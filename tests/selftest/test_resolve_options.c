/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** Test: hegel_resolve_options — what a run would use, read before the
** run: the typed fields, the settings string, the HEGEL_* environment,
** profiles and the default profile, as one hegel_run_options.
**
** Layer 1: mix() folds a drawn value into a run fingerprint.
** Layer 2: a body counting its cases and fingerprinting its draws in
**          memory shared with the fork children.
** Layer 3:
**   - the defaults: 100 cases, no seed, the 10 s deadline, every
**     tri-state decided (never 0);
**   - the defaults follow the environment: the development profile
**     with no CI variable set, the ci profile (too_slow suppressed,
**     derandomized) with CI or GITHUB_ACTIONS=true; main() sets and
**     unsets those itself, so the test checks the same on a CI runner
**     and off one;
**   - precedence, as the runs apply it: HEGEL_TEST_CASES, over it the
**     settings string, over both the typed field; a registered profile
**     and its timeout; HEGEL_C_TIMEOUT_MS over the profile's;
**   - every typed field comes back as set;
**   - what it says is what runs: a run executes the resolved number of
**     cases, and a run given the resolved options draws what the run
**     given the original ones draws (nofork and fork);
**   - it reads the state of the moment: the default profile set later is
**     seen by the next call only;
**   - an unknown profile and a bad settings string return 1 and leave
**     *out alone; inside a test case it is a health failure.
**
** Expected: EXIT 0.
*/
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hegel_c.h"
#include "selftest_shared.h"

/* ---- Layer 1: function under test ---- */

static uint64_t mix (uint64_t acc, int x)
{
  return acc * 1000003u + (uint64_t) x;
}

/* ---- Layer 2: observed body ---- */

typedef struct {
  int      n_calls;
  uint64_t fingerprint;
} observed;

static observed * obs;                  /* shared: fork children write it */

static void test_observe (hegel_testcase * tc)
{
  int x = hegel_draw_int (tc, 0, 1000000);
  obs->n_calls ++;
  obs->fingerprint = mix (obs->fingerprint, x);
}

static void test_resolves_in_a_case (hegel_testcase * tc)
{
  hegel_run_options r;
  (void) hegel_draw_int (tc, 0, 1);
  hegel_resolve_options (NULL, &r);
}

/* ---- Layer 3: runner (see Makefile TESTS_PASS) ---- */

static int failures;

static void check (int ok, const char * what)
{
  printf ("  %-74s %s\n", what, ok ? "ok" : "FAILED");
  if (!ok) failures ++;
}

/* fn (opts) with stderr captured in `err` (when given). */
static int quietly (int (*fn) (const hegel_run_options *, void *), const hegel_run_options * o,
                    void * arg, char * err, size_t cap)
{
  FILE * tmp = tmpfile ();
  int    saved_out = dup (1), saved_err = dup (2);

  fflush (stdout);
  fflush (stderr);
  dup2 (fileno (tmp), 1);
  dup2 (fileno (tmp), 2);
  int rc = fn (o, arg);
  fflush (stdout);
  fflush (stderr);
  dup2 (saved_out, 1);
  dup2 (saved_err, 2);
  close (saved_out);
  close (saved_err);
  if (err) {
    rewind (tmp);
    err[fread (err, 1, cap - 1, tmp)] = 0;
  }
  fclose (tmp);
  return rc;
}

static int do_resolve (const hegel_run_options * o, void * out)
{
  return hegel_resolve_options (o, out);
}

static int do_run_nofork (const hegel_run_options * o, void * fn)
{
  return hegel_run_test_nofork_with ((void (*) (hegel_testcase *)) fn, o);
}

static int do_run_fork (const hegel_run_options * o, void * fn)
{
  return hegel_run_test_with ((void (*) (hegel_testcase *)) fn, o);
}

/* One observed run; the counts are in *obs afterwards. */
static int observe (const hegel_run_options * o, int use_fork)
{
  obs = selftest_shared (sizeof *obs);
  return quietly (use_fork ? do_run_fork : do_run_nofork, o, (void *) test_observe, NULL, 0);
}

/* What makes the engine pick a default profile by itself (libhegel
** 0.53.8): ANTITHESIS_OUTPUT_DIR means workload, any of the others ci,
** none development. */
static const char * const env_profile_vars[] = {
  "ANTITHESIS_OUTPUT_DIR", "CI", "TF_BUILD", "BUILDKITE", "CIRCLECI", "CIRRUS_CI",
  "CODEBUILD_BUILD_ID", "GITHUB_ACTIONS", "GITLAB_CI", "HEROKU_TEST_RUN_ID",
  "TEAMCITY_VERSION", "bamboo.buildKey"
};

/* The two fields the development and ci profiles differ in. */
static int is_development (const hegel_run_options * r)
{
  return r->suppress_health == 0 && r->derandomize == HEGEL_OFF;
}

static int is_ci (const hegel_run_options * r)
{
  return r->suppress_health == HEGEL_SUPPRESS_TOO_SLOW && r->derandomize == HEGEL_ON;
}

static uint64_t cases_of (const hegel_run_options * o)
{
  hegel_run_options r;
  return hegel_resolve_options (o, &r) == 0 ? r.test_cases : 0;
}

int main (void)
{
  hegel_run_options r, r2;
  static char       err[8192];

  printf ("Resolved run options...\n");
  unsetenv ("HEGEL_C_REPRODUCE");
  unsetenv ("HEGEL_TEST_CASES");
  unsetenv ("HEGEL_SEED");
  unsetenv ("HEGEL_DEFAULT_PROFILE");
  unsetenv ("HEGEL_C_TIMEOUT_MS");
  unsetenv ("HEGEL_REPORT_MULTIPLE_FAILURES");
  for (size_t i = 0; i < sizeof env_profile_vars / sizeof *env_profile_vars; i++)
    unsetenv (env_profile_vars[i]);

  /* the defaults, off CI: the development profile */
  memset (&r, 0x55, sizeof r);
  check (hegel_resolve_options (NULL, &r) == 0, "defaults: resolved");
  check (r.test_cases == 100 && !r.has_seed && r.seed == 0, "defaults: 100 cases, no seed");
  check (r.timeout_ms == HEGEL_DEFAULT_TIMEOUT_MS, "defaults: the 10 s deadline");
  check (r.skip_phases == 0 && r.suppress_health == 0 && r.report_multiple == 0,
         "defaults: every phase, every health check, one failure per run");
  check (r.derandomize == HEGEL_OFF
         && r.stop_on_first_failure == HEGEL_ON && r.print_blob == HEGEL_ON
         && r.show_statistics == HEGEL_OFF && r.unbounded_choices == HEGEL_OFF,
         "defaults: every tri-state decided");
  check (r.backend == HEGEL_BACKEND_DEFAULT && r.nondeterminism >= HEGEL_NONDETERMINISM_QUIET
         && r.nondeterminism <= HEGEL_NONDETERMINISM_ERROR, "defaults: a backend, a strictness");
  check (r.profile == NULL && r.settings == NULL && r.test_file == NULL
         && r.test_function == NULL, "defaults: no strings invented");

  /* the defaults follow the environment; each profile by name is the same */
  setenv ("CI", "true", 1);
  check (hegel_resolve_options (NULL, &r) == 0 && is_ci (&r) && r.test_cases == 100
         && r.skip_phases == 0, "CI set: the defaults are the ci profile's");
  check (hegel_resolve_options (&(hegel_run_options){ .profile = "development" }, &r) == 0
         && is_development (&r), "CI set: the development profile by name is still itself");
  unsetenv ("CI");
  setenv ("GITHUB_ACTIONS", "true", 1);
  check (hegel_resolve_options (NULL, &r) == 0 && is_ci (&r), "GITHUB_ACTIONS=true: ci too");
  setenv ("GITHUB_ACTIONS", "false", 1);
  check (hegel_resolve_options (NULL, &r) == 0 && is_development (&r),
         "GITHUB_ACTIONS=false: development");
  unsetenv ("GITHUB_ACTIONS");
  check (hegel_resolve_options (&(hegel_run_options){ .profile = "ci" }, &r) == 0 && is_ci (&r),
         "off CI: the ci profile by name");
  check (hegel_resolve_options (NULL, &r) == 0 && is_development (&r),
         "off CI again: development again");

  /* precedence */
  setenv ("HEGEL_TEST_CASES", "15", 1);
  check (cases_of (NULL) == 15, "HEGEL_TEST_CASES is seen");
  check (cases_of (&(hegel_run_options){ .settings = "test_cases=12" }) == 12,
         "the settings string wins over the environment");
  check (cases_of (&(hegel_run_options){ .settings = "test_cases=12", .test_cases = 9 }) == 9,
         "the typed field wins over both");
  unsetenv ("HEGEL_TEST_CASES");

  check (hegel_register_profile ("resolve_p", &(hegel_run_options){
           .test_cases = 7, .timeout_ms = 250, .derandomize = HEGEL_ON }) == 0,
         "a profile is registered");
  check (hegel_resolve_options (&(hegel_run_options){ .profile = "resolve_p" }, &r) == 0
         && r.test_cases == 7 && r.timeout_ms == 250 && r.derandomize == HEGEL_ON
         && r.profile && strcmp (r.profile, "resolve_p") == 0,
         "a named profile: its cases, its timeout, its settings, its name kept");
  setenv ("HEGEL_C_TIMEOUT_MS", "0", 1);
  check (hegel_resolve_options (&(hegel_run_options){ .profile = "resolve_p" }, &r) == 0
         && r.timeout_ms == HEGEL_OFF, "HEGEL_C_TIMEOUT_MS=0: no deadline, over the profile's");
  unsetenv ("HEGEL_C_TIMEOUT_MS");

  /* every typed field comes back */
  {
    hegel_run_options o = {
      .test_cases = 33, .has_seed = 1, .seed = 0xC0FFEEull,
      .suppress_health = HEGEL_SUPPRESS_TOO_SLOW | HEGEL_SUPPRESS_FILTER_TOO_MUCH,
      .skip_phases = HEGEL_SKIP_SHRINK | HEGEL_SKIP_TARGET, .report_multiple = 1,
      .derandomize = HEGEL_OFF, .stop_on_first_failure = HEGEL_OFF,
      .show_statistics = HEGEL_ON, .print_blob = HEGEL_OFF, .unbounded_choices = HEGEL_ON,
      .backend = HEGEL_BACKEND_URANDOM, .nondeterminism = HEGEL_NONDETERMINISM_ERROR,
      .test_file = "somewhere.c", .test_line = 12, .test_function = "test_x",
      .timeout_ms = HEGEL_OFF,
    };
    check (hegel_resolve_options (&o, &r) == 0, "typed fields: resolved");
    check (r.test_cases == 33 && r.has_seed && r.seed == 0xC0FFEEull, "typed fields: cases and seed");
    check (r.suppress_health == o.suppress_health && r.skip_phases == o.skip_phases
           && r.report_multiple == 1, "typed fields: health checks, phases, report_multiple");
    check (r.derandomize == HEGEL_OFF && r.stop_on_first_failure == HEGEL_OFF
           && r.show_statistics == HEGEL_ON && r.print_blob == HEGEL_OFF
           && r.unbounded_choices == HEGEL_ON, "typed fields: the five tri-states");
    check (r.backend == HEGEL_BACKEND_URANDOM && r.nondeterminism == HEGEL_NONDETERMINISM_ERROR
           && r.timeout_ms == HEGEL_OFF, "typed fields: backend, strictness, no deadline");
    check (r.test_file == o.test_file && r.test_line == 12 && r.test_function == o.test_function,
           "typed fields: the test location, as given");
  }
  setenv ("HEGEL_REPORT_MULTIPLE_FAILURES", "1", 1);
  check (hegel_resolve_options (NULL, &r) == 0 && r.report_multiple == 1,
         "HEGEL_REPORT_MULTIPLE_FAILURES is seen");
  unsetenv ("HEGEL_REPORT_MULTIPLE_FAILURES");

  /* what it says is what runs */
  for (int use_fork = 0; use_fork <= 1; use_fork ++) {
    const char *      m = use_fork ? "fork" : "nofork";
    hegel_run_options o = { .profile = "resolve_p", .settings = "test_cases=23" };
    char              what[128];
    int               rc, n;
    uint64_t          fp;

    rc = hegel_resolve_options (&o, &r);
    snprintf (what, sizeof what, "[%s] a run executes the resolved number of cases", m);
    check (rc == 0 && r.test_cases == 23 && observe (&o, use_fork) == 0
           && obs->n_calls == 23, what);
    n = obs->n_calls;
    fp = obs->fingerprint;
    snprintf (what, sizeof what, "[%s] a run given the resolved options draws the same", m);
    check (observe (&r, use_fork) == 0 && obs->n_calls == n && obs->fingerprint == fp, what);

    o = (hegel_run_options){ .test_cases = 40, .has_seed = 1, .seed = 77 };
    rc = hegel_resolve_options (&o, &r);
    snprintf (what, sizeof what, "[%s] the same with a seed and no profile", m);
    check (rc == 0 && observe (&o, use_fork) == 0 && (fp = obs->fingerprint, obs->n_calls == 40)
           && observe (&r, use_fork) == 0 && obs->n_calls == 40 && obs->fingerprint == fp, what);

    snprintf (what, sizeof what, "[%s] inside a test case: a health failure", m);
    rc = quietly (use_fork ? do_run_fork : do_run_nofork, NULL, (void *) test_resolves_in_a_case,
                  err, sizeof err);
    check (rc == 1 && strstr (err, "Health check failure")
           && strstr (err, "hegel_resolve_options inside a test case"), what);
  }

  /* the state of the moment */
  check (cases_of (NULL) == 100, "before hegel_set_default_profile: the engine default");
  hegel_set_default_profile ("resolve_p");
  check (cases_of (NULL) == 7, "after it: the default profile's cases");
  check (hegel_resolve_options (NULL, &r) == 0 && r.timeout_ms == 250 && r.profile == NULL,
         "... and its timeout, with no profile named");
  hegel_set_default_profile (NULL);
  check (cases_of (NULL) == 100, "cleared: the engine default again");

  /* errors */
  memset (&r, 0x55, sizeof r);
  r2 = r;
  check (quietly (do_resolve, &(hegel_run_options){ .profile = "no_such_profile" }, &r,
                  err, sizeof err) == 1 && strstr (err, "no_such_profile"),
         "an unknown profile: 1, with the run's message");
  check (quietly (do_resolve, &(hegel_run_options){ .settings = "test_cases" }, &r,
                  err, sizeof err) == 1 && strstr (err, "not key=value"),
         "a bad settings string: 1, with the run's message");
  check (memcmp (&r, &r2, sizeof r) == 0, "... and *out untouched");
  check (hegel_resolve_options (NULL, NULL) == 0, "a NULL out only checks the options");

  if (failures) {
    fprintf (stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  return 0;
}
