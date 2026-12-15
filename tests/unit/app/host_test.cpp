// The app host: service commands to the control client, app commands, setup activity, the update check.
#include <filesystem>
#include <mutex>

#include "app/host_facts.h"
#include "app/pages/page_app.h"
#include "app/service_host.h"
#include "tests/unit/app/test_util.h"

using namespace lhsync;
using apptest::TestServer;
using apptest::WaitUntil;
using pages::Command;

namespace {

const char *kHello = R"({"type":"hello","protocol":1,"version":"2.0.0","host":"steamvr","data_dir":"X:\\LHSync"})";

struct Opened {
  std::mutex mu;
  std::vector<std::string> paths;
  void Add(const std::string &p) {
    std::lock_guard<std::mutex> lock(mu);
    paths.push_back(p);
  }
  std::vector<std::string> All() {
    std::lock_guard<std::mutex> lock(mu);
    return paths;
  }
};

ServiceHost::Options Opts(const std::string &endpoint, const std::string &api_base, Opened &opened) {
  ServiceHost::Options o;
  o.app_version = "2.0.0";
  o.endpoint = endpoint;
  o.api_base = api_base;
  o.open = [&opened](const std::string &p) {
    opened.Add(p);
    return true;
  };
  o.no_service_reason = [] { return std::string(); };  // the tests read no process list and no SteamVR file
  return o;
}

bool PollUntil(ServiceHost &h, const std::function<bool()> &cond, double timeout_s = 10) {
  return WaitUntil(
      [&] {
        h.Poll();
        return cond();
      },
      timeout_s);
}

}  // namespace

TEST_CASE("app commands open the data folder, the log, the download page and the modules folder") {
  std::string name = apptest::UniqueName("lhsync-test-host-");
  TestServer srv;
  srv.greeting = {kHello, R"({"type":"status","t":1,"state":"aligned","settings":{"check_updates":false}})"};
  REQUIRE(srv.Start(name));
  Opened opened;
  ServiceHost::Options o = Opts(name, "http://127.0.0.1:9", opened);
  std::string modules_dir = (std::filesystem::temp_directory_path() / (name + "-modules")).u8string();
  o.setup.modules_dir = modules_dir;
  ServiceHost h(o);
  h.Start();
  REQUIRE(PollUntil(h, [&] { return h.Model().status.received; }));
  Command c;
  c.kind = Command::OpenDataFolder;
  h.OnCommand(c);
  c.kind = Command::OpenLog;
  h.OnCommand(c);
  c.kind = Command::OpenDownloadPage;
  h.OnCommand(c);
  c.kind = Command::OpenModulesFolder;
  h.OnCommand(c);
  std::vector<std::string> p = opened.All();
  REQUIRE(p.size() == 4);
  CHECK(p[0] == "X:\\LHSync");
  CHECK(p[1] == "X:\\LHSync\\lhsync.log");
  CHECK(p[2] == std::string("https://github.com/") + LHSYNC_REPOSITORY + "/releases/latest");
  // The modules folder is made before it is opened.
  CHECK(p[3] == modules_dir);
  CHECK(std::filesystem::is_directory(std::filesystem::u8path(modules_dir)));
  std::error_code ec;
  std::filesystem::remove_all(std::filesystem::u8path(modules_dir), ec);
  // Service commands go to the service.
  c.kind = Command::Pause;
  c.on = true;
  h.OnCommand(c);
  REQUIRE(WaitUntil([&] { return srv.Lines().size() == 1; }));
  CHECK(srv.Lines()[0] == R"({"type":"command","id":1,"cmd":"pause","on":true})");
  h.Stop();
}

#ifdef _WIN32
TEST_CASE("the first status with check_updates true runs one update check") {
  std::string name = apptest::UniqueName("lhsync-test-host-");
  apptest::HttpServer api(200, R"({"tag_name":"v2.1.0"})");
  TestServer srv;
  srv.greeting = {kHello, R"({"type":"status","t":1,"state":"aligned","settings":{"check_updates":true}})",
                  R"({"type":"status","t":2,"state":"aligned","settings":{"check_updates":true}})"};
  REQUIRE(srv.Start(name));
  Opened opened;
  ServiceHost h(Opts(name, api.Base(), opened));
  int first_status = 0;
  h.on_first_status = [&](const pages::PageModel &) { first_status++; };
  h.Start();
  REQUIRE(PollUntil(h, [&] { return h.Model().update_version == "2.1.0"; }));
  for (int i = 0; i < 20; i++) {
    h.Poll();
    platform::SleepMs(5);
  }
  CHECK(api.Requests().size() == 1);
  CHECK(first_status == 1);
  h.Stop();
}
#endif

TEST_CASE("check_updates false: no request") {
  std::string name = apptest::UniqueName("lhsync-test-host-");
  apptest::HttpServer api(200, R"({"tag_name":"v2.1.0"})");
  TestServer srv;
  srv.greeting = {kHello, R"({"type":"status","t":1,"state":"aligned","settings":{"check_updates":false}})"};
  REQUIRE(srv.Start(name));
  Opened opened;
  ServiceHost h(Opts(name, api.Base(), opened));
  h.Start();
  REQUIRE(PollUntil(h, [&] { return h.Model().status.received; }));
  for (int i = 0; i < 40; i++) {
    h.Poll();
    platform::SleepMs(5);
  }
  h.Stop();
  CHECK(api.Requests().empty());
  CHECK(h.Model().update_version.empty());
}

TEST_CASE("the SteamVR settings text that holds the driver as switched off") {
  CHECK(DriverOffInSettings(R"({"driver_lhsync": {"enable": false}})"));
  CHECK(DriverOffInSettings(R"({"steamvr": {}, "driver_lhsync": {"enable": true, "blocked_by_safe_mode": true}})"));
  CHECK_FALSE(DriverOffInSettings(R"({"driver_lhsync": {"enable": true}})"));
  CHECK_FALSE(DriverOffInSettings(R"({"driver_lhsync": {}})"));
  CHECK_FALSE(DriverOffInSettings(R"({"driver_other": {"enable": false}})"));
  CHECK_FALSE(DriverOffInSettings("not json"));
  CHECK_FALSE(DriverOffInSettings("[1]"));
}

TEST_CASE("without a service the model holds the reason; with a status it is empty") {
  std::string name = apptest::UniqueName("lhsync-test-host-reason-");
  Opened opened;
  ServiceHost::Options o = Opts(name, "http://127.0.0.1:9", opened);
  std::string reason = "driver_off";
  int asked = 0;
  o.no_service_reason = [&] {
    asked++;
    return reason;
  };
  ServiceHost h(o);
  h.Start();
  h.Poll();
  CHECK(h.Model().no_service == "driver_off");
  CHECK(pages::StateOf(h.Model()).title == "Switched off in SteamVR");
  h.Poll();
  h.Poll();
  CHECK(asked == 1);  // read again after 2 s
  // The service starts and answers: the reason goes.
  TestServer srv;
  srv.greeting = {kHello, R"({"type":"status","t":1,"state":"aligned","settings":{"check_updates":false}})"};
  REQUIRE(srv.Start(name));
  REQUIRE(PollUntil(h, [&] { return h.Model().status.received; }));
  h.Poll();
  CHECK(h.Model().no_service.empty());
  CHECK(pages::StateOf(h.Model()).title == "Aligned");
  h.Stop();
}

TEST_CASE("--modules host: no control client, setup rows active on the Modules tab only") {
  Opened opened;
  ServiceHost::Options o = Opts("", "http://127.0.0.1:9", opened);
  o.control = false;
  ServiceHost h(o);
  CHECK(h.control() == nullptr);
  h.Start();
  h.ShowingTab(pages::kTabStatus, true);
  h.Poll();
  CHECK_FALSE(h.Model().setup.adb_found);  // no adb in the options
  Command c;
  c.kind = Command::Realign;
  h.OnCommand(c);  // no control client: ignored
  c.kind = Command::SetupPcInstall;
  h.OnCommand(c);  // rows for this computer: ignored
  h.ShowingTab(pages::kTabModules, true);
  h.OverlayShowingTab(pages::kTabStatus, false);
  h.Poll();
  h.Stop();
  CHECK(opened.All().empty());
}
