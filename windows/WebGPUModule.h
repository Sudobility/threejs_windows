// @sudobility/threejs_windows — react-native-webgpu's native module on Windows.
//
// Registered under react-native-webgpu's own name, "WebGPUModule", so its
// JavaScript (`WebGPUModule.install()` in src/main/installNative.ts) finds it
// unchanged. install() builds react-native-webgpu's RNWebGPUManager on the JS
// runtime, which puts `RNWebGPU`, `navigator.gpu` and the WebGPU classes on
// it, exactly as the iOS and Android modules do.
//
// The app picks the module up with AddAttributedModules(packageBuilder, true);
// see ThreejsWindows.h.
#pragma once

#include <NativeModules.h>

#include <memory>

namespace rnwgpu {
class RNWebGPUManager;
} // namespace rnwgpu

namespace ThreejsWindows {

REACT_MODULE(WebGPUModule, L"WebGPUModule")
struct WebGPUModule {
  /** Runs on the JS thread when the module is created; keeps the runtime. */
  REACT_INIT(Initialize)
  void Initialize(winrt::Microsoft::ReactNative::ReactContext const &context,
                  facebook::jsi::Runtime &runtime) noexcept;

  /** Installs WebGPU on the JS runtime. Synchronous, on the JS thread. */
  REACT_SYNC_METHOD(install)
  bool install() noexcept;

  /**
   * The manager of the running instance, or null before install() and once
   * the instance is destroyed. WebGPUView reads it from the UI thread.
   */
  static std::shared_ptr<rnwgpu::RNWebGPUManager> Manager() noexcept;

 private:
  winrt::Microsoft::ReactNative::ReactContext m_context{nullptr};
  facebook::jsi::Runtime *m_runtime{nullptr};
};

} // namespace ThreejsWindows
