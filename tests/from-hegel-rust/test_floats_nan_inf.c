/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/* RUST_SOURCE: tests/test_floats.rs::f64_tests::can_find_nan
** Also: f64_tests::can_find_inf, ::finite, and the same three in f32_tests
** (the Rust tests are one macro, float_tests!, instantiated for f32 and f64).
** Rust tests do:
**   can_find_nan: find_any(floats(), |n| n.is_nan())
**   can_find_inf: find_any(floats(), |n| n.is_infinite())
**   finite:       assert_all_examples(floats().allow_nan(false).allow_infinity(false),
**                                     |n| n.is_finite())
**
** Mapping: hegel-rust's floats() with no bound may give NaN and infinities;
** in hegel-c that is an unbounded draw (-INFINITY..INFINITY, infinities on
** by default) with allow_nan.  allow_nan(false) is hegel-c's default,
** allow_infinity(false) is allow_infinity = HEGEL_OFF.  find_any's 5000
** attempts are the case budget of a run that must fail.
*/
#include <math.h>
#include <stdio.h>

#include "hegel_c.h"

static const hegel_float_options any_float = { .allow_nan = true };
static const hegel_float_options finite_float = { .allow_infinity = HEGEL_OFF };

/* ---- f64 ---- */

static void find_f64_nan (hegel_testcase * tc) {
  double n = hegel_draw_double_with (tc, -INFINITY, INFINITY, &any_float);
  HEGEL_ASSERT (!isnan (n), "n=%g", n);
}

static void find_f64_inf (hegel_testcase * tc) {
  double n = hegel_draw_double_with (tc, -INFINITY, INFINITY, &any_float);
  HEGEL_ASSERT (!isinf (n), "n=%g", n);
}

static void test_f64_finite (hegel_testcase * tc) {
  double n = hegel_draw_double_with (tc, -INFINITY, INFINITY, &finite_float);
  HEGEL_ASSERT (isfinite (n), "n=%g should be finite", n);
}

/* ---- f32 ---- */

static void find_f32_nan (hegel_testcase * tc) {
  float n = hegel_draw_float_with (tc, -INFINITY, INFINITY, &any_float);
  HEGEL_ASSERT (!isnan (n), "n=%g", (double) n);
}

static void find_f32_inf (hegel_testcase * tc) {
  float n = hegel_draw_float_with (tc, -INFINITY, INFINITY, &any_float);
  HEGEL_ASSERT (!isinf (n), "n=%g", (double) n);
}

static void test_f32_finite (hegel_testcase * tc) {
  float n = hegel_draw_float_with (tc, -INFINITY, INFINITY, &finite_float);
  HEGEL_ASSERT (isfinite (n), "n=%g should be finite", (double) n);
}

/* Layer 3: runner */

int main (void) {
  int errors = 0;

  if (hegel_run_test_result_n (find_f64_nan, 5000) != 1) {
    fprintf (stderr, "ERROR: should find a NaN f64\n");
    errors++;
  }
  if (hegel_run_test_result_n (find_f64_inf, 5000) != 1) {
    fprintf (stderr, "ERROR: should find an infinite f64\n");
    errors++;
  }
  if (hegel_run_test_result (test_f64_finite) != 0) {
    fprintf (stderr, "ERROR: f64 finite check should pass\n");
    errors++;
  }
  if (hegel_run_test_result_n (find_f32_nan, 5000) != 1) {
    fprintf (stderr, "ERROR: should find a NaN f32\n");
    errors++;
  }
  if (hegel_run_test_result_n (find_f32_inf, 5000) != 1) {
    fprintf (stderr, "ERROR: should find an infinite f32\n");
    errors++;
  }
  if (hegel_run_test_result (test_f32_finite) != 0) {
    fprintf (stderr, "ERROR: f32 finite check should pass\n");
    errors++;
  }

  if (errors > 0) {
    fprintf (stderr, "%d check(s) failed\n", errors);
    return (1);
  }
  return (0);
}
