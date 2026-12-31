// In-app update (Windows). Update downloads LHSync-Setup.exe of the newer release into the update folder and checks it.
// SteamVR holds the driver and the setup replaces this app's file, so a copy of the app in the update folder then waits
// until both are closed and runs the setup.
//
// Update folder <data folder>\update:
//   LHSync-Setup.exe    the checked setup (LHSync-Setup.exe.part during the download)
//   update.json         {"version", "sha256", "error"}: the setup waits; with an error it was not installed
//   LHSync-update.exe   the copy of the app that runs the setup
//   setup.log           log of the last setup run
// The copy deletes the setup after its run, and update.json and setup.log when it succeeded. The next start of the app
// deletes the copy, and all of it once the app is of that version.
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "app/pages/model.h"
#include "app/update_check.h"
#include "platform/process.h"
#include "platform/run.h"

namespace lhsync {

struct PendingUpdate {
  std::string version;
  std::string sha256;  // of LHSync-Setup.exe
  std::string error;   // reason the setup was not installed; empty: it waits
};
// false without an update.json that holds a version, a SHA-256 and, unless it holds an error, its setup in the folder.
bool ReadPendingUpdate(const std::string &dir, PendingUpdate &p);
bool WritePendingUpdate(const std::string &dir, const PendingUpdate &p);
// Deletes the files listed above; the folder too when it is then empty.
void ClearUpdateFolder(const std::string &dir);

class AppUpdate {
 public:
  struct Options {
    std::string dir;         // update folder; empty: no in-app update, the page opens the download page
    std::string version;     // of this app
    std::string repository;  // <owner>/<name>
    std::string download_base = "https://github.com";
    // Starts the copy of the app that runs the setup (RunUpdateSetup). Called on the caller's or the download's thread.
    std::function<bool(std::string *error)> start_installer;
  };

  explicit AppUpdate(Options options);
  ~AppUpdate();  // Stop()

  // Takes up an update that waits in the folder; empties the folder otherwise.
  void Load();
  // A result of the update check.
  void Found(const UpdateResult &r);
  // Downloads the found release.
  void Begin();
  // Ends a download.
  void Stop();
  // The update fields of the model. true when one changed.
  bool Poll(pages::PageModel &m);

 private:
  void Download(UpdateResult r);
  void SetState(pages::PageModel::Update state, const std::string &error);

  Options opt_;
  std::thread thread_;
  std::atomic<bool> stop_{false};
  std::mutex mu_;
  UpdateResult found_;
  std::string version_;  // of the shown update; empty: none
  pages::PageModel::Update state_ = pages::PageModel::Update::Found;
  int percent_ = 0;
  std::string error_;
};

struct UpdateSetupOptions {
  std::string dir;                      // update folder
  std::function<bool()> busy;           // SteamVR or the app runs
  std::function<bool()> cancelled;      // Windows shuts down, or the app was uninstalled
  std::function<platform::RunResult(const std::string &exe, const std::vector<std::string> &args)> run;
  std::function<void()> pause;          // between two looks at busy
};
// Waits until nothing is busy, checks the setup again, runs it and deletes it. Returns the exit code of the process.
int RunUpdateSetup(const UpdateSetupOptions &o);

#ifdef _WIN32
// Update folder of an app that LHSync-Setup.exe installed under payload_root; "" for any other (the zip, a build folder).
std::string UpdateFolder(const std::string &payload_root);
// Copies this app into dir and starts the copy with --run-update-setup <pid of this process> <path of this app>.
bool StartUpdateInstaller(const std::string &dir, std::string *error);
// The mode --run-update-setup.
int RunUpdateSetupMode(platform::Pid app, const std::string &app_exe);
#endif

}  // namespace lhsync
