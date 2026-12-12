/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* Temporal draws with options, and the validators that go with them:
** every drawn value lies inside its bounds and obeys its options (weekday
** and month masks, precision, offset granularity, span units and sign
** policy), and a validator says "yes" exactly when the arguments hold a
** value.  Run PASSES (exit 0).
**
** Three layers:
**   1. Functions under test — the calendar and unit arithmetic a C
**      program would write itself: weekday_of () (day number -> weekday),
**      holds_multiple () (is there a whole number of a unit in a range),
**      dates_hold_allowed_day () and span_spec_is_sound () (what the
**      engine's argument checks must conclude, worked out independently)
**   2. Hegel tests          — arguments are DRAWN (bounds, masks, the
**      precision, the span spec); the validator's answer must be the
**      independent one; when it is "yes" the draw is made (a validator
**      accepting what the draw refuses would abort the run as a health
**      failure) and its value checked against the arguments
**   3. Makefile runner      — TESTS_PASS; each property runs in fork mode
**      and in nofork mode, must exit 0; the nofork runs also count how
**      often the validator said yes and no, and main wants both */

#include "hegel_c.h"

#include <stddef.h>
#include <stdio.h>

/* ---- Layer 1: functions under test ---- */

/* Days since 1970-01-01 (proleptic Gregorian, any year). */
static int64_t days_from_civil (int64_t y, int m, int d)
{
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  int64_t yoe = y - era * 400;
  int64_t doy = (153 * ((m + 9) % 12) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

static hegel_date civil_from_days (int64_t z)
{
  z += 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  int64_t doe = z - era * 146097;
  int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int64_t mp = (5 * doy + 2) / 153;
  int64_t d = doy - (153 * mp + 2) / 5 + 1;
  int64_t m = mp < 10 ? mp + 3 : mp - 9;
  hegel_date r = { (int32_t) (yoe + era * 400 + (m <= 2)), (uint8_t) m, (uint8_t) d };
  return r;
}

static int64_t day_number (hegel_date d)
{
  return days_from_civil (d.year, d.month, d.day);
}

/* 0 = Monday .. 6 = Sunday (1970-01-01 was a Thursday). */
static int weekday_of (hegel_date d)
{
  return (int) (((day_number (d) + 3) % 7 + 7) % 7);
}

static bool day_is_allowed (hegel_date d, uint32_t weekdays, uint32_t months)
{
  return (!weekdays || (weekdays >> weekday_of (d) & 1))
      && (!months || (months >> (d.month - 1) & 1));
}

/* Does [lo, hi] hold a day the masks allow (0 = every one)? */
static bool dates_hold_allowed_day (hegel_date lo, hegel_date hi, uint32_t weekdays,
                                    uint32_t months)
{
  for (int64_t z = day_number (lo); z <= day_number (hi); z++)
    if (day_is_allowed (civil_from_days (z), weekdays, months)) return true;
  return false;
}

/* Is there a whole multiple of `unit` (> 0) in [lo, hi]? */
static bool holds_multiple (int64_t lo, int64_t hi, int64_t unit)
{
  int64_t r = ((lo % unit) + unit) % unit;      /* lo's distance above a multiple */
  int64_t first = r ? lo + (unit - r) : lo;
  return first <= hi;
}

static int64_t precision_ns (uint32_t precision)
{
  static const int64_t ns[6] = { 1, 1000, 1000000, 1000000000LL, 60000000000LL,
                                 3600000000000LL };
  return ns[precision];
}

static int64_t time_ns (hegel_time t)
{
  return ((t.hour * 60LL + t.minute) * 60 + t.second) * 1000000000LL + t.nanosecond;
}

/* Is seconds + nanoseconds a whole number of the precision's unit?  (The
** two parts are both multiples then, whatever their signs.) */
static bool is_whole (int64_t seconds, int64_t nanoseconds, uint32_t precision)
{
  int64_t unit = precision_ns (precision);
  if (unit < 1000000000LL) return nanoseconds % unit == 0;
  return nanoseconds == 0 && seconds % (unit / 1000000000LL) == 0;
}

static int64_t granularity_seconds (uint32_t granularity)
{
  static const int64_t s[4] = { 1, 60, 900, 3600 };   /* HEGEL_OFFSET_SECONDS..HOURS */
  return s[granularity];
}

#define N_UNITS 10

static const size_t unit_offset[N_UNITS] = {
  offsetof (hegel_span, years), offsetof (hegel_span, months), offsetof (hegel_span, weeks),
  offsetof (hegel_span, days), offsetof (hegel_span, hours), offsetof (hegel_span, minutes),
  offsetof (hegel_span, seconds), offsetof (hegel_span, milliseconds),
  offsetof (hegel_span, microseconds), offsetof (hegel_span, nanoseconds)
};

/* Unit i of a span, in HEGEL_SPAN_UNIT_* bit order. */
static int64_t * unit_of (hegel_span * s, int i)
{
  return (int64_t *) ((char *) s + unit_offset[i]);
}

/* Can a span be drawn from this spec?  It needs a unit; no negative
** minimum when nothing may be negative; and under one sign for all, a
** sign every unit's bounds admit. */
static bool span_spec_is_sound (hegel_span_spec * s)
{
  bool all_admit_nonneg = true, all_admit_nonpos = true, no_negative_min = true;
  if (!s->units) return false;
  for (int i = 0; i < N_UNITS; i++) {
    if (!(s->units >> i & 1)) continue;
    if (*unit_of (&s->max, i) < 0) all_admit_nonneg = false;
    if (*unit_of (&s->min, i) > 0) all_admit_nonpos = false;
    if (*unit_of (&s->min, i) < 0) no_negative_min = false;
  }
  if (s->sign == HEGEL_SPAN_SIGN_MIXED) return true;
  if (s->sign == HEGEL_SPAN_SIGN_NONNEGATIVE) return no_negative_min;
  return all_admit_nonneg || all_admit_nonpos;
}

/* ---- Layer 2: properties ---- */

/* How often each validator said yes / no (nofork runs only: a fork child's
** counts die with it). */
enum { V_DATE, V_TIME, V_DATETIME, V_TIMESTAMP, V_OFFSET, V_DURATION, V_SPAN, V_COUNT };
static long accepted[V_COUNT], refused[V_COUNT];

static bool verdict (int which, bool ok, const char * why)
{
  if (ok) accepted[which]++; else refused[which]++;
  HEGEL_ASSERT (ok == (why[0] == '\0'), "validator said %s with the reason \"%s\"",
                ok ? "yes" : "no", why);
  return ok;
}

static void prop_date_options (hegel_testcase * tc)
{
  static const hegel_date from = { 1900, 1, 1 }, to = { 2100, 12, 31 };
  char why[256];
  hegel_date lo = hegel_draw_date (tc, &from, &to);
  hegel_date hi = civil_from_days (day_number (lo) + hegel_draw_int (tc, 0, 80));
  hegel_date_options o = { (uint32_t) hegel_draw_int (tc, 0, 127),
                           (uint32_t) hegel_draw_int (tc, 0, 4095) };

  bool sound = dates_hold_allowed_day (lo, hi, o.weekdays, o.months);
  bool ok = hegel_validate_date (tc, &lo, &hi, &o, why, sizeof why);
  HEGEL_ASSERT (ok == sound, "validator says %d, but an allowed day in the bounds: %d", ok,
                sound);
  if (verdict (V_DATE, ok, why)) {
    hegel_date d = hegel_draw_date_with (tc, &lo, &hi, &o);
    HEGEL_ASSERT (day_number (lo) <= day_number (d) && day_number (d) <= day_number (hi),
                  "date outside its bounds");
    HEGEL_ASSERT (day_is_allowed (d, o.weekdays, o.months),
                  "%d-%u-%u (weekday %d) is outside masks 0x%x / 0x%x", (int) d.year, d.month,
                  d.day, weekday_of (d), (unsigned) o.weekdays, (unsigned) o.months);
  }

  /* Default bounds (0001..9999) always hold a day of any mask. */
  hegel_date any = hegel_draw_date_with (tc, NULL, NULL, &o);
  HEGEL_ASSERT (any.year >= 1 && any.year <= 9999 && day_is_allowed (any, o.weekdays, o.months),
                "default-bounded date ignores its masks");

  /* No options is hegel_draw_date. */
  hegel_date plain = hegel_draw_date_with (tc, &lo, &hi, NULL);
  HEGEL_ASSERT (day_number (lo) <= day_number (plain) && day_number (plain) <= day_number (hi),
                "option-less date outside its bounds");
}

static void prop_time_precision (hegel_testcase * tc)
{
  char why[256];
  hegel_time_options o = { (uint32_t) hegel_draw_int (tc, 0, 5) };
  int64_t unit = precision_ns (o.precision);

  hegel_time a = hegel_draw_time (tc, NULL, NULL), b = hegel_draw_time (tc, NULL, NULL);
  hegel_time lo = time_ns (a) <= time_ns (b) ? a : b, hi = time_ns (a) <= time_ns (b) ? b : a;
  bool sound = holds_multiple (time_ns (lo), time_ns (hi), unit);
  bool ok = hegel_validate_time (tc, &lo, &hi, &o, why, sizeof why);
  HEGEL_ASSERT (ok == sound, "validator says %d, but a time at precision %u in the bounds: %d",
                ok, (unsigned) o.precision, sound);
  if (verdict (V_TIME, ok, why)) {
    hegel_time t = hegel_draw_time_with (tc, &lo, &hi, &o);
    HEGEL_ASSERT (time_ns (lo) <= time_ns (t) && time_ns (t) <= time_ns (hi),
                  "time outside its bounds");
    HEGEL_ASSERT (time_ns (t) % unit == 0, "%02u:%02u:%02u.%09u is not at precision %u",
                  t.hour, t.minute, t.second, (unsigned) t.nanosecond, (unsigned) o.precision);
  }

  /* The whole day holds a time at every precision. */
  hegel_time whole = hegel_draw_time_with (tc, NULL, NULL, &o);
  HEGEL_ASSERT (time_ns (whole) % unit == 0 && whole.hour <= 23,
                "whole-day time is not at its precision");
}

static int datetime_cmp (hegel_datetime a, hegel_datetime b)
{
  int64_t x = day_number (a.date), y = day_number (b.date);
  if (x != y) return x < y ? -1 : 1;
  return time_ns (a.time) < time_ns (b.time) ? -1 : time_ns (a.time) > time_ns (b.time);
}

static void prop_datetime_precision (hegel_testcase * tc)
{
  char why[256];
  hegel_time_options o = { (uint32_t) hegel_draw_int (tc, 0, 5) };
  int64_t unit = precision_ns (o.precision);

  /* Close bounds, so that some hold no value at the coarser precisions:
  ** hi is lo plus up to two hours, on the same day or the next. */
  hegel_datetime lo = hegel_draw_datetime (tc, NULL, NULL);
  int64_t end = time_ns (lo.time) + hegel_draw_i64 (tc, 0, 7200000000000LL);
  int64_t day = 86400000000000LL;
  hegel_datetime hi = lo;
  if (end >= day) {
    hi.date = civil_from_days (day_number (lo.date) + 1);
    end -= day;
  }
  hegel_assume (tc, hi.date.year <= 9999);
  hi.time.hour = (uint8_t) (end / 3600000000000LL);
  hi.time.minute = (uint8_t) (end / 60000000000LL % 60);
  hi.time.second = (uint8_t) (end / 1000000000LL % 60);
  hi.time.nanosecond = (uint32_t) (end % 1000000000LL);

  /* A datetime at a precision is a day and a time of day at it, so the
  ** bounds hold one when [lo, hi] reaches a multiple on lo's day, or
  ** midnight of the next. */
  bool sound = datetime_cmp (lo, hi) == 0 ? time_ns (lo.time) % unit == 0
             : hi.date.day != lo.date.day ? true
             : holds_multiple (time_ns (lo.time), time_ns (hi.time), unit);
  bool ok = hegel_validate_datetime (tc, &lo, &hi, &o, why, sizeof why);
  HEGEL_ASSERT (ok == sound, "validator says %d, but a datetime at precision %u in the "
                "bounds: %d", ok, (unsigned) o.precision, sound);
  if (verdict (V_DATETIME, ok, why)) {
    hegel_datetime v = hegel_draw_datetime_with (tc, &lo, &hi, &o);
    HEGEL_ASSERT (datetime_cmp (lo, v) <= 0 && datetime_cmp (v, hi) <= 0,
                  "datetime outside its bounds");
    HEGEL_ASSERT (time_ns (v.time) % unit == 0, "datetime's time is not at precision %u",
                  (unsigned) o.precision);
  }
}

static int timestamp_cmp (hegel_timestamp a, hegel_timestamp b)
{
  if (a.second != b.second) return a.second < b.second ? -1 : 1;
  return a.nanosecond < b.nanosecond ? -1 : a.nanosecond > b.nanosecond;
}

static void prop_timestamps (hegel_testcase * tc)
{
  /* The engine's whole range: years -999999..999999. */
  static const hegel_timestamp first = { -31619087596800LL, 0 };
  static const hegel_timestamp last = { 31494784780799LL, 999999999 };
  char why[256];

  /* Default bounds: 0001-01-01T00:00:00Z .. 9999-12-31T23:59:59.999999999Z. */
  hegel_timestamp d = hegel_draw_timestamp (tc, NULL, NULL);
  HEGEL_ASSERT (d.second >= days_from_civil (1, 1, 1) * 86400
                && d.second < days_from_civil (10000, 1, 1) * 86400
                && d.nanosecond <= 999999999u,
                "default-bounded timestamp %lld.%09u out of range", (long long) d.second,
                (unsigned) d.nanosecond);

  hegel_time_options o = { (uint32_t) hegel_draw_int (tc, 0, 5) };
  hegel_timestamp a = hegel_draw_timestamp (tc, &first, &last);
  hegel_timestamp b = a;
  /* Half the time a bound close to the first (within two hours), so that
  ** some ranges hold no instant at the coarser precisions. */
  if (hegel_draw_bool (tc)) {
    b = hegel_draw_timestamp (tc, &first, &last);
  } else {
    int64_t ns = a.nanosecond + hegel_draw_i64 (tc, 0, 7200000000000LL);
    b.second += ns / 1000000000LL;
    b.nanosecond = (uint32_t) (ns % 1000000000LL);
    hegel_assume (tc, timestamp_cmp (b, last) <= 0);
  }
  hegel_timestamp lo = timestamp_cmp (a, b) <= 0 ? a : b, hi = timestamp_cmp (a, b) <= 0 ? b : a;

  bool ok = hegel_validate_timestamp (tc, &lo, &hi, &o, why, sizeof why);
  if (verdict (V_TIMESTAMP, ok, why)) {
    hegel_timestamp v = hegel_draw_timestamp_with (tc, &lo, &hi, &o);
    HEGEL_ASSERT (timestamp_cmp (lo, v) <= 0 && timestamp_cmp (v, hi) <= 0,
                  "timestamp outside its bounds");
    HEGEL_ASSERT (v.nanosecond <= 999999999u && is_whole (v.second, v.nanosecond, o.precision),
                  "timestamp %lld.%09u is not at precision %u", (long long) v.second,
                  (unsigned) v.nanosecond, (unsigned) o.precision);
  } else {
    /* Refused: no whole unit since the epoch in the bounds.  Checked the
    ** slow way where the range is short enough to walk by seconds. */
    HEGEL_ASSERT (o.precision >= HEGEL_PRECISION_MICROSECONDS, "nanosecond bounds refused");
    if (o.precision >= HEGEL_PRECISION_SECONDS && hi.second - lo.second <= 7300)
      for (int64_t s = lo.second + (lo.nanosecond != 0); s <= hi.second; s++)
        HEGEL_ASSERT (!is_whole (s, 0, o.precision), "refused bounds hold second %lld",
                      (long long) s);
  }
}

static void prop_offsets (hegel_testcase * tc)
{
  char why[256];
  int a = hegel_draw_int (tc, -HEGEL_OFFSET_MAX, HEGEL_OFFSET_MAX);
  int b = hegel_draw_int (tc, -HEGEL_OFFSET_MAX, HEGEL_OFFSET_MAX);
  int32_t lo = a < b ? a : b, hi = a < b ? b : a;
  hegel_offset_options o = { (uint32_t) hegel_draw_int (tc, 0, 3), hegel_draw_bool (tc) };
  int64_t unit = granularity_seconds (o.granularity);

  bool sound = holds_multiple (lo, hi, unit);
  bool ok = hegel_validate_offset (tc, lo, hi, &o, why, sizeof why);
  HEGEL_ASSERT (ok == sound, "validator says %d, but an offset of granularity %u in [%d, %d]: "
                "%d", ok, (unsigned) o.granularity, (int) lo, (int) hi, sound);
  if (verdict (V_OFFSET, ok, why)) {
    hegel_offset v = hegel_draw_offset_with (tc, lo, hi, &o);
    if (!v.known) {
      HEGEL_ASSERT (o.allow_unknown && v.seconds == 0, "an unknown offset nobody allowed");
    } else {
      HEGEL_ASSERT (lo <= v.seconds && v.seconds <= hi, "offset %d outside [%d, %d]",
                    (int) v.seconds, (int) lo, (int) hi);
      HEGEL_ASSERT (v.seconds % unit == 0, "offset %d is not a whole number of %lld s",
                    (int) v.seconds, (long long) unit);
    }
  }

  /* No options: any known offset in the bounds. */
  hegel_offset plain = hegel_draw_offset (tc, lo, hi);
  HEGEL_ASSERT (plain.known && lo <= plain.seconds && plain.seconds <= hi,
                "plain offset %d outside [%d, %d]", (int) plain.seconds, (int) lo, (int) hi);
}

static bool duration_is_valid (hegel_duration d)
{
  return d.nanoseconds >= -999999999 && d.nanoseconds <= 999999999
      && !(d.seconds > 0 && d.nanoseconds < 0) && !(d.seconds < 0 && d.nanoseconds > 0);
}

static int duration_cmp (hegel_duration a, hegel_duration b)
{
  if (a.seconds != b.seconds) return a.seconds < b.seconds ? -1 : 1;
  return a.nanoseconds < b.nanoseconds ? -1 : a.nanoseconds > b.nanoseconds;
}

static void prop_durations (hegel_testcase * tc)
{
  char why[256];

  /* Default bounds: every duration. */
  hegel_duration d = hegel_draw_duration (tc, NULL, NULL);
  HEGEL_ASSERT (duration_is_valid (d), "invalid duration { %lld, %d }", (long long) d.seconds,
                (int) d.nanoseconds);

  /* Bounds a few hours around zero, so that the walk below is short and
  ** the coarser precisions are sometimes refused. */
  static const hegel_duration near_lo = { -10000, 0 }, near_hi = { 10000, 0 };
  hegel_time_options o = { (uint32_t) hegel_draw_int (tc, 0, 5) };
  hegel_duration a = hegel_draw_duration (tc, &near_lo, &near_hi);
  hegel_duration b = hegel_draw_duration (tc, &near_lo, &near_hi);
  hegel_duration lo = duration_cmp (a, b) <= 0 ? a : b, hi = duration_cmp (a, b) <= 0 ? b : a;

  int64_t unit = precision_ns (o.precision);
  bool sound = holds_multiple (lo.seconds * 1000000000LL + lo.nanoseconds,
                               hi.seconds * 1000000000LL + hi.nanoseconds, unit);
  bool ok = hegel_validate_duration (tc, &lo, &hi, &o, why, sizeof why);
  HEGEL_ASSERT (ok == sound, "validator says %d, but a duration at precision %u in the "
                "bounds: %d", ok, (unsigned) o.precision, sound);
  if (verdict (V_DURATION, ok, why)) {
    hegel_duration v = hegel_draw_duration_with (tc, &lo, &hi, &o);
    HEGEL_ASSERT (duration_is_valid (v), "invalid bounded duration");
    HEGEL_ASSERT (duration_cmp (lo, v) <= 0 && duration_cmp (v, hi) <= 0,
                  "duration outside its bounds");
    HEGEL_ASSERT (is_whole (v.seconds, v.nanoseconds, o.precision),
                  "duration { %lld, %d } is not at precision %u", (long long) v.seconds,
                  (int) v.nanoseconds, (unsigned) o.precision);
  }

  /* Every duration, at a precision. */
  hegel_duration whole = hegel_draw_duration_with (tc, NULL, NULL, &o);
  HEGEL_ASSERT (duration_is_valid (whole) && is_whole (whole.seconds, whole.nanoseconds,
                                                       o.precision),
                "unbounded duration is not at its precision");
}

static void check_span (hegel_span v, hegel_span_spec * s)
{
  bool positive = false, negative = false;
  for (int i = 0; i < N_UNITS; i++) {
    int64_t x = *unit_of (&v, i);
    if (x > 0) positive = true;
    if (x < 0) negative = true;
    if (!(s->units >> i & 1)) {
      HEGEL_ASSERT (x == 0, "unit %d is %lld but was not enabled", i, (long long) x);
      continue;
    }
    HEGEL_ASSERT (*unit_of (&s->min, i) <= x && x <= *unit_of (&s->max, i),
                  "unit %d is %lld, outside [%lld, %lld]", i, (long long) x,
                  (long long) *unit_of (&s->min, i), (long long) *unit_of (&s->max, i));
  }
  if (s->sign == HEGEL_SPAN_SIGN_UNIFORM)
    HEGEL_ASSERT (!(positive && negative), "units of both signs under the uniform policy");
  if (s->sign == HEGEL_SPAN_SIGN_NONNEGATIVE)
    HEGEL_ASSERT (!negative, "a negative unit under the nonnegative policy");
}

static void prop_spans (hegel_testcase * tc)
{
  char why[256];
  hegel_span_spec s = { 0 };
  s.units = (uint32_t) hegel_draw_int (tc, 0, HEGEL_SPAN_UNIT_ALL);
  s.sign = (uint32_t) hegel_draw_int (tc, 0, 2);
  for (int i = 0; i < N_UNITS; i++) {
    if (!(s.units >> i & 1)) continue;
    int64_t a = hegel_draw_i64 (tc, -50, 50), b = hegel_draw_i64 (tc, -50, 50);
    *unit_of (&s.min, i) = a < b ? a : b;
    *unit_of (&s.max, i) = a < b ? b : a;
  }

  bool sound = span_spec_is_sound (&s);
  bool ok = hegel_validate_span (tc, &s, why, sizeof why);
  HEGEL_ASSERT (ok == sound, "validator says %d for units 0x%x sign %u, expected %d (%s)", ok,
                (unsigned) s.units, (unsigned) s.sign, sound, why);
  if (verdict (V_SPAN, ok, why)) check_span (hegel_draw_span (tc, &s), &s);

  /* NULL spec: every unit, any magnitude, one sign. */
  hegel_span any = hegel_draw_span (tc, NULL);
  bool positive = false, negative = false;
  for (int i = 0; i < N_UNITS; i++) {
    if (*unit_of (&any, i) > 0) positive = true;
    if (*unit_of (&any, i) < 0) negative = true;
  }
  HEGEL_ASSERT (!(positive && negative), "default span has units of both signs");
}

/* ---- Layer 3: runner (see Makefile TESTS_PASS) ---- */

int main (void)
{
  static void (* const props[]) (hegel_testcase *) = {
    prop_date_options, prop_time_precision, prop_datetime_precision, prop_timestamps,
    prop_offsets, prop_durations, prop_spans
  };
  static const char * const names[V_COUNT] = { "date", "time", "datetime", "timestamp",
                                               "offset", "duration", "span" };
  hegel_run_options o = { .test_cases = 300 };
  int n = (int) (sizeof props / sizeof props[0]), failed = 0, one_sided = 0;

  for (int i = 0; i < n; i++) {
    failed += hegel_run_test_with (props[i], &o);
    failed += hegel_run_test_nofork_with (props[i], &o);
  }
  for (int i = 0; i < V_COUNT; i++) {
    printf ("hegel_validate_%-9s accepted %ld, refused %ld\n", names[i], accepted[i],
            refused[i]);
    if (!accepted[i] || !refused[i]) one_sided++;
  }
  printf ("%d of %d runs failed, %d validators never said both yes and no\n", failed, 2 * n,
          one_sided);
  return failed != 0 || one_sided != 0;
}
