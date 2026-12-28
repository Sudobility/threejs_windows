#include "ThreejsWindows.h"

namespace ThreejsWindows {

void RegisterThreejsWindows(
    winrt::Microsoft::ReactNative::IReactPackageBuilder const &packageBuilder) noexcept {
  // WebGPUModule registers itself through REACT_MODULE, which the app's
  // AddAttributedModules(packageBuilder, true) collects.
  RegisterWebGPUView(packageBuilder);
}

} // namespace ThreejsWindows
