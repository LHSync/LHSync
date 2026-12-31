// The Windows part of the in-app update: the install folder, the copy of the app and its wait for SteamVR and the app.
#include <windows.h>

#include "app/app_update.h"
#include "core/util/files.h"
#include "platform/clock.h"
#include "platform/paths.h"
#include "platform/process.h"
#include "platform/single_instance.h"

namespace lhsync {

namespace {

std::wstring Wide(const std::string &s) {
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  if (n <= 1) return std::wstring();
  std::wstring w((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
  w.resize((size_t)n - 1);
  return w;
}

constexpr const char *kCopyInstance = "LHSync-update";

// true while a process of this user holds the instance name (platform/single_instance.h).
bool InstanceRuns(const std::string &name) {
  HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, Wide("Local\\" + name).c_str());
  if (!m) return false;
  CloseHandle(m);
  return true;
}

}  // namespace

std::string UpdateFolder(const std::string &payload_root) {
  // The uninstaller next to the payload is there only after LHSync-Setup.exe.
  if (payload_root.empty() || !FileExists(payload_root + "\\unins000.exe")) return std::string();
  std::string data = platform::DataDir();
  return data.empty() ? std::string() : data + "\\update";
}

bool StartUpdateInstaller(const std::string &dir, std::string *error) {
  std::string app = platform::ExecutableDir() + "\\LHSync.exe", copy = dir + "\\LHSync-update.exe";
  for (int i = 0;; i++) {
    if (InstanceRuns(kCopyInstance)) return true;  // a copy runs and waits
    if (CopyFileW(Wide(app).c_str(), Wide(copy).c_str(), FALSE)) break;
    // A copy that starts or ends, or another program (a virus scanner), holds the file: 2 s for it to let go.
    DWORD code = GetLastError();
    if (code == ERROR_SHARING_VIOLATION && i < 20) {
      platform::SleepMs(100);
      continue;
    }
    if (error) *error = "CopyFile failed (error " + std::to_string(code) + ")";
    return false;
  }
  return platform::StartDetached(copy, {"--run-update-setup", std::to_string((long long)platform::CurrentPid()), app},
                                 dir, nullptr, error, true);
}

int RunUpdateSetupMode(platform::Pid app, const std::string &app_exe) {
  platform::SingleInstance instance;
  if (!instance.Acquire(kCopyInstance, [] {})) return 0;
  // The app that started this copy ends with SteamVR; until then the wait costs nothing.
  platform::WaitProcessExit(app, -1);
  UpdateSetupOptions o;
  o.dir = platform::DataDir() + "\\update";
  o.busy = [] { return platform::ProcessRunning("vrserver.exe") || InstanceRuns(platform::AppInstanceName()); };
  o.cancelled = [&] { return GetSystemMetrics(SM_SHUTTINGDOWN) != 0 || !FileExists(app_exe); };
  o.run = [](const std::string &exe, const std::vector<std::string> &args) {
    return platform::RunProcess(exe, args, -1);
  };
  o.pause = [] { platform::SleepMs(platform::ProcessRunning("vrserver.exe") ? 2000 : 250); };
  return RunUpdateSetup(o);
}

}  // namespace lhsync
