/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* Custom zone sources: zone data the test gives the engine instead of
** the bundled database, in every form there is (fields, a yearly rule, a
** TZif file, an offset oracle probed through callbacks, a link, a loader
** that supplies data on demand), built in main () and used by draws and
** queries inside test cases, by handle and as the process's default.
** The engine must answer from that data: at any instant, the offset it
** reports in a custom zone is the one the test's own model of that zone
** gives.  Run PASSES (exit 0).
**
** Three layers:
**   1. Functions under test — what a C program has when it brings its
**      own zone data: tzif_write () (a TZif version 2 file, RFC 9636,
**      from types, transitions and a footer), eu_rule_is_dst () (the
**      yearly rule "last Sunday of March to last Sunday of October, at
**      01:00 UT"), clock_type_at () / clock_next_change () (a clock
**      library that answers lookups from a private table, the kind of
**      thing an oracle wraps), table_type_at () (a transition table
**      lookup)
**   2. Hegel tests          — prop_names (what the source lists and
**      draws), prop_data (offset_at / resolve in each custom zone against
**      the model, at drawn instants and around every transition),
**      prop_zoned (zoned datetimes drawn in the custom zones), prop_lazy
**      (a source whose loader supplies zones, a link and a TZif file on
**      demand, fails for one name and misbehaves for another),
**      prop_default / prop_restored (the source as the process's default,
**      then the bundled database again)
**   3. Makefile runner      — TESTS_PASS; every property in fork mode and
**      in nofork mode, exit 0.  main also checks what only the process
**      that owns the engine can see: every building call's result, that
**      the oracle and loader callbacks ran there (in fork mode too, where
**      the test bodies run in children), each lazy name loaded once, and
**      the loader released when its source is freed */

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

static int64_t floor_div (int64_t a, int64_t b)
{
  return a / b - (a % b < 0);
}

/* Midnight UT of a date, in Unix seconds. */
static int64_t utc (int y, int m, int d)
{
  return days_from_civil (y, m, d) * 86400;
}

/* What a clock set `offset` seconds east of UT shows at `ts`. */
static hegel_datetime wall_clock (hegel_timestamp ts, int32_t offset)
{
  int64_t local = ts.second + offset, day = floor_div (local, 86400);
  int64_t sod = local - day * 86400;
  hegel_datetime r;
  r.date = civil_from_days (day);
  r.time.hour = (uint8_t) (sod / 3600);
  r.time.minute = (uint8_t) (sod % 3600 / 60);
  r.time.second = (uint8_t) (sod % 60);
  r.time.nanosecond = ts.nanosecond;
  return r;
}

/* The last Sunday of a 31-day month, as a day number (1970-01-01, a
** Thursday, is day 0). */
static int64_t last_sunday (int year, int month)
{
  int64_t last = days_from_civil (year, month, 31);
  return last - ((last + 4) % 7 + 7) % 7;
}

/* The European rule: daylight time from the last Sunday of March to the
** last Sunday of October, both changes at 01:00 UT. */
static bool eu_rule_is_dst (int64_t instant)
{
  int year = civil_from_days (floor_div (instant, 86400)).year;
  return instant >= last_sunday (year, 3) * 86400 + 3600
      && instant < last_sunday (year, 10) * 86400 + 3600;
}

/* A transition table: `type` is in force from `instant` on. */
typedef struct {
  int64_t         instant;
  hegel_zone_type type;
} change;

static const hegel_zone_type * table_type_at (const hegel_zone_type * initial,
                                              const change * table, int n, int64_t instant)
{
  const hegel_zone_type * t = initial;
  for (int i = 0; i < n && table[i].instant <= instant; i++) t = &table[i].type;
  return t;
}

/* A clock library with a private table: it answers "what is in force at
** this instant" and "when does it next change", nothing else. */
static const hegel_zone_type clock_first = { 9000, false, "ANC" };     /* +02:30 */
static change clock_table[7];
#define CLOCK_CHANGES ((int) (sizeof clock_table / sizeof clock_table[0]))

static void clock_init (void)
{
  const hegel_zone_type old = { 10800, false, "OLD" }, new = { 12600, false, "NEW" };
  const hegel_zone_type ndt = { 16200, true, "NDT" }, fut = { 0, false, "FUT" };
  clock_table[0] = (change){ utc (1990, 5, 1), old };
  clock_table[1] = (change){ utc (2005, 7, 1), new };          /* the base offset moves */
  clock_table[2] = (change){ utc (2006, 4, 1) + 7200, ndt };   /* two summers           */
  clock_table[3] = (change){ utc (2006, 10, 1) + 7200, new };
  clock_table[4] = (change){ utc (2007, 4, 1) + 7200, ndt };
  clock_table[5] = (change){ utc (2007, 10, 1) + 7200, new };
  clock_table[6] = (change){ utc (2015, 1, 1), fut };
}

static const hegel_zone_type * clock_type_at (int64_t instant)
{
  return table_type_at (&clock_first, clock_table, CLOCK_CHANGES, instant);
}

static bool clock_next_change (int64_t after, int64_t * instant)
{
  for (int i = 0; i < CLOCK_CHANGES; i++)
    if (clock_table[i].instant > after) {
      *instant = clock_table[i].instant;
      return true;
    }
  return false;
}

/* A TZif file, version 2 (RFC 9636): a version 1 block nobody reads any
** more, then the 64-bit block (transition instants, the type each one
** starts, the types, their abbreviations) and the footer, a POSIX TZ
** string that rules after the last transition.  types[0] is in force
** before the first transition.  Returns the file's length, 0 if it does
** not fit. */
static uint8_t * put_be (uint8_t * p, uint64_t v, int bytes)
{
  for (int i = bytes - 1; i >= 0; i--) *p++ = (uint8_t) (v >> (8 * i));
  return p;
}

static uint8_t * tzif_header (uint8_t * p, uint32_t timecnt, uint32_t typecnt, uint32_t charcnt)
{
  memcpy (p, "TZif2", 5);
  memset (p + 5, 0, 15);
  p = put_be (p + 20, 0, 4);          /* isutcnt  */
  p = put_be (p, 0, 4);               /* isstdcnt */
  p = put_be (p, 0, 4);               /* leapcnt  */
  p = put_be (p, timecnt, 4);
  p = put_be (p, typecnt, 4);
  return put_be (p, charcnt, 4);
}

static size_t tzif_write (uint8_t * out, size_t cap, const hegel_zone_type * types, int n_types,
                          const int64_t * instants, const uint8_t * starts, int n_transitions,
                          const char * footer)
{
  uint32_t charcnt = 0;
  for (int i = 0; i < n_types; i++) charcnt += (uint32_t) strlen (types[i].abbreviation) + 1;
  size_t need = 44 + 6 + 4 + 44 + (size_t) n_transitions * 9 + (size_t) n_types * 6 + charcnt
                + strlen (footer) + 2;
  if (need > cap) return 0;

  uint8_t * p = tzif_header (out, 0, 1, 4);     /* version 1: one type, UT */
  p = put_be (p, 0, 6);
  memcpy (p, "UTC", 4);
  p = tzif_header (p + 4, (uint32_t) n_transitions, (uint32_t) n_types, charcnt);
  for (int i = 0; i < n_transitions; i++) p = put_be (p, (uint64_t) instants[i], 8);
  for (int i = 0; i < n_transitions; i++) *p++ = starts[i];
  uint32_t at = 0;
  for (int i = 0; i < n_types; i++) {
    p = put_be (p, (uint32_t) types[i].utoff, 4);
    *p++ = types[i].is_dst;
    *p++ = (uint8_t) at;
    at += (uint32_t) strlen (types[i].abbreviation) + 1;
  }
  for (int i = 0; i < n_types; i++) {
    size_t len = strlen (types[i].abbreviation) + 1;
    memcpy (p, types[i].abbreviation, len);
    p += len;
  }
  *p++ = '\n';
  memcpy (p, footer, strlen (footer));
  p += strlen (footer);
  *p++ = '\n';
  return (size_t) (p - out);
}

/* ---- The zones of the test, and the model of each ---- */

enum { Z_ALIAS, Z_FIXED, Z_JUMP, Z_ORACLE, Z_RULE, Z_SAMPLED, Z_TZIF, Z_COUNT };
static const char * const zone_names[Z_COUNT] = {     /* in byte order, as a source lists them */
  "Test/Alias", "Test/Fixed", "Test/Jump", "Test/Oracle", "Test/Rule", "Test/Sampled",
  "Test/Tzif"
};

/* Test/Fixed: one type for ever. */
static const hegel_zone_type fixed_type = { 20700, false, "FXT" };     /* +05:45 */

/* Test/Jump (and its link Test/Alias): one summer, 2020. */
static const hegel_zone_type jump_std = { 3600, false, "JST" }, jump_dst = { 7200, true, "JDT" };
#define JUMP_FORWARD 1583024400       /* 2020-03-01T01:00:00Z: 02:00 becomes 03:00 */
#define JUMP_BACK    1604192400       /* 2020-11-01T01:00:00Z: 03:00 becomes 02:00 */
static const change jump_table[2] = { { JUMP_FORWARD, { 7200, true, "JDT" } },
                                      { JUMP_BACK, { 3600, false, "JST" } } };

/* Test/Rule: mean time until 1980, then the European rule for ever. */
static const hegel_zone_type rule_first = { 0, false, "RMT" };
static const hegel_zone_type rule_std = { 3600, false, "RST" }, rule_dst = { 7200, true, "RDT" };
static int64_t rule_from;             /* 1980-01-01T00:00:00Z */

/* Test/Tzif: local mean time until 1900, standard time until 1980, the
** summer of 1980 as explicit transitions, then the footer's rule (the
** European one again). */
static const hegel_zone_type tzif_types[3] = { { 1234, false, "LMT" }, { 3600, false, "TST" },
                                               { 7200, true, "TDT" } };
static int64_t tzif_instants[3];
static const uint8_t tzif_starts[3] = { 1, 2, 1 };
static const char tzif_footer[] = "TST-1TDT,M3.5.0,M10.5.0/3";
static uint8_t tzif_file[256];
static size_t tzif_len;

/* Test/Oracle and Test/Sampled: the clock library, probed over the years
** 2000 to 2010.  What it does before and after is not seen: the type at
** the start of 2000 holds before, the last one after. */
#define PROBE_FIRST_YEAR 2000
#define PROBE_LAST_YEAR  2010

static const hegel_zone_type * model (int zone, int64_t instant)
{
  switch (zone) {
    case Z_FIXED: return &fixed_type;
    case Z_ALIAS:
    case Z_JUMP:  return table_type_at (&jump_std, jump_table, 2, instant);
    case Z_RULE:
      if (instant < rule_from) return &rule_first;
      return eu_rule_is_dst (instant) ? &rule_dst : &rule_std;
    case Z_TZIF:
      if (instant < tzif_instants[0]) return &tzif_types[0];
      if (instant < tzif_instants[1]) return &tzif_types[1];
      return &tzif_types[eu_rule_is_dst (instant) ? 2 : 1];
    default: {
      int64_t first = utc (PROBE_FIRST_YEAR, 1, 1), last = utc (PROBE_LAST_YEAR + 1, 1, 1) - 1;
      return clock_type_at (instant < first ? first : instant > last ? last : instant);
    }
  }
}

/* Every instant at which some zone of the test changes. */
static int64_t all_changes[16];
static int n_all_changes;

/* ---- The sources, built in main () ---- */

static hegel_zone_source custom, lazy;

/* Counted in the process that owns the engine. */
static long oracle_offset_calls, oracle_next_calls, loader_releases;
static long loads_a, loads_b, loads_tzif, loads_bad, loads_meddle, loads_other;

static int oracle_offset (int64_t instant, hegel_zone_type * out, void * ctx)
{
  (void) ctx;
  oracle_offset_calls++;
  *out = *clock_type_at (instant);
  return 0;
}

static int oracle_next (int64_t after, bool * found, int64_t * instant, void * ctx)
{
  (void) ctx;
  oracle_next_calls++;
  *found = clock_next_change (after, instant);
  return 0;
}

/* An oracle whose library fails: the building call must fail with it. */
static int oracle_broken (int64_t instant, hegel_zone_type * out, void * ctx)
{
  (void) instant;
  (void) out;
  (void) ctx;
  hegel_zone_callback_error ("the clock library is not initialised");
  return 3;
}

static const hegel_zone_type lazy_type = { -3600, false, "LAT" };

static int loader (hegel_zone_source source, const char * name, void * ctx)
{
  long * marker = ctx;
  if (*marker != 0x10ad) return 9;                       /* not the ctx given */
  if (strcmp (name, "Lazy/A") == 0) {
    hegel_zone_data d = { .initial = lazy_type };
    loads_a++;
    return hegel_zone_source_add_zone (source, name, &d);
  }
  if (strcmp (name, "Lazy/B") == 0) {
    loads_b++;
    return hegel_zone_source_add_link (source, name, "Lazy/A");
  }
  if (strcmp (name, "Lazy/Tzif") == 0) {
    loads_tzif++;
    return hegel_zone_source_add_tzif (source, name, tzif_file, tzif_len);
  }
  if (strcmp (name, "Lazy/Bad") == 0) {
    loads_bad++;
    hegel_zone_callback_error ("no data for Lazy/Bad today");
    return 7;
  }
  if (strcmp (name, "Lazy/Meddle") == 0) {               /* not its source: refused */
    loads_meddle++;
    return hegel_zone_source_add_link (custom, "Test/Extra", "Test/Fixed");
  }
  loads_other++;
  return 0;                                              /* a name it does not know */
}

static void loader_release (void * ctx)
{
  long * marker = ctx;
  if (*marker == 0x10ad) loader_releases++;
}

/* Build both sources; returns how many building calls failed. */
static int build_sources (void)
{
  static long marker = 0x10ad;
  int failed = 0;

  clock_init ();
  rule_from = utc (1980, 1, 1);
  tzif_instants[0] = utc (1900, 1, 1);
  tzif_instants[1] = last_sunday (1980, 3) * 86400 + 3600;
  tzif_instants[2] = last_sunday (1980, 10) * 86400 + 3600;
  tzif_len = tzif_write (tzif_file, sizeof tzif_file, tzif_types, 3, tzif_instants, tzif_starts,
                         3, tzif_footer);
  failed += tzif_len == 0;

  all_changes[n_all_changes++] = JUMP_FORWARD;
  all_changes[n_all_changes++] = JUMP_BACK;
  all_changes[n_all_changes++] = rule_from;
  for (int i = 0; i < 3; i++) all_changes[n_all_changes++] = tzif_instants[i];
  for (int i = 1; i < CLOCK_CHANGES - 1; i++) all_changes[n_all_changes++] = clock_table[i].instant;
  all_changes[n_all_changes++] = last_sunday (2031, 3) * 86400 + 3600;    /* the rules, later */
  all_changes[n_all_changes++] = last_sunday (2031, 10) * 86400 + 3600;

  custom = hegel_zone_source_new ();
  lazy = hegel_zone_source_new ();
  failed += custom.id != 1 || lazy.id != 2;

  hegel_zone_data fixed = { .initial = fixed_type };
  hegel_zone_transition jumps[2] = { { JUMP_FORWARD, jump_dst }, { JUMP_BACK, jump_std } };
  hegel_zone_data jump = { .initial = jump_std, .transitions = jumps, .n_transitions = 2 };
  hegel_zone_transition rule_start = { rule_from, rule_std };
  hegel_zone_data rule = {
    .initial = rule_first, .transitions = &rule_start, .n_transitions = 1,
    .after = HEGEL_ZONE_AFTER_RULE, .standard = rule_std, .has_dst = true, .dst = rule_dst,
    /* local times, each in the offset in force before the change */
    .dst_start = { HEGEL_ZONE_RULE_DAY_MONTH_WEEK_DAY, 0, 3, 5, 0, 2 * 3600 },
    .dst_end = { HEGEL_ZONE_RULE_DAY_MONTH_WEEK_DAY, 0, 10, 5, 0, 3 * 3600 },
  };
  hegel_zone_oracle asked = { .offset_at = oracle_offset, .next_transition = oracle_next,
                              .first_year = PROBE_FIRST_YEAR, .last_year = PROBE_LAST_YEAR,
                              .after = HEGEL_ZONE_AFTER_HOLD };
  hegel_zone_oracle sampled = asked;
  sampled.next_transition = NULL;

  failed += hegel_zone_source_add_zone (custom, "Test/Fixed", &fixed);
  failed += hegel_zone_source_add_zone (custom, "Test/Jump", &jump);
  failed += hegel_zone_source_add_zone (custom, "Test/Rule", &rule);
  failed += hegel_zone_source_add_tzif (custom, "Test/Tzif", tzif_file, tzif_len);
  failed += hegel_zone_source_add_oracle (custom, "Test/Oracle", &asked);
  failed += hegel_zone_source_add_oracle (custom, "Test/Sampled", &sampled);
  failed += hegel_zone_source_add_link (custom, "Test/Alias", "Test/Jump");
  failed += hegel_zone_source_set_version (custom, "test-1");

  static const char * const declared[] = { "Lazy/A", "Lazy/B" };
  failed += hegel_zone_source_declare (lazy, declared, 2);
  failed += hegel_zone_source_set_loader (lazy, loader, &marker, loader_release);
  return failed;
}

/* Building calls that must be refused (each prints its reason on
** stderr); returns how many were accepted. */
static int refused_calls (void)
{
  hegel_zone_data fixed = { .initial = fixed_type };
  hegel_zone_transition backwards[2] = { { JUMP_BACK, jump_std }, { JUMP_FORWARD, jump_dst } };
  hegel_zone_data unordered = { .initial = jump_std, .transitions = backwards,
                                .n_transitions = 2 };
  hegel_zone_oracle broken = { .offset_at = oracle_broken, .first_year = 2000,
                               .last_year = 2001 };
  hegel_zone_source nobody = { 99 };
  int accepted = 0;

  accepted += !hegel_zone_source_add_zone (custom, "Etc/Unknown", &fixed);   /* not a name   */
  accepted += !hegel_zone_source_add_zone (custom, "", &fixed);
  accepted += !hegel_zone_source_add_zone (custom, "Test/Unordered", &unordered);
  accepted += !hegel_zone_source_add_zone (custom, "Test/Null", NULL);
  accepted += !hegel_zone_source_add_tzif (custom, "Test/Garbage", tzif_file, 40);
  accepted += !hegel_zone_source_add_oracle (custom, "Test/Broken", &broken);
  accepted += !hegel_zone_source_add_link (custom, "Test/Self", "Test/Self");
  accepted += !hegel_zone_source_add_zone (nobody, "Test/Fixed", &fixed);    /* no source    */
  accepted += !hegel_zone_source_add_zone ((hegel_zone_source){ 0 }, "Test/Fixed", &fixed);
  accepted += !hegel_zone_source_add_zone (hegel_zone_source_bundled (), "Test/Fixed", &fixed);
  accepted += !hegel_zone_source_set_version (hegel_zone_source_bundled (), "mine");
  accepted += !hegel_zone_source_free (nobody);
  accepted += !hegel_set_default_zone_source (nobody);
  return accepted;
}

/* ---- Layer 2: properties ---- */

/* What the nofork runs saw (a fork child's counts die with it). */
static long saw_unknown, saw_gap, saw_fold[2], saw_near_change, saw_zone[Z_COUNT];

static int zone_index (const char * name)
{
  for (int i = 0; i < Z_COUNT; i++)
    if (strcmp (name, zone_names[i]) == 0) return i;
  return -1;
}

static void prop_names (hegel_testcase * tc)
{
  char version[32];
  hegel_zone_source_version (tc, custom, version, sizeof version);
  HEGEL_ASSERT_STR_EQ (version, "test-1");
  HEGEL_ASSERT_EQ (hegel_zone_source_name_count (tc, custom), Z_COUNT);
  int i = hegel_draw_int (tc, 0, Z_COUNT - 1);
  HEGEL_ASSERT_STR_EQ (hegel_zone_source_name (tc, custom, (size_t) i), zone_names[i]);

  /* What the source says of each of its names. */
  hegel_zone_info info = hegel_timezone_info_in (tc, custom, zone_names[i]);
  hegel_zone_info fixed = hegel_timezone_info_in (tc, custom, "Test/Fixed");
  hegel_zone_info paris = hegel_timezone_info (tc, "Europe/Paris");
  HEGEL_ASSERT (info.known && info.is_link == (i == Z_ALIAS), "%s: known %d, link %d",
                zone_names[i], info.known, info.is_link);
  HEGEL_ASSERT_STR_EQ (info.primary_name, i == Z_ALIAS ? "Test/Jump" : zone_names[i]);
  HEGEL_ASSERT (((info.tags & HEGEL_TIMEZONE_TAG_LINK) != 0) == (i == Z_ALIAS)
                && ((info.tags & HEGEL_TIMEZONE_TAG_FIXED) != 0) == (i == Z_FIXED),
                "%s: tags %#x", zone_names[i], info.tags);
  /* A name the bundled catalogue lacks: the rank after all of its own. */
  HEGEL_ASSERT (info.rank == fixed.rank && info.rank > paris.rank && info.rank < UINT16_MAX,
                "%s: rank %u", zone_names[i], info.rank);

  /* A source is its own world: no bundled name in it, none of its names
  ** in the bundled database. */
  HEGEL_ASSERT (paris.known && !hegel_timezone_info_in (tc, custom, "Europe/Paris").known,
                "Europe/Paris in the custom source");
  HEGEL_ASSERT (!hegel_timezone_info (tc, zone_names[i]).known
                && !hegel_timezone_info_in (tc, hegel_zone_source_bundled (),
                                            zone_names[i]).known,
                "%s in the bundled database", zone_names[i]);

  /* Names are drawn from it, under the spec's switches. */
  hegel_timezone_spec all = { .source = custom };
  hegel_timezone_spec primary = { .source = custom, .no_links = true };
  hegel_timezone_spec with_unknown = { .source = custom, .unknown = true };
  static const char * const two[] = { "Test/Tzif", "Nowhere/Land" };
  hegel_timezone_spec listed = { .source = custom, .names = two, .n_names = 2, .opaque = true };
  char * name = hegel_draw_timezone (tc, &all);
  HEGEL_ASSERT (zone_index (name) >= 0, "the source drew %s", name);
  saw_zone[zone_index (name)]++;
  name = hegel_draw_timezone (tc, &primary);
  HEGEL_ASSERT (zone_index (name) >= 0 && zone_index (name) != Z_ALIAS, "no_links drew %s", name);
  name = hegel_draw_timezone (tc, &with_unknown);
  if (strcmp (name, "Etc/Unknown") == 0) saw_unknown++;
  else HEGEL_ASSERT (zone_index (name) >= 0, "unknown drew %s", name);
  name = hegel_draw_timezone (tc, &listed);
  HEGEL_ASSERT (strcmp (name, two[0]) == 0 || strcmp (name, two[1]) == 0, "list drew %s", name);

  /* The bundled names are refused in this source, and said to be. */
  static const char * const paris_name[] = { "Europe/Paris" };
  hegel_timezone_spec foreign = { .source = custom, .names = paris_name, .n_names = 1 };
  char why[256];
  HEGEL_ASSERT (!hegel_validate_timezone (tc, &foreign, why, sizeof why)
                && strstr (why, "Europe/Paris"), "a foreign name accepted: %s", why);
}

/* The engine's answers against the model, in every custom zone. */
static void prop_data (hegel_testcase * tc)
{
  static const hegel_timestamp from = { -4102444800LL, 0 };     /* 1840 */
  static const hegel_timestamp to = { 4102444800LL, 0 };        /* 2100 */
  int zone = hegel_draw_int (tc, 0, Z_COUNT - 1);
  hegel_timestamp at;
  if (hegel_draw_bool (tc)) {     /* within two seconds of a change */
    at.second = all_changes[hegel_draw_int (tc, 0, n_all_changes - 1)]
                + hegel_draw_int (tc, -2, 2);
    at.nanosecond = (uint32_t) hegel_draw_int (tc, 0, 999999999);
    saw_near_change++;
  } else
    at = hegel_draw_timestamp (tc, &from, &to);

  const hegel_zone_type * want = model (zone, at.second);
  hegel_zone_offset got = hegel_timezone_offset_at_in (tc, custom, zone_names[zone], at);
  HEGEL_ASSERT (got.offset.known, "%s: offset not known", zone_names[zone]);
  HEGEL_ASSERT_EQ (got.offset.seconds, want->utoff, "%s at %lld", zone_names[zone],
                   (long long) at.second);
  HEGEL_ASSERT_EQ (got.is_dst, want->is_dst, "%s at %lld", zone_names[zone],
                   (long long) at.second);
  HEGEL_ASSERT_STR_EQ (got.abbreviation, want->abbreviation);

  /* The wall clock that offset gives is never a skipped time, and
  ** resolves back to the instant: the unique one, or one of the two of a
  ** fold. */
  hegel_datetime wall = wall_clock (at, got.offset.seconds);
  hegel_zone_resolution r = hegel_timezone_resolve_in (tc, custom, zone_names[zone], wall);
  HEGEL_ASSERT (r.kind != HEGEL_TIMEZONE_KIND_GAP, "%s: a clock showed a skipped time",
                zone_names[zone]);
  int64_t later = r.timestamp.second + r.offset_before - r.offset_after;
  HEGEL_ASSERT (r.timestamp.nanosecond == at.nanosecond
                && (r.timestamp.second == at.second
                    || (r.kind == HEGEL_TIMEZONE_KIND_FOLD && later == at.second)),
                "%s: %lld resolves to %lld (kind %u)", zone_names[zone], (long long) at.second,
                (long long) r.timestamp.second, r.kind);
  HEGEL_ASSERT_EQ (r.offset.seconds, model (zone, r.timestamp.second)->utoff);
}

/* Zoned datetimes drawn in the custom zones. */
static void prop_zoned (hegel_testcase * tc)
{
  static const hegel_datetime first = { { 1970, 1, 1 }, { 0, 0, 0, 0 } };
  static const hegel_datetime last = { { 2040, 12, 31 }, { 23, 59, 59, 999999999 } };
  hegel_timezone_spec zones = { .source = custom };
  hegel_zoned_spec spec = { .civil_min = &first, .civil_max = &last };
  hegel_zoned_datetime z = hegel_draw_zoned_datetime (tc, &zones, &spec);
  int zone = zone_index (z.zone);
  HEGEL_ASSERT (zone >= 0, "drew a zoned datetime in %s", z.zone);
  hegel_zone_resolution r = hegel_timezone_resolve_in (tc, custom, z.zone, z.civil);
  HEGEL_ASSERT_EQ (z.offset.seconds, model (zone, z.timestamp.second)->utoff, "in %s", z.zone);
  HEGEL_ASSERT (z.kind == r.kind && z.offset_before == r.offset_before
                && z.offset_after == r.offset_after, "%s: the draw and resolve disagree", z.zone);
  char text[HEGEL_FORMAT_MAX];
  hegel_format_zoned_datetime (tc, &z, text, sizeof text);
  HEGEL_ASSERT (strstr (text, z.zone), "\"%s\" does not name %s", text, z.zone);

  /* The hour Test/Jump repeats, through its link: 02:00 to 03:00 on
  ** 2020-11-01, first at +02:00, then at +01:00. */
  static const hegel_datetime fold_lo = { { 2020, 11, 1 }, { 2, 0, 0, 0 } };
  static const hegel_datetime fold_hi = { { 2020, 11, 1 }, { 2, 59, 59, 999999999 } };
  hegel_zoned_spec fold = { .civil_min = &fold_lo, .civil_max = &fold_hi,
                            .precision = HEGEL_PRECISION_SECONDS };
  z = hegel_draw_zoned_datetime_for_zone (tc, custom, "Test/Alias", &fold);
  int64_t past_two = z.civil.time.minute * 60 + z.civil.time.second;
  HEGEL_ASSERT_STR_EQ (z.zone, "Test/Alias");
  HEGEL_ASSERT (z.kind == HEGEL_TIMEZONE_KIND_FOLD && z.offset_before == 7200
                && z.offset_after == 3600 && z.offset.seconds == (z.fold ? 3600 : 7200),
                "02:%02u:%02u on 2020-11-01 is not a fold", z.civil.time.minute,
                z.civil.time.second);
  HEGEL_ASSERT_EQ (z.timestamp.second, JUMP_BACK - (z.fold ? 0 : 3600) + past_two);
  saw_fold[z.fold]++;

  /* The hour it skips: 02:00 to 03:00 on 2020-03-01, read with the
  ** offset before, so past the jump. */
  static const hegel_datetime gap_lo = { { 2020, 3, 1 }, { 2, 0, 0, 0 } };
  static const hegel_datetime gap_hi = { { 2020, 3, 1 }, { 2, 59, 59, 999999999 } };
  hegel_zoned_spec gap = { .civil_min = &gap_lo, .civil_max = &gap_hi,
                           .precision = HEGEL_PRECISION_SECONDS };
  z = hegel_draw_zoned_datetime_for_zone (tc, custom, "Test/Jump", &gap);
  past_two = z.civil.time.minute * 60 + z.civil.time.second;
  HEGEL_ASSERT (z.kind == HEGEL_TIMEZONE_KIND_GAP && !z.fold && z.offset_before == 3600
                && z.offset_after == 7200 && z.offset.seconds == 7200, "not a gap");
  HEGEL_ASSERT_EQ (z.timestamp.second, JUMP_FORWARD + past_two);
  saw_gap++;
}

/* The source whose data comes from its loader. */
static void prop_lazy (hegel_testcase * tc)
{
  static const hegel_datetime y2k = { { 2000, 1, 1 }, { 0, 0, 0, 0 } };
  static const hegel_datetime y2001 = { { 2001, 1, 1 }, { 0, 0, 0, 0 } };
  static const char * const declared[] = { "Lazy/A", "Lazy/B" };
  hegel_timezone_spec zones = { .source = lazy, .names = declared, .n_names = 2 };
  hegel_zoned_spec spec = { .civil_min = &y2k, .civil_max = &y2001 };

  /* The two declared names: a zone and a link to it. */
  hegel_zoned_datetime z = hegel_draw_zoned_datetime (tc, &zones, &spec);
  HEGEL_ASSERT (strcmp (z.zone, "Lazy/A") == 0 || strcmp (z.zone, "Lazy/B") == 0, "drew %s",
                z.zone);
  HEGEL_ASSERT (z.offset.known && z.offset.seconds == -3600, "%s: offset %d", z.zone,
                (int) z.offset.seconds);
  hegel_zone_info link = hegel_timezone_info_in (tc, lazy, "Lazy/B");
  HEGEL_ASSERT (link.known && link.is_link, "Lazy/B is not a link");
  HEGEL_ASSERT_STR_EQ (link.primary_name, "Lazy/A");
  hegel_zone_offset o = hegel_timezone_offset_at_in (tc, lazy, "Lazy/B", z.timestamp);
  HEGEL_ASSERT_STR_EQ (o.abbreviation, "LAT");

  /* A name nobody declared: the loader is asked, and has a TZif file. */
  hegel_timestamp at = hegel_draw_timestamp (tc, NULL, NULL);
  o = hegel_timezone_offset_at_in (tc, lazy, "Lazy/Tzif", at);
  HEGEL_ASSERT_EQ (o.offset.seconds, model (Z_TZIF, at.second)->utoff);
  z = hegel_draw_zoned_datetime_for_zone (tc, lazy, "Lazy/Tzif", &spec);
  HEGEL_ASSERT_EQ (z.offset.seconds, model (Z_TZIF, z.timestamp.second)->utoff);

  /* A name the loader does not know is unknown, not an error. */
  HEGEL_ASSERT (!hegel_timezone_info_in (tc, lazy, "Lazy/Nope").known, "Lazy/Nope is known");

  /* A loader that fails, with a message or by misuse, fails what needed
  ** the data, with its reason. */
  static const char * const bad[] = { "Lazy/Bad" }, * const meddle[] = { "Lazy/Meddle" };
  hegel_timezone_spec bad_zone = { .source = lazy, .names = bad, .n_names = 1 };
  hegel_timezone_spec meddle_zone = { .source = lazy, .names = meddle, .n_names = 1 };
  char why[400];
  HEGEL_ASSERT (!hegel_validate_timezone (tc, &bad_zone, why, sizeof why)
                && strstr (why, "no data for Lazy/Bad today"),
                "the loader's failure is reported as \"%s\"", why);
  HEGEL_ASSERT (!hegel_validate_timezone (tc, &meddle_zone, why, sizeof why)
                && strstr (why, "hegel_zone_source_add_link inside a zone-source callback"),
                "the loader's misuse is reported as \"%s\"", why);
  HEGEL_ASSERT (!hegel_timezone_info_in (tc, custom, "Test/Extra").known,
                "a loader changed another source");
}

/* While `custom` is the process's default source. */
static void prop_default (hegel_testcase * tc)
{
  const hegel_zone_source dflt = { 0 };
  char version[32];
  hegel_zone_source_version (tc, dflt, version, sizeof version);
  HEGEL_ASSERT_STR_EQ (version, "test-1");
  HEGEL_ASSERT_EQ (hegel_zone_source_name_count (tc, dflt), Z_COUNT);

  /* The plain queries and NULL specs mean it ... */
  hegel_zoned_datetime z = hegel_draw_zoned_datetime (tc, NULL, NULL);
  int zone = zone_index (z.zone);
  HEGEL_ASSERT (zone >= 0, "the default source drew %s", z.zone);
  HEGEL_ASSERT_EQ (z.offset.seconds, model (zone, z.timestamp.second)->utoff, "in %s", z.zone);
  HEGEL_ASSERT_EQ (hegel_timezone_offset_at (tc, z.zone, z.timestamp).offset.seconds,
                   z.offset.seconds);
  HEGEL_ASSERT (zone_index (hegel_draw_timezone (tc, NULL)) >= 0, "a name of another source");
  HEGEL_ASSERT (hegel_timezone_info (tc, "Test/Fixed").known
                && !hegel_timezone_info (tc, "Europe/Paris").known, "the default's names");

  /* ... and the bundled database is still there by handle. */
  hegel_timezone_spec bundled = { .source = hegel_zone_source_bundled () };
  char * name = hegel_draw_timezone (tc, &bundled);
  HEGEL_ASSERT (zone_index (name) < 0
                && hegel_timezone_info_in (tc, hegel_zone_source_bundled (), name).known,
                "the bundled source drew %s", name);
  HEGEL_ASSERT_GT (hegel_zone_source_name_count (tc, hegel_zone_source_bundled ()), 400);
  hegel_tzdb_version (tc, version, sizeof version);
  HEGEL_ASSERT (version[0] == '2', "tzdb version \"%s\"", version);
}

/* After hegel_set_default_zone_source ({ 0 }): the bundled database. */
static void prop_restored (hegel_testcase * tc)
{
  const hegel_zone_source dflt = { 0 };
  char * name = hegel_draw_timezone (tc, NULL);
  HEGEL_ASSERT (zone_index (name) < 0 && hegel_timezone_info (tc, name).known, "drew %s", name);
  HEGEL_ASSERT (!hegel_timezone_info (tc, "Test/Fixed").known
                && hegel_timezone_info (tc, "Europe/Paris").known, "the default's names");
  HEGEL_ASSERT_EQ (hegel_zone_source_name_count (tc, dflt),
                   hegel_zone_source_name_count (tc, hegel_zone_source_bundled ()));
  /* The custom source is still usable by handle. */
  HEGEL_ASSERT (hegel_timezone_info_in (tc, custom, "Test/Fixed").known, "the source is gone");
}

/* ---- Layer 3: runner (see Makefile TESTS_PASS) ---- */

/* Nothing here may decide which runs start: under HEGEL_C_FORK=clean the
** child runs main () again to reach its run, with building calls that do
** nothing and callbacks that never run.  Everything is judged at the end,
** which only the parent reaches. */
int main (void)
{
  static void (* const props[]) (hegel_testcase *) = { prop_names, prop_data, prop_zoned,
                                                       prop_lazy };
  hegel_run_options o = { .test_cases = 300 };
  int n = (int) (sizeof props / sizeof props[0]), failed = 0, wrong = 0;

  int build_failures = build_sources ();
  long probes = oracle_offset_calls, asks = oracle_next_calls;
  int accepted = refused_calls ();

  for (int i = 0; i < n; i++) failed += hegel_run_test_with (props[i], &o);
  /* The fork-mode bodies ran in children; the loader ran here. */
  long forked = saw_gap + saw_near_change;
  long loads_in_fork_mode = loads_a + loads_b + loads_tzif;
  for (int i = 0; i < n; i++) failed += hegel_run_test_nofork_with (props[i], &o);

  int rc_default = hegel_set_default_zone_source (custom);
  failed += hegel_run_test_with (prop_default, &o);
  failed += hegel_run_test_nofork_with (prop_default, &o);
  int freed_default = !hegel_zone_source_free (custom);     /* must be refused */
  rc_default += hegel_set_default_zone_source ((hegel_zone_source){ 0 });
  failed += hegel_run_test_with (prop_restored, &o);
  failed += hegel_run_test_nofork_with (prop_restored, &o);

  long released_early = loader_releases;
  int rc_free = hegel_zone_source_free (lazy) + hegel_zone_source_free (custom);
  int freed_twice = !hegel_zone_source_free (custom);       /* must be refused */

  const struct { const char * what; long got, want_min, want_max; } checks[] = {
    { "runs failed", failed, 0, 0 },
    { "building calls failed", build_failures, 0, 0 },
    { "bad building calls accepted", accepted, 0, 0 },
    { "oracle offset_at calls while adding", probes, 1, 1000000 },
    { "oracle next_transition calls while adding", asks, 1, 1000 },
    { "oracle calls after adding", oracle_offset_calls - probes + oracle_next_calls - asks, 0,
      0 },
    { "counted in fork mode (must be in the children)", forked, 0, 0 },
    { "loads made here during the fork-mode runs", loads_in_fork_mode, 3, 3 },
    { "loads of Lazy/A", loads_a, 1, 1 },
    { "loads of Lazy/B", loads_b, 1, 1 },
    { "loads of Lazy/Tzif", loads_tzif, 1, 1 },
    { "loads of Lazy/Bad", loads_bad, 1, 1000000 },
    { "loads of Lazy/Meddle", loads_meddle, 1, 1000000 },
    { "loads of names the loader does not know", loads_other, 1, 1 },
    { "default source set and reset failed", rc_default, 0, 0 },
    { "default source freed", freed_default, 0, 0 },
    { "loader released before its source was freed", released_early, 0, 0 },
    { "sources not freed", rc_free, 0, 0 },
    { "loader releases", loader_releases, 1, 1 },
    { "source freed twice", freed_twice, 0, 0 },
    { "Etc/Unknown drawn from the custom source", saw_unknown, 1, 1000000 },
    { "earlier instants of the fold", saw_fold[0], 1, 1000000 },
    { "later instants of the fold", saw_fold[1], 1, 1000000 },
    { "instants near a change", saw_near_change, 1, 1000000 },
  };
  for (size_t i = 0; i < sizeof checks / sizeof checks[0]; i++) {
    bool ok = checks[i].got >= checks[i].want_min && checks[i].got <= checks[i].want_max;
    printf ("%-48s %6ld %s\n", checks[i].what, checks[i].got, ok ? "" : "WRONG");
    wrong += !ok;
  }
  for (int i = 0; i < Z_COUNT; i++) {
    printf ("%-48s %6ld %s\n", zone_names[i], saw_zone[i], saw_zone[i] ? "" : "NEVER DRAWN");
    wrong += !saw_zone[i];
  }
  printf ("%d checks wrong\n", wrong);
  return wrong != 0;
}
