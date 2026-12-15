#include "service/imu/doorman_receiver.h"

#include <atomic>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

#include "platform/clock.h"
#include "service/imu/doorman_report.h"

namespace lhsync {

namespace {

std::string Upper(const std::string &s) {
  std::string out = s;
  for (char &c : out)
    if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
  return out;
}

bool IsDongle(const platform::HidDeviceInfo &d, const std::string &upper_serial) {
  return d.vendor_id == kDoormanVendorId && d.product_id == kDoormanProductId && !d.serial.empty() &&
         Upper(d.serial) == upper_serial;
}

// One open source of a slot. Its sink is called with mutex held and active true.
struct SlotState {
  std::string key;
  int slot = 0;
  ImuSink *sink = nullptr;
  std::mutex mutex;
  std::atomic<bool> active{false};
  std::atomic<bool> done{false};
  std::atomic<int64_t> samples{0};
};

class Dongle;

// Shared by the provider and its dongles. Keys: upper-case USB serial.
struct DongleTable {
  std::mutex m;
  std::map<std::string, std::weak_ptr<Dongle>> dongles;
  std::map<std::string, double> retry_until;
};

// The reader thread of the dongle being run on this thread; null on other threads.
thread_local const Dongle *tls_reader = nullptr;

class Dongle : public std::enable_shared_from_this<Dongle> {
 public:
  Dongle(std::string upper_serial, const DoormanOptions &o, std::shared_ptr<DongleTable> table)
      : serial_(std::move(upper_serial)), o_(o), table_(std::move(table)) {}

  ~Dongle() {
    if (thread_.joinable()) {
      if (thread_.get_id() == std::this_thread::get_id())
        thread_.detach();
      else
        thread_.join();
    }
  }

  bool failed() const {
    std::lock_guard<std::mutex> g(m_);
    return failed_;
  }

  // Registers a started source; starts the reader when it is not running.
  bool Add(const std::shared_ptr<SlotState> &st) {
    std::lock_guard<std::mutex> g(m_);
    if (failed_) return false;
    if (!running_) {
      std::vector<std::unique_ptr<ReceiverPort>> ports;
      for (const auto &d : o_.hid->Enumerate(kDoormanVendorId)) {
        if (!IsDongle(d, serial_)) continue;
        if (auto p = o_.hid->Open(d.path)) ports.push_back(std::move(p));
      }
      if (ports.empty()) return false;
      auto stop = std::make_shared<std::atomic<bool>>(false);
      stop_ = stop;
      running_ = true;
      auto self = shared_from_this();
      thread_ = std::thread([self, stop, p = std::move(ports)]() mutable { self->Loop(std::move(p), *stop); });
    }
    st->active = true;
    slots_.push_back(st);
    return true;
  }

  // Unregisters a source. No sink call of it runs or starts after it returns.
  void Remove(const std::shared_ptr<SlotState> &st) {
    std::thread t;
    {
      std::lock_guard<std::mutex> g(m_);
      for (size_t i = 0; i < slots_.size(); i++)
        if (slots_[i] == st) {
          slots_.erase(slots_.begin() + (std::ptrdiff_t)i);
          break;
        }
      st->active = false;
      if (slots_.empty() && thread_.joinable()) {
        if (stop_) *stop_ = true;
        running_ = false;
        t = std::move(thread_);
      }
    }
    if (tls_reader != this) {
      std::lock_guard<std::mutex> wait(st->mutex);
    }
    if (t.joinable()) {
      if (t.get_id() == std::this_thread::get_id())
        t.detach();
      else
        t.join();
    }
  }

 private:
  void Loop(std::vector<std::unique_ptr<ReceiverPort>> ports, const std::atomic<bool> &stop) {
    tls_reader = this;
    DoormanParser parser;
    std::vector<std::shared_ptr<SlotState>> targets;
    uint8_t buf[kDoormanReportBytes];
    double arrival = 0;
    auto on_frame = [&](int slot, const uint8_t *f, size_t n) {
      ImuSample s;
      if (!DecodeDoormanImu(f, n, arrival, &s)) return;
      targets.clear();
      {
        std::lock_guard<std::mutex> g(m_);
        if (stop) return;
        for (const auto &st : slots_)
          if (st->slot == slot) targets.push_back(st);
      }
      for (const auto &st : targets) {
        std::lock_guard<std::mutex> g(st->mutex);
        if (!st->active) continue;
        st->sink->OnImu(st->key, s);
        st->samples++;
      }
    };
    bool gone = false;
    while (!stop && !gone) {
      for (auto &port : ports) {
        double timeout = kDoormanReadS;
        for (int k = 0; k <= kDoormanDrainReads && !stop; k++) {
          int n = port->Read(buf, sizeof buf, timeout);
          if (n < 0) {
            gone = true;
            break;
          }
          if (n == 0) break;
          timeout = 0;
          arrival = o_.clock();
          const uint8_t *r = buf;
          size_t len = (size_t)n;
          if (o_.report_id_byte) {
            r++;
            len--;
          }
          parser.Feed(r, len, on_frame);
        }
        if (gone || stop) break;
      }
    }
    ports.clear();
    if (gone) Fail();
    tls_reader = nullptr;
  }

  void Fail() {
    {
      std::lock_guard<std::mutex> g(table_->m);
      table_->retry_until[serial_] = o_.clock() + kDoormanRetryS;
      auto it = table_->dongles.find(serial_);
      if (it != table_->dongles.end() && it->second.lock().get() == this) table_->dongles.erase(it);
    }
    std::lock_guard<std::mutex> g(m_);
    failed_ = true;
    for (const auto &st : slots_) st->done = true;
  }

  const std::string serial_;
  const DoormanOptions o_;
  std::shared_ptr<DongleTable> table_;
  mutable std::mutex m_;  // slots_, running_, failed_, thread_, stop_
  std::vector<std::shared_ptr<SlotState>> slots_;
  bool running_ = false;
  bool failed_ = false;
  std::thread thread_;
  std::shared_ptr<std::atomic<bool>> stop_;
};

class DoormanSource : public ImuSource {
 public:
  DoormanSource(std::string key, int slot, std::shared_ptr<Dongle> dongle) : dongle_(std::move(dongle)) {
    st_->key = std::move(key);
    st_->slot = slot;
  }
  ~DoormanSource() override { Stop(); }

  std::string Key() const override { return st_->key; }

  bool Start(ImuSink *sink) override {
    if (started_ || !sink) return false;
    started_ = true;
    st_->sink = sink;
    if (!dongle_->Add(st_)) {
      st_->done = true;
      return false;
    }
    return true;
  }

  void Stop() override {
    if (started_ && !stopped_) dongle_->Remove(st_);
    stopped_ = true;
    st_->done = true;
  }

  bool Done() const override { return st_->done; }
  int64_t Samples() const override { return st_->samples; }

 private:
  std::shared_ptr<SlotState> st_ = std::make_shared<SlotState>();
  std::shared_ptr<Dongle> dongle_;
  bool started_ = false;
  bool stopped_ = false;
};

class DoormanProvider : public ImuProvider {
 public:
  explicit DoormanProvider(DoormanOptions o) : o_(std::move(o)) {
    if (!o_.hid) o_.hid = PlatformReceiverHid();
    if (!o_.clock) o_.clock = [] { return platform::MonotonicSeconds(); };
  }

  std::string SourceFor(const HostDevice &device) override {
    std::string serial;
    int slot = 0;
    if (!ParseDoormanReceiver(device.receiver, &serial, &slot)) return "";
    double now = o_.clock();
    if (!listed_ || now - list_time_ >= kDoormanListS) List(now);
    return Present(Upper(serial)) ? device.receiver : "";
  }

  std::unique_ptr<ImuSource> Open(const std::string &key) override {
    std::string serial;
    int slot = 0;
    if (!ParseDoormanReceiver(key, &serial, &slot)) return nullptr;
    const std::string upper = Upper(serial);
    double now = o_.clock();
    {
      std::lock_guard<std::mutex> g(table_->m);
      auto it = table_->retry_until.find(upper);
      if (it != table_->retry_until.end() && now < it->second) return nullptr;
    }
    List(now);
    if (!Present(upper)) return nullptr;
    std::shared_ptr<Dongle> dongle;
    {
      std::lock_guard<std::mutex> g(table_->m);
      auto &w = table_->dongles[upper];
      dongle = w.lock();
      if (!dongle || dongle->failed()) {
        dongle = std::make_shared<Dongle>(upper, o_, table_);
        w = dongle;
      }
    }
    return std::make_unique<DoormanSource>(key, slot, std::move(dongle));
  }

  bool Calibration(const std::string &, const std::string &, ImuCalibration *) override { return false; }

 private:
  void List(double now) {
    list_ = o_.hid->Enumerate(kDoormanVendorId);
    list_time_ = now;
    listed_ = true;
  }

  bool Present(const std::string &upper_serial) const {
    for (const auto &d : list_)
      if (IsDongle(d, upper_serial)) return true;
    return false;
  }

  DoormanOptions o_;
  std::shared_ptr<DongleTable> table_ = std::make_shared<DongleTable>();
  std::vector<platform::HidDeviceInfo> list_;
  double list_time_ = 0;
  bool listed_ = false;
};

}  // namespace

bool ParseDoormanReceiver(const std::string &name, std::string *usb_serial, int *slot) {
  const std::string prefix = kDoormanReceiverPrefix;
  if (name.size() < prefix.size() + 3 || name.compare(0, prefix.size(), prefix) != 0) return false;
  size_t n = name.size();
  char d = name[n - 1];
  if (name[n - 2] != '/' || d < '0' || d > '9') return false;
  std::string serial = name.substr(prefix.size(), n - 2 - prefix.size());
  if (serial.empty() || serial.find('/') != std::string::npos) return false;
  if (usb_serial) *usb_serial = serial;
  if (slot) *slot = d - '0';
  return true;
}

std::unique_ptr<ImuProvider> MakeDoormanProvider(DoormanOptions options) {
  return std::make_unique<DoormanProvider>(std::move(options));
}

std::unique_ptr<ImuProvider> MakeDoormanProvider() { return MakeDoormanProvider(DoormanOptions()); }

}  // namespace lhsync
