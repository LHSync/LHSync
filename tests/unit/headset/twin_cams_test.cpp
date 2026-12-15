// headsets/common/twin_cams.h on synthetic frame streams: cameras 2 and 3 as on the Steam Frame.
#include <cstring>

#include "headsets/common/twin_cams.h"
#include "third_party/doctest/doctest.h"

namespace {

constexpr unsigned kUpper = 1u << 2 | 1u << 3;

struct Stream {
  tw_state s;
  int of[TW_MAXCAM];
  Stream() { std::memset(&s, 0, sizeof s); }
  // Frame f of both cameras: camera 3 dt_us after camera 2; fingerprints equal when same.
  void Both(int f, bool same, long long dt_us = 20) {
    unsigned long long t = 1000000000ull + f * 16700ull;
    tw_add(&s, kUpper, 2, t, 1000 + f);
    tw_add(&s, kUpper, 3, t + dt_us, same ? 1000 + f : 5000 + f);
  }
  bool Settled() { return tw_settled(&s, kUpper, of); }
};

}  // namespace

TEST_CASE("twin cameras: one sensor's image on two nodes") {
  Stream st;
  for (int f = 0; f < TW_PAIRS - 1; f++) st.Both(f, true);
  CHECK_FALSE(st.Settled());
  st.Both(TW_PAIRS - 1, true, -30);  // camera 3's frame time 30 us before camera 2's
  REQUIRE(st.Settled());
  CHECK(st.of[3] == 2);
  CHECK(st.of[2] == -1);
}

TEST_CASE("twin cameras: distinct sensors of the same moment") {
  Stream st;
  for (int f = 0; f < TW_PAIRS; f++) st.Both(f, false);
  REQUIRE(st.Settled());
  CHECK(st.of[3] == -1);
  // A pair now and then with equal fingerprints (black frames) does not make twins.
  Stream mixed;
  for (int f = 0; f < 20; f++) mixed.Both(f, f % 4 == 0);
  REQUIRE(mixed.Settled());
  CHECK(mixed.of[3] == -1);
}

TEST_CASE("twin cameras: equal images of different moments") {
  Stream st;
  for (int f = 0; f < TW_FRAMES - 1; f++) st.Both(f, true, TW_MOMENT_US);
  CHECK_FALSE(st.Settled());
  st.Both(TW_FRAMES - 1, true, TW_MOMENT_US);
  REQUIRE(st.Settled());
  CHECK(st.of[3] == -1);
}

TEST_CASE("twin cameras: fingerprints") {
  static unsigned char a[640 * 480], b[640 * 480];
  for (size_t i = 0; i < sizeof a; i++) a[i] = b[i] = (unsigned char)(i * 7 % 251);
  CHECK(tw_fingerprint(a, sizeof a) == tw_fingerprint(b, sizeof b));
  b[61 * 1000] ^= 1;  // one sampled pixel off by one
  CHECK(tw_fingerprint(a, sizeof a) != tw_fingerprint(b, sizeof b));
}

TEST_CASE("twin cameras: one camera, and one camera without frames") {
  tw_state s;
  std::memset(&s, 0, sizeof s);
  int of[TW_MAXCAM];
  CHECK(tw_settled(&s, 1u << 2, of));  // nothing to compare
  for (int f = 0; f < TW_FRAMES; f++) {
    CHECK_FALSE(tw_settled(&s, kUpper, of));
    tw_add(&s, kUpper, 2, 1000000ull + f * 16700ull, f);
  }
  REQUIRE(tw_settled(&s, kUpper, of));
  CHECK(of[3] == -1);
}
