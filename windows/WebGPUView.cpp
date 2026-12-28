// @sudobility/threejs_windows — react-native-webgpu's WebGPUView on Windows.
//
// A Fabric Composition component registered under react-native-webgpu's own
// name, "WebGPUView", so its <Canvas> mounts it unchanged. The view is a
// SpriteVisual painted with the swap chain Dawn presents to:
//
//   1. Once the view has a contextId (from <Canvas>) and a size, it makes a
//      SwapChainPanel, a wgpu::Surface on it (WebGPURuntime::makeSurface,
//      patched for Windows) and registers it with react-native-webgpu's
//      SurfaceRegistry under that contextId, as MetalView does on Apple.
//   2. When JS configures the canvas, Dawn creates a swap chain for
//      composition and hands it to the panel, which posts it here; the view
//      wraps it in a composition surface and paints its visual with it.
//   3. Layout changes resize the registry entry; unmounting detaches the
//      surface and removes the entry.
//
// Sizes given to the registry are in DIPs, like Apple's points: the canvas's
// pixel size is set from JS (clientWidth * PixelRatio), and the brush
// stretches the swap chain over the visual, which RNW sizes in pixels.

#include "ThreejsWindows.h"

#include <windows.h>

#include <winrt/Microsoft.ReactNative.Composition.h>
#include <winrt/Microsoft.UI.Composition.h>
#include <winrt/Microsoft.UI.Composition.interop.h>

#include <NativeModules.h>

#include "RNWebGPUManager.h"
#include "SurfaceRegistry.h"
#include "SwapChainPanel.h"
#include "WebGPUModule.h"
#include "WebGPURuntime.h"

namespace ThreejsWindows {

namespace RN = winrt::Microsoft::ReactNative;
namespace Composition = winrt::Microsoft::ReactNative::Composition;
namespace UIComposition = winrt::Microsoft::UI::Composition;

// ---- the props -------------------------------------------------------------

REACT_STRUCT(WebGPUViewProps)
struct WebGPUViewProps
    : winrt::implements<WebGPUViewProps, RN::IComponentProps> {
  WebGPUViewProps(RN::ViewProps props, const RN::IComponentProps &cloneFrom)
      : ViewProps(props) {
    if (cloneFrom) {
      contextId = cloneFrom.as<WebGPUViewProps>()->contextId;
    }
  }

  void SetProp(uint32_t hash, winrt::hstring propName,
               RN::IJSValueReader value) noexcept {
    // The android* and apple* props of WebGPUViewNativeComponent have no
    // field here, so ReadProp skips them.
    RN::ReadProp(hash, propName, value, *this);
  }

  /** Allocated by RNWebGPU.allocateContextId(); 0 until React sets it. */
  REACT_FIELD(contextId)
  int32_t contextId = 0;

  const RN::ViewProps ViewProps;
};

// ---- the view --------------------------------------------------------------

class WebGPUViewImpl
    : public winrt::implements<WebGPUViewImpl,
                               winrt::Windows::Foundation::IInspectable> {
 public:
  void Initialize(const RN::ComponentView &view) noexcept {
    if (auto context = view.ReactContext()) {
      m_dispatcher = context.UIDispatcher();
    }
    m_compositor = view.as<Composition::ComponentView>().Compositor();

    view.LayoutMetricsChanged(
        [weak = get_weak()](const winrt::Windows::Foundation::IInspectable &,
                            const RN::LayoutMetricsChangedArgs &args) {
          if (auto self = weak.get()) {
            self->m_layout = args.NewLayoutMetrics();
            self->Update();
          }
        });
    view.Mounted([weak = get_weak()](
                     const winrt::Windows::Foundation::IInspectable &,
                     const RN::ComponentView &) {
      if (auto self = weak.get()) {
        self->m_mounted = true;
        self->Update();
      }
    });
    view.Unmounted([weak = get_weak()](
                       const winrt::Windows::Foundation::IInspectable &,
                       const RN::ComponentView &) {
      if (auto self = weak.get()) {
        self->m_mounted = false;
        self->Detach();
      }
    });
    view.Destroying([weak = get_weak()](
                        const winrt::Windows::Foundation::IInspectable &,
                        const RN::ComponentView &) {
      if (auto self = weak.get()) {
        self->Detach();
        self->m_visual = nullptr;
      }
    });
  }

  UIComposition::Visual CreateVisual() noexcept {
    m_visual = m_compositor.CreateSpriteVisual();
    m_visual.Comment(L"WebGPUView");
    Update();
    return m_visual;
  }

  void UpdateProps(const winrt::com_ptr<WebGPUViewProps> &props) noexcept {
    const int32_t contextId = props ? props->contextId : 0;
    if (contextId != m_contextId) {
      // A new contextId is a new canvas: the old surface is the old one's.
      Detach();
      m_contextId = contextId;
    }
    Update();
  }

 private:
  float WidthDips() const noexcept { return m_layout.Frame.Width; }
  float HeightDips() const noexcept { return m_layout.Frame.Height; }

  /** Attaches the surface once everything it needs is there; else resizes. */
  void Update() noexcept {
    if (!m_visual || !m_mounted || m_contextId <= 0) return;
    const int width = static_cast<int>(WidthDips());
    const int height = static_cast<int>(HeightDips());
    if (width <= 0 || height <= 0) return;

    if (m_attachedId == m_contextId) {
      if (auto info = rnwgpu::SurfaceRegistry::getInstance().getSurfaceInfo(
              m_attachedId)) {
        info->resize(width, height);
      }
      return;
    }
    Attach(width, height);
  }

  void Attach(int width, int height) noexcept {
    auto manager = WebGPUModule::Manager();
    // <Canvas> only renders after react-native-webgpu's module has
    // installed, so the manager is there; if it is not, the next layout or
    // props change tries again.
    if (!manager) return;

    try {
      auto panel = winrt::make_self<SwapChainPanel>(
          [weak = get_weak(),
           dispatcher = m_dispatcher](winrt::com_ptr<IDXGISwapChain> chain) {
            if (!dispatcher) return;
            dispatcher.Post([weak, chain]() {
              if (auto self = weak.get()) self->Show(chain);
            });
          });

      // The registry owns one reference to the panel, given up through the
      // releaser when Dawn is done with the surface, as MetalView does with
      // its layer.
      winrt::com_ptr<::IUnknown> unknown = panel.as<::IUnknown>();
      void *nativeSurface = unknown.detach();

      auto &runtime = rnwgpu::WebGPURuntime::shared();
      auto gpu = runtime.instance();
      auto surface = runtime.makeSurface(nativeSurface);
      if (!surface) {
        static_cast<::IUnknown *>(nativeSurface)->Release();
        OutputDebugStringA(
            "[threejs_windows] WebGPUView: Dawn refused the surface\n");
        return;
      }
      auto info = rnwgpu::SurfaceRegistry::getInstance().attachSurface(
          m_contextId, gpu, width, height, nativeSurface, std::move(surface),
          [](void *retained) {
            if (retained != nullptr) {
              static_cast<::IUnknown *>(retained)->Release();
            }
          });
      m_panel = std::move(panel);
      m_attachedId = m_contextId;
      manager->flushPendingSurfaceTransition(info);
    } catch (const std::exception &e) {
      OutputDebugStringA("[threejs_windows] WebGPUView: attach failed: ");
      OutputDebugStringA(e.what());
      OutputDebugStringA("\n");
    } catch (...) {
      OutputDebugStringA("[threejs_windows] WebGPUView: attach failed\n");
    }
  }

  /** Paints the visual with Dawn's swap chain. UI thread. */
  void Show(const winrt::com_ptr<IDXGISwapChain> &chain) noexcept {
    if (!m_visual) return;
    if (!chain) {
      m_visual.Brush(nullptr);
      return;
    }
    try {
      auto interop = m_compositor.as<UIComposition::ICompositorInterop>();
      UIComposition::ICompositionSurface surface{nullptr};
      winrt::check_hresult(
          interop->CreateCompositionSurfaceForSwapChain(chain.get(), &surface));
      auto brush = m_compositor.CreateSurfaceBrush(surface);
      brush.Stretch(UIComposition::CompositionStretch::Fill);
      m_visual.Brush(brush);
    } catch (...) {
      OutputDebugStringA(
          "[threejs_windows] WebGPUView: could not show the swap chain\n");
    }
  }

  void Detach() noexcept {
    if (m_attachedId > 0) {
      auto &registry = rnwgpu::SurfaceRegistry::getInstance();
      if (auto info = registry.getSurfaceInfo(m_attachedId)) {
        info->detachSurface();
      }
      registry.removeSurfaceInfo(m_attachedId);
      m_attachedId = 0;
    }
    if (m_panel) {
      m_panel->Disconnect();
      m_panel = nullptr;
    }
    if (m_visual) m_visual.Brush(nullptr);
  }

  RN::IReactDispatcher m_dispatcher{nullptr};
  UIComposition::Compositor m_compositor{nullptr};
  UIComposition::SpriteVisual m_visual{nullptr};
  RN::LayoutMetrics m_layout{};
  winrt::com_ptr<SwapChainPanel> m_panel;
  int32_t m_contextId = 0;
  int32_t m_attachedId = 0;
  // Treated as mounted until RNW says otherwise: the first attach must not
  // depend on the order of the Mounted event and the first layout.
  bool m_mounted = true;
};

// ---- registration ----------------------------------------------------------

void RegisterWebGPUView(RN::IReactPackageBuilder const &packageBuilder) noexcept {
  packageBuilder.as<RN::IReactPackageBuilderFabric>().AddViewComponent(
      L"WebGPUView", [](RN::IReactViewComponentBuilder const &builder) noexcept {
        builder.SetCreateProps([](RN::ViewProps props,
                                  const RN::IComponentProps &cloneFrom) noexcept {
          return winrt::make<WebGPUViewProps>(props, cloneFrom);
        });
        builder.SetUpdatePropsHandler(
            [](const RN::ComponentView &view, const RN::IComponentProps &newProps,
               const RN::IComponentProps & /*oldProps*/) noexcept {
              if (auto data = view.UserData()) {
                winrt::get_self<WebGPUViewImpl>(data)->UpdateProps(
                    newProps ? newProps.as<WebGPUViewProps>() : nullptr);
              }
            });
        auto compBuilder =
            builder.as<Composition::IReactCompositionViewComponentBuilder>();
        compBuilder.SetViewComponentViewInitializer(
            [](const RN::ComponentView &view) noexcept {
              auto impl = winrt::make_self<WebGPUViewImpl>();
              impl->Initialize(view);
              view.UserData(*impl);
            });
        compBuilder.SetCreateVisualHandler(
            [](const RN::ComponentView &view) noexcept -> UIComposition::Visual {
              if (auto data = view.UserData()) {
                return winrt::get_self<WebGPUViewImpl>(data)->CreateVisual();
              }
              return nullptr;
            });
        // The visual's brush is the swap chain: RNW must not paint a
        // background colour over it.
        compBuilder.SetViewFeatures(Composition::ComponentViewFeatures::Default &
                                    ~Composition::ComponentViewFeatures::Background);
      });
}

} // namespace ThreejsWindows
