#include "hosts/monado/session.h"

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <thread>

#include "core/util/files.h"
#include "hosts/monado/openhouse_receivers.h"
#include "platform/clock.h"
#include "service/imu/imu_provider.h"
#include "tests/unit/monado/fakes.h"
#include "tests/unit/monado/test_files.h"
#include "third_party/doctest/doctest.h"

using namespace lhsync;
using namespace lhsync::monado;
using namespace lhsync::monado_test;

namespace {

const char kState[] =
    "{\"type\":\"state\",\"t\":1.5,\"bases\":[],\"receivers\":["
    "{\"serial\":\"OHDG-AB12/0\",\"connected\":\"LHR-00000001\",\"kind\":\"doorman\",\"linked\":false,\"slot\":0},"
    "{\"serial\":\"OHDG-AB12/3\",\"connected\":\"LHR-00000001\",\"kind\":\"doorman\",\"linked\":true,\"slot\":3},"
    "{\"serial\":\"OHDG-AB12/4\",\"connected\":\"\",\"kind\":\"doorman\",\"linked\":false,\"slot\":4}],\"settings\":{}}";

// openhouse's side: the greeting, a log line and the state, in pieces.
class FakeOpenhouse {
 public:
  FakeOpenhouse() {
    fd_ = socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t n = sizeof a;
    if (bind(fd_, (sockaddr *)&a, n) == 0 && listen(fd_, 4) == 0 && getsockname(fd_, (sockaddr *)&a, &n) == 0)
      port = ntohs(a.sin_port);
    thread_ = std::thread([this] {
      while (!stop_) {
        pollfd p{fd_, POLLIN, 0};
        if (poll(&p, 1, 20) <= 0) continue;
        int c = accept(fd_, nullptr, nullptr);
        const std::string all = std::string("{\"type\":\"hello\",\"protocol\":1}\n{\"type\":\"log\",\"text\":\"x\"}\n") + kState + "\n";
        for (size_t i = 0; i < all.size(); i += 90) {
          std::string part = all.substr(i, 90);
          if (send(c, part.data(), part.size(), MSG_NOSIGNAL) < 0) break;
          platform::SleepMs(1);
        }
        close(c);
      }
    });
  }
  ~FakeOpenhouse() {
    stop_ = true;
    thread_.join();
    close(fd_);
  }
  int port = 0;

 private:
  int fd_ = -1;
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

}  // namespace

TEST_CASE("session: it ends once the runtime has been gone for a while") {
  SessionEnd never;
  CHECK_FALSE(never.Over(100, false));
  CHECK_FALSE(never.Over(100 + kGoneS - 1, false));
  CHECK(never.Over(100 + kGoneS, false));

  SessionEnd back;  // a runtime that starts over
  CHECK_FALSE(back.Over(100, true));
  CHECK_FALSE(back.Over(500, true));
  CHECK_FALSE(back.Over(500 + kGoneS - 1, false));
  CHECK_FALSE(back.Over(500 + kGoneS, true));
  CHECK_FALSE(back.Over(500 + 2 * kGoneS - 1, false));
  CHECK(back.Over(500 + 2 * kGoneS, false));
}

TEST_CASE("session: connected follows the runtime") {
  auto rt = StandardRuntime();
  MonadoHost h(FakeOptions(rt, nullptr));
  CHECK_FALSE(h.connected());
  h.Step(1);
  CHECK(h.connected());
  MonadoHost none{MonadoHostOptions()};
  none.Step(1);
  CHECK_FALSE(none.connected());
}

TEST_CASE("openhouse: the receivers of a state line") {
  std::map<std::string, std::string> r;
  CHECK_FALSE(ParseOpenhouseReceivers("{\"type\":\"hello\"}", &r));
  CHECK_FALSE(ParseOpenhouseReceivers("{", &r));
  REQUIRE(ParseOpenhouseReceivers(kState, &r));
  CHECK(r == std::map<std::string, std::string>{{"LHR-00000001", "OHDG-AB12/3"}});
}

TEST_CASE("openhouse: its receivers reach the device list") {
  FakeOpenhouse oh;
  REQUIRE(oh.port > 0);
  auto rt = StandardRuntime();
  auto o = FakeOptions(rt, nullptr);
  o.openhouse_port = oh.port;
  MonadoHost h(o);
  std::string got;
  for (int i = 0; i < 200 && got != "OHDG-AB12/3"; i++) {
    h.Step(10 + i * 2);
    auto devs = h.Devices();
    REQUIRE(devs.size() == 2);
    got = devs[0].receiver;
    platform::SleepMs(10);
  }
  CHECK(got == "OHDG-AB12/3");
}

TEST_CASE("openhouse: nobody there") {
  OpenhouseReceivers off(0);
  CHECK(off.Get().empty());
  int port;
  {
    FakeOpenhouse gone;
    port = gone.port;
  }
  OpenhouseReceivers r(port);
  for (int i = 0; i < 5; i++) {
    CHECK(r.Get().empty());
    platform::SleepMs(10);
  }
}
