// Version comparison and the update check against a local server.
#ifndef _WIN32
#include <dlfcn.h>
#endif

#include <filesystem>
#include <fstream>
#include <iterator>

#include "app/update_check.h"
#include "platform/http.h"
#include "tests/unit/app/test_util.h"

using namespace lhsync;

TEST_CASE("versions compare as dotted numbers") {
  CHECK(CompareVersions("2.0.0", "2.0.1") < 0);
  CHECK(CompareVersions("2.0.1", "2.1.0") < 0);
  CHECK(CompareVersions("2.1.0", "10.0.0") < 0);
  CHECK(CompareVersions("2.0.0", "10.0.0") < 0);
  CHECK(CompareVersions("10.0.0", "2.1.0") > 0);
  CHECK(CompareVersions("2.0.0", "2.0.0") == 0);
  CHECK(CompareVersions("2.0", "2.0.0") == 0);
  CHECK(CompareVersions("v2.0.1", "2.0.0") > 0);
  CHECK(CompareVersions("V2.0.0", "v2.0.0") == 0);
  CHECK(CompareVersions("2.0.10", "2.0.9") > 0);
}

TEST_CASE("malformed tags") {
  for (const char *bad : {"", "v", "abc", "2..0", ".2.0", "2.0.", "2.0.0-beta", "2.0.0 ", "v-2.0", "2,0,0",
                          "latest", "1234567890.0"}) {
    bool ok = true;
    CompareVersions(bad, "2.0.0", &ok);
    CHECK_MESSAGE(!ok, bad);
  }
  std::vector<int> p;
  CHECK(ParseVersion("v2.10.3", p));
  CHECK(p == std::vector<int>{2, 10, 3});
}

TEST_CASE("URLs") {
  CHECK(ReleasesLatestApiUrl("https://api.github.com", "LHSync/LHSync") ==
        "https://api.github.com/repos/LHSync/LHSync/releases/latest");
  CHECK(ReleasesLatestApiUrl("http://127.0.0.1:8080/", "a/b") == "http://127.0.0.1:8080/repos/a/b/releases/latest");
  CHECK(ReleasePageUrl("LHSync/LHSync") == "https://github.com/LHSync/LHSync/releases/latest");
  // The build's repository (CMake option LHSYNC_REPOSITORY): <owner>/<name>.
  std::string repo = LHSYNC_REPOSITORY;
  size_t slash = repo.find('/');
  CHECK(slash != std::string::npos);
  CHECK(slash > 0);
  CHECK(slash + 1 < repo.size());
  CHECK(repo.find('/', slash + 1) == std::string::npos);
  platform::UrlParts u;
  REQUIRE(platform::ParseUrl("https://api.github.com/repos/x/y", u));
  CHECK(u.secure);
  CHECK(u.host == "api.github.com");
  CHECK(u.port == 443);
  CHECK(u.path == "/repos/x/y");
  REQUIRE(platform::ParseUrl("http://127.0.0.1:5000", u));
  CHECK(u.port == 5000);
  CHECK(u.path == "/");
  CHECK_FALSE(platform::ParseUrl("ftp://x/y", u));
  CHECK_FALSE(platform::ParseUrl("https://user@host/", u));
  CHECK_FALSE(platform::ParseUrl("https://host:99999/", u));
}

TEST_CASE("response bodies") {
  UpdateResult r = UpdateFromBody(200, R"({"tag_name":"v2.1.0","name":"LHSync 2.1.0"})", "2.0.0");
  CHECK(r.ok);
  CHECK(r.newer);
  CHECK(r.version == "2.1.0");
  r = UpdateFromBody(200, R"({"tag_name":"v2.0.0"})", "2.0.0");
  CHECK(r.ok);
  CHECK_FALSE(r.newer);
  r = UpdateFromBody(200, R"({"tag_name":"nightly"})", "2.0.0");
  CHECK_FALSE(r.ok);
  r = UpdateFromBody(200, "<html>", "2.0.0");
  CHECK_FALSE(r.ok);
  r = UpdateFromBody(404, R"({"message":"Not Found"})", "2.0.0");
  CHECK_FALSE(r.ok);
}

TEST_CASE("the setup among a release's files") {
  const std::string hex = "4e4a291825d81ffbfb44e092bfbc9cc31cea200c4829b426a00d46e50964453c";
  auto body = [](const std::string &assets) { return R"({"tag_name":"v2.1.0","assets":[)" + assets + "]}"; };
  auto asset = [](const std::string &name, const std::string &size, const std::string &digest) {
    return "{\"name\":\"" + name + "\",\"size\":" + size + ",\"digest\":" + digest + "}";
  };
  const std::string other = asset("LHSync-frame.tar.gz", "5", "\"sha256:" + hex + "\"");
  UpdateResult r = UpdateFromBody(200, body(other + "," + asset("LHSync-Setup.exe", "29285273", "\"sha256:" + hex + "\"")), "2.0.0");
  CHECK(r.ok);
  CHECK(r.tag == "v2.1.0");
  CHECK(r.setup_size == 29285273u);
  CHECK(r.setup_sha256 == hex);
  // Without a usable size and SHA-256 the release is found and holds no setup.
  for (const std::string &assets :
       {std::string(), other, asset("LHSync-Setup.exe", "10", "null"), asset("LHSync-Setup.exe", "10", "\"" + hex + "\""),
        asset("LHSync-Setup.exe", "10", "\"sha256:" + hex.substr(2) + "\""),
        asset("LHSync-Setup.exe", "10", "\"sha512:" + hex + "\""), asset("LHSync-Setup.exe", "0", "\"sha256:" + hex + "\""),
        asset("LHSync-Setup.exe", "-1", "\"sha256:" + hex + "\""), asset("LHSync-Setup.exe", "1e12", "\"sha256:" + hex + "\""),
        asset("LHSync-Setup.exe", "\"10\"", "\"sha256:" + hex + "\""), std::string("1,null,\"x\"")}) {
    r = UpdateFromBody(200, body(assets), "2.0.0");
    CHECK_MESSAGE(r.ok, assets);
    CHECK_MESSAGE(r.newer, assets);
    CHECK_MESSAGE(r.setup_size == 0, assets);
    CHECK_MESSAGE(r.setup_sha256.empty(), assets);
  }
}

TEST_CASE("http to an address other than 127.0.0.1 is refused before any request") {
  platform::HttpResponse h = platform::HttpGet("http://192.168.0.1/x", "LHSync/2.0.0", "", 1.0);
  CHECK(h.status == 0);
#ifdef _WIN32
  CHECK(h.error == "http only to 127.0.0.1");
#endif
}

#ifdef _WIN32
TEST_CASE("update check against a local server") {
  apptest::HttpServer srv(200, R"({"tag_name":"v2.1.0","html_url":"https://github.com/LHSync/LHSync/releases/tag/v2.1.0"})");
  UpdateResult r = CheckForUpdate(srv.Base(), "LHSync/LHSync", "2.0.0");
  CHECK(r.ok);
  CHECK(r.newer);
  CHECK(r.version == "2.1.0");
  std::vector<std::string> reqs = srv.Requests();
  REQUIRE(reqs.size() == 1);
  CHECK(reqs[0].rfind("GET /repos/LHSync/LHSync/releases/latest HTTP/1.1\r\n", 0) == 0);
  CHECK(reqs[0].find("User-Agent: LHSync/2.0.0\r\n") != std::string::npos);
  CHECK(reqs[0].find("Cookie") == std::string::npos);
  CHECK(reqs[0].find("Authorization") == std::string::npos);
}

TEST_CASE("a download goes to its file") {
  std::filesystem::path file = std::filesystem::temp_directory_path() / (apptest::UniqueName("lhsync-test-download-") + ".bin");
  const std::string path = file.u8string();
  auto content = [&] {
    std::ifstream f(file, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  };
  std::string body(300000, 'x');
  for (size_t i = 0; i < body.size(); i++) body[i] = (char)(i * 7);
  {
    apptest::HttpServer srv(200, body);
    uint64_t last = 0;
    platform::HttpResponse h = platform::HttpDownload(srv.Base() + "/f", "LHSync/2.0.0", path, body.size(), 5.0, [&](uint64_t n) {
      CHECK(n > last);
      last = n;
      return true;
    });
    CHECK(h.status == 200);
    CHECK(h.error.empty());
    CHECK(h.body.empty());
    CHECK(last == body.size());
    CHECK(content() == body);
    // One byte over the limit, and a progress function that ends the download.
    h = platform::HttpDownload(srv.Base() + "/f", "LHSync/2.0.0", path, body.size() - 1, 5.0, nullptr);
    CHECK(h.status == 0);
    CHECK(h.error == "the file is larger than expected");
    h = platform::HttpDownload(srv.Base() + "/f", "LHSync/2.0.0", path, body.size(), 5.0, [](uint64_t) { return false; });
    CHECK(h.status == 0);
    CHECK(h.error == "cancelled");
    h = platform::HttpDownload(srv.Base() + "/f", "LHSync/2.0.0", path + "/none/f", body.size(), 5.0, nullptr);
    CHECK(h.status == 0);
    CHECK(h.error == "the file cannot be written");
  }
  {
    apptest::HttpServer srv(404, "Not Found");
    platform::HttpResponse h = platform::HttpDownload(srv.Base() + "/f", "LHSync/2.0.0", path, 100, 5.0, nullptr);
    CHECK(h.status == 404);
    CHECK(content().empty());
  }
  platform::HttpResponse h = platform::HttpDownload("http://192.168.0.1/x", "LHSync/2.0.0", path, 100, 1.0, nullptr);
  CHECK(h.status == 0);
  CHECK(h.error == "http only to 127.0.0.1");
  std::error_code ec;
  std::filesystem::remove(file, ec);
}

TEST_CASE("a download ends at the headers of a response other than 200") {
  // A 503 whose body goes on for 5 s.
  platform::TcpListener l;
  REQUIRE(l.Listen(platform::kIpv4Loopback, 0));
  std::thread server([&] {
    platform::TcpStream s;
    if (!l.Accept(s, 5.0)) return;
    char buf[1024];
    s.Read(buf, sizeof buf, 2.0);
    if (!s.WriteAll("HTTP/1.1 503 Service Unavailable\r\nContent-Length: 50000\r\nConnection: close\r\n\r\n", 2.0)) return;
    for (int i = 0; i < 50 && s.WriteAll(std::string(1000, 'x'), 1.0); i++) platform::SleepMs(100);
  });
  std::filesystem::path file = std::filesystem::temp_directory_path() / (apptest::UniqueName("lhsync-test-503-") + ".bin");
  double start = platform::MonotonicSeconds();
  platform::HttpResponse h = platform::HttpDownload("http://127.0.0.1:" + std::to_string(l.port()) + "/f", "LHSync/2.0.0",
                                                    file.u8string(), 4, 5.0, [](uint64_t) { return false; });
  CHECK(platform::MonotonicSeconds() - start < 1.0);
  CHECK(h.status == 503);
  server.join();
  std::error_code ec;
  std::filesystem::remove(file, ec);
}

TEST_CASE("update check: a missing release") {
  apptest::HttpServer srv(404, R"({"message":"Not Found"})");
  UpdateResult r = CheckForUpdate(srv.Base(), "LHSync/LHSync", "2.0.0");
  CHECK_FALSE(r.ok);
  CHECK(r.error == "http status 404");
}
#else
TEST_CASE("update check on Linux against a local server, or the error of an absent libcurl") {
  void *curl = dlopen("libcurl.so.4", RTLD_NOW | RTLD_LOCAL);
  if (!curl) curl = dlopen("libcurl-gnutls.so.4", RTLD_NOW | RTLD_LOCAL);
  apptest::HttpServer srv(200, R"({"tag_name":"v2.1.0"})");
  UpdateResult r = CheckForUpdate(srv.Base(), "LHSync/LHSync", "2.0.0");
  if (!curl) {
    CHECK_FALSE(r.ok);
    CHECK(r.error == "libcurl not found");
    return;
  }
  dlclose(curl);
  CHECK(r.ok);
  CHECK(r.newer);
  CHECK(r.version == "2.1.0");
  std::vector<std::string> reqs = srv.Requests();
  REQUIRE(reqs.size() == 1);
  CHECK(reqs[0].rfind("GET /repos/LHSync/LHSync/releases/latest HTTP/1.1\r\n", 0) == 0);
  CHECK(reqs[0].find("User-Agent: LHSync/2.0.0\r\n") != std::string::npos);
}
#endif
