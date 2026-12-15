// Shared helpers of the UI tests: a recording canvas with DirectWrite text widths, fixture loading, op lookup.
#pragma once
#include <cmath>
#include <cstring>
#include <string>

#include "app/pages/model.h"
#include "app/pages/page_app.h"
#include "core/util/files.h"
#include "third_party/doctest/doctest.h"
#include "ui/recording_canvas.h"

namespace uitest {

using namespace lhsync;
using namespace lhsync::ui;

// Advance widths of Segoe UI Variable Text at 20 units, measured with DirectWrite; other strings 10 per byte.
inline float Measure(const std::string &s, Type t) {
  struct W {
    const char *s;
    float w;
  };
  static const W table[] = {
      {"Status", 53.516f},       {"Details", 59.609f},          {"Settings", 71.064f},
      {"Setup", 50.938f},        {"Realign", 64.795f},          {"Pause", 50.957f},
      {"Resume", 69.326f},       {"Save report", 100.938f},     {"Reset room", 100.654f},
      {"Install", 51.768f},      {"Install over SSH", 136.885f}, {"Find on GitHub", 134.316f},
      {"On", 26.396f},           {"Off", 27.598f},              {"Update", 64.688f},
      {"Reinstall", 73.125f},    {"Open log", 82.432f},         {"Open data folder", 150.488f},
      {"Cancel", 58.418f},
  };
  if (t == Type::Body)
    for (auto &e : table)
      if (s == e.s) return e.w;
  return 0.5f * TypeSize(t) * (float)s.size();
}

inline RecordingCanvas Rec() { return RecordingCanvas(&Measure); }

inline pages::PageModel Fixture(const char *name) {
  pages::PageModel m;
  m.app_version = "2.0.0";
  std::string text;
  REQUIRE_MESSAGE(ReadFile(std::string("tests/fixtures/pages/") + name, text), name);
  REQUIRE(pages::LoadFixture(text, m));
  return m;
}

inline void Render(RecordingCanvas &rc, pages::PageApp &app, const pages::PageModel &m) {
  rc.Reset();
  app.Draw(rc, m, 0.0);
}

inline bool Near(float a, float b) { return std::fabs(a - b) < 0.01f; }
inline bool Same(const Rect &a, const Rect &b) {
  return Near(a.x, b.x) && Near(a.y, b.y) && Near(a.w, b.w) && Near(a.h, b.h);
}

// An op of kind k with rectangle r (and radius when given).
inline const DrawOp *FindRect(const RecordingCanvas &rc, DrawOp::Kind k, Rect r, float radius = -1) {
  for (auto &op : rc.ops())
    if (op.kind == k && Same(op.rect, r) && (radius < 0 || Near(op.radius, radius))) return &op;
  return nullptr;
}

// A Text op with this string at (x, baseline).
inline const DrawOp *FindTextAt(const RecordingCanvas &rc, const std::string &s, float x, float y) {
  for (auto &op : rc.ops())
    if (op.kind == DrawOp::Text && op.text == s && Near(op.x, x) && Near(op.y, y)) return &op;
  return nullptr;
}

inline const DrawOp *FindCircle(const RecordingCanvas &rc, DrawOp::Kind k, float cx, float cy, float r) {
  for (auto &op : rc.ops())
    if (op.kind == k && Near(op.x, cx) && Near(op.y, cy) && Near(op.radius, r)) return &op;
  return nullptr;
}

// A card of the mock: stroke-centred rectangle x = 56.5, width 1167, at row top `top` with height `h`.
inline bool HasCard(const RecordingCanvas &rc, float top, float h = 72) {
  Rect r{56.5f, top + 0.5f, 1167, h - 1};
  return FindRect(rc, DrawOp::FillRect, r, 6) && FindRect(rc, DrawOp::StrokeRect, r, 6);
}

// No Text op shows a strings-table code (a missing entry shows its code).
inline bool NoCodesShown(const RecordingCanvas &rc) {
  for (auto &op : rc.ops()) {
    if (op.kind != DrawOp::Text) continue;
    for (const char *p : {"state.", "warning.", "row.", "button.", "value.", "setup.", "setting.", "details.",
                          "station.", "tab.", "dialog."})
      if (op.text.compare(0, strlen(p), p) == 0) return false;
  }
  return true;
}

}  // namespace uitest
