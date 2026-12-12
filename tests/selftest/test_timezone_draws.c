/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* Time zone draws against the bundled database: a drawn zone name is one
** its spec allows (the names / no_links / legacy / unknown / opaque
** switches), and a drawn zoned datetime is what the zone's own data says
** of its wall-clock time: the offset is the one hegel_timezone_offset_at
** gives at the drawn instant, the wall clock is that instant read with
** the offset, the classification (unique, gap, fold) and both offsets
** are hegel_timezone_resolve's, the imaginary and ambiguous policies are
** obeyed, and the value lies in the spec's bounds at its precision.  The
** three queries are checked against each other on the way.  Run PASSES
** (exit 0).
**
** Three layers:
**   1. Functions under test — the wall-clock arithmetic a C program
**      writes itself: wall_clock () (an instant read with an offset),
**      cmp_civil () / cmp_instant () (orderings), at_precision () (is a
**      time of day a whole number of a unit)
**   2. Hegel tests          — prop_names (one draw per kind of spec),
**      prop_zoned (specs with DRAWN zone lists, bounds, precision and
**      policies, on zones and days where the clocks change),
**      prop_any_zone (the default specs, every zone), prop_for_zone (the
**      zone chosen by the test), prop_queries (info / resolve / offset_at
**      on names and times of the test's choosing)
**   3. Makefile runner      — TESTS_PASS; each property runs in fork mode
**      and in nofork mode, must exit 0; the nofork runs also count what
**      was drawn, and main wants every kind of name (a link, a legacy
**      name, an opaque zone) and every kind of wall time (a gap, both
**      instants of a fold) to have turned up */

#include "hegel_c.h"

#include <stdio.h>
#include <string.h>

/* ---- Layer 1: functions under test ---- */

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

/* What a clock set `offset` seconds east of UT shows at `ts`. */
static hegel_datetime wall_clock (hegel_timestamp ts, int32_t offset)
{
  int64_t local = ts.second + offset;
  int64_t day = local >= 0 ? local / 86400 : -((-local + 86399) / 86400);
  int64_t sod = local - day * 86400;
  hegel_datetime r;
  r.date = civil_from_days (day);
  r.time.hour = (uint8_t) (sod / 3600);
  r.time.minute = (uint8_t) (sod % 3600 / 60);
  r.time.second = (uint8_t) (sod % 60);
  r.time.nanosecond = ts.nanosecond;
  return r;
}

/* The wall-clock time `seconds` after `t` on a clock that never changes. */
static hegel_datetime civil_plus (hegel_datetime t, int64_t seconds)
{
  hegel_timestamp ts = { days_from_civil (t.date.year, t.date.month, t.date.day) * 86400
                         + t.time.hour * 3600 + t.time.minute * 60 + t.time.second + seconds,
                         t.time.nanosecond };
  return wall_clock (ts, 0);
}

static int cmp_i64 (int64_t a, int64_t b)
{
  return (a > b) - (a < b);
}

static int cmp_civil (const hegel_datetime * a, const hegel_datetime * b)
{
  int64_t da = days_from_civil (a->date.year, a->date.month, a->date.day);
  int64_t db = days_from_civil (b->date.year, b->date.month, b->date.day);
  int64_t sa = a->time.hour * 3600 + a->time.minute * 60 + a->time.second;
  int64_t sb = b->time.hour * 3600 + b->time.minute * 60 + b->time.second;
  int c = cmp_i64 (da, db);
  if (!c) c = cmp_i64 (sa, sb);
  if (!c) c = cmp_i64 (a->time.nanosecond, b->time.nanosecond);
  return c;
}

static int cmp_instant (hegel_timestamp a, hegel_timestamp b)
{
  int c = cmp_i64 (a.second, b.second);
  return c ? c : cmp_i64 (a.nanosecond, b.nanosecond);
}

/* Is the time of day a whole number of the precision's unit? */
static bool at_precision (hegel_time t, uint32_t precision)
{
  static const uint32_t ns_unit[] = { 1, 1000, 1000000 };
  switch (precision) {
    case HEGEL_PRECISION_HOURS:   return !t.minute && !t.second && !t.nanosecond;
    case HEGEL_PRECISION_MINUTES: return !t.second && !t.nanosecond;
    case HEGEL_PRECISION_SECONDS: return !t.nanosecond;
    default:                      return t.nanosecond % ns_unit[precision] == 0;
  }
}

/* ---- Layer 2: properties ---- */

/* What the nofork runs saw (a fork child's counts die with it). */
static long saw_link, saw_legacy, saw_opaque, saw_listed;
static long saw_kind[3], saw_later_fold, saw_instant_bounds, saw_avoid;

static const hegel_zone_source bundled_default = { 0 };

static bool is_one_of (const char * name, const char * const * names, size_t n)
{
  for (size_t i = 0; i < n; i++)
    if (strcmp (name, names[i]) == 0) return true;
  return false;
}

/* A zoned datetime against the data of its zone: every field of the
** value follows from the zone name, the wall-clock time and the fold. */
static void check_zoned (hegel_testcase * tc, const hegel_zoned_datetime * z, bool opaque)
{
  char text[HEGEL_FORMAT_MAX];
  hegel_format_zoned_datetime (tc, z, text, sizeof text);

  if (opaque) {
    /* Only the code under test knows the zone: the wall clock is read as
    ** UTC and nothing is known of the offset. */
    hegel_zone_info info = hegel_timezone_info (tc, z->zone);
    hegel_datetime utc = wall_clock (z->timestamp, 0);
    HEGEL_ASSERT (!info.known && !info.primary_name[0], "%s: an opaque zone is known", text);
    HEGEL_ASSERT (!z->offset.known && z->offset.seconds == 0 && !z->fold
                  && z->kind == HEGEL_TIMEZONE_KIND_UNIQUE, "%s: an opaque zone has data", text);
    HEGEL_ASSERT (cmp_civil (&utc, &z->civil) == 0, "%s: not its instant read as UTC", text);
    return;
  }

  hegel_zone_offset at = hegel_timezone_offset_at (tc, z->zone, z->timestamp);
  hegel_zone_resolution r = hegel_timezone_resolve (tc, z->zone, z->civil);

  /* The offset is the one in force at the instant. */
  HEGEL_ASSERT (at.offset.seconds == z->offset.seconds && at.offset.known == z->offset.known,
                "%s: offset_at says %d", text, (int) at.offset.seconds);
  HEGEL_ASSERT (z->offset.known == (strcmp (z->zone, "Etc/Unknown") != 0),
                "%s: offset known = %d", text, z->offset.known);
  HEGEL_ASSERT (at.abbreviation[0] != '\0', "%s: no abbreviation", text);

  /* The classification and the two offsets are resolve's. */
  HEGEL_ASSERT_EQ (r.kind, z->kind, "%s", text);
  HEGEL_ASSERT_EQ (r.offset_before, z->offset_before, "%s", text);
  HEGEL_ASSERT_EQ (r.offset_after, z->offset_after, "%s", text);

  hegel_timestamp earlier = z->timestamp;
  int32_t read_with = z->offset.seconds;
  switch (z->kind) {
    case HEGEL_TIMEZONE_KIND_UNIQUE:
      HEGEL_ASSERT (!z->fold && z->offset_before == z->offset.seconds
                    && z->offset_after == z->offset.seconds, "%s: a unique time with a fold "
                    "or two offsets", text);
      break;
    case HEGEL_TIMEZONE_KIND_GAP:
      /* The clocks jumped forward over it: it is read with the offset
      ** they had before, which lands after the jump. */
      HEGEL_ASSERT (!z->fold && z->offset_after > z->offset_before
                    && z->offset.seconds == z->offset_after, "%s: not a gap's offsets", text);
      read_with = z->offset_before;
      break;
    case HEGEL_TIMEZONE_KIND_FOLD:
      /* The clocks went back over it: the earlier instant has the offset
      ** before, the later one (fold) the offset after. */
      HEGEL_ASSERT (z->offset_after < z->offset_before
                    && z->offset.seconds == (z->fold ? z->offset_after : z->offset_before),
                    "%s: not a fold's offsets", text);
      if (z->fold) earlier.second -= z->offset_before - z->offset_after;
      break;
    default:
      HEGEL_ASSERT (0, "%s: kind %u", text, z->kind);
  }
  hegel_datetime wall = wall_clock (z->timestamp, read_with);
  HEGEL_ASSERT (cmp_civil (&wall, &z->civil) == 0,
                "%s: its instant %lld read with %d is another wall time", text,
                (long long) z->timestamp.second, (int) read_with);
  /* resolve gives a fold's earlier instant, and its offset. */
  HEGEL_ASSERT (cmp_instant (r.timestamp, earlier) == 0, "%s: resolve says instant %lld", text,
                (long long) r.timestamp.second);
  HEGEL_ASSERT_EQ (r.offset.seconds, z->kind == HEGEL_TIMEZONE_KIND_FOLD ? z->offset_before
                                                                         : z->offset.seconds,
                   "%s", text);
}

/* One name per kind of spec. */
static void prop_names (hegel_testcase * tc)
{
  static const char * const listed[] = { "Europe/Paris", "Asia/Calcutta", "EST5EDT",
                                         "Etc/Unknown" };
  static const char * const mixed[] = { "Europe/Paris", "Mars/Olympus_Mons" };

  /* The default: any name of the database but the legacy ones. */
  char * name = hegel_draw_timezone (tc, NULL);
  hegel_zone_info info = hegel_timezone_info (tc, name);
  HEGEL_ASSERT (info.known && !(info.tags & HEGEL_TIMEZONE_TAG_LEGACY)
                && strcmp (name, "Etc/Unknown") != 0, "default spec drew %s", name);
  HEGEL_ASSERT (info.is_link == ((info.tags & HEGEL_TIMEZONE_TAG_LINK) != 0)
                && info.is_link == (strcmp (name, info.primary_name) != 0),
                "%s: link flag, link tag and primary name %s disagree", name, info.primary_name);
  if (info.is_link) saw_link++;

  hegel_timezone_spec no_links = { .no_links = true };
  name = hegel_draw_timezone (tc, &no_links);
  info = hegel_timezone_info (tc, name);
  HEGEL_ASSERT (info.known && !info.is_link && !(info.tags & HEGEL_TIMEZONE_TAG_LEGACY),
                "no_links drew %s", name);

  hegel_timezone_spec legacy = { .legacy = true };
  name = hegel_draw_timezone (tc, &legacy);
  info = hegel_timezone_info (tc, name);
  HEGEL_ASSERT (info.known && strcmp (name, "Etc/Unknown") != 0, "legacy drew %s", name);
  if ((info.tags & HEGEL_TIMEZONE_TAG_LEGACY)) saw_legacy++;

  hegel_timezone_spec unknown = { .unknown = true, .no_links = true };
  name = hegel_draw_timezone (tc, &unknown);
  info = hegel_timezone_info (tc, name);
  HEGEL_ASSERT (info.known && !info.is_link, "unknown drew %s", name);
  /* One name among some five hundred: too rare to count on here
  ** (test_zone_source.c does, in a source of seven names). */
  if (strcmp (name, "Etc/Unknown") == 0)
    HEGEL_ASSERT (info.rank == UINT16_MAX && (info.tags & HEGEL_TIMEZONE_TAG_UNDEFINED),
                  "Etc/Unknown: rank %u tags %#x", info.rank, info.tags);

  /* A list is drawn from as it is: a link, a legacy name and Etc/Unknown
  ** need no flag. */
  hegel_timezone_spec list = { .names = listed, .n_names = 4 };
  name = hegel_draw_timezone (tc, &list);
  HEGEL_ASSERT (is_one_of (name, listed, 4), "list drew %s", name);
  if (strcmp (name, "EST5EDT") == 0) saw_listed++;

  hegel_timezone_spec opaque = { .names = mixed, .n_names = 2, .opaque = true };
  name = hegel_draw_timezone (tc, &opaque);
  HEGEL_ASSERT (is_one_of (name, mixed, 2), "opaque list drew %s", name);
  if (strcmp (name, mixed[1]) == 0) saw_opaque++;

  HEGEL_ASSERT (hegel_validate_timezone (tc, NULL, NULL, 0)
                && hegel_validate_timezone (tc, &opaque, NULL, 0), "a good spec refused");
}

/* Wall-clock times at which a gap or a fold starts.  A zoned draw leans
** toward the start of its bounds, so bounds that start here hold the
** gap or the fold in most draws, and bounds that start an hour earlier
** in few. */
static const struct {
  const char *   zone;
  hegel_datetime start;
  uint32_t       kind;
} changes[] = {
  { "America/New_York",    { { 2024,  3, 10 }, { 2,  0, 0, 0 } }, HEGEL_TIMEZONE_KIND_GAP },
  { "America/New_York",    { { 2024, 11,  3 }, { 1,  0, 0, 0 } }, HEGEL_TIMEZONE_KIND_FOLD },
  { "Europe/Paris",        { { 2021,  3, 28 }, { 2,  0, 0, 0 } }, HEGEL_TIMEZONE_KIND_GAP },
  { "Europe/Paris",        { { 2021, 10, 31 }, { 2,  0, 0, 0 } }, HEGEL_TIMEZONE_KIND_FOLD },
  /* half an hour */
  { "Australia/Lord_Howe", { { 2022,  4,  3 }, { 1, 30, 0, 0 } }, HEGEL_TIMEZONE_KIND_FOLD },
  { "Australia/Lord_Howe", { { 2022, 10,  2 }, { 2,  0, 0, 0 } }, HEGEL_TIMEZONE_KIND_GAP },
  /* a whole day skipped */
  { "Pacific/Apia",        { { 2011, 12, 30 }, { 0,  0, 0, 0 } }, HEGEL_TIMEZONE_KIND_GAP },
  /* at midnight, and back over it */
  { "America/Sao_Paulo",   { { 2018, 11,  4 }, { 0,  0, 0, 0 } }, HEGEL_TIMEZONE_KIND_GAP },
  { "America/Sao_Paulo",   { { 2019,  2, 16 }, { 23, 0, 0, 0 } }, HEGEL_TIMEZONE_KIND_FOLD },
  /* +05:30 to +05:45 */
  { "Asia/Kathmandu",      { { 1986,  1,  1 }, { 0,  0, 0, 0 } }, HEGEL_TIMEZONE_KIND_GAP },
};
#define N_CHANGES ((int) (sizeof changes / sizeof changes[0]))

static void prop_zoned (hegel_testcase * tc)
{
  int which = hegel_draw_int (tc, 0, N_CHANGES - 1);
  const char * zone = changes[which].zone;
  hegel_timezone_spec zones = { .names = &zone, .n_names = 1 };
  hegel_zone_resolution change = hegel_timezone_resolve (tc, zone, changes[which].start);
  HEGEL_ASSERT_EQ (change.kind, changes[which].kind, "%s: the table is wrong", zone);

  /* From the change or an hour before it, for an hour to two days, on
  ** the wall clock or as instants. */
  bool at_change = hegel_draw_bool (tc);
  hegel_datetime lo = civil_plus (changes[which].start, at_change ? 0 : -3600);
  int64_t length = hegel_draw_int (tc, 1, 48) * 3600;
  hegel_datetime hi = civil_plus (lo, length);
  hegel_timestamp ilo = hegel_timezone_resolve (tc, zone, lo).timestamp;
  hegel_timestamp ihi = { ilo.second + length, 0 };

  hegel_zoned_spec spec = { 0 };
  bool by_instant = hegel_draw_bool (tc);
  if (by_instant) {
    spec.instant_min = &ilo;
    spec.instant_max = &ihi;
  } else {
    spec.civil_min = &lo;
    spec.civil_max = &hi;
  }
  /* Whole hours leave too few wall times in a gap to count on one. */
  spec.precision = (uint32_t) hegel_draw_int (tc, HEGEL_PRECISION_NANOSECONDS,
                                              HEGEL_PRECISION_MINUTES);
  spec.ambiguous = (uint32_t) hegel_draw_int (tc, HEGEL_AMBIGUOUS_BOTH, HEGEL_AMBIGUOUS_LATER);
  /* Wall-clock bounds that lie inside the gap (Apia's skipped day is
  ** longer than most of them) hold nothing but skipped times: avoiding
  ** those would leave no value, which the draw refuses. */
  bool all_skipped = !by_instant && at_change && change.kind == HEGEL_TIMEZONE_KIND_GAP
                     && length < change.offset_after - change.offset_before;
  if (!all_skipped)
    spec.imaginary = (uint32_t) hegel_draw_int (tc, HEGEL_IMAGINARY_ALLOW,
                                                HEGEL_IMAGINARY_AVOID);

  char why[256];
  HEGEL_ASSERT (hegel_validate_zoned_datetime (tc, &zones, &spec, why, sizeof why),
                "a good spec refused: %s", why);
  hegel_zoned_datetime z = hegel_draw_zoned_datetime (tc, &zones, &spec);
  char text[HEGEL_FORMAT_MAX];
  hegel_format_zoned_datetime (tc, &z, text, sizeof text);

  HEGEL_ASSERT_STR_EQ (z.zone, zone);
  check_zoned (tc, &z, false);

  /* Bounds and precision. */
  if (by_instant)
    HEGEL_ASSERT (cmp_instant (z.timestamp, ilo) >= 0 && cmp_instant (z.timestamp, ihi) <= 0,
                  "%s: instant %lld outside %lld..%lld", text, (long long) z.timestamp.second,
                  (long long) ilo.second, (long long) ihi.second);
  else
    HEGEL_ASSERT (cmp_civil (&z.civil, &lo) >= 0 && cmp_civil (&z.civil, &hi) <= 0,
                  "%s: outside the wall-clock bounds", text);
  HEGEL_ASSERT (at_precision (z.civil.time, spec.precision), "%s: not at precision %u", text,
                spec.precision);

  /* Policies. */
  if (spec.imaginary == HEGEL_IMAGINARY_AVOID)
    HEGEL_ASSERT (z.kind != HEGEL_TIMEZONE_KIND_GAP, "%s: a gap drawn under AVOID", text);
  if (z.kind == HEGEL_TIMEZONE_KIND_FOLD && spec.ambiguous != HEGEL_AMBIGUOUS_BOTH)
    HEGEL_ASSERT (z.fold == (spec.ambiguous == HEGEL_AMBIGUOUS_LATER),
                  "%s: fold %d under ambiguous policy %u", text, z.fold, spec.ambiguous);

  saw_kind[z.kind]++;
  if (z.fold) saw_later_fold++;
  if (by_instant) saw_instant_bounds++;
  if (spec.imaginary == HEGEL_IMAGINARY_AVOID) saw_avoid++;
}

/* The default specs: every zone, any wall time from year 1 to 9999. */
static void prop_any_zone (hegel_testcase * tc)
{
  static const hegel_datetime first = { { 1, 1, 1 }, { 0, 0, 0, 0 } };
  static const hegel_datetime last = { { 9999, 12, 31 }, { 23, 59, 59, 999999999 } };
  hegel_zoned_datetime z = hegel_draw_zoned_datetime (tc, NULL, NULL);
  hegel_zone_info info = hegel_timezone_info (tc, z.zone);
  HEGEL_ASSERT (info.known && !(info.tags & HEGEL_TIMEZONE_TAG_LEGACY), "drew %s", z.zone);
  HEGEL_ASSERT (cmp_civil (&z.civil, &first) >= 0 && cmp_civil (&z.civil, &last) <= 0,
                "year %d outside the default bounds", (int) z.civil.date.year);
  check_zoned (tc, &z, false);

  /* An opaque zone and Etc/Unknown: an instant and no offset. */
  static const char * const names[] = { "Etc/Unknown", "Mars/Olympus_Mons" };
  hegel_timezone_spec zones = { .names = names, .n_names = 2, .opaque = true };
  hegel_zoned_spec seconds = { .precision = HEGEL_PRECISION_SECONDS };
  z = hegel_draw_zoned_datetime (tc, &zones, &seconds);
  HEGEL_ASSERT (is_one_of (z.zone, names, 2) && z.civil.time.nanosecond == 0, "drew %s", z.zone);
  check_zoned (tc, &z, strcmp (z.zone, names[1]) == 0);
}

/* The zone is the test's: drawn by a draw of its own, here an index. */
static void prop_for_zone (hegel_testcase * tc)
{
  static const hegel_datetime y2k = { { 2000, 1, 1 }, { 0, 0, 0, 0 } };
  static const hegel_datetime y2040 = { { 2040, 1, 1 }, { 0, 0, 0, 0 } };
  size_t n = hegel_zone_source_name_count (tc, bundled_default);
  HEGEL_ASSERT_EQ (n, hegel_zone_source_name_count (tc, hegel_zone_source_bundled ()));
  HEGEL_ASSERT_GT (n, 400);
  size_t i = hegel_draw_usize (tc, 0, n - 1);
  char * zone = hegel_zone_source_name (tc, bundled_default, i);
  if (i + 1 < n)    /* ascending byte order */
    HEGEL_ASSERT (strcmp (zone, hegel_zone_source_name (tc, bundled_default, i + 1)) < 0,
                  "names %zu and %zu out of order", i, i + 1);

  hegel_zoned_spec spec = { .civil_min = &y2k, .civil_max = &y2040,
                            .precision = HEGEL_PRECISION_MILLISECONDS };
  hegel_zoned_datetime z = hegel_draw_zoned_datetime_for_zone (tc, bundled_default, zone, &spec);
  HEGEL_ASSERT_STR_EQ (z.zone, zone);
  HEGEL_ASSERT (cmp_civil (&z.civil, &y2k) >= 0 && cmp_civil (&z.civil, &y2040) <= 0
                && at_precision (z.civil.time, spec.precision), "%s: outside the spec", zone);
  check_zoned (tc, &z, false);
}

/* The queries on their own: names and times chosen here, not drawn by
** the engine. */
static void prop_queries (hegel_testcase * tc)
{
  char version[32], bundled_version[32];
  int len = hegel_tzdb_version (tc, version, sizeof version);
  HEGEL_ASSERT (len >= 5 && version[0] == '2' && version[1] == '0', "tzdb version \"%s\"",
                version);
  hegel_zone_source_version (tc, hegel_zone_source_bundled (), bundled_version,
                             sizeof bundled_version);
  HEGEL_ASSERT_STR_EQ (version, bundled_version);

  /* A link shares its target's data; a made-up name is unknown, not an
  ** error. */
  hegel_zone_info link = hegel_timezone_info (tc, "Asia/Calcutta");
  hegel_zone_info target = hegel_timezone_info_in (tc, hegel_zone_source_bundled (),
                                                   "Asia/Kolkata");
  HEGEL_ASSERT (link.known && link.is_link && target.known && !target.is_link, "link flags");
  HEGEL_ASSERT_STR_EQ (link.primary_name, "Asia/Kolkata");
  HEGEL_ASSERT_STR_EQ (target.primary_name, "Asia/Kolkata");
  HEGEL_ASSERT_NE (link.rank, target.rank);
  HEGEL_ASSERT_EQ (hegel_timezone_info (tc, "UTC").rank, 0);
  hegel_zone_info nowhere = hegel_timezone_info (tc, "Atlantis/Poseidonis");
  HEGEL_ASSERT (!nowhere.known && !nowhere.is_link && !nowhere.rank && !nowhere.tags
                && !nowhere.primary_name[0], "an unknown name has fields set");

  /* At any instant the link and its target have the same offset, and the
  ** wall clock it gives resolves back to that instant (or, in a fold, to
  ** the earlier of the two that show it). */
  hegel_timestamp at = hegel_draw_timestamp (tc, NULL, NULL);
  hegel_zone_offset a = hegel_timezone_offset_at (tc, "Asia/Calcutta", at);
  hegel_zone_offset b = hegel_timezone_offset_at (tc, "Asia/Kolkata", at);
  HEGEL_ASSERT_EQ (a.offset.seconds, b.offset.seconds);
  HEGEL_ASSERT_STR_EQ (a.abbreviation, b.abbreviation);

  int which = hegel_draw_int (tc, 0, N_CHANGES - 1);
  hegel_zone_offset o = hegel_timezone_offset_at (tc, changes[which].zone, at);
  hegel_datetime wall = wall_clock (at, o.offset.seconds);
  hegel_zone_resolution r = hegel_timezone_resolve (tc, changes[which].zone, wall);
  HEGEL_ASSERT (r.kind != HEGEL_TIMEZONE_KIND_GAP, "%s: a clock showed a skipped time",
                changes[which].zone);
  if (r.kind == HEGEL_TIMEZONE_KIND_UNIQUE || o.offset.seconds == r.offset_before)
    HEGEL_ASSERT (cmp_instant (r.timestamp, at) == 0 && r.offset.seconds == o.offset.seconds,
                  "%s: %lld does not resolve back", changes[which].zone, (long long) at.second);
  else
    HEGEL_ASSERT (r.timestamp.second + r.offset_before - r.offset_after == at.second
                  && o.offset.seconds == r.offset_after,
                  "%s: %lld is not the later instant of its fold", changes[which].zone,
                  (long long) at.second);

  /* The first change of the table, by hand: 2024-03-10 in New York. */
  static const hegel_datetime skipped = { { 2024, 3, 10 }, { 2, 30, 0, 0 } };
  static const hegel_datetime repeated = { { 2024, 11, 3 }, { 1, 30, 0, 0 } };
  r = hegel_timezone_resolve (tc, "America/New_York", skipped);
  HEGEL_ASSERT (r.kind == HEGEL_TIMEZONE_KIND_GAP && r.offset_before == -18000
                && r.offset_after == -14400 && r.offset.seconds == -14400 && r.offset.known
                && r.timestamp.second == 1710055800, "02:30 on 2024-03-10 in New York");
  r = hegel_timezone_resolve (tc, "America/New_York", repeated);
  HEGEL_ASSERT (r.kind == HEGEL_TIMEZONE_KIND_FOLD && r.offset_before == -14400
                && r.offset_after == -18000 && r.offset.seconds == -14400
                && r.timestamp.second == 1730611800, "01:30 on 2024-11-03 in New York");
  o = hegel_timezone_offset_at (tc, "America/New_York", r.timestamp);
  HEGEL_ASSERT (o.offset.seconds == -14400 && o.is_dst, "EDT before the fold");
  HEGEL_ASSERT_STR_EQ (o.abbreviation, "EDT");
  r = hegel_timezone_resolve (tc, "Etc/Unknown", repeated);
  HEGEL_ASSERT (r.kind == HEGEL_TIMEZONE_KIND_UNIQUE && !r.offset.known
                && r.timestamp.second == 1730597400, "Etc/Unknown reads a wall time as UTC");
}

/* ---- Layer 3: runner (see Makefile TESTS_PASS) ---- */

int main (void)
{
  static void (* const props[]) (hegel_testcase *) = {
    prop_names, prop_zoned, prop_any_zone, prop_for_zone, prop_queries
  };
  hegel_run_options o = { .test_cases = 300 };
  int n = (int) (sizeof props / sizeof props[0]), failed = 0, missing = 0;

  /* Fork mode first: its counts are the children's, and stay 0 here. */
  for (int i = 0; i < n; i++) failed += hegel_run_test_with (props[i], &o);
  long forked = saw_link + saw_kind[0] + saw_kind[1] + saw_kind[2];
  for (int i = 0; i < n; i++) failed += hegel_run_test_nofork_with (props[i], &o);

  const struct { const char * what; long seen; } wanted[] = {
    { "a link name", saw_link },              { "a legacy name", saw_legacy },
    { "a listed legacy name", saw_listed },
    { "an opaque zone", saw_opaque },         { "a unique wall time", saw_kind[0] },
    { "a skipped wall time", saw_kind[1] },   { "a repeated wall time", saw_kind[2] },
    { "the later instant of a fold", saw_later_fold },
    { "instant bounds", saw_instant_bounds }, { "the AVOID policy", saw_avoid },
  };
  for (size_t i = 0; i < sizeof wanted / sizeof wanted[0]; i++) {
    printf ("%-28s %ld\n", wanted[i].what, wanted[i].seen);
    if (!wanted[i].seen) missing++;
  }
  printf ("%d of %d runs failed, %d kinds of draw never seen, %ld counted in fork mode\n",
          failed, 2 * n, missing, forked);
  return failed != 0 || missing != 0 || forked != 0;
}
