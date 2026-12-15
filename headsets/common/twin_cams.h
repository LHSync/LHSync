/* Twin cameras: two video nodes that deliver one sensor's image. A camera reader adds each frame's time and fingerprint;
 * frames of two cameras from the same moment with the same fingerprint make the cameras twins. */
#ifndef LHSYNC_HEADSETS_COMMON_TWIN_CAMS_H
#define LHSYNC_HEADSETS_COMMON_TWIN_CAMS_H

#include <stddef.h>

#define TW_MAXCAM 8
#define TW_KEEP 4          /* frames kept per camera */
#define TW_MOMENT_US 2000  /* frames of two cameras less than this apart show the same moment */
#define TW_PAIRS 8         /* same-moment frame pairs that settle two cameras */
#define TW_FRAMES 90       /* frames of one of two cameras that settle them as distinct without TW_PAIRS pairs */

struct tw_state {
  unsigned long long t[TW_MAXCAM][TW_KEEP];      /* frame times, us; frame i of a camera at [i % TW_KEEP] */
  unsigned long long fp[TW_MAXCAM][TW_KEEP];     /* their fingerprints */
  unsigned n[TW_MAXCAM];                         /* frames added per camera */
  unsigned same[TW_MAXCAM][TW_MAXCAM];           /* same-moment pairs with equal fingerprints, [lower][higher] camera */
  unsigned diff[TW_MAXCAM][TW_MAXCAM];           /* same-moment pairs with different fingerprints */
};

/* FNV-1a of every 61st byte of p[0, len). */
static unsigned long long tw_fingerprint(const unsigned char *p, size_t len) {
  unsigned long long h = 1469598103934665603ull;
  for (size_t i = 0; i < len; i += 61) h = (h ^ p[i]) * 1099511628211ull;
  return h;
}

/* Adds a frame of camera k (time t_us, fingerprint fp) and compares it with the kept frames of the other cameras in
 * mask: a pair of frames is compared once, when the later of the two is added. */
static void tw_add(struct tw_state *s, unsigned mask, int k, unsigned long long t_us, unsigned long long fp) {
  if (k < 0 || k >= TW_MAXCAM) return;
  for (int j = 0; j < TW_MAXCAM; j++) {
    if (j == k || !(mask >> j & 1)) continue;
    unsigned kept = s->n[j] < TW_KEEP ? s->n[j] : TW_KEEP;
    for (unsigned i = 0; i < kept; i++) {
      unsigned long long u = s->t[j][i];
      if ((u > t_us ? u - t_us : t_us - u) >= TW_MOMENT_US) continue;
      int a = j < k ? j : k, b = j < k ? k : j;
      if (s->fp[j][i] == fp) s->same[a][b]++;
      else s->diff[a][b]++;
    }
  }
  s->t[k][s->n[k] % TW_KEEP] = t_us;
  s->fp[k][s->n[k] % TW_KEEP] = fp;
  s->n[k]++;
}

/* 1 when every pair of cameras in mask is settled: by TW_PAIRS same-moment pairs (twins when 90 % of them are equal), or
 * as distinct once one of the two has TW_FRAMES frames without. of[k]: the lower camera whose image camera k delivers,
 * -1 for none. */
static int tw_settled(const struct tw_state *s, unsigned mask, int of[TW_MAXCAM]) {
  for (int k = 0; k < TW_MAXCAM; k++) of[k] = -1;
  for (int a = 0; a < TW_MAXCAM; a++) {
    if (!(mask >> a & 1)) continue;
    for (int b = a + 1; b < TW_MAXCAM; b++) {
      if (!(mask >> b & 1)) continue;
      unsigned sm = s->same[a][b], pairs = sm + s->diff[a][b];
      if (pairs >= TW_PAIRS) {
        if (sm * 10 >= pairs * 9 && of[b] < 0) of[b] = a;
      } else if (s->n[a] < TW_FRAMES && s->n[b] < TW_FRAMES) {
        return 0;
      }
    }
  }
  return 1;
}

#endif
