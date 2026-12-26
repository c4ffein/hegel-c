/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* Float draws with options refuse combinations that hold no value, or
** that contradict each other, as health failures (the test setup is
** broken, not the code under test): NaN asked for inside a range,
** infinities asked for between two finite bounds, excluded bounds with
** nothing left between them, a bound that is NaN or the wrong infinity.
** Each misuse is its own run, in nofork and in fork mode; every one must
** be refused, with the message that says why.
**
** Three layers:
**   1. Functions under test — helpers a generator would compute its
**      bounds and options with, each wrong in a way that is easy to
**      write: sensor_options () asks for NaN on a bounded reading,
**      magnitude_options () writes "infinity is fine" for a capped
**      value, band_around () takes a radius below the spacing of doubles,
**      bucket_end () is the very next float, symmetric_low () negates a
**      zero, burst_limit () overflows, mean () divides by a count of 0
**   2. Hegel tests          — one broken generator per misuse
**   3. Makefile runner      — TESTS_HEALTH: exit non-zero with "Health
**      check failure" in the output.  main captures each run's stderr
**      and exits 1 only if every run ended in a health failure carrying
**      the expected reason */

#include "hegel_c.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- Layer 1: functions under test ---- */

/* Options for a temperature reading of a sensor that may drop out. */
static hegel_float_options sensor_options (bool may_drop_out)
{
  /* BUG: a dropped reading is NaN, but readings are drawn from a range */
  return (hegel_float_options){ .allow_nan = may_drop_out };
}

/* Options for a magnitude: non-negative, no upper limit unless capped. */
static hegel_float_options magnitude_options (bool capped)
{
  (void) capped;                       /* BUG: infinity asked for under a cap too */
  return (hegel_float_options){ .allow_infinity = HEGEL_ON };
}

/* The open band (center - radius, center + radius). */
static void band_around (double center, double radius, double * lo, double * hi)
{
  *lo = center - radius;               /* BUG: a radius below the spacing of doubles */
  *hi = center + radius;               /* at center leaves lo == hi == center        */
}

/* The end of the histogram bucket that starts at x. */
static float bucket_end (float x)
{
  return nextafterf (x, INFINITY);     /* BUG: no float between x and the next one */
}

/* The lower end of the range symmetric around 0 that ends at `high`. */
static double symmetric_low (double high)
{
  return -high;                        /* BUG: -0.0 for 0: the range is the zeros alone */
}

/* The most requests a client may send in `seconds` at `rate` per second. */
static double burst_limit (double rate, double seconds)
{
  return rate * seconds;               /* BUG: overflows to +inf */
}

static double mean (const double * xs, int n)
{
  double sum = 0;
  for (int i = 0; i < n; i++) sum += xs[i];
  return sum / n;                      /* BUG: NaN for n == 0 */
}

/* ---- Layer 2: broken generators ---- */

static const hegel_float_options above = { .exclude_min = true };
static const hegel_float_options below = { .exclude_max = true };
static const hegel_float_options between = { .exclude_min = true, .exclude_max = true };

static void nan_in_a_range (hegel_testcase * tc)
{
  hegel_float_options o = sensor_options (true);
  hegel_draw_double_with (tc, -40.0, 125.0, &o);
}

static void nan_above_a_minimum (hegel_testcase * tc)
{
  hegel_float_options o = sensor_options (true);
  hegel_draw_float_with (tc, 0.0f, INFINITY, &o);
}

static void infinity_between_finite_bounds (hegel_testcase * tc)
{
  hegel_float_options o = magnitude_options (true);
  hegel_draw_double_with (tc, 0.0, 1e6, &o);
}

static void empty_open_band (hegel_testcase * tc)
{
  double lo, hi;
  band_around (1.0, 1e-20, &lo, &hi);
  hegel_draw_double_with (tc, lo, hi, &between);
}

static void excluded_single_value (hegel_testcase * tc)
{
  hegel_draw_double_with (tc, 2.5, 2.5, &above);
}

static void nothing_between_neighbours (hegel_testcase * tc)
{
  hegel_draw_float_with (tc, 1.0f, bucket_end (1.0f), &between);
}

static void excluded_zero_of_a_zero_range (hegel_testcase * tc)
{
  hegel_draw_double_with (tc, symmetric_low (0.0), 0.0, &above);   /* (-0.0, 0.0] */
}

static void above_positive_infinity (hegel_testcase * tc)
{
  double limit = burst_limit (1e200, 1e200);
  hegel_draw_double_with (tc, limit, INFINITY, &above);
}

static void below_negative_infinity (hegel_testcase * tc)
{
  double limit = burst_limit (1e200, 1e200);
  hegel_draw_float_with (tc, -INFINITY, (float) -limit, &below);
}

static void finite_values_from_infinity_up (hegel_testcase * tc)
{
  double limit = burst_limit (1e200, 1e200);
  hegel_draw_double_with (tc, limit, INFINITY,
                          &(hegel_float_options){ .allow_infinity = HEGEL_OFF });
}

static void nan_bound (hegel_testcase * tc)
{
  double typical = mean (NULL, 0);
  hegel_draw_double_with (tc, 0.0, typical, &below);
}

static void inverted_bounds (hegel_testcase * tc)
{
  hegel_draw_double_with (tc, 1.0, -1.0, &between);
}

/* ---- Layer 3: runner (see Makefile TESTS_HEALTH) ---- */

static const struct {
  const char * name;
  void (*body) (hegel_testcase *);
  const char * reason;                  /* in the health failure's message */
} misuses[] = {
  { "allow_nan in a bounded range", nan_in_a_range,
    "Cannot have allow_nan=true with min_value or max_value" },
  { "allow_nan above a minimum (float)", nan_above_a_minimum,
    "Cannot have allow_nan=true with min_value or max_value" },
  { "HEGEL_ON between finite bounds", infinity_between_finite_bounds,
    "Cannot have allow_infinity=true with both min_value and max_value" },
  { "open band narrower than a double", empty_open_band,
    "after exclusive-bound adjustment" },
  { "the only value excluded", excluded_single_value,
    "after exclusive-bound adjustment" },
  { "nothing between two neighbours (float)", nothing_between_neighbours,
    "after exclusive-bound adjustment" },
  { "(-0.0, 0.0]", excluded_zero_of_a_zero_range,
    "after exclusive-bound adjustment" },
  { "exclude_min on +inf", above_positive_infinity,
    "exclude_min=true with min_value=inf leaves no valid float" },
  { "exclude_max on -inf (float)", below_negative_infinity,
    "exclude_max=true with max_value=-inf leaves no valid float" },
  { "HEGEL_OFF from +inf up", finite_values_from_infinity_up,
    "allow_infinity=false leaves no value" },
  { "NaN bound", nan_bound,
    "float bounds must not be NaN" },
  { "min > max", inverted_bounds,
    "must be <= max_value" },
};

/* Send stderr to a temporary file for the length of one run. */
static FILE * captured;
static int    real_stderr;

static void capture_begin (void)
{
  fflush (stderr);
  captured = tmpfile ();
  real_stderr = dup (2);
  if (!captured || real_stderr < 0) { perror ("capture"); exit (2); }
  dup2 (fileno (captured), 2);
}

static void capture_end (char * text, size_t cap)
{
  fflush (stderr);
  dup2 (real_stderr, 2);
  close (real_stderr);
  rewind (captured);
  size_t n = fread (text, 1, cap - 1, captured);
  text[n] = '\0';
  fclose (captured);
  fputs (text, stderr);                 /* the run's output, where it was going */
}

int main (void)
{
  int n = (int) (sizeof misuses / sizeof misuses[0]);
  int refused = 0;
  static char text[8192];

  for (int i = 0; i < n; i++) {
    for (int fork_mode = 0; fork_mode <= 1; fork_mode++) {
      capture_begin ();
      int rc = fork_mode ? hegel_run_test_with (misuses[i].body, NULL)
                         : hegel_run_test_nofork_with (misuses[i].body, NULL);
      capture_end (text, sizeof text);
      const char * health = rc != 0 ? strstr (text, "Health check failure: ") : NULL;
      bool ok = health && strstr (health, misuses[i].reason);
      refused += ok;
      printf ("%-40s %-7s %s\n", misuses[i].name, fork_mode ? "fork" : "nofork",
              ok ? "refused" : health ? "REFUSED FOR ANOTHER REASON" : "NOT REFUSED");
    }
  }
  printf ("%d of %d misuses refused with the expected reason\n", refused, 2 * n);
  return refused == 2 * n ? 1 : 0;
}
