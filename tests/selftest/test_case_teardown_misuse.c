/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** Test: what a case teardown (hegel_set_case_teardown) may not do.  The
** test case is over when the hook runs and its verdict is settled, so an
** assertion, hegel_fail, hegel_assume or a draw inside it is a broken
** test setup: a health failure that stops the run, under both runners.
**
** Layer 1: a pool of buffers with a live count; pool_get () takes one,
**          pool_put () returns it.  No bug: the bodies below simply keep
**          one buffer, as a test that forgot to release would.
** Layer 2: a body that takes a buffer per case, with teardowns that
**   - assert the pool is empty (a leak check, in the wrong place),
**   - call hegel_fail,
**   - assume,
**   - draw from a test case pointer the body left in a global.
** Layer 3: every (teardown, runner) pair is one run, which must return 1
**          and print "Health check failure:" with the message that names
**          the teardown; hegel_health_fail in a teardown is allowed and
**          stops the run with its own message.
**
** Expected: EXIT non-zero, with "Health check failure" in the output
** (TESTS_HEALTH); exit 0 if any run did not end that way.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hegel_c.h"

/* ---- Layer 1: function under test ---- */

#define POOL_SIZE 8

static int pool_live;

static int pool_get (void)
{
  if (pool_live >= POOL_SIZE) return -1;
  return pool_live ++;
}

static void pool_put (void)
{
  if (pool_live > 0) pool_live --;
}

/* ---- Layer 2: the body and its teardowns ---- */

static hegel_testcase * g_tc;

static void test_keeps_a_buffer (hegel_testcase * tc)
{
  int want = hegel_draw_int (tc, 0, 3);
  g_tc = tc;
  HEGEL_ASSERT (pool_get () >= 0, "pool empty (wanted buffer %d)", want);
}

static void teardown_asserts (void)
{
  HEGEL_ASSERT (pool_live == 0, "%d buffer(s) leaked", pool_live);
}

static void teardown_fails (void)
{
  pool_put ();
  hegel_fail ("teardown: giving up");
}

static void teardown_assumes (void)
{
  pool_put ();
  hegel_assume (g_tc, 0);
}

static void teardown_draws (void)
{
  pool_put ();
  (void) hegel_draw_int (g_tc, 0, 10);
}

static void teardown_health (void)
{
  pool_put ();
  hegel_health_fail ("teardown: the pool is beyond repair");
}

/* ---- Layer 3: runner (see Makefile TESTS_HEALTH) ---- */

/* One run; its stderr is captured, searched for the health failure line
** that holds `want`, and passed on.  Returns 1 when the run failed that
** way. */
static int run (const char * name, void (*teardown) (void), int use_fork, const char * want)
{
  FILE * tmp = tmpfile ();
  int saved = dup (2);
  char line[2048];
  int found = 0;

  if (!tmp) return 0;
  pool_live = 0;
  hegel_set_case_teardown (teardown);
  fflush (stderr);
  dup2 (fileno (tmp), 2);
  int rc = use_fork ? hegel_run_test_with (test_keeps_a_buffer, NULL)
                    : hegel_run_test_nofork_with (test_keeps_a_buffer, NULL);
  fflush (stderr);
  dup2 (saved, 2);
  close (saved);
  hegel_set_case_teardown (NULL);
  rewind (tmp);
  while (fgets (line, sizeof line, tmp)) {
    if (strncmp (line, "Health check failure:", 21) == 0 && strstr (line, want)) found ++;
    fputs (line, stderr);
  }
  fclose (tmp);
  int ok = rc == 1 && found == 1;
  printf ("  %-16s (%s): %s\n", name, use_fork ? "fork" : "nofork", ok ? "health failure" : "UNEXPECTED");
  fflush (stdout);
  return ok;
}

int main (void)
{
  const char * verdict = "the case teardown (hegel_set_case_teardown) failed an assertion";
  const char * engine = "engine call from the case teardown";
  int ok = 1;

  printf ("Misuse of the case teardown...\n");
  for (int use_fork = 0; use_fork <= 1; use_fork ++) {
    ok &= run ("HEGEL_ASSERT", teardown_asserts, use_fork, verdict);
    ok &= run ("hegel_fail", teardown_fails, use_fork, verdict);
    ok &= run ("hegel_assume", teardown_assumes, use_fork, verdict);
    ok &= run ("a draw", teardown_draws, use_fork, engine);
    ok &= run ("hegel_health_fail", teardown_health, use_fork, "the pool is beyond repair");
  }
  return ok ? 1 : 0;
}
