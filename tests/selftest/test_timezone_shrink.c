/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* Zone names and zoned datetimes shrink as the engine documents: a name
** down the rank ladder (hegel_zone_info.rank: UTC, then
** Africa/Johannesburg, America/Matamoros, Europe/Belgrade ...), a zoned
** datetime down the same ladder first, then toward 2000-01-01T00:00 on
** the wall clock of that zone, within its bounds.
**
** EXPECTED_SHRINK: Australia/Eucla 2000-01-01T00:00:00+02:00[Africa/Johannesburg] 2024-06-01T00:00:00-05:00[America/Matamoros] 2038-01-20T00:00:00+02:00[Africa/Johannesburg]
**
** In order:
**   name           the lowest zone on the ladder whose offset is not a
**                  whole number of hours (+08:45, rank 194 of 598)
**   zoned          the zone first: the lowest one east of UT (rank 1; UTC
**                  itself does not fail), then the wall time, which fails
**                  in that zone before 02:00 on any day: 2000-01-01T00:00
**   civil bounds   2000 is out of bounds, so the bound nearest to it; the
**                  zone is the lowest one with daylight time in force
**                  then (ranks 0 and 1 have none in 2024)
**   instant bounds the zone still comes first: in Johannesburg the wall
**                  clock is a day ahead of UT from 22:00 UT on, and the
**                  first such wall time past the bound (05:14:08 there on
**                  2038-01-19) is the next midnight.  America/Matamoros,
**                  one step up the ladder, fails at the bound itself
** Same result on 10 seeds (libhegel 0.53.5; the ladder and the offsets
** are those of its bundled database, tzdb 2026e).
**
** What does not shrink this far: the date goes toward 2000-01-01 and the
** time of day toward 00:00 separately, so a failure that needs a late
** time on the nearest day ends on the day after, at midnight (instants
** past INT32_MAX with no bounds: 2038-01-20T00:00 in UTC, not
** 2038-01-19T03:14:08, on 10 seeds of 10); and failures scattered over
** the timeline (a skipped wall time, the later instant of a repeated
** one, whatever the zone) end on a different transition from seed to
** seed (2 and 3 different ones on 8 seeds), as dates on a 29th of
** February do (test_temporal_shrink.c).
**
** Three layers:
**   1. Functions under test — four small zone computations, each with a
**      classic bug: utc_label_hours () drops the minutes of an offset,
**      utc_hour () takes % of a negative number, standard_offset ()
**      reports the offset in force, local_day () ignores the offset
**   2. Hegel tests          — one property per function; the failing value
**      is formatted (hegel_format_zoned_datetime) and kept
**   3. Makefile runner      — TESTS_SHRINK; all four fail, run nofork (the
**      last failing value is the shrunk one), main prints them on one
**      "shrunk:" line and exits 1 */

#include "hegel_c.h"

#include <stdio.h>

/* ---- Layer 1: functions under test ---- */

/* The N of a zone's "UTC+N" label. */
static int utc_label_hours (int32_t offset)
{
  return offset / 3600;                /* BUG: some zones are 30 or 45 minutes off */
}

/* The hour in UT when a clock `offset` seconds east of it shows `hour`. */
static int utc_hour (int hour, int32_t offset)
{
  return (hour - offset / 3600) % 24;  /* BUG: negative early in the day, east of UT */
}

/* A zone's standard (winter) offset, from what is in force now. */
static int32_t standard_offset (hegel_zone_offset now)
{
  return now.offset.seconds;           /* BUG: the daylight offset, in summer */
}

/* The day (since 1970-01-01) the wall clock of a zone shows at `ts`. */
static int64_t local_day (hegel_timestamp ts, int32_t offset)
{
  (void) offset;
  return ts.second / 86400;            /* BUG: the day in UT */
}

static int64_t days_from_civil (int64_t y, int m, int d)
{
  y -= m <= 2;
  int64_t era = (y >= 0 ? y : y - 399) / 400;
  int64_t yoe = y - era * 400;
  int64_t doy = (153 * ((m + 9) % 12) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}

/* ---- Layer 2: properties ---- */

static char shrunk[4][HEGEL_FORMAT_MAX];

static void prop_label (hegel_testcase * tc)
{
  static const hegel_timestamp y2k = { 946684800, 0 };
  char * zone = hegel_draw_timezone (tc, NULL);
  snprintf (shrunk[0], sizeof shrunk[0], "%s", zone);
  int32_t offset = hegel_timezone_offset_at (tc, zone, y2k).offset.seconds;
  HEGEL_ASSERT_EQ (utc_label_hours (offset) * 3600, offset, "%s", zone);
}

static void prop_utc_hour (hegel_testcase * tc)
{
  hegel_zoned_datetime z = hegel_draw_zoned_datetime (tc, NULL, NULL);
  hegel_format_zoned_datetime (tc, &z, shrunk[1], sizeof shrunk[1]);
  int hour = utc_hour (z.civil.time.hour, z.offset.seconds);
  HEGEL_ASSERT (hour >= 0 && hour <= 23, "%s is hour %d in UT", shrunk[1], hour);
}

static void prop_standard_offset (hegel_testcase * tc)
{
  static const hegel_datetime from = { { 2024, 6, 1 }, { 0, 0, 0, 0 } };
  hegel_zoned_spec spec = { .civil_min = &from };
  hegel_zoned_datetime z = hegel_draw_zoned_datetime (tc, NULL, &spec);
  hegel_format_zoned_datetime (tc, &z, shrunk[2], sizeof shrunk[2]);
  hegel_zone_offset now = hegel_timezone_offset_at (tc, z.zone, z.timestamp);
  HEGEL_ASSERT (!now.is_dst || standard_offset (now) != now.offset.seconds,
                "%s: %s is not standard time", shrunk[2], now.abbreviation);
}

static void prop_local_day (hegel_testcase * tc)
{
  static const hegel_timestamp from = { 2147483648LL, 0 };    /* INT32_MAX + 1 */
  /* A skipped wall time is on no day at all: none is drawn. */
  hegel_zoned_spec spec = { .instant_min = &from, .imaginary = HEGEL_IMAGINARY_AVOID };
  hegel_zoned_datetime z = hegel_draw_zoned_datetime (tc, NULL, &spec);
  hegel_format_zoned_datetime (tc, &z, shrunk[3], sizeof shrunk[3]);
  HEGEL_ASSERT_EQ (local_day (z.timestamp, z.offset.seconds),
                   days_from_civil (z.civil.date.year, z.civil.date.month, z.civil.date.day),
                   "%s", shrunk[3]);
}

/* ---- Layer 3: runner (see Makefile TESTS_SHRINK) ---- */

int main (void)
{
  hegel_run_options o = { .test_cases = 1000 };
  int failed = 0;
  failed += hegel_run_test_nofork_with (prop_label, &o);
  failed += hegel_run_test_nofork_with (prop_utc_hour, &o);
  failed += hegel_run_test_nofork_with (prop_standard_offset, &o);
  failed += hegel_run_test_nofork_with (prop_local_day, &o);
  printf ("shrunk: %s %s %s %s\n", shrunk[0], shrunk[1], shrunk[2], shrunk[3]);
  return failed == 4 ? 1 : 0;
}
