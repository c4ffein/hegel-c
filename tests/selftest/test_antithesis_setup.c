/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** Test: hegel_antithesis_setup_complete — main () says, once the system
** under test is up, that setup is over (libhegel >= 0.53.8).
**
** Layer 1: a lookup service that answers only once it has been started:
**          service_start () fills its table of squares, service_lookup ()
**          reads it.  The start is the setup a run inside Antithesis shares
**          between its timelines.
** Layer 2: a property: every key the service knows maps to its square.
** Layer 3: main () starts the service, then:
**   - outside Antithesis (ANTITHESIS_OUTPUT_DIR unset) the call does
**     nothing: no file appears, and the runs that follow pass;
**   - inside (ANTITHESIS_OUTPUT_DIR names a directory, and no libvoidstar
**     to load) each call appends one setup-complete line to sdk.jsonl,
**     as the Antithesis SDKs do;
**   - a fork run and a fork-clean run after it add none: the fork-clean
**     child replays main (), and its replay of the call must stay silent
**     (the runner said it);
**   - called inside a test case it is a health failure, nofork and fork.
**
** Expected: EXIT 0.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hegel_c.h"

/* ---- Layer 1: function under test ---- */

#define SERVICE_KEYS 64

static int service_table[SERVICE_KEYS];
static int service_up;

static void service_start (void)
{
  for (int i = 0; i < SERVICE_KEYS; i ++)
    service_table[i] = i * i;
  service_up = 1;
}

/* The value of `key`, or -1 while the service is down. */
static int service_lookup (int key)
{
  return service_up ? service_table[key] : -1;
}

/* ---- Layer 2: the property ---- */

static void test_lookup_is_the_square (hegel_testcase * tc)
{
  int key = hegel_draw_int (tc, 0, SERVICE_KEYS - 1);
  HEGEL_ASSERT_EQ (service_lookup (key), key * key, "key %d", key);
}

static void test_setup_complete_in_a_case (hegel_testcase * tc)
{
  (void) hegel_draw_int (tc, 0, 1);
  hegel_antithesis_setup_complete ();
}

/* ---- Layer 3: runner (see Makefile TESTS_PASS) ---- */

/* The directory that plays Antithesis's output directory.  The runner
** makes it and names it in the environment; a fork-clean child, which
** runs main () again, finds the name there and makes nothing. */
#define DIR_VAR "HEGEL_SELFTEST_ANTITHESIS_DIR"

static int failures;

static void check (int ok, const char * mode, const char * what)
{
  printf ("  [%-10s] %-64s %s\n", mode, what, ok ? "ok" : "FAILED");
  if (!ok) failures ++;
}

/* How many setup-complete lines sdk.jsonl of `dir` holds; -1 without
** the file. */
static int setup_lines (const char * dir)
{
  char   path[400], line[4096];
  int    n = 0;
  FILE * f;

  snprintf (path, sizeof path, "%s/sdk.jsonl", dir);
  f = fopen (path, "r");
  if (!f) return -1;
  while (fgets (line, sizeof line, f))
    if (strstr (line, "\"antithesis_setup\"") && strstr (line, "\"complete\""))
      n ++;
  fclose (f);
  return n;
}

/* One run with its output captured in `out`. */
static int run (void (*fn) (hegel_testcase *), int use_fork, char * out, size_t cap)
{
  hegel_run_options o = { .test_cases = 50, .has_seed = 1, .seed = 7 };
  FILE *            tmp = tmpfile ();
  int               saved_out = dup (1), saved_err = dup (2);
  size_t            n;

  fflush (stdout);
  fflush (stderr);
  dup2 (fileno (tmp), 1);
  dup2 (fileno (tmp), 2);
  int rc = use_fork ? hegel_run_test_with (fn, &o) : hegel_run_test_nofork_with (fn, &o);
  fflush (stdout);
  fflush (stderr);
  dup2 (saved_out, 1);
  dup2 (saved_err, 2);
  close (saved_out);
  close (saved_err);
  rewind (tmp);
  n = fread (out, 1, cap - 1, tmp);
  out[n] = 0;
  fclose (tmp);
  return rc;
}

int main (void)
{
  static char  out[16384];
  char         made[64] = "/tmp/hegel_antithesis_setup_XXXXXX";
  const char * dir = getenv (DIR_VAR);
  int          owner = 0, rc;

  printf ("Antithesis setup complete...\n");
  unsetenv ("HEGEL_C_REPRODUCE");
  if (!dir) {
    if (!mkdtemp (made)) {
      perror ("mkdtemp");
      return 1;
    }
    setenv (DIR_VAR, made, 1);
    dir = made;
    owner = 1;
  }

  service_start ();

  /* Outside Antithesis. */
  unsetenv ("ANTITHESIS_OUTPUT_DIR");
  hegel_antithesis_setup_complete ();
  check (setup_lines (dir) == -1, "outside", "the call returns and writes nothing");
  rc = run (test_lookup_is_the_square, 0, out, sizeof out);
  check (rc == 0, "outside", "the nofork run after it passes");
  rc = run (test_lookup_is_the_square, 1, out, sizeof out);
  check (rc == 0, "outside", "the fork run after it passes");

  /* Inside: the engine reports through $ANTITHESIS_OUTPUT_DIR/sdk.jsonl. */
  setenv ("ANTITHESIS_OUTPUT_DIR", dir, 1);
  hegel_antithesis_setup_complete ();
  check (setup_lines (dir) == 1, "inside", "one call: one setup-complete line in sdk.jsonl");
  hegel_antithesis_setup_complete ();
  check (setup_lines (dir) == 2, "inside", "a second call: a second line");
  rc = run (test_lookup_is_the_square, 0, out, sizeof out);
  check (rc == 0 && setup_lines (dir) == 2, "inside", "a nofork run passes and adds none");
  rc = run (test_lookup_is_the_square, 1, out, sizeof out);
  check (rc == 0 && setup_lines (dir) == 2, "inside", "a fork run passes and adds none");
  hegel_set_fork_mode (HEGEL_FORK_CLEAN);
  rc = run (test_lookup_is_the_square, 1, out, sizeof out);
  check (rc == 0 && setup_lines (dir) == 2, "inside",
         "a fork-clean run passes: its replays of main () add none");
  hegel_set_fork_mode (HEGEL_FORK_FAST);
  unsetenv ("ANTITHESIS_OUTPUT_DIR");

  /* Not from a test case. */
  for (int use_fork = 0; use_fork <= 1; use_fork ++) {
    rc = run (test_setup_complete_in_a_case, use_fork, out, sizeof out);
    check (rc == 1 && strstr (out, "Health check failure")
           && strstr (out, "hegel_antithesis_setup_complete inside a test case"),
           use_fork ? "fork" : "nofork", "inside a test case: a health failure");
  }
  check (setup_lines (dir) == 2, "outside", "and nothing more was reported");

  if (owner) {
    char cmd[128];
    snprintf (cmd, sizeof cmd, "rm -rf %s", made);
    if (system (cmd) != 0) failures ++;
  }
  if (failures) {
    fprintf (stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  return 0;
}
