<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft pull request for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-10 against libhegel 0.53.5 (`main` at fad16118d).
The change is `fix-datetime-pair.patch` next to this file (`git apply` it on that commit).
Everything below the line is the text to post.

---

# `lower_and_bump`: also step an integer toward its shrink target on the same side

Patch: `fix-datetime-pair.patch`, against `main` at `fad16118d` (libhegel 0.53.5). Issue text: `issue-datetime-pair.md`.

## Problem

A test failing for every datetime from `2038-01-19T03:14:08` on shrinks to `2038-01-20T00:00:00` on 20 of 20 seeds. Reaching the boundary needs the day choice one lower and the time choice raised in the same step, which is what `lower_and_bump` is for. For the choice it lowers, the pass tries the simplest value and the value at `index - 1`. The index of an integer with room on both sides of its shrink target alternates between the sides, so `index - 1` of `target + d` is `target - (d - 1)`: a day in 1961 here. `target + (d - 1)` is never tried.

With the lower bound at 2000-01-01 the day choice is one-sided, `index - 1` is the previous day, and the same test reaches the boundary on 20 of 20 seeds.

## Change

`libhegel/src/native/shrinker/index_passes.rs`, 11 lines in `lower_and_bump`: for an integer choice, the value one step nearer its (clamped) shrink target on the same side is a third decrement candidate, skipped when it equals one of the other two.

- The candidate lies between the current value and the target, so it is in range and simpler than the current value.
- It equals an existing candidate for a one-sided integer (then it is `index - 1`) and for an integer one step from its target (then it is the simplest value). Those choices cost nothing more.
- Nothing about choices or their order changes: seeds generate the same test cases, and database entries and reproduce blobs replay as before.

## Cost

A two-sided integer two or more steps from its target gets one more candidate per pair the pass tries, up to about 20 test cases per pair and three pairs per choice (the pass pairs each choice with the next three). In the measurements below it is paid about once per shrink, when the pass runs without finding anything.

`lower_and_bump_cost.c` (below; plain `hegel_generate_integer` draws in [-1000000, 1000000], 20 seeds, 1000 test cases) measures properties that gain nothing from the candidate. Mean test cases run after the first failure:

| property | `fad16118d` | with this patch |
|---|---|---|
| 8 integers, fails when any `\|x\| >= 1000` | 249 | 249 |
| 8 integers, fails when every `\|x\| >= 10` | 1580 | 1910 (+21%) |
| 32 integers, fails when every `\|x\| >= 10` | 14201 | 16227 (+14%) |
| 2 integers, fails when `x0 + x1 >= 1000` | 110 | 110 |

All four end on the same minimum on 20 of 20 seeds before and after. The second and third rows are the worst case: every choice ends two-sided and away from its target.

A narrower variant, measured but not what the patch does: offering the new candidate only for adjacent choices (`if let (1, ChoiceData::Integer(ic, v)) = (gap, &node_i.data)`) still gives `pair` 20 of 20 and `pair-zoned` 19 of 20, and costs 1712 and 15127 on the two worst rows (+8% and +7%, against +21% and +14%). The patch offers it at every gap because the pass's two existing candidates are, and a coupled pair need not be adjacent. Say if the narrower one is preferred.

<details>
<summary>lower_and_bump_cost.c</summary>

<!-- /ignore upstream draft: libhegel code, not hegel-c; the files are next to this one -->
```c
/*
 * lower_and_bump_cost.c — what one more decrement candidate in the
 * shrinker's lower_and_bump pass costs on properties over signed integers
 * that gain nothing from it.
 *
 * Runs one always-failing property per seed and prints, per property, how
 * many seeds end on the expected minimum and the mean number of test cases
 * run after the first failure. Uses nothing but libhegel/include/hegel.h.
 *
 *   lower_and_bump_cost [SEEDS [TEST_CASES]]      (defaults: 20 seeds, 1000)
 *
 * Properties, each over N draws of hegel_generate_integer in
 * [-1000000, 1000000]:
 *   one-of-8    N = 8, fails when any |x| >= 1000
 *   all-of-8    N = 8, fails when every |x| >= 10
 *   all-of-32   N = 32, fails when every |x| >= 10
 *   sum-of-2    N = 2, fails when x0 + x1 >= 1000
 *
 * Build (from libhegel/examples, after `cargo build -p hegeltest-c --release`):
 *
 *   cc -O1 -o lower_and_bump_cost lower_and_bump_cost.c -I../include \
 *      ../../target/release/libhegel_c.a -lpthread -ldl -lm -lrt
 */

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hegel.h"

#define STR(value) ((hegel_string_t){(value), sizeof(value) - 1})

#define CHECK(call)                                                                  \
    do {                                                                             \
        hegel_result_t check_rc_ = (call);                                           \
        if (check_rc_ != HEGEL_OK) {                                                 \
            hegel_string_t check_msg_ = hegel_context_last_error(ctx);               \
            fprintf(stderr, "%s:%d: %s: rc=%d %.*s\n", __FILE__, __LINE__, #call,    \
                    (int)check_rc_, (int)check_msg_.len, check_msg_.data);           \
            exit(2);                                                                 \
        }                                                                            \
    } while (0)

enum { ONE_OF_8, ALL_OF_8, ALL_OF_32, SUM_OF_2, PROPERTIES };

static const char *names[PROPERTIES] = {"one-of-8", "all-of-8", "all-of-32", "sum-of-2"};
static const int counts[PROPERTIES] = {8, 8, 32, 2};

static bool fails(int property, const int64_t *x, int n) {
    bool any = false, all = true;
    for (int i = 0; i < n; i++) {
        int64_t magnitude = x[i] < 0 ? -x[i] : x[i];
        any = any || magnitude >= 1000;
        all = all && magnitude >= 10;
    }
    switch (property) {
    case ONE_OF_8:
        return any;
    case ALL_OF_8:
    case ALL_OF_32:
        return all;
    default:
        return x[0] + x[1] >= 1000;
    }
}

static bool is_minimal(int property, const int64_t *x, int n) {
    int64_t sum = 0;
    for (int i = 0; i < n; i++) {
        sum += x[i] < 0 ? -x[i] : x[i];
    }
    switch (property) {
    case ONE_OF_8:
        return sum == 1000;
    case ALL_OF_8:
    case ALL_OF_32:
        for (int i = 0; i < n; i++) {
            if (x[i] != 10) {
                return false;
            }
        }
        return true;
    default:
        return x[0] == 0 && x[1] == 1000;
    }
}

int main(int argc, char **argv) {
    uint64_t seeds = argc > 1 ? strtoull(argv[1], NULL, 10) : 20;
    uint64_t test_cases = argc > 2 ? strtoull(argv[2], NULL, 10) : 1000;
    hegel_context_t *ctx = hegel_context_new();

    for (int property = 0; property < PROPERTIES; property++) {
        int n = counts[property];
        uint64_t failing = 0, minimal = 0, shrink_cases = 0;
        for (uint64_t seed = 0; seed < seeds; seed++) {
            hegel_settings_t *settings;
            CHECK(hegel_settings_new(ctx, &settings));
            CHECK(hegel_settings_set_test_cases(ctx, settings, test_cases));
            CHECK(hegel_settings_set_database(ctx, settings, &STR("")));
            CHECK(hegel_settings_set_verbosity(ctx, settings, HEGEL_VERBOSITY_QUIET));
            CHECK(hegel_settings_set_seed(ctx, settings, seed, true));
            hegel_run_t *run;
            CHECK(hegel_run_start(ctx, settings, hegel_output_stderr, NULL, &run));

            int64_t last[32] = {0};
            uint64_t executions = 0, first = 0;
            for (;;) {
                hegel_test_case_t *tc;
                CHECK(hegel_next_test_case(ctx, run, &tc));
                if (tc == NULL) {
                    break;
                }
                executions++;
                int64_t x[32];
                hegel_result_t rc = HEGEL_OK;
                for (int i = 0; i < n && rc == HEGEL_OK; i++) {
                    rc = hegel_generate_integer(ctx, tc, -1000000, 1000000, &x[i]);
                }
                if (rc == HEGEL_E_STOP_TEST) {
                    CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_OVERRUN, NULL, NULL, NULL));
                } else if (rc != HEGEL_OK) {
                    hegel_string_t err = hegel_context_last_error(ctx);
                    fprintf(stderr, "draw failed: rc=%d %.*s\n", (int)rc, (int)err.len, err.data);
                    return 2;
                } else if (fails(property, x, n)) {
                    if (first == 0) {
                        first = executions;
                    }
                    memcpy(last, x, sizeof last);
                    CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_INTERESTING, &STR("property"), &STR("property"),
                                              &STR("property")));
                } else {
                    CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_VALID, NULL, NULL, NULL));
                }
                CHECK(hegel_test_case_free(ctx, tc));
            }
            CHECK(hegel_run_free(ctx, run));
            CHECK(hegel_settings_free(ctx, settings));
            if (first != 0) {
                failing++;
                minimal += is_minimal(property, last, n);
                shrink_cases += executions - first;
            }
        }
        printf("%-10s %2" PRIu64 " of %2" PRIu64 " failing seeds minimal, mean %" PRIu64
               " test cases after the first failure\n",
               names[property], minimal, failing, failing ? shrink_cases / failing : 0);
    }
    CHECK(hegel_context_free(ctx));
    return 0;
}
```

</details>

## Before and after

`temporal_shrink.c` (in the issue), 20 seeds, 1000 test cases, release build. "Shrink cases" is the mean number of test cases run after the first failure.

| mode | `fad16118d` | with this patch |
|---|---|---|
| `pair` | 0 of 20 on `2038-01-19T03:14:08`, 174 shrink cases | 20 of 20, 481 |
| `pair-after` (control, lower bound 2000-01-01) | 20 of 20, 400 | 20 of 20, 400 (same output) |
| `pair-zoned` | 0 of 20 on `2038-01-19T03:14:08+00:00[UTC]`, 330 | 19 of 20, 640 |
| `leap` | 7 of 20 on `2000-02-29`, 55 | 7 of 20, 55 (same output) |
| `gap`, `gap-wide` | 0 of 20 | same output |

`pair` now costs about what `pair-after` does (481 and 400): the extra test cases are the descent from midnight to 03:14:08. The `pair-zoned` seed that still misses (seed 8) ends on the right instant in `America/Matamoros`; the issue text says why this patch does not reach it.

Output of `./temporal_shrink pair` with this patch:

```
seed  0: 2038-01-19T03:14:08             minimal     (found at test case 3, 477 more to shrink)
seed  1: 2038-01-19T03:14:08             minimal     (found at test case 7, 484 more to shrink)
seed  2: 2038-01-19T03:14:08             minimal     (found at test case 11, 478 more to shrink)
seed  3: 2038-01-19T03:14:08             minimal     (found at test case 17, 471 more to shrink)
seed  4: 2038-01-19T03:14:08             minimal     (found at test case 5, 481 more to shrink)
seed  5: 2038-01-19T03:14:08             minimal     (found at test case 8, 488 more to shrink)
seed  6: 2038-01-19T03:14:08             minimal     (found at test case 11, 490 more to shrink)
seed  7: 2038-01-19T03:14:08             minimal     (found at test case 4, 483 more to shrink)
seed  8: 2038-01-19T03:14:08             minimal     (found at test case 2, 472 more to shrink)
seed  9: 2038-01-19T03:14:08             minimal     (found at test case 11, 491 more to shrink)
seed 10: 2038-01-19T03:14:08             minimal     (found at test case 14, 481 more to shrink)
seed 11: 2038-01-19T03:14:08             minimal     (found at test case 4, 479 more to shrink)
seed 12: 2038-01-19T03:14:08             minimal     (found at test case 3, 484 more to shrink)
seed 13: 2038-01-19T03:14:08             minimal     (found at test case 2, 473 more to shrink)
seed 14: 2038-01-19T03:14:08             minimal     (found at test case 5, 485 more to shrink)
seed 15: 2038-01-19T03:14:08             minimal     (found at test case 3, 481 more to shrink)
seed 16: 2038-01-19T03:14:08             minimal     (found at test case 14, 477 more to shrink)
seed 17: 2038-01-19T03:14:08             minimal     (found at test case 3, 483 more to shrink)
seed 18: 2038-01-19T03:14:08             minimal     (found at test case 3, 477 more to shrink)
seed 19: 2038-01-19T03:14:08             minimal     (found at test case 3, 486 more to shrink)
pair: 20 of 20 failing seeds end on 2038-01-19T03:14:08
```

## Tests

- `libhegel/tests/embedded/native/shrinker_lower_and_bump_tests.rs`: `lower_and_bump_steps_an_integer_above_its_target_toward_it` and `..._below_its_target_toward_it` (a two-sided integer and a second-of-day choice coupled through a lexicographic threshold; the pass alone moves `(14, 0)` to `(13, 86_399)` and a full shrink ends on `(13, 11_648)`), and `lower_and_bump_tries_no_step_twice_for_an_integer_next_to_its_target`. The first two fail without the source change.
- `libhegel/tests/embedded/native/draws/special_tests.rs`: `a_datetime_failing_from_an_instant_on_shrinks_to_that_instant`, through `generate_datetime` with lower bounds 0001-01-01, 2000-01-01 and 2030-06-15.

## What was run

On this patch alone, on top of `fad16118d`:

- `cargo build -p hegeltest-c && RUST_BACKTRACE=1 cargo test -p hegeltest-c` (the two commands of `just libhegel::check-tests`): all pass, 2837 unit tests, 3 ignored as on `main`, and every integration test binary.

On this patch together with `fix-gap-time.patch`:

- `cargo fmt --all --check`, `cargo clippy -p hegeltest-c --all-features --all-targets -- -D warnings`: clean.
- `scripts/check-nocov-style.py`, `check-test-modules.py`, `check-internal-asserts.py`, `check-settings-env.py`, `check-workflow-timeouts.py`, `.github/scripts/test_release.py`: pass.
- `cargo test -p hegeltest-c`: all pass (2839 unit tests).
- The Rust frontend, since it has shrink tests over these draws: `RUST_BACKTRACE=1 cargo test -p hegeltest -p hegeltest-macros` (2465 passed, 0 failed, 94 ignored) and the same with `--all-features` (2891 passed, 0 failed, 94 ignored), the two commands of `just rust::check-tests` and `check-tests-all-features`.

Not run:

- `just check-coverage`: `cargo-llvm-cov` is not installed here. The new branch is 11 lines and the three new pass tests take both arms of it, but the 100% line check has not been confirmed.
- The other frontends' suites (Python, TypeScript, C++, Java, C#, OCaml, Go), the wasm build and Miri.
- `just` itself: the installed `just` (1.40) does not parse the root justfile's module syntax, so the recipes were run as their commands.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
