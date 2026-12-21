// lhsync-monado: the Monado host and the service in one process.
#include <pthread.h>
#include <signal.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <utility>

#include "core/util/event.h"
#include "core/util/files.h"
#include "core/util/version.h"
#include "hosts/monado/monado_host.h"
#include "hosts/monado/openhouse_receivers.h"
#include "hosts/monado/session.h"
#include "platform/clock.h"
#include "platform/driver_link.h"
#include "platform/endpoint.h"
#include "platform/paths.h"
#include "service/imu/imu_provider.h"
#include "service/log_file.h"
#include "service/service.h"

namespace {

// Host events to standard error and to the service's event sink once it is set.
class StderrEvents : public lhsync::EventSink {
 public:
  void OnEvent(const lhsync::Event &e) override {
    std::string line = lhsync::LocalTimeText() + " " + lhsync::FormatEvent(e) + "\n";
    {
      std::lock_guard<std::mutex> g(m_);
      std::fputs(line.c_str(), stderr);
      std::fflush(stderr);
    }
    if (lhsync::EventSink *next = next_.load(std::memory_order_acquire)) next->OnEvent(e);
  }
  void SetNext(lhsync::EventSink *next) { next_.store(next, std::memory_order_release); }

 private:
  std::mutex m_;
  std::atomic<lhsync::EventSink *> next_{nullptr};
};

void Usage(FILE *f) { std::fputs("usage: lhsync-monado [--autostart] [--until-gone] [--no-app] [--data-dir DIR] [--endpoint NAME]\n"
             "       lhsync-monado --version\n", f); }

std::string EnvDir(const char *name, const char *below_home) {
  const char *x = getenv(name), *h = getenv("HOME");
  if (x && x[0] == '/') return x;
  return h && *h ? std::string(h) + below_home : std::string();
}

// The base station driver starts it (hosts/lighthouse_shim): under Monado and WiVRn alike, from the next login on.
bool StartedWithHeadset() {
  lhsync::platform::DriverLink link;
  link.data_dir = EnvDir("XDG_DATA_HOME", "/.local/share"), link.config_dir = EnvDir("XDG_CONFIG_HOME", "/.config");
  link.shim = lhsync::platform::ExecutableDir() + "/driver_lighthouse.so";
  std::string error;
  if (link.data_dir.empty() || link.config_dir.empty() || !link.Enable(&error)) {
    std::fprintf(stderr, "lhsync-monado stays running: %s\n", error.c_str());
    return false;
  }
  return link.Active();
}

}  // namespace

int main(int argc, char **argv) {
  lhsync::ServiceOptions options;
  bool app = true, until_gone = false, autostart = false;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--version") {
      std::printf("lhsync-monado %s\n", LHSYNC_VERSION);
      return 0;
    }
    if (a == "--autostart") {  // at login, and when the setting is turned on (then with --until-gone)
      autostart = true;
      continue;
    }
    if (a == "--until-gone") {  // ends with the VR session
      until_gone = true;
      continue;
    }
    if (a == "--no-app") {  // the app isn't opened
      app = false;
      continue;
    }
    if (a == "--help") {
      Usage(stdout);
      return 0;
    }
    if ((a == "--data-dir" || a == "--endpoint") && i + 1 < argc) {
      (a == "--data-dir" ? options.data_dir : options.endpoint_name) = argv[++i];
      continue;
    }
    Usage(stderr);
    return 2;
  }

  if (autostart) {
    if (!StartedWithHeadset()) {
      until_gone = false;  // (no driver starts it in this login: it stays)
    } else if (!until_gone) {
      // At login. One that ran on would hold the control endpoint, and SteamVR's driver stays off when it finds it taken.
      std::printf("lhsync-monado starts when a headset connects\n");
      return 0;
    }
  }

  if (until_gone) {  // (a runtime that starts over starts it again)
    const std::string name = options.endpoint_name.empty() ? lhsync::platform::ControlEndpointName() : options.endpoint_name;
    // An instance that still answers may be ending with the previous runtime: wait for it to go, then take its place.
    for (double waited = 0;; waited += 1) {
      lhsync::platform::EndpointClient running;
      if (!running.Connect(name, 0.2)) break;
      if (waited > lhsync::monado::kGoneS + lhsync::monado::MonadoHost::kRetryS) return 0;
      running.Close();
      sleep(1);
    }
  }

  // SIGINT and SIGTERM are taken by sigwait on this thread; every thread started below inherits the mask.
  sigset_t stop_signals;
  sigemptyset(&stop_signals);
  sigaddset(&stop_signals, SIGINT);
  sigaddset(&stop_signals, SIGTERM);
  pthread_sigmask(SIG_BLOCK, &stop_signals, nullptr);
  signal(SIGPIPE, SIG_IGN);

  StderrEvents events;
  lhsync::monado::MonadoHostOptions host_options = lhsync::monado::DefaultMonadoHostOptions(&events);
  host_options.start_app = app;
  lhsync::monado::MonadoHost host(std::move(host_options));
  lhsync::Service service(host, options);
  // The IMU calibrations of devices SteamVR never had.
  if (std::string preinit = lhsync::monado::DefaultOpenhousePreinitDir(); !preinit.empty())
    service.AddImuProvider(lhsync::MakeDeviceFileProvider(preinit));
  events.SetNext(service.events());
  std::string error;
  if (!service.Start(&error)) {
    events.OnEvent(lhsync::Event{0, "monado.service_failed", {lhsync::FStr("error", error)}});
    return 1;
  }

  int sig = 0;
  if (until_gone) {
    lhsync::monado::SessionEnd end;
    const timespec second{1, 0};
    while ((sig = sigtimedwait(&stop_signals, nullptr, &second)) < 0 &&
           !end.Over(lhsync::platform::MonotonicSeconds(), host.connected())) {
    }
  } else {
    sigwait(&stop_signals, &sig);
  }
  events.OnEvent(lhsync::Event{0, "monado.stopping", {sig > 0 ? lhsync::FStr("signal", sig == SIGTERM ? "SIGTERM" : "SIGINT")
                                                              : lhsync::FStr("reason", "runtime_gone")}});
  service.Stop();
  host.Close();
  events.SetNext(nullptr);
  if (host.blocked()) {
    // The runtime thread is inside xrCreateInstance; the process ends without running static destructors.
    std::fflush(nullptr);
    std::_Exit(0);
  }
  return 0;
}
