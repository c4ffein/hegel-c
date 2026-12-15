<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft issue for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-14 against libhegel 0.53.5 (tag `libhegel/0.53.5`, 68729ba2a).
The reproducer is also `repro.c` next to this file.
Everything below the line is the text to post.

---

# Clones: what a date, time or offset draw returns depends on which clone drew first

**Version:** libhegel 0.53.5 (tag `libhegel/0.53.5`, 68729ba2a), linux/amd64, built from source.

## Summary

`hegel.h` says of `hegel_test_case_clone`:

> The clone shares the test case's outcome and budgets but generates from its own choice sequence, so a clone and its source can be driven concurrently from different threads while staying deterministic under replay.

For integer draws that holds: with one seed, two clones of a test case draw the same values whatever the order their draws are made in. For date, time and offset draws it does not: the values of both clones change with which clone makes the first such draw of the test case. With threads that order is the scheduler's, so a seed no longer fixes what a generation-phase test case draws.

The reproducer uses one thread and no concurrency. Per kind of draw: one seed, 50 test cases, two clones A and B of each test case, three draws each, in the orders AAABBB, ABABAB and BBBAAA, and a hash of every (clone, draw number, value):

| Kind | AAABBB | ABABAB | BBBAAA |
|---|---|---|---|
| `hegel_generate_integer` | `fdc177eb28967be8` | `fdc177eb28967be8` | `fdc177eb28967be8` |
| `hegel_generate_date` | `1f7f1be2c16d3f76` | `1f7f1be2c16d3f76` | `2b70e7b59b29ac8f` |
| `hegel_generate_time` | `03d20c1bbab40873` | `03d20c1bbab40873` | `a14f2ed1b2b13258` |
| `hegel_generate_offset` | `f62536cd28aafc95` | `f62536cd28aafc95` | `6e58ab924a0d5767` |

The two orders in which A draws first agree; the one in which B draws first differs. Seeds 1 and 7 give the same picture.

Through our C binding, with real threads, the same was seen for datetime, timestamp, duration and zoned datetime draws (ten different value sets in ten runs of one seed with two or more workers; one value set with a single worker), and not for integers or time zone names. Those were not reduced to raw libhegel.

What stayed stable in our runs: a failure's shrunk values and its reproduce blob. What varied: the values of generation-phase test cases, and with them which failures a seed finds and the path a shrink takes.

## Cause

`NativeTestCase::datetime_parameters` in `libhegel/src/native/core/state.rs` (line 2411):

```rust
    /// This test case's [`DatetimeGenerationParameters`]: drawn from this
    /// stream's RNG the first time any stream of the family asks, [...]
    pub(crate) fn datetime_parameters(
        &mut self,
    ) -> Result<DatetimeGenerationParameters, EngineError> {
        if let Some(params) = self.family.datetime_parameters.get() {
            return Ok(*params);
        }
        let Some(rng) = self.rng.as_mut() else {
            return Ok(DatetimeGenerationParameters::default());
        };
        let params = DatetimeGenerationParameters::draw(rng)?;
        Ok(*self
            .family
            .datetime_parameters
            .get_or_init(|| Box::new(params)))
    }
```

The parameters belong to the family, but they are drawn from the RNG of whichever stream asks first (`draw_targeted` in `draws/special.rs` asks on every draw that has a target in its bounds). So both the parameters themselves and the position of that stream's RNG afterwards depend on which stream got there first, and every later value of every stream follows.

## Expected

The values a clone draws are a function of the seed and of that clone's own draws, as for integers. For instance: draw the family's datetime parameters when the family is created (or from the root stream's RNG, or from an RNG derived from the seed for this purpose alone), so that no stream's sequence depends on which stream asked first.

## Reproducer

Only `libhegel/include/hegel.h` and the static library are needed.

<!-- /ignore upstream draft: libhegel code, not hegel-c; the file is next to this one -->
```c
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
```

Commands, from the repository root:

```sh
cargo build --release -p hegeltest-c
cc -Wall -Wextra -o repro repro.c -Ilibhegel/include \
   target/release/libhegel_c.a -lpthread -ldl -lm -lrt
./repro; echo "exit status: $?"
```

Output on 68729ba2a:

```
libhegel 0.53.5, seed 4242
int      order AAABBB: 50 cases, hash fdc177eb28967be8
int      order ABABAB: 50 cases, hash fdc177eb28967be8
int      order BBBAAA: 50 cases, hash fdc177eb28967be8
int      same in every order
date     order AAABBB: 50 cases, hash 1f7f1be2c16d3f76
date     order ABABAB: 50 cases, hash 1f7f1be2c16d3f76
date     order BBBAAA: 50 cases, hash 2b70e7b59b29ac8f
date     DIFFERENT: what a clone draws depends on the order the clones were driven in
time     order AAABBB: 50 cases, hash 03d20c1bbab40873
time     order ABABAB: 50 cases, hash 03d20c1bbab40873
time     order BBBAAA: 50 cases, hash a14f2ed1b2b13258
time     DIFFERENT: what a clone draws depends on the order the clones were driven in
offset   order AAABBB: 50 cases, hash f62536cd28aafc95
offset   order ABABAB: 50 cases, hash f62536cd28aafc95
offset   order BBBAAA: 50 cases, hash 6e58ab924a0d5767
offset   DIFFERENT: what a clone draws depends on the order the clones were driven in
exit status: 1
```
