/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* The temporal draws refuse bad arguments as health failures (the test
** setup is broken, not the code under test), and the validator of each
** draw reports the same refusal without drawing: masks naming no real
** weekday or month, bounds with no allowed day or no value at the
** precision, inverted or invalid bounds, an unknown precision or
** granularity, span specs that can't be drawn from.  Each misuse is its
** own run, in nofork and in fork mode; every one must be refused.
**
** Three layers:
**   1. Functions under test — helpers a generator would compute its
**      arguments with, each wrong in a way that is easy to write:
**      weekend_mask () counts weekdays from Sunday, quarter_months ()
**      takes a 1-based quarter for a 0-based one, shift_end () wraps past
**      midnight, precision_for_digits () has no case for 12 digits,
**      timestamp_from_double () and duration_from_ms () split a negative
**      value with the wrong sign, offset_from_minutes () multiplies by
**      3600, granularity_for () returns its table's length when the step
**      is not in it
**   2. Hegel tests          — one broken generator per misuse: it asks the
**      validator (which must say no, and why), then draws
**   3. Makefile runner      — TESTS_HEALTH: exit non-zero with "Health
**      check failure" in the output.  main captures each run's stderr
**      and exits 1 only if every run ended in a health failure and, in
**      the nofork runs (where main can see what the validator answered),
**      the validator's reason is the one the draw's failure gives */

#include "hegel_c.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* ---- Layer 1: functions under test ---- */

/* The mask of Saturday and Sunday. */
static uint32_t weekend_mask (void)
{
  return (1u << 6) | (1u << 7);        /* BUG: bit 0 is Monday, there is no bit 7 */
}

/* The months of quarter q (1..4). */
static uint32_t quarter_months (int q)
{
  return 7u << (3 * q);                /* BUG: should be 3 * (q - 1) */
}

/* The end of a shift of `hours` starting at start_hour. */
static hegel_time shift_end (int start_hour, int hours)
{
  hegel_time t = { (uint8_t) ((start_hour + hours) % 24), 0, 0, 0 };   /* BUG: next day */
  return t;
}

/* The precision that keeps `digits` decimals of a second (0, 3, 6, 9). */
static uint32_t precision_for_digits (int digits)
{
  return (uint32_t) (HEGEL_PRECISION_SECONDS - digits / 3);   /* BUG: 12 digits -> -1 */
}

static hegel_timestamp timestamp_from_double (double seconds)
{
  hegel_timestamp ts;
  ts.second = (int64_t) seconds;       /* BUG: rounds toward zero, so the */
  ts.nanosecond = (uint32_t) (int64_t) ((seconds - (double) ts.second) * 1e9);   /* rest is < 0 */
  return ts;
}

static hegel_duration duration_from_ms (int64_t ms)
{
  hegel_duration d = { ms / 1000, (int32_t) (llabs (ms % 1000) * 1000000) };   /* BUG: llabs */
  return d;
}

static int32_t offset_from_minutes (int minutes)
{
  return minutes * 3600;               /* BUG: 60 */
}

/* The HEGEL_OFFSET_* granularity whose step is step_seconds. */
static uint32_t granularity_for (int step_seconds)
{
  static const int steps[4] = { 1, 60, 900, 3600 };
  uint32_t g = 0;
  while (g < 4 && steps[g] != step_seconds) g++;
  return g;                            /* BUG: 4 when the step is not in the table */
}

/* ---- Layer 2: broken generators ---- */

/* What the validator answered in this process (nofork runs: main reads it). */
static char reason[512];

static void refuses (bool accepted)
{
  if (accepted) hegel_fail ("the validator accepts arguments the draw must refuse");
}

static void bad_weekday_mask (hegel_testcase * tc)
{
  hegel_date_options o = { .weekdays = weekend_mask () };
  refuses (hegel_validate_date (tc, NULL, NULL, &o, reason, sizeof reason));
  hegel_draw_date_with (tc, NULL, NULL, &o);
}

static void bad_month_mask (hegel_testcase * tc)
{
  hegel_date_options o = { .months = quarter_months (4) };
  refuses (hegel_validate_date (tc, NULL, NULL, &o, reason, sizeof reason));
  hegel_draw_date_with (tc, NULL, NULL, &o);
}

static void no_allowed_day (hegel_testcase * tc)
{
  /* Monday to Saturday, and only Sundays allowed. */
  hegel_date lo = { 2024, 1, 1 }, hi = { 2024, 1, 6 };
  hegel_date_options o = { .weekdays = HEGEL_WEEKDAY_SUNDAY };
  refuses (hegel_validate_date (tc, &lo, &hi, &o, reason, sizeof reason));
  hegel_draw_date_with (tc, &lo, &hi, &o);
}

static void inverted_dates (hegel_testcase * tc)
{
  hegel_date lo = { 2024, 12, 31 }, hi = { 2024, 1, 1 };
  hegel_date_options o = { .months = HEGEL_MONTH_JUNE };
  refuses (hegel_validate_date (tc, &lo, &hi, &o, reason, sizeof reason));
  hegel_draw_date_with (tc, &lo, &hi, &o);
}

static void inverted_times (hegel_testcase * tc)
{
  hegel_time lo = { 22, 0, 0, 0 }, hi = shift_end (22, 8);     /* 06:00 */
  hegel_time_options o = { HEGEL_PRECISION_MINUTES };
  refuses (hegel_validate_time (tc, &lo, &hi, &o, reason, sizeof reason));
  hegel_draw_time_with (tc, &lo, &hi, &o);
}

static void unknown_precision (hegel_testcase * tc)
{
  hegel_time_options o = { precision_for_digits (12) };
  refuses (hegel_validate_time (tc, NULL, NULL, &o, reason, sizeof reason));
  hegel_draw_time_with (tc, NULL, NULL, &o);
}

static void no_time_at_precision (hegel_testcase * tc)
{
  hegel_time lo = { 9, 0, 0, 1 }, hi = { 9, 59, 59, 999999999 };
  hegel_time_options o = { HEGEL_PRECISION_HOURS };
  refuses (hegel_validate_time (tc, &lo, &hi, &o, reason, sizeof reason));
  hegel_draw_time_with (tc, &lo, &hi, &o);
}

static void datetime_unknown_precision (hegel_testcase * tc)
{
  hegel_time_options o = { 6 };        /* one past HEGEL_PRECISION_HOURS */
  refuses (hegel_validate_datetime (tc, NULL, NULL, &o, reason, sizeof reason));
  hegel_draw_datetime_with (tc, NULL, NULL, &o);
}

static void no_datetime_at_precision (hegel_testcase * tc)
{
  hegel_datetime lo = { { 2024, 3, 10 }, { 2, 30, 0, 1 } };
  hegel_datetime hi = { { 2024, 3, 10 }, { 2, 30, 0, 999 } };
  hegel_time_options o = { HEGEL_PRECISION_MICROSECONDS };
  refuses (hegel_validate_datetime (tc, &lo, &hi, &o, reason, sizeof reason));
  hegel_draw_datetime_with (tc, &lo, &hi, &o);
}

static void invalid_timestamp (hegel_testcase * tc)
{
  hegel_timestamp lo = timestamp_from_double (-86400.0);
  hegel_timestamp hi = timestamp_from_double (-1.5);   /* { -1, 3794967296 } */
  refuses (hegel_validate_timestamp (tc, &lo, &hi, NULL, reason, sizeof reason));
  hegel_draw_timestamp (tc, &lo, &hi);
}

static void inverted_timestamps (hegel_testcase * tc)
{
  hegel_timestamp lo = { 10, 0 }, hi = { 9, 999999999 };
  refuses (hegel_validate_timestamp (tc, &lo, &hi, NULL, reason, sizeof reason));
  hegel_draw_timestamp (tc, &lo, &hi);
}

static void timestamp_out_of_range (hegel_testcase * tc)
{
  hegel_timestamp hi = { INT64_MAX, 0 };
  hegel_time_options o = { HEGEL_PRECISION_SECONDS };
  refuses (hegel_validate_timestamp (tc, NULL, &hi, &o, reason, sizeof reason));
  hegel_draw_timestamp_with (tc, NULL, &hi, &o);
}

static void offset_out_of_range (hegel_testcase * tc)
{
  int32_t hi = offset_from_minutes (30);               /* 108000 s = 30 hours */
  refuses (hegel_validate_offset (tc, 0, hi, NULL, reason, sizeof reason));
  hegel_draw_offset (tc, 0, hi);
}

static void unknown_granularity (hegel_testcase * tc)
{
  hegel_offset_options o = { .granularity = granularity_for (1800) };
  refuses (hegel_validate_offset (tc, -HEGEL_OFFSET_MAX, HEGEL_OFFSET_MAX, &o, reason,
                                  sizeof reason));
  hegel_draw_offset_with (tc, -HEGEL_OFFSET_MAX, HEGEL_OFFSET_MAX, &o);
}

static void no_offset_at_granularity (hegel_testcase * tc)
{
  /* No whole hour in 00:00:01..00:59:59, and the unknown offset being
  ** allowed doesn't make one. */
  hegel_offset_options o = { HEGEL_OFFSET_HOURS, true };
  refuses (hegel_validate_offset (tc, 1, 3599, &o, reason, sizeof reason));
  hegel_draw_offset_with (tc, 1, 3599, &o);
}

static void invalid_duration (hegel_testcase * tc)
{
  hegel_duration lo = duration_from_ms (-1500);        /* { -1, +500000000 } */
  hegel_duration hi = { 10, 0 };
  refuses (hegel_validate_duration (tc, &lo, &hi, NULL, reason, sizeof reason));
  hegel_draw_duration (tc, &lo, &hi);
}

static void inverted_durations (hegel_testcase * tc)
{
  hegel_duration lo = { 5, 0 }, hi = { 0, 0 };
  hegel_time_options o = { HEGEL_PRECISION_MILLISECONDS };
  refuses (hegel_validate_duration (tc, &lo, &hi, &o, reason, sizeof reason));
  hegel_draw_duration_with (tc, &lo, &hi, &o);
}

static void span_without_units (hegel_testcase * tc)
{
  hegel_span_spec s = { .sign = HEGEL_SPAN_SIGN_MIXED };
  refuses (hegel_validate_span (tc, &s, reason, sizeof reason));
  hegel_draw_span (tc, &s);
}

static void span_bound_on_disabled_unit (hegel_testcase * tc)
{
  hegel_span_spec s = { .units = HEGEL_SPAN_UNIT_DAYS, .max = { .days = 30, .hours = 23 } };
  refuses (hegel_validate_span (tc, &s, reason, sizeof reason));
  hegel_draw_span (tc, &s);
}

static void span_inverted_unit (hegel_testcase * tc)
{
  hegel_span_spec s = { .units = HEGEL_SPAN_UNIT_DAYS, .min = { .days = 5 },
                        .max = { .days = 1 } };
  refuses (hegel_validate_span (tc, &s, reason, sizeof reason));
  hegel_draw_span (tc, &s);
}

static void span_no_common_sign (hegel_testcase * tc)
{
  hegel_span_spec s = { .units = HEGEL_SPAN_UNIT_DAYS | HEGEL_SPAN_UNIT_HOURS,
                        .min = { .days = -5, .hours = 1 }, .max = { .days = -1, .hours = 5 } };
  refuses (hegel_validate_span (tc, &s, reason, sizeof reason));
  hegel_draw_span (tc, &s);
}

static void span_negative_nonnegative (hegel_testcase * tc)
{
  hegel_span_spec s = { .units = HEGEL_SPAN_UNIT_WEEKS, .sign = HEGEL_SPAN_SIGN_NONNEGATIVE,
                        .min = { .weeks = -2 }, .max = { .weeks = 2 } };
  refuses (hegel_validate_span (tc, &s, reason, sizeof reason));
  hegel_draw_span (tc, &s);
}

static void span_unknown_sign (hegel_testcase * tc)
{
  hegel_span_spec s = { .units = HEGEL_SPAN_UNIT_YEARS, .sign = 3, .max = { .years = 9 } };
  refuses (hegel_validate_span (tc, &s, reason, sizeof reason));
  hegel_draw_span (tc, &s);
}

static void span_unknown_unit (hegel_testcase * tc)
{
  hegel_span_spec s = { .units = HEGEL_SPAN_UNIT_NANOSECONDS << 1 };   /* no eleventh unit */
  refuses (hegel_validate_span (tc, &s, reason, sizeof reason));
  hegel_draw_span (tc, &s);
}

/* ---- Layer 3: runner (see Makefile TESTS_HEALTH) ---- */

static const struct {
  const char * name;
  void (*body) (hegel_testcase *);
} misuses[] = {
  { "weekday mask with a bit past Sunday", bad_weekday_mask },
  { "month mask with bits past December", bad_month_mask },
  { "no allowed day in the bounds", no_allowed_day },
  { "inverted date bounds", inverted_dates },
  { "inverted time bounds", inverted_times },
  { "unknown precision (time)", unknown_precision },
  { "no time at the precision", no_time_at_precision },
  { "unknown precision (datetime)", datetime_unknown_precision },
  { "no datetime at the precision", no_datetime_at_precision },
  { "timestamp bound with nanosecond > 999999999", invalid_timestamp },
  { "inverted timestamp bounds", inverted_timestamps },
  { "timestamp bound past year 999999", timestamp_out_of_range },
  { "offset bound past 25:59:59", offset_out_of_range },
  { "unknown offset granularity", unknown_granularity },
  { "no offset at the granularity", no_offset_at_granularity },
  { "duration bound with parts of two signs", invalid_duration },
  { "inverted duration bounds", inverted_durations },
  { "span spec with no unit", span_without_units },
  { "span bound on a unit the mask leaves out", span_bound_on_disabled_unit },
  { "span unit with min > max", span_inverted_unit },
  { "span units with no sign in common", span_no_common_sign },
  { "negative span minimum, nonnegative policy", span_negative_nonnegative },
  { "unknown span sign policy", span_unknown_sign },
  { "span unit bit past nanoseconds", span_unknown_unit },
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

/* A message without the engine function it starts with: the validator's
** names hegel_validate_* or the builder call that refused, the draw's
** names hegel_generate_*. */
static const char * past_function_name (const char * s)
{
  const char * colon = strstr (s, ": ");
  return strncmp (s, "hegel_", 6) == 0 && colon ? colon + 2 : s;
}

/* Is the health failure in `text` the refusal the validator reported? */
static bool same_refusal (const char * text, const char * why)
{
  static const char mark[] = "Health check failure: ";
  static const char engine[] = "rejected by the engine (rc=-5): ";
  const char * h = strstr (text, mark);
  if (!h || !why[0]) return false;
  h += sizeof mark - 1;
  size_t len = strcspn (h, "\n");
  const char * e = strstr (h, engine);
  if (e && e < h + len) {               /* the engine's message, after our prefix */
    len -= (size_t) (e + sizeof engine - 1 - h);
    h = e + sizeof engine - 1;
    const char * past = past_function_name (h);
    len -= (size_t) (past - h);
    h = past;
    why = past_function_name (why);
  }
  return strlen (why) == len && strncmp (h, why, len) == 0;
}

int main (void)
{
  int n = (int) (sizeof misuses / sizeof misuses[0]);
  int refused = 0, explained = 0;
  static char text[8192];

  for (int i = 0; i < n; i++) {
    for (int fork_mode = 0; fork_mode <= 1; fork_mode++) {
      reason[0] = '\0';
      capture_begin ();
      int rc = fork_mode ? hegel_run_test_with (misuses[i].body, NULL)
                         : hegel_run_test_nofork_with (misuses[i].body, NULL);
      capture_end (text, sizeof text);
      bool health = rc != 0 && strstr (text, "Health check failure: ") != NULL;
      refused += health;
      if (!health)
        printf ("NOT REFUSED (%s): %s\n", fork_mode ? "fork" : "nofork", misuses[i].name);
      if (fork_mode) continue;
      bool same = health && same_refusal (text, reason);
      explained += same;
      printf ("%-44s %s \"%s\"\n", misuses[i].name, same ? "validator:" : "VALIDATOR DIFFERS:",
              reason);
    }
  }
  printf ("%d of %d misuses refused, %d of %d explained by the validator as by the draw\n",
          refused, 2 * n, explained, n);
  return refused == 2 * n && explained == n ? 1 : 0;
}
