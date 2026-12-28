// @sudobility/threejs_windows — react-native-webgpu's PlatformContext on Windows.
//
// What it provides:
//   - Image decoding (createImageBitmap from bytes) through WIC, on a thread
//     pool thread for the async forms.
//   - requestAnimationFrame paced by the compositor (DwmFlush), on a thread
//     of its own.
//   - retainNativeWindow for the view's swap-chain panel (a COM object).
//
// What it refuses, with an error that names Windows: blob-backed
// createImageBitmap (React Native Windows' blob store is not reachable from
// another binary; pass the bytes instead), view snapshots, video frames and
// players, and native buffers. All of those are IOSurface / AHardwareBuffer
// features of the iOS and Android builds.
#pragma once

#include "PlatformContext.h"

namespace ThreejsWindows {

class WindowsPlatformContext : public rnwgpu::PlatformContext {
 public:
  void snapshotView(const rnwgpu::ViewSnapshotRequest &request,
                    std::function<void(rnwgpu::ImageData)> onPixels,
                    std::function<void(rnwgpu::VideoFrameHandle)> onFrame,
                    std::function<void(std::string)> onError) override;

  rnwgpu::ImageData createImageBitmap(std::string blobId, double offset,
                                      double size) override;

  void createImageBitmapAsync(std::string blobId, double offset, double size,
                              std::function<void(rnwgpu::ImageData)> onSuccess,
                              std::function<void(std::string)> onError) override;

  rnwgpu::ImageData
  createImageBitmapFromData(std::span<const uint8_t> data) override;

  void createImageBitmapFromDataAsync(
      std::span<const uint8_t> data,
      std::function<void(rnwgpu::ImageData)> onSuccess,
      std::function<void(std::string)> onError) override;

  rnwgpu::VideoFrameHandle loadVideoFrame(const std::string &path) override;

  rnwgpu::VideoFrameHandle
  createTestVideoFrame(uint32_t width, uint32_t height,
                       rnwgpu::VideoPixelFormat format) override;

  rnwgpu::VideoFrameHandle createNativeBuffer(uint32_t width, uint32_t height,
                                              wgpu::TextureFormat format,
                                              bool displayP3) override;

  std::unique_ptr<rnwgpu::IVideoPlayer>
  createTestVideoPlayer(const std::string &path,
                        rnwgpu::VideoPixelFormat format) override;

  rnwgpu::VideoFrameHandle wrapNativeBuffer(void *pointer) override;

  std::function<void(void *)> retainNativeWindow(void *window) override;

  std::shared_ptr<rnwgpu::AnimationFrameSource>
  makeAnimationFrameSource() override;

  std::string writeTestVideoFile() override;
};

} // namespace ThreejsWindows
