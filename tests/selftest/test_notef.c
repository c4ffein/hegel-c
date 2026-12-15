/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** Test: hegel_notef — a note with a printf format reaches the failure
** report formatted, whole whatever its length, from the test function
** and from inside a HEGEL_ISOLATED block, under both runners.
**
** Layer 1: average() of two unsigned values, computed as (a + b) / 2:
**          the sum wraps, so the average of two large values is below
**          both of them.
** Layer 2: a property asserting min <= average <= max.  Before the
**          assert it notes its inputs and the result with hegel_notef,
**          then a line longer than any fixed buffer hegel-c could have
**          used, then one line from inside a HEGEL_ISOLATED block.
** Layer 3: the property runs with its output captured, under the nofork
**          and the fork runner.  It must fail, and the report must hold:
**   - the formatted line, whose three numbers read back as inputs that
**     do wrap and the average the function returns for them;
**   - the long line, all of it, up to its end marker;
**   - the line noted inside the block.
**
** Expected: EXIT 0.
*/
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hegel_c.h"

/* ---- Layer 1: function under test ---- */

/* The average of a and b, rounded down.  Bug: a + b wraps. */
static unsigned average (unsigned a, unsigned b)
{
  return (a + b) / 2;
}

/* ---- Layer 2: the property ---- */

#define LONG_LEN 3000

static void test_average (hegel_testcase *tc)
{
  unsigned a = (unsigned) hegel_draw_u64 (tc, 0, UINT_MAX);
  unsigned b = (unsigned) hegel_draw_u64 (tc, 0, UINT_MAX);
  unsigned avg = average (a, b);
  char     filler[LONG_LEN + 1];

  memset (filler, 'x', LONG_LEN);
  filler[LONG_LEN] = 0;
  hegel_notef (tc, "inputs a=%u b=%u, average=%u", a, b, avg);
  hegel_notef (tc, "long<%s>end of %d", filler, LONG_LEN);
  HEGEL_ISOLATED (tc) {
    hegel_notef (tc, "in the block: %s is %#x", "a", a);
  }
  HEGEL_ASSERT (avg >= (a < b ? a : b) && avg <= (a < b ? b : a),
                "average (%u, %u) = %u is outside its inputs", a, b, avg);
}

/* ---- Layer 3: runner (see Makefile TESTS_PASS) ---- */

static int check (int use_fork)
{
  const char *      m = use_fork ? "fork" : "nofork";
  hegel_run_options o = { .test_cases = 2000, .has_seed = 1, .seed = 7 };
  FILE *            tmp = tmpfile ();
  int               saved_out = dup (1), saved_err = dup (2);
  static char       out[65536];
  static char       want[LONG_LEN + 64];
  size_t            n;
  unsigned          a, b, avg;
  const char *      p;

  fflush (stdout);                      /* the report's lines are on both streams */
  fflush (stderr);
  dup2 (fileno (tmp), 1);
  dup2 (fileno (tmp), 2);
  int rc = use_fork ? hegel_run_test_with (test_average, &o)
                    : hegel_run_test_nofork_with (test_average, &o);
  fflush (stdout);
  fflush (stderr);
  dup2 (saved_out, 1);
  dup2 (saved_err, 2);
  close (saved_out);
  close (saved_err);
  rewind (tmp);
  n = fread (out, 1, sizeof out - 1, tmp);
  out[n] = 0;
  fclose (tmp);

  if (rc != 1) {
    fprintf (stderr, "  FAIL [%s]: verdict %d, expected a failing run\n", m, rc);
    return 1;
  }
  p = strstr (out, "inputs a=");
  if (!p || sscanf (p, "inputs a=%u b=%u, average=%u", &a, &b, &avg) != 3) {
    fprintf (stderr, "  FAIL [%s]: no formatted note in the report\n", m);
    return 1;
  }
  if ((uint64_t) a + b <= UINT_MAX || avg != average (a, b)) {
    fprintf (stderr, "  FAIL [%s]: the note reads a=%u b=%u average=%u\n", m, a, b, avg);
    return 1;
  }
  memcpy (want, "long<", 5);
  memset (want + 5, 'x', LONG_LEN);
  snprintf (want + 5 + LONG_LEN, sizeof want - 5 - LONG_LEN, ">end of %d", LONG_LEN);
  if (!strstr (out, want)) {
    fprintf (stderr, "  FAIL [%s]: the %d-character note is not whole in the report\n", m, LONG_LEN);
    return 1;
  }
  snprintf (want, sizeof want, "in the block: a is %#x", a);
  if (!strstr (out, want)) {
    fprintf (stderr, "  FAIL [%s]: report lacks \"%s\"\n", m, want);
    return 1;
  }
  printf ("  [%-6s] formatted, whole, and from inside a block      ok\n", m);
  return 0;
}

int main (void)
{
  int errors = 0;

  printf ("Testing hegel_notef...\n");
  unsetenv ("HEGEL_C_REPRODUCE");
  errors += check (0);
  errors += check (1);
  return errors ? 1 : 0;
}
