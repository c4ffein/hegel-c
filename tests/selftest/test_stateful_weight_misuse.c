/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* A rule weight that is not finite and positive is a health failure when
** the machine runs (the test setup is broken, not the code under test),
** with the engine's message naming the rule and the weight.
**
** Three layers:
**   1. Function under test  — a counter (counter_bump / counter_reset),
**      and observed_ratio (), which derives a rule's weight from how
**      often an operation was seen in a trace: 0 / 0 for an operation
**      that never was
**   2. Hegel test           — a two-rule machine; `reset` gets the weight
**      of an operation the trace doesn't hold, NaN
**   3. Makefile runner      — TESTS_HEALTH: exit non-zero with "Health
**      check failure" in the output (hegel_state_machine_run_n exits 1) */

#include "hegel_c.h"

#include <stdio.h>
#include <stdlib.h>

/* ---- Layer 1: functions under test ---- */

typedef struct {
  unsigned value;
} counter;

static void counter_bump (counter * c)
{
  c->value++;
}

static void counter_reset (counter * c)
{
  c->value = 0;
}

/* How often an operation ran in a recorded trace, relative to the
** others: the weight to replay it with. */
static double observed_ratio (long times_seen, long other_operations)
{
  return (double) times_seen / (double) other_operations;   /* BUG: 0 / 0 is NaN */
}

/* ---- Layer 2: the state machine ---- */

static void * machine_setup (void)
{
  return calloc (1, sizeof (counter));
}

static void machine_teardown (void * state)
{
  free (state);
}

static void rule_bump (void * state, hegel_testcase * tc)
{
  (void) tc;
  counter_bump (state);
}

static void rule_reset (void * state, hegel_testcase * tc)
{
  (void) tc;
  counter_reset (state);
}

/* ---- Layer 3: runner (see Makefile TESTS_HEALTH) ---- */

int main (void)
{
  hegel_state_machine * sm = hegel_state_machine_new (machine_setup, machine_teardown);
  hegel_state_machine_add_rule_with (sm, "bump", rule_bump,
                                     &(hegel_rule_options){ .weight = 4 });
  hegel_state_machine_add_rule_with (sm, "reset", rule_reset,
                                     &(hegel_rule_options){ .weight = observed_ratio (0, 0) });
  hegel_state_machine_run_n (sm, 50);   /* exits 1: the health failure */
  hegel_state_machine_free (sm);
  printf ("a NaN weight was accepted\n");
  return 0;
}
