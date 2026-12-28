// @sudobility/threejs_windows — the surface Dawn draws a WebGPUView into.
//
// React Native Windows views are Composition visuals, not XAML elements, and
// Dawn has no surface type for a visual. It has one for a WinUI
// SwapChainPanel, and of the panel it uses one method only: it creates a swap
// chain for composition and calls ISwapChainPanelNative::SetSwapChain with it
// (src/dawn/native/d3d/SwapChainD3D.cpp, WindowsWinUISwapChainPanel).
//
// SwapChainPanel is that interface and nothing else. It passes each swap
// chain to the view, which wraps it in a composition surface and paints its
// own visual with it. Dawn may call it from any thread (the one that
// configures the canvas, the JS thread as a rule); the view hops to the UI
// thread before touching composition.
#pragma once

#include <unknwn.h>

#include <dxgi1_2.h>
#include <winrt/base.h>

#include <functional>
#include <mutex>
#include <utility>

namespace ThreejsWindows {

/**
 * microsoft.ui.xaml.media.dxinterop.h's ISwapChainPanelNative (the WinUI 3
 * one), declared here with its IID so the package needs no XAML headers.
 * Dawn declares it the same way.
 */
struct __declspec(uuid("63aad0b8-7c24-40ff-85a8-640d944cc325"))
    IWinUISwapChainPanelNative : ::IUnknown {
  virtual HRESULT __stdcall SetSwapChain(IDXGISwapChain *swapChain) = 0;
};

class SwapChainPanel
    : public winrt::implements<SwapChainPanel, IWinUISwapChainPanelNative> {
 public:
  /** Receives each swap chain Dawn creates, or null when it lets go. */
  using SwapChainCallback =
      std::function<void(winrt::com_ptr<IDXGISwapChain>)>;

  explicit SwapChainPanel(SwapChainCallback onSwapChain)
      : m_onSwapChain(std::move(onSwapChain)) {}

  HRESULT __stdcall SetSwapChain(IDXGISwapChain *swapChain) noexcept override {
    winrt::com_ptr<IDXGISwapChain> held;
    held.copy_from(swapChain);
    SwapChainCallback callback;
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      callback = m_onSwapChain;
    }
    if (callback) {
      try {
        callback(std::move(held));
      } catch (...) {
        return E_FAIL;
      }
    }
    return S_OK;
  }

  /**
   * Stops forwarding swap chains. Dawn can outlive the view's interest in
   * the panel (the surface is released on Dawn's schedule), so the view
   * disconnects when it detaches.
   */
  void Disconnect() noexcept {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_onSwapChain = nullptr;
  }

 private:
  std::mutex m_mutex;
  SwapChainCallback m_onSwapChain;
};

} // namespace ThreejsWindows
