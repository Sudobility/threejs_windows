#include "WebGPUModule.h"

#include <windows.h>

#include <mutex>
#include <utility>

#include "RNWebGPUManager.h"
#include "WindowsPlatformContext.h"

namespace ThreejsWindows {

namespace RN = winrt::Microsoft::ReactNative;

namespace {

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
