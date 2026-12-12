/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* The Antithesis fault pause: hegel_pause_faults / hegel_unpause_faults,
** and stateful invariants declared with .pause_faults, run the program
** ANTITHESIS_FAULT_CONTROL names with --pause before the check and
** --unpause after it, also when the check fails or the body crashes; and
** do nothing when the variable is unset.  Run PASSES (exit 0).
**
** Outside Antithesis there is no fault injector, so the test stands in
** for its control program with a script that logs how it was called.
**
** Three layers:
**   1. Functions under test — a two-account ledger: ledger_transfer ()
**      moves money and keeps the books balanced; ledger_split () pays an
**      amount out in two halves and loses a unit of every odd amount (the
**      bug); ledger_is_balanced () is the audit, the check that must not
**      see a half-applied fault
**   2. Hegel tests          — a state machine whose audit invariant is
**      declared with .pause_faults (every check bracketed, fork and
**      nofork); a property with nested pauses (one pair reaches the
**      program); a failing audit and a crash inside a pause (resumed all
**      the same); misuse: a resume with no pause, a control program that
**      fails
**   3. Makefile runner      — TESTS_PASS; main reads the script's log after
**      each run and exits 0 only if every expectation held */

#include "hegel_c.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ---- Layer 1: functions under test ---- */

typedef struct {
  long balance[2];
  long total;                          /* what the books say the two hold */
} ledger;

static void ledger_transfer (ledger * l, int from, long amount)
{
  if (amount > l->balance[from]) amount = l->balance[from];
  l->balance[from] -= amount;
  l->balance[1 - from] += amount;
}

/* Pay `amount` in, half to each account. */
static void ledger_split (ledger * l, long amount)
{
  l->balance[0] += amount / 2;
  l->balance[1] += amount / 2;         /* BUG: an odd amount's last unit goes nowhere */
  l->total += amount;
}

static bool ledger_is_balanced (const ledger * l)
{
  return l->balance[0] + l->balance[1] == l->total;
}

/* ---- Layer 2: tests ---- */

/* Audits made in this process (nofork runs: main compares them with the
** control program's log). */
static long n_audits;

static void * ledger_new (void)
{
  ledger * l = calloc (1, sizeof *l);
  if (!l) abort ();
  l->balance[0] = l->total = 1000;
  return l;
}

static void rule_transfer (void * state, hegel_testcase * tc)
{
  int from = hegel_draw_int (tc, 0, 1);
  ledger_transfer (state, from, hegel_draw_int (tc, 0, 2000));
}

static void inv_balanced (const void * state, hegel_testcase * tc)
{
  (void) tc;
  n_audits++;
  HEGEL_ASSERT (ledger_is_balanced (state), "the books don't balance");
}

static void inv_no_debt (const void * state, hegel_testcase * tc)
{
  const ledger * l = state;
  (void) tc;
  HEGEL_ASSERT (l->balance[0] >= 0 && l->balance[1] >= 0, "an account is overdrawn");
}

static hegel_state_machine * ledger_machine (void)
{
  hegel_state_machine * sm = hegel_state_machine_new (ledger_new, free);
  hegel_invariant_options paused = { .pause_faults = true };
  hegel_state_machine_add_rule (sm, "transfer", rule_transfer);
  hegel_state_machine_add_invariant_with (sm, "balanced", inv_balanced, &paused);
  hegel_state_machine_add_invariant (sm, "no_debt", inv_no_debt);   /* not paused */
  return sm;
}

/* Pauses nest: the audit pauses, and so does its caller. */
static void audit (hegel_testcase * tc, const ledger * l)
{
  hegel_pause_faults (tc);
  n_audits++;
  HEGEL_ASSERT (ledger_is_balanced (l), "the books don't balance");
  hegel_unpause_faults (tc);
}

static void prop_nested_pauses (hegel_testcase * tc)
{
  ledger l = { { 1000, 0 }, 1000 };
  ledger_transfer (&l, 0, hegel_draw_int (tc, 0, 2000));
  hegel_pause_faults (tc);
  audit (tc, &l);
  hegel_unpause_faults (tc);
}

/* The audit fails inside the pause for odd amounts: no hegel_unpause_faults. */
static void prop_split_balances (hegel_testcase * tc)
{
  ledger l = { { 0, 0 }, 0 };
  ledger_split (&l, hegel_draw_int (tc, 0, 1000));
  audit (tc, &l);
}

/* The same, as a crash: the body dies inside the pause. */
static void prop_split_or_die (hegel_testcase * tc)
{
  ledger l = { { 0, 0 }, 0 };
  ledger_split (&l, hegel_draw_int (tc, 0, 1000));
  hegel_pause_faults (tc);
  if (!ledger_is_balanced (&l)) abort ();
  hegel_unpause_faults (tc);
}

static void prop_resume_without_pause (hegel_testcase * tc)
{
  hegel_draw_int (tc, 0, 1);
  hegel_unpause_faults (tc);
}

static void prop_one_pause (hegel_testcase * tc)
{
  hegel_draw_int (tc, 0, 1);
  hegel_pause_faults (tc);
  hegel_unpause_faults (tc);
}

/* ---- Layer 3: runner (see Makefile TESTS_PASS) ---- */

static char dir[256], control[300], broken[300], log_path[300];

static void write_script (const char * path, const char * body)
{
  FILE * f = fopen (path, "w");
  if (!f) { perror (path); exit (2); }
  fprintf (f, "#!/bin/sh\n%s\n", body);
  fclose (f);
  chmod (path, 0700);
}

/* The stand-in control programs, made once: a fork-clean child runs
** main () again and finds them through the environment. */
static void make_control_programs (void)
{
  const char * made = getenv ("HEGEL_C_TEST_FAULT_DIR");
  if (!made) {
    const char * tmp = getenv ("TMPDIR");
    snprintf (dir, sizeof dir, "%s/hegel-c-fault-pause-XXXXXX", tmp && *tmp ? tmp : "/tmp");
    if (!mkdtemp (dir)) { perror (dir); exit (2); }
    setenv ("HEGEL_C_TEST_FAULT_DIR", dir, 1);
  } else {
    snprintf (dir, sizeof dir, "%s", made);
  }
  snprintf (control, sizeof control, "%s/control.sh", dir);
  snprintf (broken, sizeof broken, "%s/broken.sh", dir);
  snprintf (log_path, sizeof log_path, "%s/log", dir);
  if (!made) {
    char body[400];
    snprintf (body, sizeof body, "echo \"$1\" >> '%s'", log_path);
    write_script (control, body);
    write_script (broken, "exit 3");
  }
}

/* How many --pause / --unpause pairs the control program has logged, or
** -1 if its calls are not strictly pause, unpause, pause, unpause. */
static long logged_pairs (void)
{
  FILE * f = fopen (log_path, "r");
  if (!f) return 0;
  char line[64];
  long calls = 0;
  bool ok = true;
  while (fgets (line, sizeof line, f)) {
    if (strcmp (line, calls % 2 ? "--unpause\n" : "--pause\n") != 0) ok = false;
    calls++;
  }
  fclose (f);
  return ok && calls % 2 == 0 ? calls / 2 : -1;
}

/* One run's stderr, kept out of the test's output and returned. */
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
}

static int wrong;

static void expect (bool ok, const char * what)
{
  printf ("  %-66s %s\n", what, ok ? "ok" : "WRONG");
  if (!ok) wrong++;
}

int main (void)
{
  static char text[16384];
  hegel_run_options few = { .test_cases = 10 }, more = { .test_cases = 200 };
  long before, pairs, audits;
  int rc;

  make_control_programs ();
  setenv ("ANTITHESIS_FAULT_CONTROL", control, 1);

  /* A paused invariant: one pair per check, initial and final state included. */
  hegel_state_machine * sm = ledger_machine ();
  audits = n_audits;
  hegel_state_machine_run_nofork_n (sm, 5);
  pairs = logged_pairs ();
  printf ("stateful, nofork: %ld audits, %ld pairs logged\n", n_audits - audits, pairs);
  expect (n_audits - audits >= 10, "the paused invariant was checked");
  expect (pairs == n_audits - audits, "one --pause / --unpause pair around each check");

  before = pairs;
  hegel_state_machine_run_n (sm, 5);
  pairs = logged_pairs ();
  printf ("stateful, fork: %ld pairs logged\n", pairs - before);
  expect (pairs >= before + 10, "pairs logged for a forked body's checks");
  hegel_state_machine_free (sm);

  /* Nested pauses: only the outermost pair reaches the program. */
  before = pairs;
  audits = n_audits;
  rc = hegel_run_test_nofork_with (prop_nested_pauses, &few);
  pairs = logged_pairs ();
  printf ("nested pauses: %ld audits, %ld pairs logged\n", n_audits - audits, pairs - before);
  expect (rc == 0 && n_audits > audits, "the property passed");
  expect (pairs - before == n_audits - audits, "one pair per test case, not two");

  /* A check that fails inside the pause is resumed when its case ends. */
  before = pairs;
  audits = n_audits;
  capture_begin ();
  rc = hegel_run_test_nofork_with (prop_split_balances, &more);
  capture_end (text, sizeof text);
  pairs = logged_pairs ();
  printf ("failing audit, nofork: %ld audits, %ld pairs logged\n", n_audits - audits,
          pairs - before);
  expect (rc == 1 && strstr (text, "the books don't balance"), "the audit failed");
  expect (pairs - before == n_audits - audits, "every pause resumed, failed checks included");

  before = pairs;
  capture_begin ();
  rc = hegel_run_test_with (prop_split_balances, &more);
  capture_end (text, sizeof text);
  pairs = logged_pairs ();
  printf ("failing audit, fork: %ld pairs logged\n", pairs - before);
  expect (rc == 1 && pairs > before, "the audit failed, and every pause was resumed");

  before = pairs;
  capture_begin ();
  rc = hegel_run_test_with (prop_split_or_die, &more);
  capture_end (text, sizeof text);
  pairs = logged_pairs ();
  printf ("crash inside a pause, fork: %ld pairs logged\n", pairs - before);
  expect (rc == 1 && strstr (text, "crashed with signal") && pairs > before,
          "the body crashed, and every pause was resumed");

  /* Misuse: a resume with nothing to resume. */
  before = pairs;
  capture_begin ();
  rc = hegel_run_test_with (prop_resume_without_pause, &few);
  capture_end (text, sizeof text);
  expect (rc == 1 && strstr (text, "Health check failure: hegel-c: hegel_unpause_faults "
                                   "without a hegel_pause_faults"),
          "hegel_unpause_faults with no pause is a health failure");
  expect (logged_pairs () == before, "and never reaches the control program");

  /* A control program that fails: the engine says which, and how. */
  setenv ("ANTITHESIS_FAULT_CONTROL", broken, 1);
  capture_begin ();
  rc = hegel_run_test_nofork_with (prop_one_pause, &few);
  capture_end (text, sizeof text);
  expect (rc == 1 && strstr (text, "Health check failure: hegel-c: pause_faults rejected by "
                                   "the engine") && strstr (text, "exited with status 3"),
          "a failing control program is a health failure with its status");

  /* Outside Antithesis: no variable, nothing runs. */
  unsetenv ("ANTITHESIS_FAULT_CONTROL");
  rc = hegel_run_test_with (prop_nested_pauses, &few);
  rc += hegel_run_test_nofork_with (prop_one_pause, &few);
  expect (rc == 0 && logged_pairs () == before, "no ANTITHESIS_FAULT_CONTROL: both are no-ops");

  unlink (control);
  unlink (broken);
  unlink (log_path);
  rmdir (dir);
  printf ("%d expectations wrong\n", wrong);
  return wrong != 0;
}
