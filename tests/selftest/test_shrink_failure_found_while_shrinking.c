/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** Test: a failure first met while shrinking another one is shrunk too.
**
** hegel-c runs report one failure (report_multiple_failures off): the
** engine shrinks only the failure with the smallest example.  Shrinking
** it can run into a *different* failure with a smaller example than any
** seen so far — that one is then the failure reported, so it must be
** shrunk as well, not reported as stumbled upon.
**
** Layer 1: classify(x) on x in [0, 10000] — "large" for x >= 1000,
**          "small" for 100 < x < 1000, fine otherwise.  The two are two
**          distinct HEGEL_ASSERTs, so two origins (two bugs) to the
**          engine.  Most of the range is "large", so the first failure
**          found is (almost always) large, and "small" is first reached
**          while shrinking it.
** Layer 2: the first failing execution records {which, x} in memory
**          shared with the fork children (selftest_shared.h).  The
**          reported failure is read from the report itself, its
**          "message:" line.  (Not from the last failing execution: the
**          engine's final replays come in the order of the failures'
**          origin strings, so which one is last depends on the line
**          numbers of the two asserts — ":99" sorts after ":100".)
**
** Expected: the reported failure is "small" at x = 101.
** Port of libhegel's
**   one_reported_failure_shrinks_a_smaller_failure_found_while_shrinking
** (libhegel/tests/embedded/native/test_runner_tests.rs, added in 0.48.0;
** on 0.47.x the small failure is reported unshrunk).
**
** The engine favours small values, so a third to a half of seeds find
** the small failure first and never exercise the path; main then tries
** the next seed, up to MAX_ATTEMPTS.  Each attempt fixes its seed
** (HEGEL_SEED=k, HEGEL_DERANDOMIZE=false — the env wins over the
** engine's `ci` profile, which derandomizes and would make every
** attempt the same run), so the test is deterministic everywhere.
**
** Test status: TESTS_PASS — main exits 0 iff, in the first run whose
** first failure was large, the reported failure is small at x = 101.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hegel_c.h"
#include "selftest_shared.h"

/* ---- Layer 1: the function under test ---- */

enum { FINE = 0, SMALL = 1, LARGE = 2 };

#define MAX_ATTEMPTS   30

static
int
classify (
int                 x)
{
  if (x >= 1000)
    return (LARGE);
  if (x > 100)
    return (SMALL);
  return (FINE);
}

/* ---- What the forked children saw ---- */

typedef struct {
  int                 which;
  int                 x;
} Probe;

typedef struct {
  int                 failed;           /* some execution failed */
  Probe               first;            /* the first failing execution */
} Seen;

static Seen *         seen;             /* shared with the fork children; one per attempt */

/* ---- Layer 2: hegel test ---- */

static
void
test_two_failures (
hegel_testcase *    tc)
{
  int                 x;
  Probe               p;

  x = hegel_draw_int (tc, 0, 10000);
  p.which = classify (x);
  p.x = x;
  if (p.which != FINE) {
    if (!seen->failed)
      seen->first = p;
    seen->failed = 1;
  }
  HEGEL_ASSERT (p.which != LARGE, "large failure: x=%d", x);
  HEGEL_ASSERT (p.which != SMALL, "small failure: x=%d", x);
}

/* ---- Layer 3: runner ---- */

/* One run.  Its report goes to stderr as usual, and the text of its
** "message:" line (the failure the run reported) to `msg`. */
static
int
run_reporting (
char *              msg,
size_t              cap)
{
  FILE *              tmp = tmpfile ();
  int                 saved = dup (2);
  char                line[2048];
  int                 rc;

  msg[0] = 0;
  if (tmp == NULL)
    return (0);
  fflush (stderr);
  dup2 (fileno (tmp), 2);
  rc = hegel_run_test_result (test_two_failures);
  fflush (stderr);
  dup2 (saved, 2);
  close (saved);
  rewind (tmp);
  while (fgets (line, sizeof (line), tmp) != NULL) {
    fputs (line, stderr);
    if (strncmp (line, "message: ", 9) == 0) {
      size_t            n = strcspn (line + 9, "\n");

      if (n >= cap)
        n = cap - 1;
      memcpy (msg, line + 9, n);
      msg[n] = 0;
    }
  }
  fclose (tmp);
  return (rc);
}

int
main (void)
{
  Probe               first;
  char                reported[256];
  int                 attempt;

  printf ("Shrinking a failure found while shrinking another...\n");
  for (attempt = 1; attempt <= MAX_ATTEMPTS; attempt ++) {
    char              seed[32];

    snprintf (seed, sizeof (seed), "%d", attempt);
    setenv ("HEGEL_SEED", seed, 1);
    setenv ("HEGEL_DERANDOMIZE", "false", 1);
    seen = selftest_shared (sizeof (*seen));
    if (run_reporting (reported, sizeof (reported)) == 0) {
      fprintf (stderr, "FAIL: the run found no failure\n");
      return (1);
    }
    if (!seen->failed) {
      fprintf (stderr, "FAIL: no failing execution recorded\n");
      return (1);
    }
    first = seen->first;
    if (first.which == LARGE)
      break;
    printf ("  seed %d: first failure already small (x=%d), path not exercised — "
            "next seed\n", attempt, first.x);
  }
  if (attempt > MAX_ATTEMPTS) {
    fprintf (stderr, "INCONCLUSIVE: no seed of 1..%d found the large failure first\n",
             MAX_ATTEMPTS);
    return (1);
  }
  printf ("  first failure: large at x=%d; reported: %s\n", first.x, reported);
  if (strcmp (reported, "small failure: x=101") != 0) {
    fprintf (stderr, "FAIL: expected the reported failure to be small at x=101\n");
    return (1);
  }
  return (0);
}
