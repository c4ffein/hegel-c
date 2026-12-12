/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* The formatters give the canonical text hegel_c.h documents for each
** temporal value, on any drawn value.  Run PASSES (exit 0).
**
** Three layers:
**   1. Functions under test — text_date () .. text_span (): the seven
**      formats written out in C from their description (ISO 8601 dates
**      with the expanded year, fractions without trailing zeros, RFC 3339
**      offsets, PT durations, spans with their sign rules), plus
**      utc_from_timestamp (), the instant -> civil UTC conversion the
**      timestamp format needs
**   2. Hegel tests          — for drawn values over each type's whole
**      range, hegel_format_* gives exactly that text; the examples the
**      engine's header quotes come out as quoted; a short buffer gets the
**      text cut, hegel_draw_text's contract
**   3. Makefile runner      — TESTS_PASS; fork and nofork runs, exit 0 */

#include "hegel_c.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* ---- Layer 1: functions under test ---- */

/* YYYY-MM-DD; a year outside 0..9999 gets a sign and at least six digits. */
static int text_date (char * s, size_t n, hegel_date d)
{
  if (d.year >= 0 && d.year <= 9999)
    return snprintf (s, n, "%04d-%02u-%02u", (int) d.year, d.month, d.day);
  return snprintf (s, n, "%c%06" PRId64 "-%02u-%02u", d.year < 0 ? '-' : '+',
                   d.year < 0 ? -(int64_t) d.year : (int64_t) d.year, d.month, d.day);
}

/* ".5" for 500000000: nine digits, trailing zeros dropped; "" for 0. */
static int text_fraction (char * s, size_t n, uint32_t nanosecond)
{
  char digits[16];
  if (!nanosecond) return snprintf (s, n, "%s", "");
  snprintf (digits, sizeof digits, "%09" PRIu32, nanosecond);
  size_t len = strlen (digits);
  while (len && digits[len - 1] == '0') digits[-- len] = '\0';
  return snprintf (s, n, ".%s", digits);
}

static int text_time (char * s, size_t n, hegel_time t)
{
  char frac[16];
  text_fraction (frac, sizeof frac, t.nanosecond);
  return snprintf (s, n, "%02u:%02u:%02u%s", t.hour, t.minute, t.second, frac);
}

static int text_datetime (char * s, size_t n, hegel_datetime v)
{
  char d[32], t[32];
  text_date (d, sizeof d, v.date);
  text_time (t, sizeof t, v.time);
  return snprintf (s, n, "%sT%s", d, t);
}

/* The UTC date and time of day of an instant (days floor toward the past). */
static hegel_datetime utc_from_timestamp (hegel_timestamp ts)
{
  int64_t days = ts.second / 86400, rem = ts.second % 86400;
  if (rem < 0) { rem += 86400; days --; }
  int64_t z = days + 719468;
  int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  int64_t doe = z - era * 146097;
  int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  int64_t mp = (5 * doy + 2) / 153;
  int64_t m = mp < 10 ? mp + 3 : mp - 9;
  hegel_datetime v;
  v.date.year = (int32_t) (yoe + era * 400 + (m <= 2));
  v.date.month = (uint8_t) m;
  v.date.day = (uint8_t) (doy - (153 * mp + 2) / 5 + 1);
  v.time.hour = (uint8_t) (rem / 3600);
  v.time.minute = (uint8_t) (rem / 60 % 60);
  v.time.second = (uint8_t) (rem % 60);
  v.time.nanosecond = ts.nanosecond;
  return v;
}

static int text_timestamp (char * s, size_t n, hegel_timestamp ts)
{
  char dt[64];
  text_datetime (dt, sizeof dt, utc_from_timestamp (ts));
  return snprintf (s, n, "%sZ", dt);
}

/* +HH:MM, with :SS when the seconds aren't 0; -00:00 when unknown. */
static int text_offset (char * s, size_t n, hegel_offset o)
{
  if (!o.known) return snprintf (s, n, "-00:00");
  uint32_t a = o.seconds < 0 ? 0u - (uint32_t) o.seconds : (uint32_t) o.seconds;
  int len = snprintf (s, n, "%c%02u:%02u", o.seconds < 0 ? '-' : '+', (unsigned) (a / 3600),
                      (unsigned) (a / 60 % 60));
  if (a % 60) len += snprintf (s + len, n - (size_t) len, ":%02u", (unsigned) (a % 60));
  return len;
}

/* [-]PT[nH][nM][n[.f]S], PT0S for zero. */
static int text_duration (char * s, size_t n, hegel_duration d)
{
  bool negative = d.seconds < 0 || d.nanoseconds < 0;
  uint64_t secs = d.seconds < 0 ? 0u - (uint64_t) d.seconds : (uint64_t) d.seconds;
  uint32_t nanos = d.nanoseconds < 0 ? 0u - (uint32_t) d.nanoseconds : (uint32_t) d.nanoseconds;
  if (!secs && !nanos) return snprintf (s, n, "PT0S");
  int len = snprintf (s, n, "%sPT", negative ? "-" : "");
  if (secs / 3600) len += snprintf (s + len, n - (size_t) len, "%" PRIu64 "H", secs / 3600);
  if (secs / 60 % 60)
    len += snprintf (s + len, n - (size_t) len, "%" PRIu64 "M", secs / 60 % 60);
  if (secs % 60 || nanos) {
    char frac[16];
    text_fraction (frac, sizeof frac, nanos);
    len += snprintf (s + len, n - (size_t) len, "%" PRIu64 "%sS", secs % 60, frac);
  }
  return len;
}

/* The units that aren't 0, largest first, "0s" when there are none.  No
** sign when nothing is negative; one leading "-" when nothing is positive;
** a sign on every unit when both occur. */
static int text_span (char * s, size_t n, const hegel_span * v)
{
  static const char * const suffix[10] = { "y", "mo", "w", "d", "h", "m", "s", "ms",
                                           "\xc2\xb5s", "ns" };
  const int64_t unit[10] = { v->years, v->months, v->weeks, v->days, v->hours, v->minutes,
                             v->seconds, v->milliseconds, v->microseconds, v->nanoseconds };
  bool positive = false, negative = false;
  for (int i = 0; i < 10; i++) {
    if (unit[i] > 0) positive = true;
    if (unit[i] < 0) negative = true;
  }
  if (!positive && !negative) return snprintf (s, n, "0s");
  int len = 0;
  s[0] = '\0';
  for (int i = 0; i < 10; i++) {
    if (!unit[i]) continue;
    uint64_t a = unit[i] < 0 ? 0u - (uint64_t) unit[i] : (uint64_t) unit[i];
    const char * sign = positive && negative ? (unit[i] < 0 ? "-" : "+")
                      : negative && !len     ? "-" : "";
    len += snprintf (s + len, n - (size_t) len, "%s%s%" PRIu64 "%s", len ? " " : "", sign, a,
                     suffix[i]);
  }
  return len;
}

/* ---- Layer 2: properties ---- */

#define ASSERT_TEXT(got, n, want)                                                        \
  do {                                                                                   \
    HEGEL_ASSERT_STR_EQ (got, want);                                                     \
    HEGEL_ASSERT_EQ (n, (int) strlen (want), "returned length");                         \
  } while (0)

static void prop_calendar_text (hegel_testcase * tc)
{
  static const hegel_date first = { -999999, 1, 1 }, last = { 999999, 12, 31 };
  static const hegel_datetime dt_first = { { -999999, 1, 1 }, { 0, 0, 0, 0 } };
  static const hegel_datetime dt_last = { { 999999, 12, 31 }, { 23, 59, 59, 999999999 } };
  char got[HEGEL_FORMAT_MAX], want[HEGEL_FORMAT_MAX];
  int n;

  hegel_date d = hegel_draw_date (tc, &first, &last);
  n = hegel_format_date (tc, d, got, sizeof got);
  text_date (want, sizeof want, d);
  ASSERT_TEXT (got, n, want);

  /* Whole seconds and fractions of every length both turn up: a time at
  ** a drawn precision. */
  hegel_time_options o = { (uint32_t) hegel_draw_int (tc, 0, 5) };
  hegel_time t = hegel_draw_time_with (tc, NULL, NULL, &o);
  n = hegel_format_time (tc, t, got, sizeof got);
  text_time (want, sizeof want, t);
  ASSERT_TEXT (got, n, want);

  hegel_datetime dt = hegel_draw_datetime_with (tc, &dt_first, &dt_last, &o);
  n = hegel_format_datetime (tc, dt, got, sizeof got);
  text_datetime (want, sizeof want, dt);
  ASSERT_TEXT (got, n, want);
}

static void prop_timestamp_text (hegel_testcase * tc)
{
  static const hegel_timestamp first = { -31619087596800LL, 0 };
  static const hegel_timestamp last = { 31494784780799LL, 999999999 };
  char got[HEGEL_FORMAT_MAX], want[HEGEL_FORMAT_MAX];

  hegel_time_options o = { (uint32_t) hegel_draw_int (tc, 0, 5) };
  hegel_timestamp ts = hegel_draw_timestamp_with (tc, &first, &last, &o);
  int n = hegel_format_timestamp (tc, ts, got, sizeof got);
  text_timestamp (want, sizeof want, ts);
  ASSERT_TEXT (got, n, want);

  /* The instant's text is its UTC datetime's, and Z. */
  char dt[HEGEL_FORMAT_MAX];
  int m = hegel_format_datetime (tc, utc_from_timestamp (ts), dt, sizeof dt);
  HEGEL_ASSERT (n == m + 1 && strncmp (got, dt, (size_t) m) == 0 && got[m] == 'Z',
                "timestamp \"%.60s\" is not datetime \"%.60s\" and Z", got, dt);
}

static void prop_offset_text (hegel_testcase * tc)
{
  char got[HEGEL_FORMAT_MAX], want[HEGEL_FORMAT_MAX];
  hegel_offset_options o = { (uint32_t) hegel_draw_int (tc, 0, 3), true };
  hegel_offset v = hegel_draw_offset_with (tc, -HEGEL_OFFSET_MAX, HEGEL_OFFSET_MAX, &o);
  int n = hegel_format_offset (tc, v, got, sizeof got);
  text_offset (want, sizeof want, v);
  ASSERT_TEXT (got, n, want);
}

static void prop_duration_text (hegel_testcase * tc)
{
  char got[HEGEL_FORMAT_MAX], want[HEGEL_FORMAT_MAX];
  hegel_time_options o = { (uint32_t) hegel_draw_int (tc, 0, 5) };
  hegel_duration v = hegel_draw_duration_with (tc, NULL, NULL, &o);
  int n = hegel_format_duration (tc, v, got, sizeof got);
  text_duration (want, sizeof want, v);
  ASSERT_TEXT (got, n, want);
}

static void prop_span_text (hegel_testcase * tc)
{
  char got[HEGEL_FORMAT_MAX], want[HEGEL_FORMAT_MAX];

  /* Any units, any signs: the three sign layouts all turn up. */
  hegel_span_spec s = { .units = (uint32_t) hegel_draw_int (tc, 1, HEGEL_SPAN_UNIT_ALL),
                        .sign = HEGEL_SPAN_SIGN_MIXED };
  static const int64_t wide[10] = { 9, 99, 999, 9999, INT64_MAX, INT64_MAX, INT64_MAX,
                                    INT64_MAX, INT64_MAX, INT64_MAX };
  int64_t lo[10] = { 0 }, hi[10] = { 0 };
  for (int i = 0; i < 10; i++)
    if (s.units >> i & 1) { lo[i] = -wide[i]; hi[i] = wide[i]; }
  memcpy (&s.min, lo, sizeof s.min);                  /* a span is its ten units, */
  memcpy (&s.max, hi, sizeof s.max);                  /* largest first            */
  hegel_span v = hegel_draw_span (tc, &s);
  int n = hegel_format_span (tc, &v, got, sizeof got);
  text_span (want, sizeof want, &v);
  ASSERT_TEXT (got, n, want);

  /* One sign for all: no sign, or one leading minus. */
  hegel_span u = hegel_draw_span (tc, NULL);
  n = hegel_format_span (tc, &u, got, sizeof got);
  text_span (want, sizeof want, &u);
  ASSERT_TEXT (got, n, want);
  HEGEL_ASSERT (!strchr (got, '+') && !strchr (got + 1, '-'), "uniform span \"%s\" has signs",
                got);
}

/* The examples of the engine's header, and the widest values. */
static void prop_quoted_examples (hegel_testcase * tc)
{
  char got[HEGEL_FORMAT_MAX];
  int n;

#define EXAMPLE(call, want)                                                              \
  do {                                                                                   \
    n = call;                                                                            \
    ASSERT_TEXT (got, n, want);                                                          \
  } while (0)

  EXAMPLE (hegel_format_date (tc, (hegel_date){ 2024, 3, 10 }, got, sizeof got),
           "2024-03-10");
  EXAMPLE (hegel_format_date (tc, (hegel_date){ 10000, 1, 1 }, got, sizeof got),
           "+010000-01-01");
  EXAMPLE (hegel_format_date (tc, (hegel_date){ -1, 12, 31 }, got, sizeof got),
           "-000001-12-31");
  EXAMPLE (hegel_format_time (tc, (hegel_time){ 2, 30, 0, 0 }, got, sizeof got), "02:30:00");
  EXAMPLE (hegel_format_time (tc, (hegel_time){ 2, 30, 0, 500000000 }, got, sizeof got),
           "02:30:00.5");
  EXAMPLE (hegel_format_datetime (tc, (hegel_datetime){ { 2024, 3, 10 }, { 2, 30, 0, 0 } },
                                  got, sizeof got), "2024-03-10T02:30:00");
  EXAMPLE (hegel_format_timestamp (tc, (hegel_timestamp){ 946684800, 0 }, got, sizeof got),
           "2000-01-01T00:00:00Z");
  EXAMPLE (hegel_format_timestamp (tc, (hegel_timestamp){ -2, 500000000 }, got, sizeof got),
           "1969-12-31T23:59:58.5Z");
  EXAMPLE (hegel_format_offset (tc, (hegel_offset){ 19800, true }, got, sizeof got), "+05:30");
  EXAMPLE (hegel_format_offset (tc, (hegel_offset){ -2670, true }, got, sizeof got),
           "-00:44:30");
  EXAMPLE (hegel_format_offset (tc, (hegel_offset){ 0, true }, got, sizeof got), "+00:00");
  EXAMPLE (hegel_format_offset (tc, (hegel_offset){ 0, false }, got, sizeof got), "-00:00");
  EXAMPLE (hegel_format_duration (tc, (hegel_duration){ 5405, 500000000 }, got, sizeof got),
           "PT1H30M5.5S");
  EXAMPLE (hegel_format_duration (tc, (hegel_duration){ 0, -500000000 }, got, sizeof got),
           "-PT0.5S");
  EXAMPLE (hegel_format_duration (tc, (hegel_duration){ 86400, 0 }, got, sizeof got), "PT24H");
  EXAMPLE (hegel_format_duration (tc, (hegel_duration){ 0, 0 }, got, sizeof got), "PT0S");

  hegel_span zero = { 0 }, ymd = { .years = 1, .months = 2, .days = 3 };
  hegel_span back = { .days = -3, .hours = -4 }, both = { .days = -3, .hours = 4 };
  hegel_span micro = { .microseconds = 5 };
  EXAMPLE (hegel_format_span (tc, &zero, got, sizeof got), "0s");
  EXAMPLE (hegel_format_span (tc, &ymd, got, sizeof got), "1y 2mo 3d");
  EXAMPLE (hegel_format_span (tc, &back, got, sizeof got), "-3d 4h");
  EXAMPLE (hegel_format_span (tc, &both, got, sizeof got), "-3d +4h");
  EXAMPLE (hegel_format_span (tc, &micro, got, sizeof got), "5\xc2\xb5s");

  /* The longest text there is fits HEGEL_FORMAT_MAX: every unit at an
  ** int64_t limit, signs on all of them. */
  hegel_span widest = { INT64_MIN, INT64_MAX, INT64_MIN, INT64_MAX, INT64_MIN,
                        INT64_MAX, INT64_MIN, INT64_MAX, INT64_MIN, INT64_MAX };
  char want[HEGEL_FORMAT_MAX + 64];
  int len = text_span (want, sizeof want, &widest);
  HEGEL_ASSERT_LT (len, HEGEL_FORMAT_MAX, "the widest span does not fit HEGEL_FORMAT_MAX");
  EXAMPLE (hegel_format_span (tc, &widest, got, sizeof got), want);

  /* A buffer too short: the text cut to capacity - 1 bytes, NUL-terminated,
  ** the bytes written returned; nothing written to no buffer. */
  char small[8];
  memset (small, 'x', sizeof small);
  n = hegel_format_timestamp (tc, (hegel_timestamp){ 946684800, 0 }, small, 5);
  HEGEL_ASSERT_EQ (n, 4);
  HEGEL_ASSERT_BYTES_EQ (small, "2000\0xxx", 8);
  HEGEL_ASSERT_EQ (hegel_format_date (tc, (hegel_date){ 2024, 3, 10 }, small, 0), 0);
  HEGEL_ASSERT_BYTES_EQ (small, "2000\0xxx", 8);
#undef EXAMPLE
}

/* ---- Layer 3: runner (see Makefile TESTS_PASS) ---- */

int main (void)
{
  static void (* const props[]) (hegel_testcase *) = {
    prop_calendar_text, prop_timestamp_text, prop_offset_text, prop_duration_text,
    prop_span_text
  };
  hegel_run_options o = { .test_cases = 300 }, once = { .test_cases = 1 };
  int n = (int) (sizeof props / sizeof props[0]), failed = 0;

  for (int i = 0; i < n; i++) {
    failed += hegel_run_test_with (props[i], &o);
    failed += hegel_run_test_nofork_with (props[i], &o);
  }
  failed += hegel_run_test_with (prop_quoted_examples, &once);
  failed += hegel_run_test_nofork_with (prop_quoted_examples, &once);
  printf ("%d of %d runs failed\n", failed, 2 * n + 2);
  return failed != 0;
}
