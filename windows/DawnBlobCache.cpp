// @sudobility/threejs_windows — react-native-webgpu's DawnBlobCache on Windows.
//
// Compiled in place of react-native-webgpu's cpp/rnwgpu/DawnBlobCache.cpp,
// which keeps Dawn's pipeline cache on disk with POSIX calls (stat, mkdir,
// opendir, getpid) and does not build with MSVC. This is the same cache with
// std::filesystem: the same limits, the same entry format (key size, value
// size, key, value; one file per entry named by the FNV-1a hash of its key),
// the same write-aside-and-rename, the same tidying, and the same one
// background writer. Upstream's comments explain the policies; the ones here
// cover what differs on Windows.
//
// WebGPUModule::install() sets the directory (the app's local cache folder);
// until it does, chain() leaves devices without a cache, as upstream.

#include "DawnBlobCache.h"

#include <windows.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

namespace rnwgpu {

namespace {

namespace fs = std::filesystem;

constexpr uint64_t kMaxCacheBytes = 64 * 1024 * 1024;
constexpr uint64_t kMaxEntryBytes = kMaxCacheBytes / 2;
constexpr std::chrono::seconds kAbandonedWrite{60};
constexpr std::chrono::seconds kMeasureAgainAfter{10};

// Paths are kept as UTF-8 std::string (as the header's API takes them) and
// made into fs::path, which is UTF-16 on Windows, only where used.
fs::path toPath(const std::string &utf8) {
  return fs::path(std::u8string(utf8.begin(), utf8.end()));
}

std::mutex &directoryMutex() {
  static std::mutex *const mutex = new std::mutex;
  return *mutex;
}

std::string &directorySlot() {
  static std::string *const directory = new std::string;
  return *directory;
}

std::string directory() {
  std::lock_guard<std::mutex> lock(directoryMutex());
  return directorySlot();
}

thread_local uint64_t refusedStores = 0;

class Writer {
 public:
  static Writer &shared() {
    // Never destroyed: a store can still be queued as the process exits, and
    // joining a thread from a static destructor deadlocks on the loader lock.
    static Writer *const writer = new Writer;
    return *writer;
  }

  void post(std::function<void()> job) {
    std::lock_guard<std::mutex> lock(_mutex);
    _queue.push_back(std::move(job));
    if (!_started) {
      try {
        std::thread([this] { run(); }).detach();
        _started = true;
      } catch (const std::system_error &) {
        _queue.clear();
        return;
      }
    }
    _wake.notify_one();
  }

  void wait() {
    std::unique_lock<std::mutex> lock(_mutex);
    _idle.wait(lock, [this] { return _queue.empty() && !_busy; });
  }

  // Read and written by jobs only.
  std::string tidied;
  uint64_t total = 0;
  fs::file_time_type measuredModification{};
  std::chrono::steady_clock::time_point measuredAt{};

 private:
  void run() {
    SetThreadDescription(GetCurrentThread(), L"threejs_windows blob cache");
    std::unique_lock<std::mutex> lock(_mutex);
    for (;;) {
      _wake.wait(lock, [this] { return !_queue.empty(); });
      std::function<void()> job = std::move(_queue.front());
      _queue.pop_front();
      _busy = true;
      lock.unlock();
      try {
        job();
      } catch (...) {
        // Best effort: a failed store is a cache miss next launch.
      }
      job = nullptr;
      lock.lock();
      _busy = false;
      if (_queue.empty()) {
        _idle.notify_all();
      }
    }
  }

  std::mutex _mutex;
  std::condition_variable _wake;
  std::condition_variable _idle;
  std::deque<std::function<void()>> _queue;
  bool _started = false;
  bool _busy = false;
};

fs::path entryPath(const std::string &dir, size_t keySize, const uint8_t *key) {
  uint64_t hash = 14695981039346656037ull;
  for (size_t i = 0; i < keySize; ++i) {
    hash ^= key[i];
    hash *= 1099511628211ull;
  }
  char name[17];
  snprintf(name, sizeof(name), "%016llx", static_cast<unsigned long long>(hash));
  return toPath(dir) / name;
}

uint64_t entryBytes(size_t keySize, size_t valueSize) {
  return 2 * sizeof(uint64_t) + keySize + valueSize;
}

struct Contents {
  std::vector<fs::path> entries;
  uint64_t bytes = 0;
};

Contents measure(const std::string &dir);
void tidy(const std::string &dir);

bool changedSinceMeasured(const std::string &dir) {
  const Writer &writer = Writer::shared();
  if (std::chrono::steady_clock::now() - writer.measuredAt > kMeasureAgainAfter) {
    return true;
  }
  std::error_code error;
  const auto modified = fs::last_write_time(toPath(dir), error);
  return error || modified != writer.measuredModification;
}

size_t loadEntry(size_t keySize, const uint8_t *key, size_t valueSize,
                 uint8_t *value, void * /*userdata1*/, void * /*userdata2*/) {
  const std::string dir = directory();
  if (dir.empty()) {
    return 0;
  }
  // _wfopen with FILE_SHARE_READ | FILE_SHARE_DELETE semantics is not
  // available through fopen; a load racing a rename can fail to open or make
  // the rename fail, and either is just a miss.
  FILE *file = _wfopen(entryPath(dir, keySize, key).c_str(), L"rb");
  if (file == nullptr) {
    return 0;
  }
  size_t result = 0;
  uint64_t sizes[2] = {0, 0};
  if (fread(sizes, sizeof(sizes), 1, file) == 1 && sizes[0] == keySize) {
    std::vector<uint8_t> storedKey(keySize);
    if (fread(storedKey.data(), 1, keySize, file) == keySize &&
        memcmp(storedKey.data(), key, keySize) == 0) {
      const __int64 start = _ftelli64(file);
      _fseeki64(file, 0, SEEK_END);
      const size_t stored = static_cast<size_t>(_ftelli64(file) - start);
      if (stored == sizes[1]) {
        if (value == nullptr || valueSize == 0) {
          result = stored;
        } else if (valueSize >= stored) {
          _fseeki64(file, start, SEEK_SET);
          result = fread(value, 1, stored, file) == stored ? stored : 0;
        }
      }
    }
  }
  fclose(file);
  return result;
}

void writeEntry(const std::string &dir, const std::vector<uint8_t> &key,
                const std::vector<uint8_t> &value) {
  Writer &writer = Writer::shared();
  if (writer.tidied != dir) {
    tidy(dir);
  }
  const fs::path path = entryPath(dir, key.size(), key.data());
  const uint64_t bytes = entryBytes(key.size(), value.size());
  std::error_code error;
  const uint64_t previousBytes =
      fs::is_regular_file(path, error) ? fs::file_size(path, error) : 0;
  if (previousBytes == 0) {
    fs::create_directories(toPath(dir), error);
  }
  const uint64_t growth = bytes > previousBytes ? bytes - previousBytes : 0;
  if (growth > 0 && writer.total + growth > kMaxCacheBytes) {
    if (changedSinceMeasured(dir)) {
      writer.total = measure(dir).bytes;
    }
    if (writer.total + growth > kMaxCacheBytes) {
      return;
    }
  }
  fs::path temporary = path;
  temporary += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
  FILE *file = _wfopen(temporary.c_str(), L"wb");
  if (file == nullptr) {
    return;
  }
  const uint64_t sizes[2] = {key.size(), value.size()};
  bool written = fwrite(sizes, sizeof(sizes), 1, file) == 1 &&
                 fwrite(key.data(), 1, key.size(), file) == key.size() &&
                 fwrite(value.data(), 1, value.size(), file) == value.size();
  written = fclose(file) == 0 && written;
  // std::filesystem::rename replaces an existing entry (MoveFileExW with
  // MOVEFILE_REPLACE_EXISTING).
  if (written) {
    fs::rename(temporary, path, error);
  }
  if (!written || error) {
    fs::remove(temporary, error);
    return;
  }
  writer.total += bytes - previousBytes;
}

void storeEntry(size_t keySize, const uint8_t *key, size_t valueSize,
                const uint8_t *value, void * /*userdata1*/, void * /*userdata2*/) {
  const std::string dir = directory();
  if (dir.empty()) {
    return;
  }
  if (entryBytes(keySize, valueSize) > kMaxEntryBytes) {
    refusedStores++;
    return;
  }
  Writer::shared().post([dir, key = std::vector<uint8_t>(key, key + keySize),
                         value = std::vector<uint8_t>(value, value + valueSize)] {
    writeEntry(dir, key, value);
  });
}

enum class Kind { Entry, Temporary, Other };

Kind kindOf(const std::wstring &name) {
  if (name.size() < 16) {
    return Kind::Other;
  }
  for (size_t i = 0; i < 16; i++) {
    const wchar_t c = name[i];
    if (!((c >= L'0' && c <= L'9') || (c >= L'a' && c <= L'f'))) {
      return Kind::Other;
    }
  }
  if (name.size() == 16) {
    return Kind::Entry;
  }
  if (name[16] != L'.') {
    return Kind::Other;
  }
  size_t i = 17;
  while (i < name.size() && name[i] >= L'0' && name[i] <= L'9') {
    i++;
  }
  return i > 17 && name.compare(i, std::wstring::npos, L".tmp") == 0
             ? Kind::Temporary
             : Kind::Other;
}

void noteMeasured(const std::string &dir) {
  Writer &writer = Writer::shared();
  std::error_code error;
  writer.measuredModification = fs::last_write_time(toPath(dir), error);
  if (error) writer.measuredModification = {};
  writer.measuredAt = std::chrono::steady_clock::now();
}

Contents measure(const std::string &dir) {
  Contents contents;
  std::error_code error;
  const auto now = fs::file_time_type::clock::now();
  for (fs::directory_iterator it(toPath(dir), error), end; !error && it != end;
       it.increment(error)) {
    const fs::path path = it->path();
    const Kind kind = kindOf(path.filename().wstring());
    if (kind == Kind::Other) {
      continue;
    }
    std::error_code entryError;
    if (kind == Kind::Temporary) {
      const auto written = fs::last_write_time(path, entryError);
      if (!entryError && now - written > kAbandonedWrite) {
        fs::remove(path, entryError);
      }
      continue;
    }
    const uint64_t size = fs::file_size(path, entryError);
    if (entryError) {
      continue;
    }
    contents.bytes += size;
    contents.entries.push_back(path);
  }
  noteMeasured(dir);
  return contents;
}

void tidy(const std::string &dir) {
  Writer &writer = Writer::shared();
  Contents contents = measure(dir);
  if (contents.bytes > kMaxCacheBytes) {
    std::error_code error;
    for (const auto &path : contents.entries) {
      fs::remove(path, error);
    }
    contents.bytes = 0;
    noteMeasured(dir);
  }
  writer.total = contents.bytes;
  writer.tidied = dir;
}

} // namespace

void DawnBlobCache::setDirectory(const std::string &dir) {
  std::string usable = dir;
  if (!usable.empty()) {
    std::error_code error;
    fs::create_directories(toPath(usable), error);
    if (!fs::is_directory(toPath(usable), error)) {
      usable.clear();
    }
  }
  {
    std::lock_guard<std::mutex> lock(directoryMutex());
    directorySlot() = usable;
  }
  if (!usable.empty()) {
    Writer::shared().post([usable] { tidy(usable); });
  }
}

bool DawnBlobCache::chain(wgpu::DeviceDescriptor &descriptor,
                          WGPUDawnCacheDeviceDescriptor &storage) {
  if (directory().empty()) {
    return false;
  }
  storage.dawnLoadCacheDataCallbackInfo.callback = loadEntry;
  storage.dawnStoreCacheDataCallbackInfo.callback = storeEntry;
  storage.chain.next = reinterpret_cast<WGPUChainedStruct *>(
      const_cast<wgpu::ChainedStruct *>(descriptor.nextInChain));
  descriptor.nextInChain = reinterpret_cast<wgpu::ChainedStruct *>(&storage);
  return true;
}

void DawnBlobCache::post(std::function<void()> job) {
  Writer::shared().post(std::move(job));
}

uint64_t DawnBlobCache::refusedStoresOnThisThread() { return refusedStores; }

void DawnBlobCache::waitForWrites() { Writer::shared().wait(); }

} // namespace rnwgpu
