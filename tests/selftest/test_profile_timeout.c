/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** Test: a profile registered with hegel_register_profile carries its
** timeout_ms, and the timeout keeps its place in the precedence
** (profile < the run's own timeout_ms < HEGEL_C_TIMEOUT_MS).
**
** Layer 1: settle() polls a (simulated) device until it is ready, which
**          takes the device's latency.  It has no bound on the wait, so
**          a slow device stalls the caller: what a timeout is for.
** Layer 2: one case settles a device SLOW_MS (200 ms) slow.  Under the
**          default timeout (10 s) the case passes; under a QUICK_MS
**          (50 ms) timeout it is killed and the run fails with
**          "timed out after 50 ms".  Fork mode times the case, nofork
**          mode the HEGEL_ISOLATED block around settle().
** Layer 3: each check is one run, in both modes, its report captured:
**   - no profile: passes;
**   - the profile "quick" (timeout_ms = 50) named in the options:
**     killed at 50 ms;
**   - the run's own timeout_ms (5 s, or HEGEL_OFF) wins over "quick";
**   - a profile registered from "quick" inherits its timeout, unless it
**     sets its own (HEGEL_OFF: no deadline);
**   - "quick" as the default profile (hegel_set_default_profile, or
**     HEGEL_DEFAULT_PROFILE) reaches the runs without options; `base`
**     bypasses it; a profile registered meanwhile snapshots it;
**   - HEGEL_C_TIMEOUT_MS wins over the profile and over the typed field.
**
** Every run has one test case and no shrinking (HEGEL_TEST_CASES=1,
** HEGEL_PHASES=generate): a passing run costs SLOW_MS, a killed one
** QUICK_MS per execution (the case, then its final replay).
**
** Expected: EXIT 0.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "hegel_c.h"

#define SLOW_MS     200
#define QUICK_MS    50
#define PATIENT_MS  5000

/* ---- Layer 1: function under test ---- */

/* Polls until the device has had `latency_ms` to get ready; returns the
** number of polls.  BUG: no bound on the wait. */
static
int
settle (
int                 latency_ms)
{
  struct timespec     start, now, nap = { 0, 1000000 };
  long                elapsed_ms;
  int                 polls = 0;

  clock_gettime (CLOCK_MONOTONIC, &start);
  do {
    nanosleep (&nap, NULL);
    polls ++;
    clock_gettime (CLOCK_MONOTONIC, &now);
    elapsed_ms = (long) (now.tv_sec - start.tv_sec) * 1000
               + (now.tv_nsec - start.tv_nsec) / 1000000;
  } while (elapsed_ms < latency_ms);
  return (polls);
}

/* ---- Layer 2: hegel tests ---- */

static
void
test_fork (
hegel_testcase *    tc)
{
  int                 jitter = hegel_draw_int (tc, 0, 20);
  int                 polls;

  polls = settle (SLOW_MS + jitter);
  HEGEL_ASSERT (polls >= 1, "settle: %d polls", polls);
}

static
void
test_isolated (
hegel_testcase *    tc)
{
  int                 jitter = hegel_draw_int (tc, 0, 20);

  HEGEL_ISOLATED (tc) {
    int               polls = settle (SLOW_MS + jitter);

    HEGEL_ASSERT (polls >= 1, "settle: %d polls", polls);
  }
}

/* ---- Layer 3: runner ---- */

static int            failures;

static
void
check (
int                 ok,
const char *        mode,
const char *        what)
{
  printf ("  [%-6s] %-62s %s\n", mode, what, ok ? "ok" : "FAILED");
  if (!ok)
    failures ++;
}

#define PASSED      0                   /* the run passed                        */
#define KILLED      1                   /* it failed, "timed out after 50 ms"    */
#define OTHER       2                   /* anything else                         */

/* One run (NULL options: the runner without options in fork mode, the
** defaults in nofork mode), its report captured. */
static
int
run (
const hegel_run_options *   o,
int                 use_fork)
{
  FILE *              tmp = tmpfile ();
  int                 saved_out = dup (1);
  int                 saved_err = dup (2);
  char                line[2048];
  char                want[64];
  int                 rc;
  int                 timed_out = 0;

  if (tmp == NULL)
    return (OTHER);
  fflush (stdout);
  fflush (stderr);
  dup2 (fileno (tmp), 1);
  dup2 (fileno (tmp), 2);
  if (use_fork)
    rc = o != NULL ? hegel_run_test_with (test_fork, o) : hegel_run_test_result (test_fork);
  else
    rc = hegel_run_test_nofork_with (test_isolated, o);
  fflush (stdout);
  fflush (stderr);
  dup2 (saved_out, 1);
  dup2 (saved_err, 2);
  close (saved_out);
  close (saved_err);
  snprintf (want, sizeof (want), "timed out after %d ms", QUICK_MS);
  rewind (tmp);
  while (fgets (line, sizeof (line), tmp) != NULL)
    if (strncmp (line, "message:", 8) == 0 && strstr (line, want) != NULL)
      timed_out ++;
  fclose (tmp);
  if (rc == 0)
    return (PASSED);
  return (timed_out == 1 ? KILLED : OTHER);
}

static
void
check_mode (
int                 use_fork)
{
  const char *        m = use_fork ? "fork" : "nofork";

  check (run (NULL, use_fork) == PASSED, m, "no profile: the default timeout, passes");

  {
    hegel_run_options o = { .profile = "quick" };
    check (run (&o, use_fork) == KILLED, m, "profile \"quick\": killed at its 50 ms");
    hegel_run_options p = { .profile = "quick", .timeout_ms = PATIENT_MS };
    check (run (&p, use_fork) == PASSED, m, "the run's own timeout_ms wins over the profile");
    hegel_run_options off = { .profile = "quick", .timeout_ms = HEGEL_OFF };
    check (run (&off, use_fork) == PASSED, m, "the run's own HEGEL_OFF wins over the profile");
  }

  {
    hegel_run_options o = { .profile = "quick_heir" };
    check (run (&o, use_fork) == KILLED, m, "a profile registered from \"quick\" inherits 50 ms");
    hegel_run_options off = { .profile = "quick_off" };
    check (run (&off, use_fork) == PASSED, m, "... unless it sets its own: HEGEL_OFF, no deadline");
  }

  {
    hegel_run_options one = { .test_cases = 1 };
    hegel_run_options base = { .profile = "base" };
    hegel_run_options made = { .profile = "made_under_quick" };

    check (hegel_set_default_profile ("quick") == 0, m, "hegel_set_default_profile (\"quick\")");
    check (run (NULL, use_fork) == KILLED, m, "default profile: a run without options is killed");
    check (run (&base, use_fork) == PASSED, m, "profile \"base\" bypasses the default profile");
    check (hegel_register_profile ("made_under_quick", &one) == 0, m,
           "register a profile while \"quick\" is the default");
    check (hegel_set_default_profile (NULL) == 0, m, "hegel_set_default_profile (NULL)");
    check (run (NULL, use_fork) == PASSED, m, "cleared: a run without options passes");
    check (run (&made, use_fork) == KILLED, m, "the profile registered meanwhile kept 50 ms");
  }

  {
    setenv ("HEGEL_DEFAULT_PROFILE", "quick", 1);
    check (run (NULL, use_fork) == KILLED, m, "HEGEL_DEFAULT_PROFILE=quick: killed");
    unsetenv ("HEGEL_DEFAULT_PROFILE");
  }

  {
    hegel_run_options o = { .profile = "quick" };
    hegel_run_options p = { .timeout_ms = PATIENT_MS };
    char              ms[16];

    snprintf (ms, sizeof (ms), "%d", PATIENT_MS);
    setenv ("HEGEL_C_TIMEOUT_MS", ms, 1);
    check (run (&o, use_fork) == PASSED, m, "HEGEL_C_TIMEOUT_MS wins over the profile");
    snprintf (ms, sizeof (ms), "%d", QUICK_MS);
    setenv ("HEGEL_C_TIMEOUT_MS", ms, 1);
    check (run (&p, use_fork) == KILLED, m, "HEGEL_C_TIMEOUT_MS wins over the typed field");
    unsetenv ("HEGEL_C_TIMEOUT_MS");
  }
}

int
main (void)
{
  hegel_run_options   quick = { .timeout_ms = QUICK_MS };
  hegel_run_options   heir = { .profile = "quick", .test_cases = 1 };
  hegel_run_options   off = { .profile = "quick", .timeout_ms = HEGEL_OFF };

  setenv ("HEGEL_TEST_CASES", "1", 1);
  setenv ("HEGEL_PHASES", "generate", 1);
  unsetenv ("HEGEL_DEFAULT_PROFILE");
  unsetenv ("HEGEL_C_TIMEOUT_MS");

  printf ("Timeouts in registered profiles...\n");
  check (hegel_register_profile ("quick", &quick) == 0, "-", "register \"quick\"");
  check (hegel_register_profile ("quick_heir", &heir) == 0, "-", "register \"quick_heir\"");
  check (hegel_register_profile ("quick_off", &off) == 0, "-", "register \"quick_off\"");

  check_mode (0);
  check_mode (1);

  if (failures) {
    fprintf (stderr, "%d check(s) failed\n", failures);
    return (1);
  }
  return (0);
}
