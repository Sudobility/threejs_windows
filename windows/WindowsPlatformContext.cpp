// react-native-webgpu's headers before <windows.h> (its IN/OUT macros).
#include "AnimationFrames.h"
#include "WindowsPlatformContext.h"

#include <windows.h>

#include <dwmapi.h>
#include <unknwn.h>
#include <wincodec.h>
#include <winrt/base.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#pragma comment(lib, "windowscodecs.lib")
#pragma comment(lib, "dwmapi.lib")
#pragma comment(lib, "ole32.lib")

namespace ThreejsWindows {

namespace {

constexpr const char *kNotOnWindows =
    " is not supported on Windows: react-native-webgpu implements it with "
    "IOSurface (Apple) and AHardwareBuffer (Android) only";

[[noreturn]] void ThrowNotOnWindows(const char *what) {
  throw std::runtime_error(std::string(what) + kNotOnWindows);
}

/** COM for the calling thread, for as long as the object lives. */
class ComScope {
 public:
  ComScope() noexcept {
    const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    // RPC_E_CHANGED_MODE: the thread is already in an apartment (the JS
    // thread may be STA). WIC works in either; just do not uninitialise.
    m_owned = SUCCEEDED(hr);
  }
  ~ComScope() {
    if (m_owned) CoUninitialize();
  }
  ComScope(const ComScope &) = delete;
  ComScope &operator=(const ComScope &) = delete;

 private:
  bool m_owned = false;
};

void Check(HRESULT hr, const char *step) {
  if (FAILED(hr)) {
    char code[16];
    sprintf_s(code, "0x%08lX", static_cast<unsigned long>(hr));
    throw std::runtime_error(std::string("createImageBitmap: ") + step +
                             " failed (" + code + ")");
  }
}

/**
 * Decodes an encoded image (PNG, JPEG, BMP, GIF, TIFF, ICO, and any codec
 * installed on the system, such as WebP or HEIF) into tightly packed RGBA8,
 * straight (not premultiplied) alpha, first frame only.
 */
rnwgpu::ImageData Decode(std::span<const uint8_t> bytes) {
  if (bytes.empty()) {
    throw std::runtime_error("createImageBitmap: no image data");
  }
  if (bytes.size() > static_cast<size_t>(MAXDWORD)) {
    throw std::runtime_error("createImageBitmap: image data too large");
  }
  ComScope com;

  winrt::com_ptr<IWICImagingFactory> factory;
  Check(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                         CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.put())),
        "creating the WIC factory");

  // InitializeFromMemory takes a non-const pointer and reads it lazily, so
  // the stream reads from a copy this function owns until it returns.
  std::vector<uint8_t> copy(bytes.begin(), bytes.end());
  winrt::com_ptr<IWICStream> stream;
  Check(factory->CreateStream(stream.put()), "creating a stream");
  Check(stream->InitializeFromMemory(copy.data(),
                                     static_cast<DWORD>(copy.size())),
        "reading the data");

  winrt::com_ptr<IWICBitmapDecoder> decoder;
  Check(factory->CreateDecoderFromStream(stream.get(), nullptr,
                                         WICDecodeMetadataCacheOnDemand,
                                         decoder.put()),
        "finding a decoder (unknown image format?)");

  winrt::com_ptr<IWICBitmapFrameDecode> frame;
  Check(decoder->GetFrame(0, frame.put()), "decoding the first frame");

  winrt::com_ptr<IWICBitmapSource> rgba;
  Check(WICConvertBitmapSource(GUID_WICPixelFormat32bppRGBA, frame.get(),
                               rgba.put()),
        "converting to RGBA");

  UINT width = 0;
  UINT height = 0;
  Check(rgba->GetSize(&width, &height), "reading the size");
  if (width == 0 || height == 0) {
    throw std::runtime_error("createImageBitmap: the image is empty");
  }
  const UINT stride = width * 4;
  const UINT64 total = static_cast<UINT64>(stride) * height;
  if (total > static_cast<UINT64>(MAXUINT)) {
    throw std::runtime_error("createImageBitmap: image too large");
  }

  rnwgpu::ImageData result;
  result.data.resize(static_cast<size_t>(total));
  Check(rgba->CopyPixels(nullptr, stride, static_cast<UINT>(total),
                         result.data.data()),
        "copying the pixels");
  result.width = width;
  result.height = height;
  result.format = wgpu::TextureFormat::RGBA8Unorm;
  result.premultiplied = false;
  return result;
}

/** Runs a job on the Windows thread pool. */
void RunOnThreadPool(std::function<void()> job) {
  auto *heapJob = new std::function<void()>(std::move(job));
  const BOOL queued = TrySubmitThreadpoolCallback(
      [](PTP_CALLBACK_INSTANCE, void *context) {
        std::unique_ptr<std::function<void()>> owned(
            static_cast<std::function<void()> *>(context));
        (*owned)();
      },
      heapJob, nullptr);
  if (!queued) {
    // No pool thread to be had: run it here rather than lose the callback.
    std::unique_ptr<std::function<void()>> owned(heapJob);
    (*owned)();
  }
}

/**
 * requestAnimationFrame paced by the desktop compositor: DwmFlush returns
 * once DWM has composed the next frame, which is the display's refresh on
 * the monitor the app is composed on. One-shot, as the contract asks:
 * requests made before a frame arrives are coalesced into it.
 */
class DwmAnimationFrameSource : public rnwgpu::AnimationFrameSource {
 public:
  DwmAnimationFrameSource() : m_thread([this] { Run(); }) {}

  ~DwmAnimationFrameSource() override {
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_stopping = true;
    }
    m_wake.notify_all();
    if (m_thread.joinable()) m_thread.join();
  }

  void requestFrame() override {
    {
      std::lock_guard<std::mutex> lock(m_mutex);
      m_requested = true;
    }
    m_wake.notify_one();
  }

 private:
  void Run() {
    SetThreadDescription(GetCurrentThread(), L"threejs_windows frames");
    for (;;) {
      {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_wake.wait(lock, [this] { return m_requested || m_stopping; });
        if (m_stopping) return;
        m_requested = false;
      }
      if (FAILED(DwmFlush())) {
        // Composition is off (a locked or remote session): fall back to a
        // 60 Hz tick so animation keeps going.
        std::this_thread::sleep_for(std::chrono::microseconds(16667));
      }
      const auto now = std::chrono::steady_clock::now().time_since_epoch();
      deliverFrame(
          std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
    }
  }

  std::mutex m_mutex;
  std::condition_variable m_wake;
  bool m_requested = false;
  bool m_stopping = false;
  // Last, so the state above exists before the thread starts.
  std::thread m_thread;
};

} // namespace

void WindowsPlatformContext::snapshotView(
    const rnwgpu::ViewSnapshotRequest & /*request*/,
    std::function<void(rnwgpu::ImageData)> /*onPixels*/,
    std::function<void(rnwgpu::VideoFrameHandle)> /*onFrame*/,
    std::function<void(std::string)> onError) {
  if (onError) {
    onError("drawElementImageToTexture is not supported on Windows yet");
  }
}

rnwgpu::ImageData WindowsPlatformContext::createImageBitmap(
    std::string /*blobId*/, double /*offset*/, double /*size*/) {
  throw std::runtime_error(
      "createImageBitmap(Blob) is not supported on Windows: React Native "
      "Windows' blob store cannot be read from another binary. Pass the "
      "bytes instead, e.g. createImageBitmap(await blob.arrayBuffer()) or "
      "an ArrayBuffer from fetch");
}

void WindowsPlatformContext::createImageBitmapAsync(
    std::string blobId, double offset, double size,
    std::function<void(rnwgpu::ImageData)> /*onSuccess*/,
    std::function<void(std::string)> onError) {
  try {
    createImageBitmap(std::move(blobId), offset, size);
  } catch (const std::exception &e) {
    if (onError) onError(e.what());
  }
}

rnwgpu::ImageData WindowsPlatformContext::createImageBitmapFromData(
    std::span<const uint8_t> data) {
  return Decode(data);
}

void WindowsPlatformContext::createImageBitmapFromDataAsync(
    std::span<const uint8_t> data,
    std::function<void(rnwgpu::ImageData)> onSuccess,
    std::function<void(std::string)> onError) {
  // The span is only valid for this call: the job owns a copy.
  auto owned = std::make_shared<std::vector<uint8_t>>(data.begin(), data.end());
  RunOnThreadPool([owned, onSuccess = std::move(onSuccess),
                   onError = std::move(onError)] {
    try {
      auto image = Decode(*owned);
      if (onSuccess) onSuccess(std::move(image));
    } catch (const std::exception &e) {
      if (onError) onError(e.what());
    } catch (...) {
      if (onError) onError("createImageBitmap: decoding failed");
    }
  });
}

rnwgpu::VideoFrameHandle
WindowsPlatformContext::loadVideoFrame(const std::string & /*path*/) {
  ThrowNotOnWindows("loadVideoFrame");
}

rnwgpu::VideoFrameHandle WindowsPlatformContext::createTestVideoFrame(
    uint32_t /*width*/, uint32_t /*height*/,
    rnwgpu::VideoPixelFormat /*format*/) {
  ThrowNotOnWindows("createTestVideoFrame");
}

rnwgpu::VideoFrameHandle WindowsPlatformContext::createNativeBuffer(
    uint32_t /*width*/, uint32_t /*height*/, wgpu::TextureFormat /*format*/,
    bool /*displayP3*/) {
  ThrowNotOnWindows("createNativeBuffer");
}

std::unique_ptr<rnwgpu::IVideoPlayer>
WindowsPlatformContext::createTestVideoPlayer(
    const std::string & /*path*/, rnwgpu::VideoPixelFormat /*format*/) {
  ThrowNotOnWindows("createVideoPlayer");
}

rnwgpu::VideoFrameHandle
WindowsPlatformContext::wrapNativeBuffer(void * /*pointer*/) {
  ThrowNotOnWindows("wrapNativeBuffer");
}

std::function<void(void *)>
WindowsPlatformContext::retainNativeWindow(void *window) {
  // On Windows the "window" is a COM object: the view's swap-chain panel
  // (SwapChainPanel.h). COM reference counts are thread-safe, so the
  // releaser may run on the rendering thread.
  if (window != nullptr) {
    static_cast<IUnknown *>(window)->AddRef();
  }
  return [](void *retained) {
    if (retained != nullptr) {
      static_cast<IUnknown *>(retained)->Release();
    }
  };
}

std::shared_ptr<rnwgpu::AnimationFrameSource>
WindowsPlatformContext::makeAnimationFrameSource() {
  return std::make_shared<DwmAnimationFrameSource>();
}

std::string WindowsPlatformContext::writeTestVideoFile() {
  ThrowNotOnWindows("writeTestVideoFile");
}

} // namespace ThreejsWindows
