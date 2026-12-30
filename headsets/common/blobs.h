/* Bright-blob detector of the headset camera readers. */
#ifndef LHSYNC_HEADSETS_COMMON_BLOBS_H
#define LHSYNC_HEADSETS_COMMON_BLOBS_H

/* TinyCC (the Quest's Frida CModule) has no NEON intrinsics. */
#if defined(__ARM_NEON) && !defined(__TINYC__) && !defined(BL_DISABLE_NEON)
#include <arm_neon.h>
#define BL_NEON 1
#endif

#define BL_MAXB 48       /* blobs per frame */
#define BL_SATURATED 250 /* threshold of pass 1, pixel value */

struct bl_bufs {
  unsigned char *scratch; /* the image, w x h */
  unsigned short *cells;  /* per cell: pixels >= T, at least (w / 16) * (h / 16) entries */
  int *lab;               /* per cell: union-find parent, at least (w / 16) * (h / 16) entries */
  unsigned char *hot;     /* per cell: 1 = left out of later passes; hot_cap entries */
  int hot_cap;
};

struct bl_out {
  unsigned long long sx[BL_MAXB]; /* sum of x * 10 + 5 */
  unsigned long long sy[BL_MAXB]; /* sum of y * 10 + 5 */
  unsigned int np[BL_MAXB];       /* pixels >= T */
  int pk[BL_MAXB];                /* brightest pixel in the blob's cells */
};

static int bl_find(int *lab, int x) {
  while (lab[x] != x) {
    lab[x] = lab[lab[x]];
    x = lab[x];
  }
  return x;
}

/* Counts the pixel at offset px, which is >= T, in its cell. */
static void bl_count(const struct bl_bufs *b, unsigned int px, int w, int cw, int ch, int hot) {
  int y = (int)(px / (unsigned int)w), x = (int)(px - (unsigned int)y * (unsigned int)w);
  if ((y >> 4) >= ch || (x >> 4) >= cw) return;
  int q = (y >> 4) * cw + (x >> 4);
  if (hot && b->hot[q]) return;
  if (b->cells[q] < 65535) b->cells[q]++;
}

static int bl_pass(const struct bl_bufs *b, int w, int h, int T, int mark, int nbl, struct bl_out *o) {
  unsigned int n = (unsigned int)(w * h);
  int cw = w >> 4, ch = h >> 4, nc = cw * ch, hot = nc <= b->hot_cap;
  unsigned short *cells = b->cells;
  int *lab = b->lab;
  for (int q = 0; q < nc; q++) cells[q] = 0;
  /* Word test: no byte of the 8 is >= min(T, 128). */
  unsigned long long add = 0x0101010101010101ull * (unsigned long long)(127 - (T - 1 > 127 ? 127 : T - 1));
  const unsigned long long *q8 = (const unsigned long long *)b->scratch;
  unsigned int nw = n >> 3, j = 0;
#ifdef BL_NEON
  if (T >= 0 && T <= 255) {
    uint8x16_t vt = vdupq_n_u8((unsigned char)T);
    for (; j + 8 <= nw; j += 8) { /* 64 pixels per step */
      const unsigned char *s = b->scratch + (j << 3);
      uint8x16_t ge[4];
      for (int v = 0; v < 4; v++) ge[v] = vcgeq_u8(vld1q_u8(s + 16 * v), vt);
      if (!vmaxvq_u8(vorrq_u8(vorrq_u8(ge[0], ge[1]), vorrq_u8(ge[2], ge[3])))) continue;
      for (int v = 0; v < 4; v++) {
        /* Narrows to 4 bits per pixel, then keeps one of them. */
        unsigned long long m =
            vget_lane_u64(vreinterpret_u64_u8(vshrn_n_u16(vreinterpretq_u16_u8(ge[v]), 4)), 0) & 0x8888888888888888ull;
        for (; m; m &= m - 1)
          bl_count(b, (j << 3) + 16u * (unsigned int)v + (unsigned int)(__builtin_ctzll(m) >> 2), w, cw, ch, hot);
      }
    }
  }
#endif
  /* The pixels NEON did not take; all of them without it. */
  for (; j < nw; j++) {
    unsigned long long x = q8[j];
    if (!(((x + add) | x) & 0x8080808080808080ull)) continue;
    for (int bb = 0; bb < 8; bb++) {
      if ((int)((x >> (8 * bb)) & 0xFF) < T) continue;
      bl_count(b, (j << 3) + (unsigned int)bb, w, cw, ch, hot);
    }
  }
  for (int q = 0; q < nc; q++) lab[q] = q;
  for (int cy = 0; cy < ch; cy++)
    for (int cx = 0; cx < cw; cx++) {
      int q = cy * cw + cx;
      if (!cells[q]) continue;
      if (mark && hot)
        for (int dy = -1; dy <= 1; dy++)
          for (int dx = -1; dx <= 1; dx++)
            if (cy + dy >= 0 && cy + dy < ch && cx + dx >= 0 && cx + dx < cw) b->hot[q + dy * cw + dx] = 1;
      int nb[4] = {cx > 0 ? q - 1 : -1, cy > 0 ? q - cw : -1, (cy > 0 && cx > 0) ? q - cw - 1 : -1,
                   (cy > 0 && cx < cw - 1) ? q - cw + 1 : -1};
      for (int e = 0; e < 4; e++)
        if (nb[e] >= 0 && cells[nb[e]]) {
          int r1 = bl_find(lab, q), r2 = bl_find(lab, nb[e]);
          if (r1 != r2) lab[r1] = r2;
        }
    }
  int roots[BL_MAXB], b0 = nbl;
  for (int q = 0; q < nc; q++) {
    if (!cells[q]) continue;
    int r = bl_find(lab, q), bi = -1;
    for (int e = b0; e < nbl; e++)
      if (roots[e] == r) {
        bi = e;
        break;
      }
    if (bi < 0) {
      if (nbl == BL_MAXB) continue;
      bi = nbl++;
      roots[bi] = r;
      o->sx[bi] = o->sy[bi] = 0;
      o->np[bi] = 0;
      o->pk[bi] = 0;
    }
    int x0 = (q % cw) * 16, y0 = (q / cw) * 16;
#ifdef BL_NEON
    static const unsigned char column[16] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15};
    uint8x16_t col = vld1q_u8(column), vt = vdupq_n_u8((unsigned char)(T > 0 ? T : 0)), peak = vdupq_n_u8(0);
    for (int y = y0; y < y0 + 16; y++) {
      uint8x16_t v = vld1q_u8(b->scratch + (unsigned int)y * (unsigned int)w + x0);
      uint8x16_t ge = vcgeq_u8(v, vt); /* 0xFF where the pixel is >= T */
      peak = vmaxq_u8(peak, v);
      unsigned int count = vaddvq_u8(vandq_u8(ge, vdupq_n_u8(1)));
      unsigned int columns = vaddlvq_u8(vandq_u8(ge, col));
      o->sx[bi] += (unsigned long long)(x0 * 10 + 5) * count + 10ull * columns;
      o->sy[bi] += (unsigned long long)(y * 10 + 5) * count;
      o->np[bi] += count;
    }
    int top = vmaxvq_u8(peak);
    if (top > o->pk[bi]) o->pk[bi] = top;
#else
    for (int y = y0; y < y0 + 16; y++) {
      const unsigned char *row = b->scratch + (unsigned int)y * (unsigned int)w;
      for (int x = x0; x < x0 + 16; x++) {
        int v = row[x];
        if (v > o->pk[bi]) o->pk[bi] = v;
        if (v < T) continue;
        o->sx[bi] += (unsigned long long)(x * 10 + 5);
        o->sy[bi] += (unsigned long long)(y * 10 + 5);
        o->np[bi]++;
      }
    }
#endif
  }
  return nbl;
}

/* mean10: the frame mean x 10. thr_min: lowest threshold of pass 2. Returns the number of blobs in o. */
static int bl_scan(const struct bl_bufs *b, int w, int h, int mean10, int thr_min, struct bl_out *o) {
  int nc = (w >> 4) * (h >> 4), T = mean10 * 4 / 10;
  if (T < thr_min) T = thr_min;
  for (int q = 0; q < nc && q < b->hot_cap; q++) b->hot[q] = 0;
  int nbl = bl_pass(b, w, h, BL_SATURATED, 1, 0, o);
  if (T < BL_SATURATED && nc <= b->hot_cap) nbl = bl_pass(b, w, h, T, 0, nbl, o);
  return nbl;
}

#endif
