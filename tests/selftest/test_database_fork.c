/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** Test: the example database under the fork runners — with
** HEGEL_DATABASE set, a failure one invocation of the binary found is
** the first test case of the next invocation.  (test_run_options checks
** the same under the nofork runner.)
**
** Layer 1: clamp_level() should bring a level into 0..999; the upper
**          clamp is missing (the deliberate bug), so any x >= 1000 comes
**          back unchanged.  The smallest counterexample is 1000.
** Layer 2: the property "clamp_level (x) is in 0..999", in fork mode.
**          Each case records, in memory shared with the runner
**          (selftest_shared.h), the number of the first failing call and
**          the value it drew.
** Layer 3: the database key is "<binary>#<run number>", so replay works
**          across invocations of the binary: main executes itself
**          ("invocation <seed>": one seeded fork-mode run, results on a
**          line of stdout) three times,
**   1. seed 4, no database: the first case passes (the control: nothing
**      about seed 4 makes its first case fail);
**   2. seed 3, HEGEL_DATABASE=<a fresh directory>: the run fails, not on
**      its first case, and the directory is no longer empty;
**   3. seed 4, the same database: the first case fails, on the stored
**      (shrunk) counterexample, 1000.
**
** Expected: EXIT 0.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <dirent.h>
#include <fcntl.h>
#include <sys/wait.h>

#include "hegel_c.h"
#include "selftest_shared.h"

/* ---- Layer 1: function under test ---- */

static int clamp_level (int x)
{
  if (x < 0) return 0;
  return x;                             /* BUG: no clamp to 999 */
}

/* ---- Layer 2: the property ---- */

typedef struct {
  int   calls;
  int   first_fail_call;                /* 0: no failing call yet */
  int   first_fail_value;
  pid_t body_pid;
} Seen;

static Seen * seen;                     /* shared with the fork children */

static void test_clamp (hegel_testcase * tc)
{
  int x = hegel_draw_int (tc, 0, 1000000);
  int level = clamp_level (x);

  seen->calls ++;
  seen->body_pid = getpid ();
  if (level > 999 && seen->first_fail_call == 0) {
    seen->first_fail_call = seen->calls;
    seen->first_fail_value = x;
  }
  HEGEL_ASSERT (level >= 0 && level <= 999, "clamp_level (%d) = %d", x, level);
}

/* ---- Layer 3: runner ---- */

typedef struct {
  int rc;
  int forked;                           /* the bodies ran in another process */
  int first_fail_call;
  int first_fail_value;
} Result;

#define RESULT_FMT "invocation: rc=%d forked=%d first_fail_call=%d first_fail_value=%d"

/* What one invocation of the binary does: a seeded run in fork mode. */
static int invocation_main (const char * seed)
{
  hegel_run_options o = { .has_seed = 1, .seed = strtoull (seed, NULL, 10) };

  seen = selftest_shared (sizeof *seen);
  int rc = hegel_run_test_with (test_clamp, &o);
  printf (RESULT_FMT "\n", rc, seen->body_pid != 0 && seen->body_pid != getpid (),
          seen->first_fail_call, seen->first_fail_value);
  return 0;
}

/* Execute the binary as a new invocation and read its result line.
** Returns 0, or -1 when the invocation did not report. */
static int invocation (int seed, Result * r)
{
  int fds[2];
  char arg[16], line[512];
  int status, found = 0;

  snprintf (arg, sizeof arg, "%d", seed);
  if (pipe (fds) != 0) return -1;
  fflush (stdout);
  pid_t pid = fork ();
  if (pid == 0) {
    int null = open ("/dev/null", O_WRONLY);
    close (fds[0]);
    dup2 (fds[1], 1);
    if (null >= 0) dup2 (null, 2);
    unsetenv (SELFTEST_SHARED_ENV);     /* a new invocation: its own shared memory */
    execl ("/proc/self/exe", "test_database_fork", "invocation", arg, (char *) NULL);
    _exit (127);
  }
  close (fds[1]);
  FILE * f = fdopen (fds[0], "r");
  while (f && fgets (line, sizeof line, f))
    if (sscanf (line, RESULT_FMT, &r->rc, &r->forked, &r->first_fail_call,
                &r->first_fail_value) == 4)
      found = 1;
  if (f) fclose (f); else close (fds[0]);
  if (pid < 0 || waitpid (pid, &status, 0) < 0 || !WIFEXITED (status) || WEXITSTATUS (status) != 0)
    return -1;
  return found ? 0 : -1;
}

static int dir_entries (const char * path)
{
  DIR * d = opendir (path);
  struct dirent * ent;
  int n = 0;

  if (!d) return 0;
  while ((ent = readdir (d)) != NULL)
    if (strcmp (ent->d_name, ".") != 0 && strcmp (ent->d_name, "..") != 0) n ++;
  closedir (d);
  return n;
}

static int failures;

static void check (int ok, const char * what)
{
  printf ("  %-64s %s\n", what, ok ? "ok" : "FAILED");
  if (!ok) failures ++;
}

int main (int argc, char * argv[])
{
  char db[] = "/tmp/hegel_database_fork_XXXXXX";
  char cmd[128];
  Result r;

  if (argc == 3 && strcmp (argv[1], "invocation") == 0)
    return invocation_main (argv[2]);

  printf ("The example database in fork mode...\n");
  unsetenv ("HEGEL_DATABASE");
  unsetenv ("HEGEL_SEED");
  unsetenv ("HEGEL_C_REPRODUCE");

  memset (&r, 0, sizeof r);
  check (invocation (4, &r) == 0 && r.rc == 1 && r.forked, "seed 4, no database: the run fails, in fork mode");
  check (r.first_fail_call > 1, "seed 4, no database: its first case passes");

  if (mkdtemp (db) == NULL) {
    perror ("mkdtemp");
    return 1;
  }
  setenv ("HEGEL_DATABASE", db, 1);

  memset (&r, 0, sizeof r);
  check (invocation (3, &r) == 0 && r.rc == 1 && r.forked, "seed 3, HEGEL_DATABASE: the run fails, in fork mode");
  check (r.first_fail_call > 1, "seed 3, HEGEL_DATABASE: not on its first case");
  check (dir_entries (db) > 0, "seed 3, HEGEL_DATABASE: the failure is stored");

  memset (&r, 0, sizeof r);
  check (invocation (4, &r) == 0 && r.rc == 1 && r.forked, "seed 4, same database: the run fails, in fork mode");
  check (r.first_fail_call == 1, "seed 4, same database: the stored failure is replayed first");
  check (r.first_fail_value == 1000, "seed 4, same database: it is the shrunk counterexample, 1000");

  unsetenv ("HEGEL_DATABASE");
  snprintf (cmd, sizeof cmd, "rm -rf %s", db);
  if (system (cmd) != 0) fprintf (stderr, "warning: could not remove %s\n", db);

  if (failures) {
    fprintf (stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  return 0;
}
