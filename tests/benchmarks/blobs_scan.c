#include "headsets/common/blobs.h"

int bench_scan_scalar(const struct bl_bufs *b, int w, int h, int mean10, int threshold, struct bl_out *out) {
  return bl_scan(b, w, h, mean10, threshold, out);
}
