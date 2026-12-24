#include "app/service_host.h"
#include "app/pages/strings.h"
#include "core/util/files.h"
#include "core/util/strings.h"
#include "platform/clock.h"
#include "platform/paths.h"
#include "platform/process.h"
#include <algorithm>
#include <cstdlib>

namespace lhsync {
using pages::Bi;

void ServiceHost::PicoCommand(const std::string &a) {
  auto &p = model_.pico;
  const auto data = platform::DataDir();
  platform::CreateDirs(data);
  if (a == "ru" || a == "en") {
    pages::russian = a == "ru";
    if (!p.busy) { p.message.clear(); p.failed = false; p.progress = 0; }
    if (!WriteFileAtomic(JoinPath(data,"pico-language.txt"), a)) {
      p.failed = true;
      p.message = Bi("Не удалось сохранить язык.", "Could not save language.");
    }
    return;
  }
  if (a == "stop" && p.busy) {
    WriteFileAtomic(pico_job_ + ".stop", "stop");
    return;
  }
  if (p.busy) return;
  if (a=="auto" || a=="manual") {
    p.failed=!WriteFileAtomic(JoinPath(platform::ExecutableDir(),"pico-room.mode"),a);
    if (p.failed) {
      p.message=Bi("Не удалось сохранить режим.","Could not save room mode.");
    } else {
      p.automatic=a=="auto";
      p.message.clear();
      p.progress=0;
    }
    return;
  }
  if (p.automatic && (a=="both" || a=="left" || a=="right")) return;
  static const std::vector<std::string> valid = {"pc","rollback","usb","check","backup","archive","restore","both","left","right","report","reportusb"};
  if (std::find(valid.begin(),valid.end(),a)==valid.end()) return;
  const auto dir = platform::ExecutableDir();
  const auto exe = JoinPath(dir,"PicoTools.exe");
  p.action = a;
  p.progress = 0;
  p.message = Bi("Подготовка…","Preparing…");
  p.failed = false;
  pico_last_.clear();
  pico_job_ = JoinPath(data, "pico-job-" + std::to_string(platform::CurrentPid()) + "-" +
                             std::to_string((int64_t)(1000 * platform::MonotonicSeconds())));
  p.busy = platform::StartDetached(exe, {"--job",a,pico_job_,pages::russian ? "ru":"en"}, dir, &pico_pid_);
  if (!p.busy) {
    p.failed = true;
    p.message = Bi("Не удалось запустить PicoTools.exe. Проверьте комплект.", "Cannot start PicoTools.exe. Check the package.");
  }
}

bool ServiceHost::PollPico() {
  auto &p = model_.pico;
  const double now = platform::MonotonicSeconds();
  if (!p.busy || now < pico_poll_) return false;
  pico_poll_ = now + .15;
  const bool alive = platform::ProcessAlive(pico_pid_);
  std::string s;
  if (ReadFile(pico_job_,s) && s != pico_last_ && s.find('\n')!=std::string::npos) {
    pico_last_ = s;
    const int value = std::atoi(s.c_str());
    p.progress = std::clamp(value,0,100);
    p.message = s.substr(s.find('\n')+1);
    p.failed = value < 0;
    if (alive) return true;
  }
  if (alive) return false;
  p.busy = false;
  if (!p.failed && p.progress != 100) {
    p.failed = true;
    p.message = Bi("Операция прервана. Проверьте журнал.", "Operation interrupted. Check the log.");
  }
  return true;
}
}  // namespace lhsync
