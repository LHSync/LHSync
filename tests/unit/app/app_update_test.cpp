// The in-app update: the download, the update folder at the app's start, and the run of the setup.
#ifdef _WIN32
#include <filesystem>
#include <fstream>
#include <iterator>

#include "app/app_update.h"
#include "core/util/sha256.h"
#include "tests/unit/app/test_util.h"

using namespace lhsync;
using apptest::WaitUntil;
using State = pages::PageModel::Update;
namespace fs = std::filesystem;

namespace {

std::string Hash(const std::string &data) {
  Sha256Digest d = Sha256(data.data(), data.size());
  return ToHex(d.data(), d.size());
}

// An update folder in a temporary folder, deleted at the end.
struct Folder {
  fs::path root = fs::temp_directory_path() / apptest::UniqueName("lhsync-test-update-");
  fs::path path = root / "update";
  std::string dir = path.u8string();
  ~Folder() {
    std::error_code ec;
    fs::remove_all(root, ec);
  }
  void Write(const char *file, const std::string &text) {
    fs::create_directories(path);
    std::ofstream(path / file, std::ios::binary) << text;
  }
  std::string Read(const char *file) const {
    std::ifstream f(path / file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  }
  bool Has(const char *file) const { return fs::exists(path / file); }
  void Pending(const std::string &version, const std::string &setup, const std::string &error = "") {
    Write("LHSync-Setup.exe", setup);
    WritePendingUpdate(dir, {version, Hash(setup), error});
  }
};

UpdateResult Release(const std::string &version, const std::string &setup) {
  UpdateResult r;
  r.ok = r.newer = true;
  r.version = version;
  r.tag = "v" + version;
  r.setup_size = setup.size();
  r.setup_sha256 = Hash(setup);
  return r;
}

struct Fixture {
  Folder folder;
  int starts = 0;
  std::string start_error;
  pages::PageModel m;

  AppUpdate::Options Options(const std::string &base) {
    AppUpdate::Options o;
    o.dir = folder.dir;
    o.version = "2.0.0";
    o.repository = "LHSync/LHSync";
    o.download_base = base;
    o.start_installer = [this](std::string *error) {
      starts++;
      if (!start_error.empty()) *error = start_error;
      return start_error.empty();
    };
    return o;
  }
  bool Reaches(AppUpdate &u, State s) {
    return WaitUntil([&] {
      u.Poll(m);
      return m.update == s;
    });
  }
};

const std::string kSetup = std::string("MZ setup ") + std::string(200000, 's');

}  // namespace

TEST_CASE("Update downloads the setup, checks it and starts the installer") {
  Fixture f;
  apptest::HttpServer srv(200, kSetup);
  AppUpdate u(f.Options(srv.Base()));
  u.Load();
  CHECK_FALSE(u.Poll(f.m));
  u.Begin();  // nothing found yet
  u.Found(Release("2.1.0", kSetup));
  CHECK(u.Poll(f.m));
  CHECK_FALSE(u.Poll(f.m));
  CHECK(f.m.update_version == "2.1.0");
  CHECK(f.m.update == State::Found);
  CHECK(f.m.update_in_app);
  CHECK(srv.Requests().empty());
  u.Begin();
  u.Begin();
  REQUIRE(f.Reaches(u, State::Ready));
  CHECK(f.m.update_percent == 100);
  CHECK(f.starts == 1);
  CHECK(f.folder.Read("LHSync-Setup.exe") == kSetup);
  CHECK_FALSE(f.folder.Has("LHSync-Setup.exe.part"));
  PendingUpdate p;
  REQUIRE(ReadPendingUpdate(f.folder.dir, p));
  CHECK(p.version == "2.1.0");
  CHECK(p.sha256 == Hash(kSetup));
  CHECK(p.error.empty());
  u.Begin();  // it waits: no second download
  u.Stop();
  std::vector<std::string> reqs = srv.Requests();
  REQUIRE(reqs.size() == 1);
  CHECK(reqs[0].rfind("GET /LHSync/LHSync/releases/download/v2.1.0/LHSync-Setup.exe HTTP/1.1\r\n", 0) == 0);
  CHECK(reqs[0].find("User-Agent: LHSync/2.0.0\r\n") != std::string::npos);
}

TEST_CASE("a file that is not the release's setup is deleted and not run; Update tries again") {
  Fixture f;
  std::string sent;
  std::string error = "the file is damaged";
  SUBCASE("another file of the same size") { sent = std::string(kSetup.size(), 'x'); }
  SUBCASE("a file cut short") { sent = kSetup.substr(0, 1000); }
  SUBCASE("a larger file") {
    sent = kSetup + "x";
    error = "the file is larger than expected";
  }
  SUBCASE("an empty file") { sent = ""; }
  bool good = false;
  apptest::HttpServer srv(200, "");
  srv.route = [&](const std::string &, int &, std::string &body) { body = good ? kSetup : sent; };
  AppUpdate u(f.Options(srv.Base()));
  u.Found(Release("2.1.0", kSetup));
  u.Begin();
  REQUIRE(f.Reaches(u, State::NotDownloaded));
  CHECK(f.m.update_error == error);
  CHECK(f.m.update_version == "2.1.0");
  CHECK(f.starts == 0);
  CHECK_FALSE(f.folder.Has("LHSync-Setup.exe"));
  CHECK_FALSE(f.folder.Has("LHSync-Setup.exe.part"));
  CHECK_FALSE(f.folder.Has("update.json"));
  good = true;
  u.Begin();
  REQUIRE(f.Reaches(u, State::Ready));
  CHECK(f.m.update_error.empty());
  CHECK(f.starts == 1);
}

TEST_CASE("the reasons of an update that fails") {
  Fixture f;
  SUBCASE("the release's file is missing") {
    apptest::HttpServer srv(404, "Not Found");
    AppUpdate u(f.Options(srv.Base()));
    u.Found(Release("2.1.0", kSetup));
    u.Begin();
    REQUIRE(f.Reaches(u, State::NotDownloaded));
    CHECK(f.m.update_error == "http status 404");
  }
  SUBCASE("the installer does not start") {
    apptest::HttpServer srv(200, kSetup);
    f.start_error = "CreateProcess failed (error 5)";
    AppUpdate u(f.Options(srv.Base()));
    u.Found(Release("2.1.0", kSetup));
    u.Begin();
    REQUIRE(f.Reaches(u, State::NotInstalled));
    CHECK(f.m.update_error == "CreateProcess failed (error 5)");
  }
}

TEST_CASE("without an update folder or a setup in the release the page keeps the download page") {
  Fixture f;
  apptest::HttpServer srv(200, kSetup);
  AppUpdate::Options o = f.Options(srv.Base());
  UpdateResult r = Release("2.1.0", kSetup);
  SUBCASE("no update folder") { o.dir.clear(); }
  SUBCASE("no setup") {
    r.setup_size = 0;
    r.setup_sha256.clear();
  }
  AppUpdate u(o);
  u.Load();
  u.Found(r);
  u.Begin();
  u.Poll(f.m);
  CHECK(f.m.update_version == "2.1.0");
  CHECK(f.m.update == State::Found);
  CHECK_FALSE(f.m.update_in_app);
  CHECK(srv.Requests().empty());
}

TEST_CASE("the update folder at the start of the app") {
  Fixture f;
  AppUpdate u(f.Options("http://127.0.0.1:9"));
  SUBCASE("a newer version waits") {
    f.folder.Pending("2.1.0", kSetup);
    u.Load();
    u.Poll(f.m);
    CHECK(f.starts == 1);
    CHECK(f.m.update_version == "2.1.0");
    CHECK(f.m.update == State::Ready);
    // The update check finds the same release, then a newer one.
    u.Found(Release("2.1.0", kSetup));
    u.Poll(f.m);
    CHECK(f.m.update == State::Ready);
    u.Found(Release("2.2.0", kSetup));
    u.Poll(f.m);
    CHECK(f.m.update == State::Found);
    CHECK(f.m.update_version == "2.2.0");
    CHECK(f.folder.Has("LHSync-Setup.exe"));
  }
  SUBCASE("its setup failed") {
    f.folder.Pending("2.1.0", kSetup, "setup exit code 5");
    fs::remove(f.folder.path / "LHSync-Setup.exe");
    u.Load();
    u.Found(Release("2.1.0", kSetup));
    u.Poll(f.m);
    CHECK(f.starts == 0);
    CHECK(f.m.update == State::NotInstalled);
    CHECK(f.m.update_error == "setup exit code 5");
  }
  SUBCASE("an update that is installed, older, or without its files is deleted") {
    SUBCASE("installed: no update.json") { f.folder.Write("LHSync-Setup.exe", kSetup); }
    SUBCASE("older") { f.folder.Pending("1.9.0", kSetup); }
    SUBCASE("this version") { f.folder.Pending("2.0.0", kSetup); }
    SUBCASE("this version, failed before") { f.folder.Pending("2.0.0", kSetup, "setup exit code 5"); }
    SUBCASE("no setup") { WritePendingUpdate((fs::create_directories(f.folder.path), f.folder.dir), {"2.1.0", "00", ""}); }
    SUBCASE("damaged update.json") {
      f.folder.Pending("2.1.0", kSetup);
      f.folder.Write("update.json", "{\"version\":");
    }
    f.folder.Write("LHSync-update.exe", "x");
    f.folder.Write("LHSync-Setup.exe.part", "x");
    f.folder.Write("setup.log", "x");
    u.Load();
    CHECK_FALSE(u.Poll(f.m));
    CHECK(f.starts == 0);
    CHECK_FALSE(fs::exists(f.folder.path));
  }
  SUBCASE("a file of the user stays") {
    f.folder.Write("notes.txt", "x");
    f.folder.Write("LHSync-Setup.exe", kSetup);
    u.Load();
    CHECK(f.folder.Has("notes.txt"));
    CHECK_FALSE(f.folder.Has("LHSync-Setup.exe"));
  }
}

namespace {

// RunUpdateSetup with scripted answers: busy per look (then `later`), and one exit code per run.
struct Setup {
  Folder folder;
  std::vector<bool> busy;
  bool later = false;
  bool cancelled = false;
  std::vector<int> codes;
  std::vector<std::vector<std::string>> runs;
  int pauses = 0;
  std::function<void()> on_pause;

  int Run() {
    UpdateSetupOptions o;
    o.dir = folder.dir;
    o.busy = [this] {
      if (busy.empty()) return later;
      bool b = busy.front();
      busy.erase(busy.begin());
      return b;
    };
    o.cancelled = [this] { return cancelled; };
    o.pause = [this] {
      REQUIRE(++pauses < 1000);
      if (on_pause) on_pause();
    };
    o.run = [this](const std::string &exe, const std::vector<std::string> &args) {
      std::vector<std::string> call = {exe};
      call.insert(call.end(), args.begin(), args.end());
      runs.push_back(call);
      platform::RunResult r;
      REQUIRE(runs.size() <= codes.size());
      folder.Write("setup.log", "log");
      r.exit_code = codes[runs.size() - 1];
      r.started = r.exit_code >= 0;
      if (!r.started) r.error = "CreateProcess failed (error 2)";
      return r;
    };
    return RunUpdateSetup(o);
  }
  std::string Error() {
    PendingUpdate p;
    return ReadPendingUpdate(folder.dir, p) ? p.error : "no update.json";
  }
};

}  // namespace

TEST_CASE("the setup runs once SteamVR and the app are closed") {
  Setup s;
  s.folder.Pending("2.1.0", kSetup);
  s.busy = {true, true, true, false};
  s.codes = {0};
  CHECK(s.Run() == 0);
  CHECK(s.pauses == 3);
  REQUIRE(s.runs.size() == 1);
  CHECK(s.runs[0] == std::vector<std::string>{s.folder.dir + "\\LHSync-Setup.exe", "/SILENT", "/SUPPRESSMSGBOXES",
                                              "/NORESTART", "/LOG=" + s.folder.dir + "\\setup.log"});
  // Nothing of the download stays.
  CHECK(s.Error() == "no update.json");
  CHECK(fs::is_empty(s.folder.path));
}

TEST_CASE("the setup is deleted once the system lets go of it") {
  Setup s;
  s.folder.Pending("2.1.0", kSetup);
  s.codes = {0};
  std::ifstream held(s.folder.path / "LHSync-Setup.exe", std::ios::binary);
  REQUIRE(held);
  SUBCASE("after a moment") {
    s.on_pause = [&] {
      if (s.pauses == 3) held.close();
    };
    CHECK(s.Run() == 0);
    CHECK(s.pauses == 3);
    CHECK_FALSE(s.folder.Has("LHSync-Setup.exe"));
  }
  SUBCASE("not at all: the wait ends") {
    CHECK(s.Run() == 0);
    CHECK(s.pauses == 20);
    CHECK_FALSE(s.folder.Has("update.json"));
  }
}

TEST_CASE("an installed update does not run again when its files cannot be deleted") {
  Setup s;
  s.folder.Pending("2.1.0", kSetup);
  s.codes = {0};
  std::ifstream json, setup;
  SUBCASE("update.json") { json.open(s.folder.path / "update.json", std::ios::binary); }
  SUBCASE("update.json and the setup") {
    json.open(s.folder.path / "update.json", std::ios::binary);
    setup.open(s.folder.path / "LHSync-Setup.exe", std::ios::binary);
  }
  CHECK(s.Run() == 0);
  json.close();
  setup.close();
  // The next start is the installed version.
  Fixture f;
  AppUpdate::Options o = f.Options("http://127.0.0.1:9");
  o.dir = s.folder.dir;
  o.version = "2.1.0";
  AppUpdate u(o);
  u.Load();
  CHECK(f.starts == 0);
  CHECK_FALSE(s.folder.Has("LHSync-Setup.exe"));
}

TEST_CASE("SteamVR starts again before the setup is done: the setup runs after its next end") {
  Setup s;
  s.folder.Pending("2.1.0", kSetup);
  // Closed; back after the run (exit code 7: the setup saw it, 5: a file was in use); closed again.
  s.busy = {false, true, true, true, false, true, true, false};
  s.codes = {7, 5, 0};
  CHECK(s.Run() == 0);
  CHECK(s.runs.size() == 3);
  CHECK(s.pauses == 3);
  CHECK(s.Error() == "no update.json");
}

TEST_CASE("a setup that was cut off runs again, also when the app it replaced empties the folder") {
  Setup s;
  s.folder.Pending("2.1.0", kSetup);
  s.busy = {false, true, true, true, false};
  s.codes = {5, 0};
  s.on_pause = [&] {
    Fixture f;
    AppUpdate::Options o = f.Options("http://127.0.0.1:9");
    o.dir = s.folder.dir;
    o.version = "2.1.0";
    AppUpdate u(o);
    u.Load();
    CHECK(f.starts == 0);
    CHECK_FALSE(s.folder.Has("update.json"));
    CHECK(s.folder.Has("LHSync-Setup.exe"));
  };
  CHECK(s.Run() == 0);
  CHECK(s.runs.size() == 2);
  CHECK(fs::is_empty(s.folder.path));
}

TEST_CASE("a setup that fails is not run again and leaves its reason") {
  Setup s;
  s.folder.Pending("2.1.0", kSetup);
  std::string reason;
  SUBCASE("exit code") {
    s.codes = {5};
    reason = "setup exit code 5";
  }
  SUBCASE("no start") {
    s.codes = {-1};
    reason = "CreateProcess failed (error 2)";
  }
  SUBCASE("SteamVR was back each time") {
    s.busy = {false, true, false, true, false, true, false, true, false, true};
    s.codes = {7, 7, 7, 7, 7};
    reason = "setup exit code 7";
  }
  size_t expected = s.codes.size();
  CHECK(s.Run() == 1);
  CHECK(s.runs.size() == expected);
  CHECK(s.Error() == reason);
  CHECK_FALSE(s.folder.Has("LHSync-Setup.exe"));
  CHECK(s.folder.Has("setup.log"));
  // The next copy leaves it alone.
  s.codes.push_back(0);
  CHECK(s.Run() == 0);
  CHECK(s.runs.size() == expected);
}

TEST_CASE("no setup runs when it changed, when it is cancelled, or without update.json") {
  Setup s;
  s.folder.Pending("2.1.0", kSetup);
  SUBCASE("changed after the download") {
    s.folder.Write("LHSync-Setup.exe", kSetup + "x");
    CHECK(s.Run() == 1);
    CHECK(s.Error() == "the file is damaged");
    CHECK_FALSE(s.folder.Has("LHSync-Setup.exe"));
  }
  SUBCASE("Windows shuts down or the app was uninstalled: it still waits") {
    s.cancelled = true;
    CHECK(s.Run() == 0);
    CHECK(s.Error().empty());
    CHECK(s.folder.Has("LHSync-Setup.exe"));
  }
  SUBCASE("no update.json") {
    fs::remove(s.folder.path / "update.json");
    CHECK(s.Run() == 0);
  }
  CHECK(s.runs.empty());
}
#endif
