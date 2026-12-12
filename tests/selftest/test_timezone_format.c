/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* hegel_format_zoned_datetime gives the text hegel_c.h documents, the
** form of RFC 9557 (an RFC 3339 date-time, the zone in brackets, then
** this engine's own [gap] / [fold=N] suffix), on any drawn value.  Run
** PASSES (exit 0).
**
** Three layers:
**   1. Function under test — text_zoned (): the format written out in C
**      from its description (date with the expanded year, fraction
**      without trailing zeros, offset as +HH:MM[:SS], Z in Etc/Unknown,
**      -00:00 when the offset is not known, [zone], the suffix)
**   2. Hegel tests         — for drawn values (any zone, legacy names,
**      Etc/Unknown and an opaque zone included; bounds out to the years
**      -999999 and 999999; every precision) the formatter gives exactly
**      that text; the examples the engine's header quotes come out as
**      quoted, both from values written by hand and from the draws that
**      produce them; a short buffer gets the text cut
**   3. Makefile runner     — TESTS_PASS; fork and nofork runs, exit 0;
**      the nofork run counts the shapes of text it saw and main wants
**      them all */

#include "hegel_c.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* ---- Layer 1: function under test ---- */

/* The text of a zoned datetime; returns its length. */
static int text_zoned (char * s, size_t n, const hegel_zoned_datetime * z)
{
  const hegel_date * d = &z->civil.date;
  const hegel_time * t = &z->civil.time;
  int len;

  /* YYYY-MM-DD; a year outside 0..9999 gets a sign and six digits. */
  if (d->year >= 0 && d->year <= 9999)
    len = snprintf (s, n, "%04d-%02u-%02u", (int) d->year, d->month, d->day);
  else
    len = snprintf (s, n, "%c%06" PRId64 "-%02u-%02u", d->year < 0 ? '-' : '+',
                    d->year < 0 ? -(int64_t) d->year : (int64_t) d->year, d->month, d->day);
  len += snprintf (s + len, n - (size_t) len, "T%02u:%02u:%02u", t->hour, t->minute, t->second);

  /* The fraction: nine digits, trailing zeros dropped, nothing for 0. */
  if (t->nanosecond) {
    char digits[16];
    snprintf (digits, sizeof digits, "%09" PRIu32, t->nanosecond);
    size_t k = strlen (digits);
    while (digits[k - 1] == '0') digits[-- k] = '\0';
    len += snprintf (s + len, n - (size_t) len, ".%s", digits);
  }

  /* The offset: Z where the zone is not known, -00:00 where the offset
  ** is not, else +HH:MM with :SS when the seconds aren't 0. */
  if (strcmp (z->zone, "Etc/Unknown") == 0)
    len += snprintf (s + len, n - (size_t) len, "Z");
  else if (!z->offset.known)
    len += snprintf (s + len, n - (size_t) len, "-00:00");
  else {
    int32_t o = z->offset.seconds;
    uint32_t a = o < 0 ? 0u - (uint32_t) o : (uint32_t) o;
    len += snprintf (s + len, n - (size_t) len, "%c%02u:%02u", o < 0 ? '-' : '+',
                     (unsigned) (a / 3600), (unsigned) (a / 60 % 60));
    if (a % 60) len += snprintf (s + len, n - (size_t) len, ":%02u", (unsigned) (a % 60));
  }

  len += snprintf (s + len, n - (size_t) len, "[%s]", z->zone);
  if (z->kind == HEGEL_TIMEZONE_KIND_GAP)
    len += snprintf (s + len, n - (size_t) len, "[gap]");
  else if (z->kind == HEGEL_TIMEZONE_KIND_FOLD)
    len += snprintf (s + len, n - (size_t) len, "[fold=%d]", z->fold ? 1 : 0);
  return len;
}

/* ---- Layer 2: properties ---- */

#define ASSERT_TEXT(got, n, want)                                                        \
  do {                                                                                   \
    HEGEL_ASSERT_STR_EQ (got, want);                                                     \
    HEGEL_ASSERT_EQ (n, (int) strlen (want), "returned length");                         \
  } while (0)

/* What the nofork run printed (a fork child's counts die with it). */
static long saw_gap, saw_fold[2], saw_z, saw_unknown_offset, saw_seconds_offset,
            saw_expanded_year, saw_fraction, saw_whole_second;

static void prop_zoned_text (hegel_testcase * tc)
{
  static const hegel_datetime first = { { -999999, 1, 1 }, { 0, 0, 0, 0 } };
  static const hegel_datetime last = { { 999999, 12, 31 }, { 23, 59, 59, 999999999 } };
  static const char * const odd[] = { "Etc/Unknown", "Mars/Olympus_Mons", "Africa/Monrovia",
                                      "Europe/Amsterdam" };
  char got[HEGEL_FORMAT_MAX], want[HEGEL_FORMAT_MAX];

  /* Any zone, legacy names too, or one of four that print an unusual
  ** offset: none, an unknown one, and before 1972 (Monrovia) or 1937
  ** (Amsterdam) one with seconds. */
  hegel_timezone_spec any = { .legacy = true, .unknown = true };
  hegel_timezone_spec few = { .names = odd, .n_names = 4, .opaque = true };
  hegel_zoned_spec spec = { .precision = (uint32_t) hegel_draw_int (tc, 0, 5) };
  bool wide = hegel_draw_bool (tc);
  if (wide) {
    spec.civil_min = &first;
    spec.civil_max = &last;
  }
  hegel_zoned_datetime z = hegel_draw_zoned_datetime (tc, hegel_draw_bool (tc) ? &few : &any,
                                                      &spec);
  int n = hegel_format_zoned_datetime (tc, &z, got, sizeof got);
  int len = text_zoned (want, sizeof want, &z);
  HEGEL_ASSERT_LT (len, HEGEL_FORMAT_MAX, "%s does not fit HEGEL_FORMAT_MAX", z.zone);
  ASSERT_TEXT (got, n, want);

  if (z.kind == HEGEL_TIMEZONE_KIND_GAP) saw_gap++;
  if (z.kind == HEGEL_TIMEZONE_KIND_FOLD) saw_fold[z.fold]++;
  if (strcmp (z.zone, "Etc/Unknown") == 0) saw_z++;
  else if (!z.offset.known) saw_unknown_offset++;
  else if (z.offset.seconds % 60) saw_seconds_offset++;
  if (z.civil.date.year < 0 || z.civil.date.year > 9999) saw_expanded_year++;
  if (z.civil.time.nanosecond) saw_fraction++;
  else saw_whole_second++;
}

/* A repeated or skipped wall time in a zone that has many of them. */
static void prop_transition_text (hegel_testcase * tc)
{
  static const hegel_datetime lo = { { 2024, 11, 3 }, { 1, 0, 0, 0 } };
  static const hegel_datetime hi = { { 2024, 11, 3 }, { 1, 59, 59, 999999999 } };
  static const hegel_datetime gap_lo = { { 2024, 3, 10 }, { 2, 0, 0, 0 } };
  static const hegel_datetime gap_hi = { { 2024, 3, 10 }, { 2, 59, 59, 999999999 } };
  char got[HEGEL_FORMAT_MAX], want[HEGEL_FORMAT_MAX];
  bool gap = hegel_draw_bool (tc);
  hegel_zoned_spec spec = { .civil_min = gap ? &gap_lo : &lo, .civil_max = gap ? &gap_hi : &hi };

  hegel_zoned_datetime z = hegel_draw_zoned_datetime_for_zone (tc, (hegel_zone_source){ 0 },
                                                               "America/New_York", &spec);
  int n = hegel_format_zoned_datetime (tc, &z, got, sizeof got);
  text_zoned (want, sizeof want, &z);
  ASSERT_TEXT (got, n, want);
  HEGEL_ASSERT_EQ (z.kind, gap ? HEGEL_TIMEZONE_KIND_GAP : HEGEL_TIMEZONE_KIND_FOLD);
  HEGEL_ASSERT (strstr (got, gap ? "-04:00[America/New_York][gap]"
                                 : z.fold ? "-05:00[America/New_York][fold=1]"
                                          : "-04:00[America/New_York][fold=0]"),
                "\"%s\" does not end as it should", got);
  if (gap) saw_gap++;
  else saw_fold[z.fold]++;
}

/* The examples of the engine's header: written by hand, and as the draw
** pinned to that wall time gives them. */
static void prop_quoted_examples (hegel_testcase * tc)
{
  static const struct {
    const char *   zone;
    hegel_datetime civil;
    hegel_offset   offset;
    uint32_t       kind;
    bool           fold;
    const char *   text;
  } examples[] = {
    { "America/New_York", { { 2024, 3, 10 }, { 1, 30, 0, 0 } }, { -18000, true },
      HEGEL_TIMEZONE_KIND_UNIQUE, false, "2024-03-10T01:30:00-05:00[America/New_York]" },
    { "America/New_York", { { 2024, 3, 10 }, { 2, 30, 0, 0 } }, { -14400, true },
      HEGEL_TIMEZONE_KIND_GAP, false, "2024-03-10T02:30:00-04:00[America/New_York][gap]" },
    { "America/New_York", { { 2024, 11, 3 }, { 1, 30, 0, 0 } }, { -18000, true },
      HEGEL_TIMEZONE_KIND_FOLD, true, "2024-11-03T01:30:00-05:00[America/New_York][fold=1]" },
    { "America/New_York", { { 2024, 11, 3 }, { 1, 30, 0, 0 } }, { -14400, true },
      HEGEL_TIMEZONE_KIND_FOLD, false, "2024-11-03T01:30:00-04:00[America/New_York][fold=0]" },
    { "Etc/Unknown", { { 2000, 1, 1 }, { 0, 0, 0, 0 } }, { 0, false },
      HEGEL_TIMEZONE_KIND_UNIQUE, false, "2000-01-01T00:00:00Z[Etc/Unknown]" },
    { "Mars/Base", { { 2000, 1, 1 }, { 0, 0, 0, 0 } }, { 0, false },
      HEGEL_TIMEZONE_KIND_UNIQUE, false, "2000-01-01T00:00:00-00:00[Mars/Base]" },
    { "Africa/Monrovia", { { 1960, 6, 1 }, { 12, 0, 0, 500000000 } }, { -2670, true },
      HEGEL_TIMEZONE_KIND_UNIQUE, false, "1960-06-01T12:00:00.5-00:44:30[Africa/Monrovia]" },
  };
  char got[HEGEL_FORMAT_MAX], want[HEGEL_FORMAT_MAX];

  for (size_t i = 0; i < sizeof examples / sizeof examples[0]; i++) {
    /* By hand: only the printed fields are set. */
    hegel_zoned_datetime v = { .zone = examples[i].zone, .civil = examples[i].civil,
                               .offset = examples[i].offset, .kind = examples[i].kind,
                               .fold = examples[i].fold };
    int n = hegel_format_zoned_datetime (tc, &v, got, sizeof got);
    ASSERT_TEXT (got, n, examples[i].text);
    text_zoned (want, sizeof want, &v);
    HEGEL_ASSERT_STR_EQ (want, examples[i].text);

    /* Drawn: that zone, bounds that hold that one wall time, and the
    ** instant the example means. */
    const char * zone = examples[i].zone;
    hegel_timezone_spec zones = { .names = &zone, .n_names = 1, .opaque = true };
    hegel_zoned_spec spec = { .civil_min = &examples[i].civil, .civil_max = &examples[i].civil,
                              .ambiguous = examples[i].fold ? HEGEL_AMBIGUOUS_LATER
                                                            : HEGEL_AMBIGUOUS_EARLIER };
    hegel_zoned_datetime z = hegel_draw_zoned_datetime (tc, &zones, &spec);
    n = hegel_format_zoned_datetime (tc, &z, got, sizeof got);
    ASSERT_TEXT (got, n, examples[i].text);
  }

  /* A buffer too short: the text cut to capacity - 1 bytes, NUL-terminated,
  ** the bytes written returned; nothing written to no buffer. */
  hegel_zoned_datetime v = { .zone = "Europe/Paris", .civil = { { 2024, 3, 10 }, { 0 } },
                             .offset = { 3600, true } };
  char small[8];
  memset (small, 'x', sizeof small);
  int n = hegel_format_zoned_datetime (tc, &v, small, 5);
  HEGEL_ASSERT_EQ (n, 4);
  HEGEL_ASSERT_BYTES_EQ (small, "2024\0xxx", 8);
  HEGEL_ASSERT_EQ (hegel_format_zoned_datetime (tc, &v, small, 0), 0);
  HEGEL_ASSERT_BYTES_EQ (small, "2024\0xxx", 8);
}

/* ---- Layer 3: runner (see Makefile TESTS_PASS) ---- */

int main (void)
{
  hegel_run_options o = { .test_cases = 500 }, once = { .test_cases = 1 };
  int failed = 0, missing = 0;

  failed += hegel_run_test_with (prop_zoned_text, &o);
  failed += hegel_run_test_with (prop_transition_text, &o);
  failed += hegel_run_test_with (prop_quoted_examples, &once);
  long forked = saw_fraction + saw_whole_second + saw_gap;
  failed += hegel_run_test_nofork_with (prop_zoned_text, &o);
  failed += hegel_run_test_nofork_with (prop_transition_text, &o);
  failed += hegel_run_test_nofork_with (prop_quoted_examples, &once);

  const struct { const char * what; long seen; } wanted[] = {
    { "[gap]", saw_gap },                    { "[fold=0]", saw_fold[0] },
    { "[fold=1]", saw_fold[1] },             { "Z", saw_z },
    { "-00:00", saw_unknown_offset },        { "an offset with seconds", saw_seconds_offset },
    { "an expanded year", saw_expanded_year }, { "a fraction", saw_fraction },
    { "a whole second", saw_whole_second },
  };
  for (size_t i = 0; i < sizeof wanted / sizeof wanted[0]; i++) {
    printf ("%-24s %ld\n", wanted[i].what, wanted[i].seen);
    if (!wanted[i].seen) missing++;
  }
  printf ("%d of 6 runs failed, %d shapes of text never seen, %ld counted in fork mode\n",
          failed, missing, forked);
  return failed != 0 || missing != 0 || forked != 0;
}
