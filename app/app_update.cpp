#include "app/app_update.h"

#include <filesystem>
#include <fstream>
#include <system_error>
#include <utility>

#include "core/util/files.h"
#include "core/util/json.h"
#include "core/util/sha256.h"
#include "core/util/strings.h"
#include "platform/http.h"
#include "platform/paths.h"

namespace lhsync {

using State = pages::PageModel::Update;

namespace {

constexpr const char *kJsonFile = "update.json";
constexpr const char *kPartFile = "LHSync-Setup.exe.part";
constexpr const char *kLogFile = "setup.log";
constexpr const char *kCopyFile = "LHSync-update.exe";

constexpr int kMaxTries = 5;  // setup runs that met SteamVR or the app again

std::string In(const std::string &dir, const char *file) { return dir + "\\" + file; }

bool Remove(const std::string &path) {
  std::error_code ec;
  std::filesystem::remove(std::filesystem::u8path(path), ec);
  return !ec;
}

bool Sha256Matches(const std::string &path, const std::string &sha256) {
  std::string data;
  if (sha256.empty() || !ReadFile(path, data)) return false;
  Sha256Digest d = Sha256(data.data(), data.size());
  return ToHex(d.data(), d.size()) == sha256;
}

std::string Text(const JVal &v, const char *key) {
  const JVal *s = v.get(key);
  return s && s->t == JVal::Str ? s->s : std::string();
}

}  // namespace

bool ReadPendingUpdate(const std::string &dir, PendingUpdate &p) {
  std::string text;
  JVal v;
  if (dir.empty() || !ReadFile(In(dir, kJsonFile), text) || !JParse(text, v)) return false;
  p.version = Text(v, "version");
  p.sha256 = Text(v, "sha256");
  p.error = Text(v, "error");
  std::vector<int> parts;
  return ParseVersion(p.version, parts) && !p.sha256.empty() &&
         (!p.error.empty() || FileExists(In(dir, kUpdateSetupFile)));
}

bool WritePendingUpdate(const std::string &dir, const PendingUpdate &p) {
  JsonWriter w;
  w.BeginObject().Key("version").Str(p.version).Key("sha256").Str(p.sha256).Key("error").Str(p.error).EndObject();
  return WriteFileAtomic(In(dir, kJsonFile), w.str());
}

void ClearUpdateFolder(const std::string &dir) {
  if (dir.empty()) return;
  // update.json first: a waiting copy installs nothing without it.
  for (const char *file : {kJsonFile, kPartFile, kUpdateSetupFile, kLogFile, kCopyFile}) Remove(In(dir, file));
  Remove(dir);
}

AppUpdate::AppUpdate(Options options) : opt_(std::move(options)) {}

AppUpdate::~AppUpdate() { Stop(); }

void AppUpdate::Load() {
  if (opt_.dir.empty()) return;
  PendingUpdate p;
  if (!ReadPendingUpdate(opt_.dir, p) || CompareVersions(p.version, opt_.version) <= 0) {
    ClearUpdateFolder(opt_.dir);
    return;
  }
  std::string error = p.error;
  bool waits = error.empty() && opt_.start_installer && opt_.start_installer(&error);
  std::lock_guard<std::mutex> lock(mu_);
  version_ = p.version;
  SetState(waits ? State::Ready : State::NotInstalled, error);
}

void AppUpdate::Found(const UpdateResult &r) {
  if (!r.ok || !r.newer) return;
  std::lock_guard<std::mutex> lock(mu_);
  found_ = r;
  if (state_ == State::Downloading) return;
  if (!version_.empty() && CompareVersions(r.version, version_) <= 0) return;  // that one waits or failed
  version_ = r.version;
  SetState(State::Found, std::string());
}

void AppUpdate::Begin() {
  UpdateResult r;
  {
    std::lock_guard<std::mutex> lock(mu_);
    if (opt_.dir.empty() || found_.setup_sha256.empty() || state_ == State::Downloading || state_ == State::Ready) return;
    r = found_;
    version_ = r.version;
    percent_ = 0;
    SetState(State::Downloading, std::string());
  }
  if (thread_.joinable()) thread_.join();
  stop_ = false;
  thread_ = std::thread([this, r] { Download(r); });
}

void AppUpdate::Stop() {
  stop_ = true;
  if (thread_.joinable()) thread_.join();
}

void AppUpdate::Download(UpdateResult r) {
  auto fail = [this](State state, const std::string &error) {
    std::lock_guard<std::mutex> lock(mu_);
    SetState(state, error);
  };
  const std::string part = In(opt_.dir, kPartFile), setup = In(opt_.dir, kUpdateSetupFile);
  if (!platform::CreateDirs(opt_.dir)) return fail(State::NotDownloaded, "the update folder cannot be made");
#ifdef _WIN32
  std::string url = opt_.download_base + "/" + opt_.repository + "/releases/download/" + r.tag + "/" + kUpdateSetupFile;
  platform::HttpResponse h =
      platform::HttpDownload(url, "LHSync/" + opt_.version, part, r.setup_size, 15.0, [&](uint64_t bytes) {
        std::lock_guard<std::mutex> lock(mu_);
        percent_ = (int)(bytes * 100 / r.setup_size);
        return !stop_;
      });
#else
  platform::HttpResponse h;
  h.error = "not on this system";
#endif
  std::string error = h.error;
  if (error.empty() && h.status != 200) error = Fmt("http status %d", h.status);
  if (error.empty() && !Sha256Matches(part, r.setup_sha256)) error = "the file is damaged";
  if (!error.empty()) {
    Remove(part);
    return fail(State::NotDownloaded, error);
  }
  // Without update.json no waiting copy takes the setup while it is replaced.
  Remove(In(opt_.dir, kJsonFile));
  std::error_code ec;
  std::filesystem::rename(std::filesystem::u8path(part), std::filesystem::u8path(setup), ec);
  PendingUpdate p;
  p.version = r.version;
  p.sha256 = r.setup_sha256;
  if (ec || !WritePendingUpdate(opt_.dir, p)) return fail(State::NotDownloaded, "the update folder cannot be written");
  if (!opt_.start_installer || !opt_.start_installer(&error)) return fail(State::NotInstalled, error);
  fail(State::Ready, std::string());
}

void AppUpdate::SetState(State state, const std::string &error) {
  state_ = state;
  error_ = error;
}

bool AppUpdate::Poll(pages::PageModel &m) {
  std::lock_guard<std::mutex> lock(mu_);
  bool in_app = !opt_.dir.empty() && !found_.setup_sha256.empty();
  bool changed = m.update_version != version_ || m.update != state_ || m.update_percent != percent_ ||
                 m.update_error != error_ || m.update_in_app != in_app;
  m.update_version = version_;
  m.update = state_;
  m.update_percent = percent_;
  m.update_error = error_;
  m.update_in_app = in_app;
  return changed;
}

int RunUpdateSetup(const UpdateSetupOptions &o) {
  const std::string setup = In(o.dir, kUpdateSetupFile);
  PendingUpdate p;
  std::ifstream keep;
  for (int tries = 0;;) {
    while (o.busy()) o.pause();
    if (o.cancelled()) return 0;  // the next start of the app takes it up again
    if (tries == 0 && (!ReadPendingUpdate(o.dir, p) || !p.error.empty())) return 0;
    p.error = "the file is damaged";
    if (Sha256Matches(setup, p.sha256)) {
      platform::RunResult r =
          o.run(setup, {"/SILENT", "/SUPPRESSMSGBOXES", "/NORESTART", "/LOG=" + In(o.dir, kLogFile)});
      bool installed = r.started && r.exit_code == 0;
      // SteamVR started again before the setup was done: once more after its end. The open file keeps the setup from an
      // app that the setup has replaced already and that empties the folder.
      if (!installed && r.started && o.busy() && ++tries < kMaxTries) {
        if (!keep.is_open()) keep.open(std::filesystem::u8path(setup), std::ios::binary);
        continue;
      }
      p.error = installed ? std::string() : r.started ? Fmt("setup exit code %d", r.exit_code) : r.error;
    }
    keep.close();
    // The system can hold a file for a moment after the end of the setup.
    auto remove = [&](const char *file) {
      for (int i = 0; i < 20 && !Remove(In(o.dir, file)); i++) o.pause();
    };
    if (p.error.empty()) {
      remove(kJsonFile);
      remove(kLogFile);
    } else {
      WritePendingUpdate(o.dir, p);
    }
    remove(kUpdateSetupFile);
    return p.error.empty() ? 0 : 1;
  }
}

}  // namespace lhsync
