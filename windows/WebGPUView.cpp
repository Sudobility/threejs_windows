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
//   3. Layout changes resize the registry entry. Unmounting switches the
//      entry to offscreen rendering and keeps it, as Android does when its
//      surface goes away: the JS context holds that entry, so a remount
//      attaches a new surface to it. Destroying the view, or a new
//      contextId, detaches and removes the entry.
//
// Sizes given to the registry are in DIPs, like Apple's points: the canvas's
// pixel size is set from JS (clientWidth * PixelRatio), and the brush
// stretches the swap chain over the visual, which RNW sizes in pixels.

// Include order matters here:
// - react-native-webgpu's headers come first, before anything that includes
//   <windows.h>: minwindef.h defines IN and OUT as empty macros, and
//   rnwgpu/api/Convertors.h names template parameters IN and OUT.
// - <unknwn.h> comes before any C++/WinRT header: C++/WinRT supports classic
//   COM interfaces (SwapChainPanel's IWinUISwapChainPanelNative) only when
//   IUnknown is declared before winrt/base.h, and WIN32_LEAN_AND_MEAN keeps
//   <windows.h> from declaring it.
#include "RNWebGPUManager.h"
#include "SurfaceRegistry.h"
#include "WebGPURuntime.h"

#include <windows.h>
#include <unknwn.h>

#include "ThreejsWindows.h"

#include <winrt/Microsoft.ReactNative.Composition.h>
#include <winrt/Microsoft.UI.Composition.h>
#include <winrt/Microsoft.UI.Composition.interop.h>

#include <NativeModules.h>

#include "SwapChainPanel.h"
#include "WebGPUModule.h"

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
        self->Detach(/* keepEntry = */ true);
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
      // Each attach has a generation: a swap chain posted for an earlier
      // panel (Dawn hands it over on its own thread, so the post can land
      // after a detach and the next attach) is dropped rather than shown.
      const uint64_t generation = ++m_generation;
      auto panel = winrt::make_self<SwapChainPanel>(
          [weak = get_weak(), dispatcher = m_dispatcher,
           generation](winrt::com_ptr<IDXGISwapChain> chain) {
            if (!dispatcher) return;
            dispatcher.Post([weak, chain, generation]() {
              if (auto self = weak.get()) self->Show(chain, generation);
            });
          });

      // The registry owns one reference to the panel, given up through the
      // releaser when Dawn is done with the surface, as MetalView does with
      // its layer. The interface pointer is the object's IUnknown (single
      // inheritance); Dawn only calls QueryInterface on it.
      IWinUISwapChainPanelNative *raw = panel.get();
      raw->AddRef();
      void *nativeSurface = static_cast<::IUnknown *>(raw);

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
  void Show(const winrt::com_ptr<IDXGISwapChain> &chain,
            uint64_t generation) noexcept {
    if (!m_visual || !m_panel || generation != m_generation) return;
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

  /**
   * Gives the surface back. With `keepEntry` (an unmount) the registry entry
   * stays and renders offscreen until a surface attaches again; otherwise it
   * is removed.
   */
  void Detach(bool keepEntry = false) noexcept {
    // Disconnected first, so that the swap chain Dawn clears while it
    // releases the surface is not forwarded to a view that is going away.
    if (m_panel) {
      m_panel->Disconnect();
      m_panel = nullptr;
    }
    ++m_generation;
    if (m_attachedId > 0) {
      auto &registry = rnwgpu::SurfaceRegistry::getInstance();
      if (auto info = registry.getSurfaceInfo(m_attachedId)) {
        if (keepEntry) {
          info->switchToOffscreen();
        } else {
          info->detachSurface();
        }
      }
      if (!keepEntry) registry.removeSurfaceInfo(m_attachedId);
      m_attachedId = 0;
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
  uint64_t m_generation = 0;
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
