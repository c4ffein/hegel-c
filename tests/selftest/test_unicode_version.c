/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** Test: hegel_set_unicode_version — the string generators follow the
** Unicode version of the code under test instead of the engine's newest.
**
** Layer 1: lower_u15 (), the lower-casing of a library whose tables stop
**          at Unicode 15.1: ASCII, Latin-1, basic Cyrillic, and every
**          character it does not know maps to itself.  Garay, a script
**          with case added in Unicode 16.0, is among those.
** Layer 2: a property over four letters (a, É, CYRILLIC CAPITAL LETTER
**          ZHE, U+0416, and GARAY CAPITAL LETTER A, U+10D50): any
**          character that matches the letter without regard to case,
**          drawn with hegel_draw_regex ("(?i)<letter>"), lower-cases to
**          what the letter lower-cases to.
** Layer 3: each check is one run, under the nofork and the fork runner:
**   - with the engine's newest tables the property fails: the generator
**     knows U+10D70, the small letter the library never heard of;
**   - after hegel_set_unicode_version ("15.1.0") it holds: the
**     generator's Garay has no case either;
**   - NULL brings the newest tables back, and the failure with them;
**   - a version newer than the engine's is its newest; one older than
**     14.0.0 and a string that is no version are refused;
**   - called inside a test case it is a health failure.
**
** Expected: EXIT 0.
*/
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "hegel_c.h"

/* ---- Layer 1: function under test ---- */

/* The lower-case form of a code point, by tables frozen at Unicode 15.1. */
static uint32_t lower_u15 (uint32_t c)
{
  if (c >= 'A' && c <= 'Z') return c + 32;
  if (c >= 0xC0 && c <= 0xDE && c != 0xD7) return c + 32;     /* Latin-1 */
  if (c >= 0x410 && c <= 0x42F) return c + 32;                 /* Cyrillic A..YA */
  if (c >= 0x400 && c <= 0x40F) return c + 80;                 /* IE WITH GRAVE..DZHE */
  return c;                                                    /* no case, or unknown */
}

/* ---- Layer 2: the property ---- */

static const struct {
  uint32_t     code;
  const char * pattern;             /* "(?i)" and the letter, in UTF-8 */
} letters[] = {
  { 'a',     "(?i)a" },
  { 0xC9,    "(?i)\xC3\x89" },
  { 0x416,   "(?i)\xD0\x96" },
  { 0x10D50, "(?i)\xF0\x90\xB5\x90" },
};

static uint32_t decode_utf8 (const unsigned char * s)
{
  if (s[0] < 0x80) return s[0];
  if (s[0] < 0xE0) return ((uint32_t) (s[0] & 0x1F) << 6) | (s[1] & 0x3F);
  if (s[0] < 0xF0)
    return ((uint32_t) (s[0] & 0x0F) << 12) | ((uint32_t) (s[1] & 0x3F) << 6) | (s[2] & 0x3F);
  return ((uint32_t) (s[0] & 0x07) << 18) | ((uint32_t) (s[1] & 0x3F) << 12)
         | ((uint32_t) (s[2] & 0x3F) << 6) | (s[3] & 0x3F);
}

static void test_case_insensitive_match (hegel_testcase * tc)
{
  int      i = hegel_draw_int (tc, 0, 3);
  char     buf[16];
  uint32_t c;

  hegel_draw_regex (tc, letters[i].pattern, buf, sizeof buf);
  c = decode_utf8 ((const unsigned char *) buf);
  HEGEL_ASSERT (lower_u15 (c) == lower_u15 (letters[i].code),
                "U+%04X matches U+%04X without regard to case, but lower-cases to U+%04X, "
                "not U+%04X", c, letters[i].code, lower_u15 (c), lower_u15 (letters[i].code));
}

static void test_sets_version_in_a_case (hegel_testcase * tc)
{
  (void) hegel_draw_int (tc, 0, 1);
  hegel_set_unicode_version ("15.1.0");
}

/* ---- Layer 3: runner (see Makefile TESTS_PASS) ---- */

static int failures;

static void check (int ok, const char * mode, const char * what)
{
  printf ("  [%-6s] %-62s %s\n", mode, what, ok ? "ok" : "FAILED");
  if (!ok) failures ++;
}

/* One run with its output captured in `out`. */
static int run (void (*fn) (hegel_testcase *), int use_fork, char * out, size_t cap)
{
  hegel_run_options o = { .test_cases = 300, .has_seed = 1, .seed = 5 };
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

/* A call that must be refused, its message kept off the test's output. */
static int refused (const char * version)
{
  int saved = dup (2);
  FILE * null = fopen ("/dev/null", "w");

  fflush (stderr);
  if (null) dup2 (fileno (null), 2);
  int rc = hegel_set_unicode_version (version);
  fflush (stderr);
  dup2 (saved, 2);
  close (saved);
  if (null) fclose (null);
  return rc == 1;
}

static void check_mode (int use_fork)
{
  const char * m = use_fork ? "fork" : "nofork";
  static char  out[16384];
  int          rc;

  rc = run (test_case_insensitive_match, use_fork, out, sizeof out);
  check (rc == 1 && strstr (out, "U+10D70 matches U+10D50"), m,
         "newest tables: the small Garay letter is drawn, the property fails");

  check (hegel_set_unicode_version ("15.1.0") == 0, m, "\"15.1.0\" is accepted");
  rc = run (test_case_insensitive_match, use_fork, out, sizeof out);
  check (rc == 0, m, "Unicode 15.1: Garay has no case, the property holds");

  check (hegel_set_unicode_version (NULL) == 0, m, "NULL is accepted");
  rc = run (test_case_insensitive_match, use_fork, out, sizeof out);
  check (rc == 1 && strstr (out, "U+10D70 matches U+10D50"), m,
         "NULL: the newest tables again, and the failure");

  check (hegel_set_unicode_version ("99.0.0") == 0, m, "a version newer than the engine's is accepted");
  rc = run (test_case_insensitive_match, use_fork, out, sizeof out);
  check (rc == 1, m, "... as its newest: the property fails");

  check (refused ("13.0.0"), m, "a version older than 14.0.0 is refused");
  check (refused ("banana"), m, "a string that is no version is refused");
  rc = run (test_case_insensitive_match, use_fork, out, sizeof out);
  check (rc == 1, m, "a refused call changes nothing");

  rc = run (test_sets_version_in_a_case, use_fork, out, sizeof out);
  check (rc == 1 && strstr (out, "Health check failure")
         && strstr (out, "hegel_set_unicode_version inside a test case"), m,
         "inside a test case: a health failure");
  hegel_set_unicode_version (NULL);
}

int main (void)
{
  printf ("Unicode version of the generators...\n");
  unsetenv ("HEGEL_C_REPRODUCE");
  check_mode (0);
  check_mode (1);
  if (failures) {
    fprintf (stderr, "%d check(s) failed\n", failures);
    return 1;
  }
  return 0;
}
