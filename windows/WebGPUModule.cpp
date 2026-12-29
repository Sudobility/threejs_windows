// react-native-webgpu's headers before <windows.h>: minwindef.h defines IN
// and OUT as empty macros, and rnwgpu/api/Convertors.h names template
// parameters IN and OUT.
#include "DawnBlobCache.h"
#include "RNWebGPUManager.h"

#include "WebGPUModule.h"

#include <windows.h>
#include <shlobj.h>

#include <filesystem>
#include <mutex>
#include <string>
#include <utility>

#include "WindowsPlatformContext.h"

// SHGetKnownFolderPath.
#pragma comment(lib, "shell32.lib")

namespace ThreejsWindows {

namespace RN = winrt::Microsoft::ReactNative;

namespace {

// Where Dawn keeps the pipelines it compiles, so a relaunch does not compile
// them again (see DawnBlobCache): %LOCALAPPDATA%\<executable name>\webgpu-dawn,
// UTF-8. A packaged app's writes there are redirected into its package's
// LocalCache folder by Windows, so this serves packaged and unpackaged apps
// alike. Empty when either folder cannot be found: the cache stays off.
std::string CacheDirectory() noexcept {
  try {
    PWSTR localAppData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT,
                                    nullptr, &localAppData))) {
      return {};
    }
    std::filesystem::path dir(localAppData);
    CoTaskMemFree(localAppData);
    std::wstring module(MAX_PATH, L'\0');
    for (;;) {
      const DWORD length = GetModuleFileNameW(
          nullptr, module.data(), static_cast<DWORD>(module.size()));
      if (length == 0) {
        return {};
      }
      if (length < module.size()) {
        module.resize(length);
        break;
      }
      module.resize(module.size() * 2);
    }
    dir /= std::filesystem::path(module).stem();
    dir /= L"webgpu-dawn";
    const std::u8string utf8 = dir.u8string();
    return std::string(utf8.begin(), utf8.end());
  } catch (...) {
    return {};
  }
}

struct InstalledManager {
  std::shared_ptr<rnwgpu::RNWebGPUManager> manager;
  // The runtime it was installed on. A reload makes a new runtime, and a
  // manager from the old one must never serve it.
  facebook::jsi::Runtime *runtime = nullptr;
};

std::mutex &ManagerMutex() noexcept {
  static std::mutex mutex;
  return mutex;
}

InstalledManager &ManagerSlot() noexcept {
  static InstalledManager slot;
  return slot;
}

void Log(const char *message) noexcept {
  OutputDebugStringA("[threejs_windows] ");
  OutputDebugStringA(message);
  OutputDebugStringA("\n");
}

} // namespace

void WebGPUModule::Initialize(RN::ReactContext const &context,
                              facebook::jsi::Runtime &runtime) noexcept {
  m_context = context;
  m_runtime = &runtime;

  // The manager belongs to this instance: drop it when the instance goes, so
  // a reload installs a fresh one. Its destructor touches no JSI (it clears
  // the surface registry and the current platform context), so it is safe
  // here whatever state the runtime is in.
  context.Notifications().Subscribe(
      RN::ReactNotificationId<RN::InstanceDestroyedEventArgs>{
          L"ReactNative.InstanceSettings", L"InstanceDestroyed"},
      [runtime = &runtime](
          winrt::Windows::Foundation::IInspectable const & /*sender*/,
          RN::ReactNotificationArgs<RN::InstanceDestroyedEventArgs> const
              &args) noexcept {
        std::shared_ptr<rnwgpu::RNWebGPUManager> retired;
        {
          std::lock_guard<std::mutex> lock(ManagerMutex());
          auto &slot = ManagerSlot();
          if (slot.runtime == runtime) {
            retired = std::move(slot.manager);
            slot.runtime = nullptr;
          }
        }
        retired.reset();
        args.Subscription().Unsubscribe();
      });
}

bool WebGPUModule::install() noexcept {
  if (!m_runtime) {
    // Web debugging runs JS in a browser: there is no JSI runtime to install
    // on.
    Log("install: no JSI runtime (is the app using web debugging?)");
    return false;
  }
  {
    std::lock_guard<std::mutex> lock(ManagerMutex());
    const auto &slot = ManagerSlot();
    if (slot.manager && slot.runtime == m_runtime) {
      return true;
    }
  }

  auto callInvoker = m_context.CallInvoker();
  if (!callInvoker) {
    Log("install: the React context has no CallInvoker");
    return false;
  }

  // A manager left from another runtime goes first: its destructor clears
  // the process-wide surface registry, which must not happen to the surfaces
  // of the manager made next.
  std::shared_ptr<rnwgpu::RNWebGPUManager> stale;
  {
    std::lock_guard<std::mutex> lock(ManagerMutex());
    auto &slot = ManagerSlot();
    stale = std::move(slot.manager);
    slot.runtime = nullptr;
  }
  stale.reset();

  // Before the manager, as on iOS and Android: devices made from here on
  // chain the cache. Setting it again on a reload is harmless.
  rnwgpu::DawnBlobCache::setDirectory(CacheDirectory());

  try {
    auto platformContext = std::make_shared<WindowsPlatformContext>();
    auto manager = std::make_shared<rnwgpu::RNWebGPUManager>(
        m_runtime, std::move(callInvoker), std::move(platformContext));
    std::lock_guard<std::mutex> lock(ManagerMutex());
    auto &slot = ManagerSlot();
    slot.manager = std::move(manager);
    slot.runtime = m_runtime;
    return true;
  } catch (const std::exception &e) {
    Log("install failed:");
    Log(e.what());
    return false;
  } catch (...) {
    Log("install failed with an unknown exception");
    return false;
  }
}

std::shared_ptr<rnwgpu::RNWebGPUManager> WebGPUModule::Manager() noexcept {
  std::lock_guard<std::mutex> lock(ManagerMutex());
  return ManagerSlot().manager;
}

} // namespace ThreejsWindows
