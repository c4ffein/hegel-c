/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/* Weighted stateful rules (hegel_state_machine_add_rule_with): a weight
** biases which rule the engine picks, a zero weight (or no options at
** all) is the unweighted API pick for pick, and a weighted rule keeps its
** precondition.  Run PASSES (exit 0).
**
** What a weight is measured on.  Swarm testing disables each rule for
** whole stretches of a case whatever its weight, so over a run two rules
** share the steps about evenly at any weights (push took 48% to 61% of
** them at 1:1, 54% to 66% at 9:1, 47% to 61% at 1:9).  The weight shows
** among the rules that are enabled: a rule that just ran is enabled, so
** right after one step of each rule both are, and the next pick follows
** the weights.  The statistic is the share of pushes among those picks:
** 48% to 53% unweighted, 80% to 87% with push weighted 9:1 and 14% to 20%
** at 1:9 (40 seeds each, libhegel 0.53.5, 500 cases, 1500 to 5800 such
** picks a run).  The margins below are 7 points or more away from every
** one of those runs.
**
** Three layers:
**   1. Function under test  — a ring buffer of 8 ints (ring_push /
**      ring_pop), checked against a model FIFO
**   2. Hegel tests          — a two-rule machine, push and pop, each
**      always applicable (a refused push or pop is checked too); its
**      rules tally every pick in memory the runner can read
**   3. Makefile runner      — TESTS_PASS; main runs the machine nofork
**      at 1:1, 9:1 and 1:9 and checks the statistic; then, with one seed,
**      registers the rules four unweighted ways (the plain call, NULL
**      options, zero options, weight 1.0) and wants the same picks and
**      draws from each, in nofork and in fork mode, and the same picks
**      from the 9:1 machine in both modes; then runs weighted rules with
**      preconditions, whose bodies assert them */

#include "hegel_c.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

/* ---- Layer 1: the ring buffer under test ---- */

#define RING_CAP 8

typedef struct {
  int items[RING_CAP];
  int head, len;
} ring;

static bool ring_push (ring * q, int v)
{
  if (q->len == RING_CAP) return false;
  q->items[(q->head + q->len++) % RING_CAP] = v;
  return true;
}

static bool ring_pop (ring * q, int * v)
{
  if (q->len == 0) return false;
  *v = q->items[q->head];
  q->head = (q->head + 1) % RING_CAP;
  q->len--;
  return true;
}

/* ---- Layer 2: the state machine ---- */

enum { PUSH, POP };

/* What the rules record, for main.  In fork mode a rule runs in a child
** of the runner (forked, and in clean mode re-executed), so this is a
** shared mapping of an unlinked temporary file whose descriptor every
** child inherits; a re-executed child finds its number in the
** environment. */
typedef struct {
  long     picks[2];            /* steps of each rule                          */
  long     after_both[2];       /* ... of those, right after one step of each  */
  uint64_t hash;                /* FNV-1a of every pick and every drawn value  */
} tally;

#define TALLY_ENV "HEGEL_SELFTEST_WEIGHTS_FD"

static tally * seen;
static bool    seen_is_mine;    /* false in a fork-clean child replaying main () */

static void tally_open (void)
{
  const char * inherited = getenv (TALLY_ENV);
  int fd = inherited ? atoi (inherited) : -1;
  if (!inherited) {
    char path[] = "/tmp/hegel-selftest-weights-XXXXXX", number[16];
    fd = mkstemp (path);
    if (fd < 0 || unlink (path) != 0 || ftruncate (fd, sizeof (tally)) != 0) {
      perror ("tally file");
      exit (2);
    }
    snprintf (number, sizeof number, "%d", fd);
    setenv (TALLY_ENV, number, 1);
    seen_is_mine = true;
  }
  seen = mmap (NULL, sizeof *seen, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  if (seen == MAP_FAILED) {
    perror ("tally mmap");
    exit (2);
  }
}

static void mix (int v)
{
  for (int i = 0; i < 4; i++)
    seen->hash = (seen->hash ^ ((unsigned) v >> (8 * i) & 0xff)) * 1099511628211ull;
}

typedef struct {
  ring q;
  int  model[RING_CAP];         /* what the ring must hold, oldest first */
  int  model_len;
  int  last, before_last;       /* the rules of the two steps before this one */
} machine;

static void * machine_setup (void)
{
  machine * m = calloc (1, sizeof *m);
  if (!m) abort ();
  m->last = m->before_last = -1;
  return m;
}

static void machine_teardown (void * state)
{
  free (state);
}

static void picked (machine * m, int rule)
{
  seen->picks[rule]++;
  if (m->last >= 0 && m->before_last >= 0 && m->last != m->before_last) seen->after_both[rule]++;
  m->before_last = m->last;
  m->last = rule;
  mix (rule);
}

static void rule_push (void * state, hegel_testcase * tc)
{
  machine * m = state;
  picked (m, PUSH);
  int v = hegel_draw_int (tc, 0, 999);
  mix (v);
  bool pushed = ring_push (&m->q, v);
  HEGEL_ASSERT_EQ (pushed, m->model_len < RING_CAP, "push with %d queued", m->model_len);
  if (pushed) m->model[m->model_len++] = v;
}

static void rule_pop (void * state, hegel_testcase * tc)
{
  (void) tc;
  machine * m = state;
  picked (m, POP);
  int v = -1;
  bool popped = ring_pop (&m->q, &v);
  HEGEL_ASSERT_EQ (popped, m->model_len > 0, "pop with %d queued", m->model_len);
  if (!popped) return;
  HEGEL_ASSERT_EQ (v, m->model[0], "popped out of order");
  memmove (m->model, m->model + 1, (size_t) --m->model_len * sizeof m->model[0]);
}

static void inv_length (const void * state, hegel_testcase * tc)
{
  (void) tc;
  const machine * m = state;
  HEGEL_ASSERT_EQ (m->q.len, m->model_len);
}

/* The same rules behind preconditions: a full ring is not pushed to, an
** empty one not popped from. */
static bool can_push (const void * state)
{
  return ((const machine *) state)->model_len < RING_CAP;
}

static bool can_pop (const void * state)
{
  return ((const machine *) state)->model_len > 0;
}

static void rule_push_guarded (void * state, hegel_testcase * tc)
{
  HEGEL_ASSERT (can_push (state), "push picked on a full ring (precondition ignored)");
  rule_push (state, tc);
}

static void rule_pop_guarded (void * state, hegel_testcase * tc)
{
  HEGEL_ASSERT (can_pop (state), "pop picked on an empty ring (precondition ignored)");
  rule_pop (state, tc);
}

/* ---- Layer 3: runner (see Makefile TESTS_PASS) ---- */

enum { PLAIN_CALL, NULL_OPTIONS, ZERO_OPTIONS, WEIGHTS };

/* Run the push / pop machine and return what its rules recorded. */
static tally run_machine (int how, double push_weight, double pop_weight, bool use_fork,
                          uint64_t cases)
{
  hegel_state_machine * sm = hegel_state_machine_new (machine_setup, machine_teardown);
  switch (how) {
    case PLAIN_CALL:
      hegel_state_machine_add_rule (sm, "push", rule_push);
      hegel_state_machine_add_rule (sm, "pop", rule_pop);
      break;
    case NULL_OPTIONS:
      hegel_state_machine_add_rule_with (sm, "push", rule_push, NULL);
      hegel_state_machine_add_rule_with (sm, "pop", rule_pop, NULL);
      break;
    case ZERO_OPTIONS:
      hegel_state_machine_add_rule_with (sm, "push", rule_push, &(hegel_rule_options){ 0 });
      hegel_state_machine_add_rule_with (sm, "pop", rule_pop, &(hegel_rule_options){ 0 });
      break;
    default:
      hegel_state_machine_add_rule_with (sm, "push", rule_push,
                                         &(hegel_rule_options){ .weight = push_weight });
      hegel_state_machine_add_rule_with (sm, "pop", rule_pop,
                                         &(hegel_rule_options){ .weight = pop_weight });
  }
  hegel_state_machine_add_invariant (sm, "length", inv_length);
  if (seen_is_mine) {
    memset (seen, 0, sizeof *seen);
    seen->hash = 14695981039346656037ull;
  }
  if (use_fork) hegel_state_machine_run_n (sm, cases);
  else hegel_state_machine_run_nofork_n (sm, cases);
  hegel_state_machine_free (sm);
  return *seen;
}

/* The share of pushes among the picks made right after one step of each
** rule must lie in [low, high]. */
static int share_outside (const char * what, tally t, double low, double high)
{
  long n = t.after_both[PUSH] + t.after_both[POP];
  double share = n ? (double) t.after_both[PUSH] / (double) n : -1;
  bool ok = n >= 500 && share >= low && share <= high;
  printf ("%-9s %5ld pushes %5ld pops; with both enabled %4ld picks, %4.1f%% pushes "
          "(want %2.0f%%..%3.0f%%)%s\n", what, t.picks[PUSH], t.picks[POP], n, 100 * share,
          100 * low, 100 * high, ok ? "" : "  OUTSIDE");
  return !ok;
}

static bool same_tally (tally a, tally b)
{
  return a.hash == b.hash && a.picks[PUSH] == b.picks[PUSH] && a.picks[POP] == b.picks[POP]
      && a.after_both[PUSH] == b.after_both[PUSH] && a.after_both[POP] == b.after_both[POP];
}

int main (void)
{
  int bad = 0;
  tally_open ();

  /* The statistic, nofork (500 cases take a fraction of a second there). */
  bad += share_outside ("1:1", run_machine (PLAIN_CALL, 0, 0, false, 500), 0.40, 0.60);
  bad += share_outside ("push 9:1", run_machine (WEIGHTS, 9, 1, false, 500), 0.65, 1.00);
  bad += share_outside ("pop 1:9", run_machine (WEIGHTS, 1, 9, false, 500), 0.00, 0.35);

  /* One seed for the next runs (the caller's, if there is one).  A rule
  ** registered without a weight, however that is written, makes the same
  ** machine; and a machine makes the same picks in fork mode as in nofork
  ** mode, weighted or not, so the weights cross the pipe as given. */
  setenv ("HEGEL_SEED", "20261210", 0);
  tally plain[2], weighted[2];
  for (int use_fork = 0; use_fork <= 1; use_fork++) {
    plain[use_fork] = run_machine (PLAIN_CALL, 0, 0, use_fork, 60);
    tally null_options = run_machine (NULL_OPTIONS, 0, 0, use_fork, 60);
    tally zero_options = run_machine (ZERO_OPTIONS, 0, 0, use_fork, 60);
    tally weight_one = run_machine (WEIGHTS, 1.0, 1.0, use_fork, 60);
    weighted[use_fork] = run_machine (WEIGHTS, 9, 1, use_fork, 60);
    bool same = plain[use_fork].picks[PUSH] + plain[use_fork].picks[POP] > 0
             && same_tally (plain[use_fork], null_options)
             && same_tally (plain[use_fork], zero_options)
             && same_tally (plain[use_fork], weight_one);
    /* ... and a weight changes the picks, or the hash would prove nothing */
    bool differs = weighted[use_fork].hash != plain[use_fork].hash;
    printf ("%-6s same seed: plain call %016llx, NULL %016llx, zero %016llx, weight 1.0 %016llx"
            "%s; 9:1 %016llx%s\n", use_fork ? "fork" : "nofork",
            (unsigned long long) plain[use_fork].hash, (unsigned long long) null_options.hash,
            (unsigned long long) zero_options.hash, (unsigned long long) weight_one.hash,
            same ? "" : "  DIFFERENT", (unsigned long long) weighted[use_fork].hash,
            differs ? "" : "  THE SAME");
    bad += !same + !differs;
  }
  bool modes_agree = same_tally (plain[0], plain[1]) && same_tally (weighted[0], weighted[1]);
  printf ("fork and nofork made %s\n", modes_agree ? "the same picks" : "DIFFERENT picks");
  bad += !modes_agree;

  /* Weights and preconditions together; the bodies assert the preconditions. */
  for (int use_fork = 0; use_fork <= 1; use_fork++) {
    hegel_state_machine * sm = hegel_state_machine_new (machine_setup, machine_teardown);
    hegel_state_machine_add_rule_with (sm, "push", rule_push_guarded,
        &(hegel_rule_options){ .weight = 5, .precondition = can_push });
    hegel_state_machine_add_rule_with (sm, "pop", rule_pop_guarded,
        &(hegel_rule_options){ .weight = 0.5, .precondition = can_pop });
    hegel_state_machine_add_invariant (sm, "length", inv_length);
    if (use_fork) hegel_state_machine_run_n (sm, 60);
    else hegel_state_machine_run_nofork_n (sm, 200);
    hegel_state_machine_free (sm);
  }

  printf ("%d checks failed\n", bad);
  return bad != 0;
}
