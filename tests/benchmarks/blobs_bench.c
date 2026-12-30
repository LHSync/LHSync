#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "headsets/common/blobs.h"

int bench_scan_scalar(const struct bl_bufs *, int, int, int, int, struct bl_out *);

enum
{
  WIDTH = 1280,
  HEIGHT = 1024,
  CELLS = (WIDTH / 16) * (HEIGHT / 16),
  ROUNDS = 5
};
static unsigned char pixels[WIDTH * HEIGHT], hot[CELLS];
static unsigned short cells[CELLS];
static int labels[CELLS];
static struct bl_bufs buffers = {pixels, cells, labels, hot, CELLS};
static volatile unsigned long long sink;

typedef int (*scan_fn)(const struct bl_bufs *, int, int, int, int, struct bl_out *);

static void square(int x, int y, int size, unsigned char value)
{
  for (int dy = 0; dy < size; dy++)
    for (int dx = 0; dx < size; dx++)
      pixels[(y + dy) * WIDTH + x + dx] = value;
}

static void make_image(int scenario)
{
  memset(pixels, 10, sizeof pixels);
  if (scenario == 0)
    return;
  int count = scenario == 1 ? 12 : 200;
  for (int i = 0; i < count; i++)
  {
    int x = 16 + (i * 73) % (WIDTH - 32);
    int y = 16 + (i * 97) % (HEIGHT - 32);
    square(x, y, 5, i % 2 ? 150 : 255);
  }
}

static int check_results(void)
{
  struct bl_out scalar, neon;
  int a = bench_scan_scalar(&buffers, WIDTH, HEIGHT, 100, 64, &scalar);
  int b = bl_scan(&buffers, WIDTH, HEIGHT, 100, 64, &neon);
  if (a != b)
    return 0;
  for (int i = 0; i < a; i++)
    if (scalar.sx[i] != neon.sx[i] || scalar.sy[i] != neon.sy[i] || scalar.np[i] != neon.np[i] ||
        scalar.pk[i] != neon.pk[i])
      return 0;
  return 1;
}

static double now_seconds(void)
{
  struct timespec ts;
  if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
  {
    perror("clock_gettime");
    exit(1);
  }
  return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static double measure(scan_fn scan, int iterations)
{
  struct bl_out out;
  unsigned long long sum = 0;
  double start = now_seconds();
  for (int i = 0; i < iterations; i++)
  {
    int n = scan(&buffers, WIDTH, HEIGHT, 100, 64, &out);
    sum += (unsigned int)n;
    if (n)
      sum += out.sx[0] + out.sy[0] + out.np[0] + (unsigned int)out.pk[0];
  }
  double elapsed = now_seconds() - start;
  sink += sum;
  return elapsed;
}

int main(int argc, char **argv)
{
  int iterations = 50;
  if (argc > 2)
  {
    fprintf(stderr, "Usage: %s [iterations per round, 1-100000]\n", argv[0]);
    return 2;
  }
  if (argc == 2)
  {
    char *end;
    errno = 0;
    long n = strtol(argv[1], &end, 10);
    if (errno || end == argv[1] || *end || n < 1 || n > 100000)
    {
      fprintf(stderr, "Iterations must be an integer from 1 to 100000.\n");
      return 2;
    }
    iterations = (int)n;
  }
#ifndef BL_NEON
  {
    fprintf(stderr, "NEON implementation unavailable; build for AArch64.\n");
  }
#endif

  const char *names[] = {"dark", "sparse", "crowded"};
  printf("%dx%d synthetic frames, %d rounds, %d scans per round\n", WIDTH, HEIGHT, ROUNDS, iterations);
  for (int scenario = 0; scenario < 3; scenario++)
  {
    make_image(scenario);
    if (!check_results())
    {
      fprintf(stderr, "%s: scalar and NEON results differ\n", names[scenario]);
      return 1;
    }
    measure(bench_scan_scalar, 5);
    measure(bl_scan, 5);
    double scalar = 0, neon = 0;
    for (int round = 0; round < ROUNDS; round++)
    {
      if (round % 2 == 0)
      {
        scalar += measure(bench_scan_scalar, iterations);
        neon += measure(bl_scan, iterations);
      }
      else
      {
        neon += measure(bl_scan, iterations);
        scalar += measure(bench_scan_scalar, iterations);
      }
    }
    double scans = (double)ROUNDS * iterations;
    printf("%-7s scalar %8.1f us  NEON %8.1f us  speedup %.2fx  results match\n", names[scenario],
           scalar * 1e6 / scans, neon * 1e6 / scans, scalar / neon);
  }
  return 0;
}
