// @sudobility/threejs_windows — rnwgpu::waitForSharedFence on Windows.
//
// react-native-webgpu's NativeBufferViewRegistry.h declares it for every
// platform and its present() calls it outside Android, but only Android
// (NativeBufferViewRegistry.cpp) and Apple (apple/NativeBufferFenceWait.mm)
// define it. Windows has no native buffers (WindowsPlatformContext refuses to
// make or wrap one), so no fence can be presented: this reports the wait as
// failed, which present() treats as a dropped buffer, and links.

#include "NativeBufferViewRegistry.h"

#include <cstdint>
#include <functional>
#include <utility>

namespace rnwgpu {

void waitForSharedFence(wgpu::SharedFence /*fence*/,
                        uint64_t /*signaledValue*/,
                        std::function<void(bool)> done) {
  if (done) {
    std::move(done)(false);
  }
}

} // namespace rnwgpu
