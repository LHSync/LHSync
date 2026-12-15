// lhsync-monado: the Monado host and the service in one process.
#include <pthread.h>
#include <signal.h>

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>

#include "core/util/event.h"
#include "core/util/version.h"
#include "hosts/monado/monado_host.h"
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

void Usage(FILE *f) { std::fputs("usage: lhsync-monado [--data-dir DIR] [--endpoint NAME] | --version\n", f); }

}  // namespace

int main(int argc, char **argv) {
  lhsync::ServiceOptions options;
  for (int i = 1; i < argc; i++) {
    std::string a = argv[i];
    if (a == "--version") {
      std::printf("lhsync-monado %s\n", LHSYNC_VERSION);
      return 0;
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

  // SIGINT and SIGTERM are taken by sigwait on this thread; every thread started below inherits the mask.
  sigset_t stop_signals;
  sigemptyset(&stop_signals);
  sigaddset(&stop_signals, SIGINT);
  sigaddset(&stop_signals, SIGTERM);
  pthread_sigmask(SIG_BLOCK, &stop_signals, nullptr);
  signal(SIGPIPE, SIG_IGN);

  StderrEvents events;
  lhsync::monado::MonadoHost host(lhsync::monado::DefaultMonadoHostOptions(&events));
  lhsync::Service service(host, options);
  events.SetNext(service.events());
  std::string error;
  if (!service.Start(&error)) {
    events.OnEvent(lhsync::Event{0, "monado.service_failed", {lhsync::FStr("error", error)}});
    return 1;
  }

  int sig = 0;
  sigwait(&stop_signals, &sig);
  events.OnEvent(lhsync::Event{0, "monado.stopping", {lhsync::FStr("signal", sig == SIGTERM ? "SIGTERM" : "SIGINT")}});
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
