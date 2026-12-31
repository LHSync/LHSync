#include <windows.h>
#include <winhttp.h>

#include <cstdio>

#include "core/util/files.h"
#include "platform/http.h"
#include "platform/win/wide.h"

namespace lhsync {
namespace platform {

namespace {

struct Handle {
  HINTERNET h = nullptr;
  explicit Handle(HINTERNET x) : h(x) {}
  ~Handle() {
    if (h) WinHttpCloseHandle(h);
  }
  Handle(const Handle &) = delete;
  Handle &operator=(const Handle &) = delete;
};

constexpr size_t kMaxBody = 1 << 20;

// Takes one block of the body. false: the request ends with *error.
using Sink = std::function<bool(const char *data, size_t size, std::string *error)>;

// The response without its body, which went to sink. ok_only: a status other than 200 ends the request at its headers.
HttpResponse Request(const std::string &url, const std::string &user_agent, const std::string &accept,
                     double timeout_s, bool ok_only, const Sink &sink) {
  HttpResponse r;
  UrlParts u;
  if (!ParseUrl(url, u)) {
    r.error = "invalid url";
    return r;
  }
  if (!u.secure && !IsLoopbackHost(u.host)) {
    r.error = "http only to 127.0.0.1";
    return r;
  }
  // Loopback requests go direct; others use the system's proxy setting.
  Handle session(WinHttpOpen(win::Wide(user_agent).c_str(),
                             u.secure ? WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY : WINHTTP_ACCESS_TYPE_NO_PROXY,
                             WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
  if (!session.h) {
    r.error = win::ErrorText("WinHttpOpen", GetLastError());
    return r;
  }
  int ms = (int)(timeout_s * 1000.0);
  if (ms <= 0) ms = 1;
  WinHttpSetTimeouts(session.h, ms, ms, ms, ms);
  DWORD no_cookies = WINHTTP_DISABLE_COOKIES;
  WinHttpSetOption(session.h, WINHTTP_OPTION_DISABLE_FEATURE, &no_cookies, sizeof no_cookies);
  Handle conn(WinHttpConnect(session.h, win::Wide(u.host).c_str(), (INTERNET_PORT)u.port, 0));
  if (!conn.h) {
    r.error = win::ErrorText("WinHttpConnect", GetLastError());
    return r;
  }
  Handle req(WinHttpOpenRequest(conn.h, L"GET", win::Wide(u.path).c_str(), nullptr, WINHTTP_NO_REFERER,
                                WINHTTP_DEFAULT_ACCEPT_TYPES, u.secure ? WINHTTP_FLAG_SECURE : 0));
  if (!req.h) {
    r.error = win::ErrorText("WinHttpOpenRequest", GetLastError());
    return r;
  }
  DWORD no_auth = WINHTTP_AUTOLOGON_SECURITY_LEVEL_HIGH;
  WinHttpSetOption(req.h, WINHTTP_OPTION_AUTOLOGON_POLICY, &no_auth, sizeof no_auth);
  std::wstring headers = accept.empty() ? std::wstring() : L"Accept: " + win::Wide(accept) + L"\r\n";
  if (!WinHttpSendRequest(req.h, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(), (DWORD)-1L,
                          WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
      !WinHttpReceiveResponse(req.h, nullptr)) {
    r.error = win::ErrorText("WinHttpSendRequest", GetLastError());
    return r;
  }
  DWORD status = 0, size = sizeof status;
  if (!WinHttpQueryHeaders(req.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                           &status, &size, WINHTTP_NO_HEADER_INDEX)) {
    r.error = win::ErrorText("WinHttpQueryHeaders", GetLastError());
    return r;
  }
  if (ok_only && status != 200) {
    r.status = (int)status;
    return r;
  }
  for (;;) {
    DWORD avail = 0;
    if (!WinHttpQueryDataAvailable(req.h, &avail)) {
      r.error = win::ErrorText("WinHttpQueryDataAvailable", GetLastError());
      return r;
    }
    if (avail == 0) break;
    std::string chunk(avail, '\0');
    DWORD got = 0;
    if (!WinHttpReadData(req.h, &chunk[0], avail, &got)) {
      r.error = win::ErrorText("WinHttpReadData", GetLastError());
      return r;
    }
    if (got == 0) break;
    if (!sink(chunk.data(), got, &r.error)) return r;
  }
  r.status = (int)status;
  return r;
}

}  // namespace

HttpResponse HttpGet(const std::string &url, const std::string &user_agent, const std::string &accept,
                     double timeout_s) {
  std::string body;
  auto sink = [&](const char *data, size_t size, std::string *error) {
    if (body.size() + size > kMaxBody) {
      *error = "body over 1 MiB";
      return false;
    }
    body.append(data, size);
    return true;
  };
  HttpResponse r = Request(url, user_agent, accept, timeout_s, false, sink);
  if (r.status) r.body = body;
  return r;
}

HttpResponse HttpDownload(const std::string &url, const std::string &user_agent, const std::string &path,
                          uint64_t max_bytes, double timeout_s, const std::function<bool(uint64_t)> &progress) {
  HttpResponse r;
  std::FILE *f = OpenForWriting(path);
  if (!f) {
    r.error = "the file cannot be written";
    return r;
  }
  uint64_t written = 0;
  r = Request(url, user_agent, std::string(), timeout_s, true, [&](const char *data, size_t size, std::string *error) {
    if (size > max_bytes - written) {
      *error = "the file is larger than expected";
      return false;
    }
    if (std::fwrite(data, 1, size, f) != size) {
      *error = "the file cannot be written";
      return false;
    }
    written += size;
    if (progress && !progress(written)) {
      *error = "cancelled";
      return false;
    }
    return true;
  });
  if (std::fclose(f) != 0 && r.error.empty()) {
    r.status = 0;
    r.error = "the file cannot be written";
  }
  return r;
}

}  // namespace platform
}  // namespace lhsync
