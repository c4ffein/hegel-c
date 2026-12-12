/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* The temporal draws shrink as values, each toward the target the engine
** documents for it, and within their options: a failure shrinks to the
** failing value nearest that target.
**
** EXPECTED_SHRINK: 1969-12-31T23:59:59.999999999Z -00:01 PT596H31M23.648S 2730y 8mo 2090-01-06 12:01:00
**
** In order:
**   timestamp  toward 2000-01-01T00:00:00Z, by distance, as one value: of
**              the failing instants (those before 1970 that are not a
**              midnight) the very last, a nanosecond before the epoch (a
**              shrinker working field by field would stop at ...:59Z)
**   offset     to a known offset, then toward 0: one minute west
**   duration   toward zero: the first one past INT32_MAX milliseconds
**   span       each unit toward 0, largest unit first: the fewest years
**              that can overflow, then the fewest months that do
**   date       toward the allowed day nearest 2000-01-01: the day count
**              overflows from 2089-09-18 (a Sunday in September) on, the
**              options allow Fridays in January, and 2090-01-06 is the
**              first of those after it
**   time       toward the earliest time at the precision: the first whole
**              MINUTE past noon, where the bug shows from 12:00:01 on
** Same result on 10 seeds (libhegel 0.53.5).  Each failing set is one
** stretch of values, so the nearest failing value is where bisecting on
** the distance ends.  A scattered set does not shrink that far: dates
** failing only on a 29th of February end on a different leap day from
** seed to seed, with or without options.
**
** Three layers:
**   1. Functions under test — six small conversions, each with a classic
**      bug: day_of_epoch () divides toward zero (wrong before 1970),
**      offset_minutes_field () takes % of a negative offset,
**      duration_ms32 () keeps milliseconds in 32 bits, span_months16 ()
**      keeps months in 16, days_since_2000 () keeps days in 16,
**      seconds_to_noon () is unsigned
**   2. Hegel tests          — one property per function; the failing value
**      is formatted (hegel_format_*) and kept
**   3. Makefile runner      — TESTS_SHRINK; all six fail, run nofork (the
**      last failing value is the shrunk one), main prints them on one
**      "shrunk:" line and exits 1 */

#include "hegel_c.h"

#include <stdio.h>

/* ---- Layer 1: functions under test ---- */

/* The day an instant falls on, counted from 1970-01-01. */
static int64_t day_of_epoch (hegel_timestamp ts)
{
  return ts.second / 86400;            /* BUG: rounds toward zero, not down */
}

/* The MM of an offset written +HH:MM. */
static int offset_minutes_field (int32_t seconds)
{
  return seconds % 3600 / 60;          /* BUG: negative for offsets west of UT */
}

static int32_t duration_ms32 (hegel_duration d)
{
  uint64_t ms = (uint64_t) d.seconds * 1000u + (uint64_t) (d.nanoseconds / 1000000);
  return (int32_t) (uint32_t) ms;      /* BUG: 32 bits hold 24.8 days */
}

static int16_t span_months16 (const hegel_span * s)
{
  return (int16_t) (uint16_t) (uint64_t) (s->years * 12 + s->months);   /* BUG: 16 bits */
}

static int64_t days_from_civil (int64_t y, int m, int d)
{
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  int64_t yoe = y - era * 400;
  int64_t doy = (153 * ((m + 9) % 12) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static int16_t days_since_2000 (hegel_date d)
{
  int64_t days = days_from_civil (d.year, d.month, d.day) - days_from_civil (2000, 1, 1);
  return (int16_t) (uint16_t) (uint64_t) days;   /* BUG: 16 bits end in 2089 */
}

static unsigned seconds_to_noon (hegel_time t)
{
  return 43200u - (t.hour * 3600u + t.minute * 60u + t.second);   /* BUG: wraps after noon */
}

/* ---- Layer 2: properties ---- */

static char shrunk[6][HEGEL_FORMAT_MAX];

static void prop_day_of_epoch (hegel_testcase * tc)
{
  hegel_timestamp ts = hegel_draw_timestamp (tc, NULL, NULL);
  hegel_format_timestamp (tc, ts, shrunk[0], sizeof shrunk[0]);
  int64_t day = day_of_epoch (ts);
  HEGEL_ASSERT (day * 86400 <= ts.second && ts.second < (day + 1) * 86400,
                "%s is not on day %lld", shrunk[0], (long long) day);
}

static void prop_offset_field (hegel_testcase * tc)
{
  hegel_offset_options o = { .allow_unknown = true };
  hegel_offset off = hegel_draw_offset_with (tc, -HEGEL_OFFSET_MAX, HEGEL_OFFSET_MAX, &o);
  hegel_format_offset (tc, off, shrunk[1], sizeof shrunk[1]);
  int mm = offset_minutes_field (off.seconds);
  HEGEL_ASSERT (mm >= 0 && mm <= 59, "minutes field of %s is %d", shrunk[1], mm);
}

static void prop_duration_ms (hegel_testcase * tc)
{
  hegel_time_options o = { HEGEL_PRECISION_MILLISECONDS };
  hegel_duration d = hegel_draw_duration_with (tc, NULL, NULL, &o);
  hegel_format_duration (tc, d, shrunk[2], sizeof shrunk[2]);
  int32_t ms = duration_ms32 (d);
  bool negative = d.seconds < 0 || d.nanoseconds < 0;
  HEGEL_ASSERT (negative ? ms < 0 : ms >= 0, "%s is %d ms", shrunk[2], (int) ms);
}

static void prop_span_months (hegel_testcase * tc)
{
  hegel_span_spec s = { .units = HEGEL_SPAN_UNIT_YEARS | HEGEL_SPAN_UNIT_MONTHS,
                        .sign = HEGEL_SPAN_SIGN_NONNEGATIVE,
                        .max = { .years = 5000, .months = 11 } };
  hegel_span v = hegel_draw_span (tc, &s);
  hegel_format_span (tc, &v, shrunk[3], sizeof shrunk[3]);
  HEGEL_ASSERT (span_months16 (&v) >= 0, "%s is %d months", shrunk[3], span_months16 (&v));
}

static void prop_day_count (hegel_testcase * tc)
{
  static const hegel_date from_2000 = { 2000, 1, 1 };
  hegel_date_options o = { .weekdays = HEGEL_WEEKDAY_FRIDAY, .months = HEGEL_MONTH_JANUARY };
  hegel_date d = hegel_draw_date_with (tc, &from_2000, NULL, &o);
  hegel_format_date (tc, d, shrunk[4], sizeof shrunk[4]);
  HEGEL_ASSERT (days_since_2000 (d) >= 0, "%s is day %d", shrunk[4], days_since_2000 (d));
}

static void prop_noon (hegel_testcase * tc)
{
  hegel_time_options o = { HEGEL_PRECISION_MINUTES };
  hegel_time t = hegel_draw_time_with (tc, NULL, NULL, &o);
  hegel_format_time (tc, t, shrunk[5], sizeof shrunk[5]);
  HEGEL_ASSERT (seconds_to_noon (t) <= 43200u, "%s is %u s before noon", shrunk[5],
                seconds_to_noon (t));
}

/* ---- Layer 3: runner (see Makefile TESTS_SHRINK) ---- */

int main (void)
{
  hegel_run_options o = { .test_cases = 1000 };
  int failed = 0;
  failed += hegel_run_test_nofork_with (prop_day_of_epoch, &o);
  failed += hegel_run_test_nofork_with (prop_offset_field, &o);
  failed += hegel_run_test_nofork_with (prop_duration_ms, &o);
  failed += hegel_run_test_nofork_with (prop_span_months, &o);
  failed += hegel_run_test_nofork_with (prop_day_count, &o);
  failed += hegel_run_test_nofork_with (prop_noon, &o);
  printf ("shrunk: %s %s %s %s %s %s\n", shrunk[0], shrunk[1], shrunk[2], shrunk[3], shrunk[4],
          shrunk[5]);
  return failed == 6 ? 1 : 0;
}
