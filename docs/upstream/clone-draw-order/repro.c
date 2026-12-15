/*
 * repro.c: do two clones of one test case draw the same values whatever
 * the order their draws are made in?
 *
 * hegel.h says of hegel_test_case_clone: the clone "generates from its own
 * choice sequence, so a clone and its source can be driven concurrently
 * from different threads while staying deterministic under replay".
 *
 * One thread, no concurrency: for each kind of draw, one seed, 50 test
 * cases, two clones A and B of each test case making 3 draws each, in
 * three orders: AAABBB, ABABAB, BBBAAA. Prints a hash of every (clone,
 * draw number, value) per order. The three hashes of a kind should be
 * equal.
 *
 * Build (from the repository root, after
 * `cargo build --release -p hegeltest-c`):
 *
 *   cc -Wall -Wextra -o repro repro.c -Ilibhegel/include \
 *      target/release/libhegel_c.a -lpthread -ldl -lm -lrt
 *
 * Run:
 *   ./repro [seed]
 *
 * Exits 1 when a kind's values depend on the order, 0 otherwise.
 */

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hegel.h"

#define STR(value) ((hegel_string_t){(value), sizeof(value) - 1})

#define CHECK(call)                                                                \
  do {                                                                             \
    hegel_result_t check_rc_ = (call);                                             \
    if (check_rc_ != HEGEL_OK) {                                                   \
      hegel_string_t check_msg_ = hegel_context_last_error (ctx);                  \
      fprintf (stderr, "%s:%d: %s: rc=%d %.*s\n", __FILE__, __LINE__, #call,       \
               (int) check_rc_, (int) check_msg_.len, check_msg_.data);            \
      exit (2);                                                                    \
    }                                                                              \
  } while (0)

static uint64_t mix (uint64_t h, uint64_t v)
{
  h ^= v;
  h *= 0x100000001b3ULL;
  return h ^ (h >> 29);
}

static const char * kind;

/* One draw on `tc`; returns a hash of the value, or sets *rc. */
static uint64_t draw (hegel_context_t * ctx, hegel_test_case_t * tc, hegel_result_t * rc)
{
  if (strcmp (kind, "int") == 0) {
    int64_t v = 0;
    *rc = hegel_generate_integer (ctx, tc, 0, 1000000, &v);
    return (uint64_t) v;
  }
  if (strcmp (kind, "date") == 0) {
    hegel_date_t lo = { 1, 1, 1 }, hi = { 9999, 12, 31 }, v = { 0, 0, 0 };
    *rc = hegel_generate_date (ctx, tc, lo, hi, NULL, &v);
    return mix (mix ((uint64_t) v.year, v.month), v.day);
  }
  if (strcmp (kind, "time") == 0) {
    hegel_time_t lo = { 0, 0, 0, 0 }, hi = { 23, 59, 59, 999999999 }, v = { 0, 0, 0, 0 };
    *rc = hegel_generate_time (ctx, tc, lo, hi, 0, &v);
    return mix (mix (mix (v.hour, v.minute), v.second), v.nanosecond);
  }
  if (strcmp (kind, "offset") == 0) {
    hegel_offset_t v;
    memset (&v, 0, sizeof v);
    *rc = hegel_generate_offset (ctx, tc, -3600, 3600, 0, false, &v);
    return (uint64_t) v.seconds;
  }
  fprintf (stderr, "unknown kind %s\n", kind);
  exit (2);
}

int main (int argc, char ** argv)
{
  uint64_t seed = argc > 1 ? strtoull (argv[1], NULL, 10) : 4242;
  static const char * const kinds[] = { "int", "date", "time", "offset" };
  static const char * const orders[] = { "AAABBB", "ABABAB", "BBBAAA" };
  hegel_context_t * ctx = hegel_context_new ();
  hegel_string_t version;
  int different = 0;

  if (hegel_version (ctx, &version) == HEGEL_OK)
    printf ("libhegel %.*s, seed %" PRIu64 "\n", (int) version.len, version.data, seed);
  for (size_t k = 0; k < sizeof kinds / sizeof *kinds; k++) {
  uint64_t hashes[3];
  kind = kinds[k];

  for (int o = 0; o < 3; o++) {
    hegel_settings_t * settings;
    CHECK (hegel_settings_new (ctx, &settings));
    CHECK (hegel_settings_set_test_cases (ctx, settings, 50));
    CHECK (hegel_settings_set_database (ctx, settings, &STR ("")));
    CHECK (hegel_settings_set_seed (ctx, settings, seed, true));
    hegel_run_t * run;
    CHECK (hegel_run_start (ctx, settings, hegel_output_stderr, NULL, &run));

    uint64_t h = 0, cases = 0;
    for (;;) {
      hegel_test_case_t * tc;
      CHECK (hegel_next_test_case (ctx, run, &tc));
      if (tc == NULL) break;
      cases++;
      hegel_test_case_t * clone[2];
      CHECK (hegel_test_case_clone (ctx, tc, &clone[0]));
      CHECK (hegel_test_case_clone (ctx, tc, &clone[1]));
      uint64_t v[2][3] = { { 0 } };
      int count[2] = { 0, 0 };
      hegel_result_t rc = HEGEL_OK;
      for (const char * p = orders[o]; *p && rc == HEGEL_OK; p++) {
        int who = *p - 'A';
        v[who][count[who]] = draw (ctx, clone[who], &rc);
        count[who]++;
      }
      if (rc == HEGEL_E_STOP_TEST) {
        CHECK (hegel_mark_complete (ctx, tc, HEGEL_STATUS_OVERRUN, NULL, NULL, NULL));
      } else if (rc == HEGEL_E_ASSUME) {
        CHECK (hegel_mark_complete (ctx, tc, HEGEL_STATUS_INVALID, NULL, NULL, NULL));
      } else if (rc != HEGEL_OK) {
        hegel_string_t err = hegel_context_last_error (ctx);
        fprintf (stderr, "draw failed: rc=%d %.*s\n", (int) rc, (int) err.len, err.data);
        return 2;
      } else {
        for (int who = 0; who < 2; who++)
          for (int i = 0; i < 3; i++) h = mix (mix (h, (uint64_t) (who * 3 + i)), v[who][i]);
        CHECK (hegel_mark_complete (ctx, tc, HEGEL_STATUS_VALID, NULL, NULL, NULL));
      }
      CHECK (hegel_test_case_free (ctx, clone[0]));
      CHECK (hegel_test_case_free (ctx, clone[1]));
      CHECK (hegel_test_case_free (ctx, tc));
    }
    CHECK (hegel_run_free (ctx, run));
    CHECK (hegel_settings_free (ctx, settings));
    hashes[o] = h;
    printf ("%-8s order %s: %" PRIu64 " cases, hash %016" PRIx64 "\n", kind, orders[o], cases, h);
  }
  int same = hashes[0] == hashes[1] && hashes[1] == hashes[2];
  printf ("%-8s %s\n", kind, same ? "same in every order" : "DIFFERENT: what a clone draws depends on "
          "the order the clones were driven in");
  different += !same;
  }
  CHECK (hegel_context_free (ctx));
  return different ? 1 : 0;
}
