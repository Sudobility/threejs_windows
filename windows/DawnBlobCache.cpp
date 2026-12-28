// @sudobility/threejs_windows — react-native-webgpu's DawnBlobCache on Windows.
//
// Compiled in place of react-native-webgpu's cpp/rnwgpu/DawnBlobCache.cpp,
// which keeps Dawn's pipeline cache on disk with POSIX calls and does not
// build with MSVC. Same header, same behaviour as upstream when no cache
// directory is set: chain() leaves the device descriptor alone, so Dawn
// compiles shaders and pipelines afresh each launch, and post() runs jobs in
// order on one background thread (GPUDevice flushes pipeline caches through
// it).
//
// A disk cache on Windows (std::filesystem under %LOCALAPPDATA%) is the
// natural next step; until then setDirectory() is accepted and ignored.

#include "DawnBlobCache.h"

#include <windows.h>

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <thread>
#include <utility>

namespace rnwgpu {

namespace {

class Writer {
 public:
  static Writer &shared() {
    // Never destroyed: jobs may still be queued while the process exits, and
    // joining a thread from a static destructor deadlocks under the loader
    // lock.
    static Writer *writer = new Writer();
    return *writer;
  }

  void post(std::function<void()> job) {
    {
      std::lock_guard<std::mutex> lock(_mutex);
      _jobs.push_back(std::move(job));
      if (!_started) {
        _started = true;
        std::thread([this] { run(); }).detach();
      }
    }
    _changed.notify_all();
  }

  void wait() {
    std::unique_lock<std::mutex> lock(_mutex);
    _changed.wait(lock, [this] { return _jobs.empty() && !_busy; });
  }

 private:
  void run() {
    SetThreadDescription(GetCurrentThread(), L"threejs_windows blob cache");
    std::unique_lock<std::mutex> lock(_mutex);
    for (;;) {
      _changed.wait(lock, [this] { return !_jobs.empty(); });
      auto job = std::move(_jobs.front());
      _jobs.pop_front();
      _busy = true;
      lock.unlock();
      try {
        if (job) job();
      } catch (...) {
        // A failed job must not take the queue down with it.
      }
      lock.lock();
      _busy = false;
      _changed.notify_all();
    }
  }

  std::mutex _mutex;
  std::condition_variable _changed;
  std::deque<std::function<void()>> _jobs;
  bool _started = false;
  bool _busy = false;
};

} // namespace

void DawnBlobCache::setDirectory(const std::string & /*directory*/) {}

bool DawnBlobCache::chain(wgpu::DeviceDescriptor & /*descriptor*/,
                          WGPUDawnCacheDeviceDescriptor & /*storage*/) {
  return false;
}

void DawnBlobCache::post(std::function<void()> job) {
  Writer::shared().post(std::move(job));
}

uint64_t DawnBlobCache::refusedStoresOnThisThread() { return 0; }

void DawnBlobCache::waitForWrites() { Writer::shared().wait(); }

} // namespace rnwgpu
