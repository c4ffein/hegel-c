/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* The time zone draws, queries and zone-source functions refuse misuse
** as health failures (the test setup is broken, not the code under
** test): a zone name the source does not have, a spec that allows no
** name, inverted or contradictory bounds, bounds no zone has a value in,
** unknown policies, a source handle that names no source, and a zone
** source built or changed inside a test case.  Where a validator exists
** it reports the same refusal without drawing.  Each misuse is its own
** run, in nofork and in fork mode; every one must be refused.
**
** Three layers:
**   1. Functions under test — helpers a generator would compute its
**      arguments with, each wrong in a way that is easy to write:
**      zone_name_for () keeps the space of "New York", zones_of_region ()
**      compares the prefix case-sensitively and keeps nothing,
**      overnight_window () wraps past midnight, window_before () adds
**      where it should subtract, policy_for () returns its table's length
**      for a word it does not know, source_of_region () counts regions
**      from 1, shared_source () makes its source on first use (inside the
**      test case), alias_in () adds a link when it is asked for one
**   2. Hegel tests          — one broken generator per misuse: it asks the
**      validator when the misuse is one a validator can see (it must say
**      no, and why), then draws or queries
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

/* The IANA name of a city's zone. */
static const char * zone_name_for (const char * region, const char * city, char * buf, size_t n)
{
  snprintf (buf, n, "%s/%s", region, city);      /* BUG: "New York" is New_York there */
  return buf;
}

/* The names of `all` that start with "<region>/"; returns how many. */
static size_t zones_of_region (const char * const * all, size_t n, const char * region,
                               const char ** out)
{
  size_t kept = 0, len = strlen (region);
  for (size_t i = 0; i < n; i++)
    if (strncmp (all[i], region, len) == 0 && all[i][len] == '/')   /* BUG: "europe" != */
      out[kept++] = all[i];                                         /* "Europe"         */
  return kept;
}

/* The wall-clock window of `hours` hours starting at start_hour on `day`. */
static void overnight_window (hegel_date day, int start_hour, int hours, hegel_datetime * lo,
                              hegel_datetime * hi)
{
  *lo = (hegel_datetime){ day, { (uint8_t) start_hour, 0, 0, 0 } };
  *hi = (hegel_datetime){ day, { (uint8_t) ((start_hour + hours) % 24), 0, 0, 0 } };
                                                 /* BUG: the same day, hours earlier */
}

/* The `seconds` seconds that end at `end`. */
static void window_before (hegel_timestamp end, int64_t seconds, hegel_timestamp * lo,
                           hegel_timestamp * hi)
{
  *lo = (hegel_timestamp){ end.second + seconds, end.nanosecond };   /* BUG: + for - */
  *hi = end;
}

/* HEGEL_IMAGINARY_* for a configuration word. */
static uint32_t policy_for (const char * word)
{
  static const char * const words[2] = { "allow", "avoid" };
  uint32_t i = 0;
  while (i < 2 && strcmp (words[i], word) != 0) i++;
  return i;                                      /* BUG: 2 for a word not in the table */
}

/* The sources main () made, one per region, regions numbered from 0. */
static hegel_zone_source first_source;
#define N_REGIONS 3

static hegel_zone_source source_of_region (int region)
{
  return (hegel_zone_source){ first_source.id + region };
}

/* The zone source every test of the file shares. */
static hegel_zone_source shared_source (void)
{
  static hegel_zone_source made;
  if (!made.id) made = hegel_zone_source_new ();   /* BUG: the first caller is a test case */
  return made;
}

/* Make sure `source` knows `alias` as another name of `target`. */
static void alias_in (hegel_zone_source source, const char * alias, const char * target)
{
  hegel_zone_source_add_link (source, alias, target);   /* BUG: callers are test cases */
}

/* ---- Layer 2: broken generators ---- */

/* What the validator answered in this process (nofork runs: main reads it). */
static char reason[512];

static hegel_zone_source freed_source;     /* made and freed in main () */

static void refuses (bool accepted)
{
  if (accepted) hegel_fail ("the validator accepts arguments the draw must refuse");
}

static const hegel_zone_source dflt = { 0 };
static const hegel_datetime noon = { { 2024, 3, 10 }, { 12, 0, 0, 0 } };

/* -- misuse a validator sees -- */

static void unknown_zone_name (hegel_testcase * tc)
{
  char buf[64];
  const char * name = zone_name_for ("America", "New York", buf, sizeof buf);
  hegel_timezone_spec zones = { .names = &name, .n_names = 1 };
  refuses (hegel_validate_timezone (tc, &zones, reason, sizeof reason));
  hegel_draw_timezone (tc, &zones);
}

static void spec_allows_nothing (hegel_testcase * tc)
{
  static const char * const all[] = { "Europe/Paris", "Europe/Rome", "Asia/Tokyo" };
  const char * kept[3];
  hegel_timezone_spec zones = { .names = kept,
                                .n_names = zones_of_region (all, 3, "europe", kept) };
  refuses (hegel_validate_timezone (tc, &zones, reason, sizeof reason));
  hegel_draw_timezone (tc, &zones);
}

static void flags_leave_no_name (hegel_testcase * tc)
{
  /* The only zone of region 2's source is spelled as one of IANA's
  ** legacy names, and legacy names were not asked for. */
  hegel_timezone_spec zones = { .source = source_of_region (2) };
  refuses (hegel_validate_timezone (tc, &zones, reason, sizeof reason));
  hegel_draw_timezone (tc, &zones);
}

static void link_to_nowhere (hegel_testcase * tc)
{
  /* Region 0's source has a link whose target was never added: found
  ** when a spec first reads the source's names. */
  hegel_timezone_spec zones = { .source = source_of_region (0) };
  refuses (hegel_validate_zoned_datetime (tc, &zones, NULL, reason, sizeof reason));
  hegel_draw_zoned_datetime (tc, &zones, NULL);
}

static void inverted_civil_bounds (hegel_testcase * tc)
{
  hegel_datetime lo, hi;
  overnight_window ((hegel_date){ 2024, 3, 10 }, 22, 8, &lo, &hi);     /* 22:00 .. 06:00 */
  hegel_zoned_spec spec = { .civil_min = &lo, .civil_max = &hi };
  refuses (hegel_validate_zoned_datetime (tc, NULL, &spec, reason, sizeof reason));
  hegel_draw_zoned_datetime (tc, NULL, &spec);
}

static void inverted_instant_bounds (hegel_testcase * tc)
{
  hegel_timestamp lo, hi;
  window_before ((hegel_timestamp){ 1710072000, 0 }, 3600, &lo, &hi);
  hegel_zoned_spec spec = { .instant_min = &lo, .instant_max = &hi };
  refuses (hegel_validate_zoned_datetime (tc, NULL, &spec, reason, sizeof reason));
  hegel_draw_zoned_datetime (tc, NULL, &spec);
}

static void bounds_of_both_kinds (hegel_testcase * tc)
{
  hegel_timestamp from = { 1710072000, 0 };
  hegel_zoned_spec spec = { .civil_max = &noon, .instant_min = &from };
  refuses (hegel_validate_zoned_datetime (tc, NULL, &spec, reason, sizeof reason));
  hegel_draw_zoned_datetime (tc, NULL, &spec);
}

static void unknown_imaginary_policy (hegel_testcase * tc)
{
  hegel_zoned_spec spec = { .imaginary = policy_for ("reject") };
  refuses (hegel_validate_zoned_datetime (tc, NULL, &spec, reason, sizeof reason));
  hegel_draw_zoned_datetime (tc, NULL, &spec);
}

static void unknown_ambiguous_policy (hegel_testcase * tc)
{
  hegel_zoned_spec spec = { .ambiguous = HEGEL_AMBIGUOUS_LATER + 1 };
  refuses (hegel_validate_zoned_datetime (tc, NULL, &spec, reason, sizeof reason));
  hegel_draw_zoned_datetime (tc, NULL, &spec);
}

static void unknown_precision (hegel_testcase * tc)
{
  hegel_zoned_spec spec = { .precision = HEGEL_PRECISION_HOURS + 1 };
  refuses (hegel_validate_zoned_datetime (tc, NULL, &spec, reason, sizeof reason));
  hegel_draw_zoned_datetime (tc, NULL, &spec);
}

static void no_wall_time_at_precision (hegel_testcase * tc)
{
  hegel_datetime lo = { { 2024, 3, 10 }, { 10, 15, 0, 0 } };
  hegel_datetime hi = { { 2024, 3, 10 }, { 10, 45, 0, 0 } };
  hegel_zoned_spec spec = { .civil_min = &lo, .civil_max = &hi,
                            .precision = HEGEL_PRECISION_HOURS };
  refuses (hegel_validate_zoned_datetime (tc, NULL, &spec, reason, sizeof reason));
  hegel_draw_zoned_datetime (tc, NULL, &spec);
}

static void spec_source_out_of_range (hegel_testcase * tc)
{
  hegel_timezone_spec zones = { .source = source_of_region (N_REGIONS) };   /* the last + 1 */
  refuses (hegel_validate_timezone (tc, &zones, reason, sizeof reason));
  hegel_draw_timezone (tc, &zones);
}

static void spec_source_freed (hegel_testcase * tc)
{
  hegel_timezone_spec zones = { .source = freed_source };
  refuses (hegel_validate_zoned_datetime (tc, &zones, NULL, reason, sizeof reason));
  hegel_draw_zoned_datetime (tc, &zones, NULL);
}

/* -- misuse only the draw or the query can see: no validator answer -- */

static void no_zone_has_a_value (hegel_testcase * tc)
{
  /* 02:00 to 03:00 on 2024-03-10 never happened in New York, and nothing
  ** else is asked for.  Both specs are sound on their own. */
  static const char * const zone[] = { "America/New_York" };
  hegel_datetime lo = { { 2024, 3, 10 }, { 2, 10, 0, 0 } };
  hegel_datetime hi = { { 2024, 3, 10 }, { 2, 50, 0, 0 } };
  hegel_timezone_spec zones = { .names = zone, .n_names = 1 };
  hegel_zoned_spec spec = { .civil_min = &lo, .civil_max = &hi,
                            .imaginary = HEGEL_IMAGINARY_AVOID };
  if (!hegel_validate_zoned_datetime (tc, &zones, &spec, NULL, 0))
    hegel_fail ("the validator refuses specs that are each sound");
  hegel_draw_zoned_datetime (tc, &zones, &spec);
}

static void null_zone_name (hegel_testcase * tc)
{
  static const char * const names[] = { "Europe/Paris", NULL };
  hegel_timezone_spec zones = { .names = names, .n_names = 2 };
  hegel_draw_timezone (tc, &zones);
}

static void names_missing (hegel_testcase * tc)
{
  hegel_timezone_spec zones = { .n_names = 3 };
  hegel_draw_zoned_datetime (tc, &zones, NULL);
}

static void for_zone_unknown_name (hegel_testcase * tc)
{
  char buf[64];
  hegel_draw_zoned_datetime_for_zone (tc, dflt, zone_name_for ("America", "New York", buf,
                                                               sizeof buf), NULL);
}

static void for_zone_null_name (hegel_testcase * tc)
{
  hegel_draw_zoned_datetime_for_zone (tc, dflt, NULL, NULL);
}

static void for_zone_source_out_of_range (hegel_testcase * tc)
{
  hegel_draw_zoned_datetime_for_zone (tc, source_of_region (N_REGIONS), "Region/Zone", NULL);
}

static void resolve_unknown_name (hegel_testcase * tc)
{
  hegel_timezone_resolve (tc, "Atlantis/Poseidonis", noon);
}

static void offset_at_unknown_name (hegel_testcase * tc)
{
  hegel_timezone_offset_at_in (tc, source_of_region (0), "Europe/Paris",
                               (hegel_timestamp){ 0, 0 });
}

static void query_source_out_of_range (hegel_testcase * tc)
{
  hegel_timezone_info_in (tc, source_of_region (N_REGIONS), "UTC");
}

static void query_source_freed (hegel_testcase * tc)
{
  hegel_zone_source_name_count (tc, freed_source);
}

static void query_source_negative (hegel_testcase * tc)
{
  char version[32];
  hegel_zone_source_version (tc, (hegel_zone_source){ -2 }, version, sizeof version);
}

static void name_index_out_of_range (hegel_testcase * tc)
{
  size_t n = hegel_zone_source_name_count (tc, source_of_region (0));
  hegel_zone_source_name (tc, source_of_region (0), n);
}

static void format_unknown_kind (hegel_testcase * tc)
{
  hegel_zoned_datetime z = hegel_draw_zoned_datetime (tc, NULL, NULL);
  char text[HEGEL_FORMAT_MAX];
  z.kind = 7;
  hegel_format_zoned_datetime (tc, &z, text, sizeof text);
}

static void format_null_zone (hegel_testcase * tc)
{
  hegel_zoned_datetime z = { .civil = noon };
  char text[HEGEL_FORMAT_MAX];
  hegel_format_zoned_datetime (tc, &z, text, sizeof text);
}

/* -- zone sources belong to main () -- */

static void source_built_in_test_case (hegel_testcase * tc)
{
  hegel_timezone_spec zones = { .source = shared_source () };
  hegel_draw_timezone (tc, &zones);
}

static void source_changed_in_test_case (hegel_testcase * tc)
{
  alias_in (source_of_region (0), "Region/Alias", "Region/Zone");
  hegel_draw_zoned_datetime_for_zone (tc, source_of_region (0), "Region/Alias", NULL);
}

static void zone_added_in_test_case (hegel_testcase * tc)
{
  /* The engine's own protocol for builds without callbacks (declare,
  ** draw a name, add its data, draw in it) is not hegel-c's: a loader
  ** does this. */
  hegel_zone_data utc = { .initial = { 0, false, "UTC" } };
  hegel_timezone_spec zones = { .source = source_of_region (1) };
  char * name = hegel_draw_timezone (tc, &zones);          /* "Region/Later", declared */
  hegel_zone_source_add_zone (source_of_region (1), name, &utc);
}

static void default_set_in_test_case (hegel_testcase * tc)
{
  hegel_set_default_zone_source (source_of_region (0));
  hegel_draw_timezone (tc, NULL);
}

static void source_freed_in_test_case (hegel_testcase * tc)
{
  hegel_draw_timezone (tc, NULL);
  hegel_zone_source_free (source_of_region (1));
}

/* ---- Layer 3: runner (see Makefile TESTS_HEALTH) ---- */

static const struct {
  const char * name;
  void (*body) (hegel_testcase *);
  bool validated;       /* the body asked a validator, which must give the draw's reason */
} misuses[] = {
  { "zone name the source lacks", unknown_zone_name, true },
  { "empty list of names", spec_allows_nothing, true },
  { "flags that leave no name", flags_leave_no_name, true },
  { "source with a link to a name it lacks", link_to_nowhere, true },
  { "inverted civil bounds", inverted_civil_bounds, true },
  { "inverted instant bounds", inverted_instant_bounds, true },
  { "civil and instant bounds together", bounds_of_both_kinds, true },
  { "unknown imaginary policy", unknown_imaginary_policy, true },
  { "unknown ambiguous policy", unknown_ambiguous_policy, true },
  { "unknown precision", unknown_precision, true },
  { "no wall time at the precision", no_wall_time_at_precision, true },
  { "spec with a source handle past the last", spec_source_out_of_range, true },
  { "spec with a freed source", spec_source_freed, true },
  { "bounds no allowed zone has a value in", no_zone_has_a_value, false },
  { "NULL in the list of names", null_zone_name, false },
  { "n_names without names", names_missing, false },
  { "for_zone: name the source lacks", for_zone_unknown_name, false },
  { "for_zone: NULL name", for_zone_null_name, false },
  { "for_zone: source handle past the last", for_zone_source_out_of_range, false },
  { "resolve in an unknown zone", resolve_unknown_name, false },
  { "offset_at in a zone of another source", offset_at_unknown_name, false },
  { "query with a source handle past the last", query_source_out_of_range, false },
  { "query with a freed source", query_source_freed, false },
  { "query with a negative source handle", query_source_negative, false },
  { "name index past the last", name_index_out_of_range, false },
  { "format: unknown kind", format_unknown_kind, false },
  { "format: NULL zone", format_null_zone, false },
  { "source made inside a test case", source_built_in_test_case, false },
  { "link added inside a test case", source_changed_in_test_case, false },
  { "zone added inside a test case", zone_added_in_test_case, false },
  { "default source set inside a test case", default_set_in_test_case, false },
  { "source freed inside a test case", source_freed_in_test_case, false },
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
** names hegel_*_validate or the builder call that refused, the draw's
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
  int refused = 0, explained = 0, validated = 0;
  static char text[8192];

  /* A source that is gone, then one per region.  (Nothing below depends
  ** on these calls' results: under HEGEL_C_FORK=clean the child replays
  ** them without the engine.) */
  hegel_zone_data zone = { .initial = { 3600, false, "RZT" } };
  freed_source = hegel_zone_source_new ();
  first_source = hegel_zone_source_new ();
  hegel_zone_source second = hegel_zone_source_new ();
  hegel_zone_source third = hegel_zone_source_new ();
  hegel_zone_source_add_zone (freed_source, "Region/Zone", &zone);
  hegel_zone_source_free (freed_source);
  hegel_zone_source_add_zone (first_source, "Region/Zone", &zone);
  hegel_zone_source_add_link (first_source, "Region/Link", "Region/Nowhere");
  static const char * const declared[] = { "Region/Later" };
  hegel_zone_source_declare (second, declared, 1);
  hegel_zone_source_add_zone (third, "US/Eastern", &zone);

  for (int i = 0; i < n; i++) {
    validated += misuses[i].validated;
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
      if (fork_mode || !misuses[i].validated) continue;
      bool same = health && same_refusal (text, reason);
      explained += same;
      printf ("%-44s %s \"%s\"\n", misuses[i].name, same ? "validator:" : "VALIDATOR DIFFERS:",
              reason);
    }
  }
  printf ("%d of %d misuses refused, %d of %d explained by the validator as by the draw\n",
          refused, 2 * n, explained, validated);
  return refused == 2 * n && explained == validated ? 1 : 0;
}
