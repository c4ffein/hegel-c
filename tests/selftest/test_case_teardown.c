/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** Test: hegel_set_case_teardown — the hook runs once after every test
** case that ended in an orderly way, in the process that ran the test
** function, before the case's hegel_alloc blocks are freed and after a
** state machine's own teardown.
**
** Layer 1: a handle table, the kind of global state a C library keeps:
**          reg_open () takes one of REG_SLOTS slots and reg_close ()
**          gives it back.  The deliberate bug: an off-by-one in
**          reg_open's range check makes it report failure for the last
**          slot, after taking it (the failing property below).  And a
**          caller that stops at an error leaves its handles open, as
**          callers do.
** Layer 2: bodies that open handles and end every way a case can end
**          (return, hegel_assume, a failed HEGEL_ASSERT, an overrun
**          while the failure shrinks, hegel_health_fail, a crash), with
**          a setup hook that counts cases and a teardown hook that
**          closes every handle.  Counters live in memory shared with
**          the fork children (selftest_shared.h).
** Layer 3: each check is one run, under the nofork and the fork runners:
**   - cases that return or assume: one teardown per case, each in the
**     process that ran the body, each seeing the body's hegel_alloc
**     block; under nofork no handle is ever left for the next case;
**   - a failing property (shrinking included, overruns among its
**     executions): one teardown per case;
**   - a health failure: the teardown still runs;
**   - a setup hook that fails the case itself: the teardown still runs;
**   - a crash: under the fork runner the crashed cases get no teardown
**     (the child is gone), every other case does; under nofork with the
**     crash in a HEGEL_ISOLATED block every case gets one, in the
**     runner, none in the block's child;
**   - a state machine: its own teardown runs first, once per case;
**   - a state machine whose cases are discarded mid-sequence (an
**     invariant that assumes): its own teardown still runs once per
**     case, and so does the hook;
**   - hegel_set_case_teardown (NULL): no teardown, and what it was for
**     shows: under nofork the handles leak from case to case until the
**     first property fails.
**
** Expected: EXIT 0.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hegel_c.h"
#include "selftest_shared.h"

/* ---- Layer 1: function under test ---- */

#define REG_SLOTS 4

static int reg_used[REG_SLOTS];

/* Take a free slot; returns its index, or -1 when the table is full. */
static int reg_open (void)
{
  for (int i = 0; i < REG_SLOTS; i++)
    if (!reg_used[i]) {
      reg_used[i] = 1;
      if (i >= REG_SLOTS - 1) return -1;      /* BUG: should be i >= REG_SLOTS */
      return i;
    }
  return -1;
}

static void reg_close (int h)
{
  if (h >= 0 && h < REG_SLOTS) reg_used[h] = 0;
}

static int reg_count (void)
{
  int n = 0;
  for (int i = 0; i < REG_SLOTS; i++) n += reg_used[i];
  return n;
}

static void reg_close_all (void)
{
  memset (reg_used, 0, sizeof reg_used);
}

/* ---- Layer 2: hooks and bodies ---- */

typedef struct {
  int setups;
  int bodies;             /* test functions entered */
  int ended;              /* ... that got to a return, an assume, an assert or a crash */
  int crashes;            /* bodies about to crash */
  int teardowns;
  int wrong_process;      /* teardowns in another process than the body's */
  int blocks_seen;        /* teardowns that could still read the body's hegel_alloc block */
  int leftover;           /* cases that started with handles open */
  int after_machine;      /* teardowns that ran after the state machine's own */
  int machine_after;      /* state machine teardowns that ran after the case teardown */
  int machine_torn;       /* state machine teardowns */
  int discards;           /* machine cases about to be discarded by an invariant */
} Counts;

#define MAGIC 0x7ea4d0b1

static Counts * g_counts;         /* shared with fork children; one per run */
static pid_t    g_body_pid;       /* the rest: this process's view of its current case */
static int *    g_block;
static int      g_machine_torn;
static int      g_case_torn;
static int      g_gives_up;       /* inv_gives_up: 0 not drawn yet, 1 gives up, 2 goes on */

static void case_setup (void)
{
  g_counts->setups ++;
  if (reg_count () != 0) g_counts->leftover ++;
  g_body_pid = 0;
  g_block = NULL;
  g_machine_torn = 0;
  g_case_torn = 0;
  g_gives_up = 0;
}

/* A setup hook that cannot set up: the case fails before its body. */
static void case_setup_fails (void)
{
  case_setup ();
  g_body_pid = getpid ();           /* no body: the process the case ended in */
  hegel_fail ("test_case_teardown: the setup hook failed");
}

static void case_teardown (void)
{
  g_counts->teardowns ++;
  if (g_body_pid != getpid ()) g_counts->wrong_process ++;
  if (g_block && *g_block == MAGIC) g_counts->blocks_seen ++;
  if (g_machine_torn) g_counts->after_machine ++;
  g_case_torn = 1;
  reg_close_all ();
}

static void enter (hegel_testcase * tc)
{
  g_counts->bodies ++;
  g_body_pid = getpid ();
  g_block = hegel_alloc (tc, sizeof *g_block);
  *g_block = MAGIC;
}

/* Opens up to 2 handles (never the buggy last slot) and ends by a return
** with the handles closed, a return with them open, or an assume. */
static void test_mixed (hegel_testcase * tc)
{
  enter (tc);
  int n = hegel_draw_int (tc, 0, 2);
  int how = hegel_draw_int (tc, 0, 2);
  int h[2];
  for (int i = 0; i < n; i++) {
    h[i] = reg_open ();
    HEGEL_ASSERT (h[i] >= 0, "open %d of %d failed", i + 1, n);
  }
  g_counts->ended ++;
  hegel_assume (tc, how != 2);
  if (how == 0)
    for (int i = 0; i < n; i++) reg_close (h[i]);
}

/* Opens as many handles as a drawn list has elements: the last slot's
** bug fails it, with the earlier handles open.  The smallest failure
** has REG_SLOTS elements; shrinking deletes elements, and a replay of a
** shortened case runs out of choices mid-list (an overrun). */
static void test_fails (hegel_testcase * tc)
{
  enter (tc);
  int n = hegel_draw_int (tc, 0, REG_SLOTS);
  for (int i = 0; i < n; i++) {
    int tag = hegel_draw_int (tc, 0, 1000);
    int h = reg_open ();
    if (h < 0) g_counts->ended ++;
    HEGEL_ASSERT (h >= 0, "open %d of %d failed (tag %d)", i + 1, n, tag);
  }
  g_counts->ended ++;
}

static void test_health (hegel_testcase * tc)
{
  enter (tc);
  (void) reg_open ();
  g_counts->ended ++;
  hegel_health_fail ("test_case_teardown: a deliberate health failure");
}

/* The code under test "crashes" once two handles are open. */
static void use_handles (int n)
{
  for (int i = 0; i < n; i++) (void) reg_open ();
  if (reg_count () >= 2) abort ();
}

static void test_crash_fork (hegel_testcase * tc)
{
  enter (tc);
  int n = hegel_draw_int (tc, 0, 2);
  g_counts->ended ++;
  if (n >= 2) g_counts->crashes ++;
  use_handles (n);
}

static void test_crash_isolated (hegel_testcase * tc)
{
  enter (tc);
  int n = hegel_draw_int (tc, 0, 2);
  g_counts->ended ++;
  if (n >= 2) g_counts->crashes ++;
  HEGEL_ISOLATED (tc) {
    use_handles (n);
  }
}

/* A state machine over the table: open and close, never the last slot. */
static void * machine_setup (void)
{
  g_counts->bodies ++;
  g_body_pid = getpid ();
  return calloc (REG_SLOTS, sizeof (int));
}

static void machine_teardown (void * state)
{
  g_counts->machine_torn ++;
  if (g_case_torn) g_counts->machine_after ++;
  g_machine_torn = 1;
  free (state);
}

static void rule_open (void * state, hegel_testcase * tc)
{
  int * held = state;
  (void) tc;
  if (reg_count () < REG_SLOTS - 1) held[reg_open ()] = 1;
}

static void rule_close (void * state, hegel_testcase * tc)
{
  int * held = state;
  int h = hegel_draw_int (tc, 0, REG_SLOTS - 1);
  if (held[h]) {
    reg_close (h);
    held[h] = 0;
  }
}

static void inv_count (const void * state, hegel_testcase * tc)
{
  const int * held = state;
  int n = 0;
  (void) tc;
  for (int i = 0; i < REG_SLOTS; i++) n += held[i];
  HEGEL_ASSERT (n == reg_count (), "model holds %d handles, the table %d", n, reg_count ());
}

/* A caller that gives up: about one case in four is abandoned at its
** first open handle, handle open, state not freed.  Which cases is a draw
** of the case's own, made once (on the initial state), so the share of
** discards does not depend on which rules the engine enables. */
static void inv_gives_up (const void * state, hegel_testcase * tc)
{
  (void) state;
  if (!g_gives_up) g_gives_up = hegel_draw_int (tc, 0, 3) == 0 ? 1 : 2;
  if (g_gives_up == 1 && reg_count () >= 1) {
    g_counts->discards ++;
    hegel_assume (tc, 0);
  }
}

/* ---- Layer 3: runner ---- */

static int failures;

static void check (int ok, const char * mode, const char * what)
{
  printf ("  [%-6s] %-66s %s\n", mode, what, ok ? "ok" : "FAILED");
  if (!ok) failures ++;
}

/* One run, its report silenced; the counts are in *g_counts afterwards. */
static int run (void (*fn) (hegel_testcase *), int use_fork, uint64_t test_cases)
{
  hegel_run_options o = { .test_cases = test_cases };
  int saved_out = dup (1), saved_err = dup (2);
  FILE * null = fopen ("/dev/null", "w");

  g_counts = selftest_shared (sizeof *g_counts);
  fflush (stdout);
  fflush (stderr);
  if (null) {
    dup2 (fileno (null), 1);
    dup2 (fileno (null), 2);
  }
  int rc = use_fork ? hegel_run_test_with (fn, &o) : hegel_run_test_nofork_with (fn, &o);
  fflush (stdout);
  fflush (stderr);
  dup2 (saved_out, 1);
  dup2 (saved_err, 2);
  close (saved_out);
  close (saved_err);
  if (null) fclose (null);
  reg_close_all ();                     /* a cleared hook's leftovers, a health failure's */
  return rc;
}

static void check_mode (int use_fork)
{
  const char * m = use_fork ? "fork" : "nofork";
  const Counts * c;
  int rc;

  hegel_set_case_setup (case_setup);
  hegel_set_case_teardown (case_teardown);

  rc = run (test_mixed, use_fork, 200);
  c = g_counts;
  check (rc == 0 && c->setups >= 200 && c->bodies == c->setups, m, "return / assume: the run passes");
  check (c->teardowns == c->setups, m, "return / assume: one teardown per case");
  check (c->wrong_process == 0, m, "return / assume: in the process that ran the body");
  check (c->blocks_seen == c->teardowns, m, "return / assume: before the hegel_alloc blocks are freed");
  check (c->leftover == 0, m, "return / assume: no handle left for the next case");

  rc = run (test_fails, use_fork, 1000);
  c = g_counts;
  check (rc == 1 && c->bodies == c->setups, m, "failing property: the run fails");
  check (c->ended < c->bodies, m, "failing property: some executions were overruns");
  check (c->teardowns == c->setups && c->wrong_process == 0, m,
         "failing property: one teardown per case, shrinking included");
  check (c->leftover == 0, m, "failing property: no handle left for the next case");

  rc = run (test_health, use_fork, 10);
  c = g_counts;
  check (rc == 1 && c->setups == 1, m, "health failure: the run stops at its first case");
  check (c->teardowns == 1 && c->wrong_process == 0, m, "health failure: the teardown ran");

  hegel_set_case_setup (case_setup_fails);
  rc = run (test_mixed, use_fork, 10);
  hegel_set_case_setup (case_setup);
  c = g_counts;
  check (rc == 1 && c->setups > 0 && c->bodies == 0, m, "failing setup hook: the run fails, no body runs");
  check (c->teardowns == c->setups && c->wrong_process == 0, m, "failing setup hook: the teardown ran");

  rc = run (use_fork ? test_crash_fork : test_crash_isolated, use_fork, 200);
  c = g_counts;
  check (rc == 1 && c->crashes > 0, m, "crash: the run fails");
  if (use_fork)
    check (c->teardowns == c->setups - c->crashes, m,
           "crash: no teardown for a crashed case, one for every other");
  else
    check (c->teardowns == c->setups, m,
           "crash in HEGEL_ISOLATED: one teardown per case, none in the block's child");
  check (c->wrong_process == 0, m, "crash: teardowns in the process that ran the body");

  {
    hegel_state_machine * sm = hegel_state_machine_new (machine_setup, machine_teardown);
    hegel_state_machine_add_rule (sm, "open", rule_open);
    hegel_state_machine_add_rule (sm, "close", rule_close);
    hegel_state_machine_add_invariant (sm, "count", inv_count);
    g_counts = selftest_shared (sizeof *g_counts);
    if (use_fork)
      hegel_state_machine_run_n (sm, 50);       /* exits non-zero if the machine fails */
    else
      hegel_state_machine_run_nofork_n (sm, 50);
    hegel_state_machine_free (sm);
    c = g_counts;
    check (c->teardowns == c->setups && c->setups >= 50 && c->wrong_process == 0, m,
           "state machine: one teardown per case");
    check (c->machine_torn == c->bodies && c->machine_after == 0
           && c->after_machine == c->teardowns, m,
           "state machine: its own teardown runs first, once per case");
    check (c->leftover == 0, m, "state machine: no handle left for the next case");
  }

  {
    hegel_state_machine * sm = hegel_state_machine_new (machine_setup, machine_teardown);
    hegel_state_machine_add_rule (sm, "open", rule_open);
    hegel_state_machine_add_rule (sm, "close", rule_close);
    hegel_state_machine_add_invariant (sm, "count", inv_count);
    hegel_state_machine_add_invariant (sm, "gives up", inv_gives_up);
    g_counts = selftest_shared (sizeof *g_counts);
    if (use_fork)
      hegel_state_machine_run_n (sm, 50);
    else
      hegel_state_machine_run_nofork_n (sm, 50);
    hegel_state_machine_free (sm);
    c = g_counts;
    check (c->discards > 0 && c->setups > 50, m, "discarded machine cases: there were some");
    check (c->machine_torn == c->bodies && c->bodies == c->setups, m,
           "discarded machine cases: the machine's teardown ran for every case");
    check (c->teardowns == c->setups && c->after_machine == c->teardowns
           && c->machine_after == 0 && c->wrong_process == 0, m,
           "discarded machine cases: then the case teardown, once per case");
    check (c->leftover == 0, m, "discarded machine cases: no handle left for the next case");
  }

  hegel_set_case_teardown (NULL);
  rc = run (test_mixed, use_fork, 200);
  c = g_counts;
  check (c->setups > 0 && c->teardowns == 0, m, "hegel_set_case_teardown (NULL): no teardown");
  if (use_fork)
    check (rc == 0 && c->leftover == 0, m, "... each child starts from the runner's empty table");
  else
    check (rc == 1 && c->leftover > 0, m, "... handles leak from case to case: the property fails");
  hegel_set_case_setup (NULL);
}

int main (void)
{
  printf ("Case teardown...\n");
  check_mode (0);
  check_mode (1);
  if (failures) {
    fprintf (stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  return 0;
}
