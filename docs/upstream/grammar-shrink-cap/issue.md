<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft issue for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-10 against libhegel 0.53.5 (`main` at fad16118d).
The reproducer is also `repro.c` next to this file.
Everything below the line is the text to post.

---

# A string drawn from a grammar can be reported far from minimal: one accepted hoist per sibling uses up the 500-improvement cap

**Version:** libhegel 0.53.5, `main` at fad16118d (release commit 68729ba2a plus one docs commit). Linux x86-64, rustc 1.99.0, release build.

## What happens

A property over strings drawn with `hegel_generate_grammar` fails whenever the string contains a small witness. When the first failing string is wide (hundreds of sibling subtrees, most of them irrelevant to the failure), the reported counterexample can still be thousands of characters long, although the minimal one has six.

With the grammar of balanced parentheses `start: ("(" start ")")*`, the default `max_size` (8192) and the property "no string nests three deep" (minimal counterexample `((()))`), seed 31 gives:

- first failing string: 3,080 characters;
- reported counterexample: 1,286 characters;
- the shrinker's debug summary: `Shrinking made a total of 492949 calls of which 500 shrank.`

500 is `MAX_SHRINKS` (`libhegel/src/native/core/mod.rs:114`). Of seeds 0 to 199, 7 end this way (31, 90, 117, 127, 144, 150, 191), with reported lengths between 1,020 and 3,078 characters; the other 193 report `((()))`.

Nothing in the run result or in the output at quiet, normal or verbose verbosity says the shrink stopped at the cap. That is a separate request (see "Related" below).

This was first noticed through a C binding built on libhegel; everything here uses `libhegel/include/hegel.h` only.

## Reproducer

`repro.c`, self-contained, modelled on `libhegel/examples/failing.c`:

<!-- /ignore upstream draft: libhegel code, not hegel-c; the files are next to this one -->
```c
/*
 * repro.c — a grammar string whose shrink stops at the 500-improvement cap.
 *
 * Grammar:  start: ("(" start ")")*        (balanced parentheses)
 * Property: no string nests three deep.    Smallest counterexample: ((()))
 *
 * Usage: ./repro <seed>
 * Prints the length of the first failing string, the length of the one the
 * run reports, how often the test ran after the first failure, and the
 * shrinker's own summary line (the one line kept of the debug output).
 *
 * Build, from the repository root, after `cargo build --release -p hegeltest-c`:
 *   cc -O2 -o repro repro.c -Ilibhegel/include -Ltarget/release -lhegel_c \
 *      -Wl,-rpath,$PWD/target/release
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hegel.h"

#define S(lit) ((hegel_string_t){(lit), sizeof(lit) - 1})
#define CHECK(call)                                                   \
    do {                                                              \
        if ((call) != HEGEL_OK) {                                     \
            hegel_string_t e = hegel_context_last_error(ctx);         \
            fprintf(stderr, "%s: %.*s\n", #call, (int)e.len, e.data); \
            exit(2);                                                  \
        }                                                             \
    } while (0)

static bool nests_three_deep(const char *s, size_t len) {
    int depth = 0;
    for (size_t i = 0; i < len; i++) {
        depth += s[i] == '(' ? 1 : -1;
        if (depth >= 3) return true;
    }
    return false;
}

static void shrink_summary_only(void *user_data, const char *line, size_t len) {
    (void)user_data;
    if (len > 14 && memcmp(line, "Shrinking made", 14) == 0) printf("  engine: %.*s\n", (int)len, line);
}

int main(int argc, char **argv) {
    uint64_t seed = argc > 1 ? strtoull(argv[1], NULL, 10) : 0;
    hegel_context_t *ctx = hegel_context_new();

    hegel_grammar_builder_t *builder;
    hegel_grammar_t *grammar;
    CHECK(hegel_grammar_builder_new(ctx, S("start: (\"(\" start \")\")*\n"), &builder));
    CHECK(hegel_grammar_new(ctx, builder, NULL, 0, 0, NULL, NULL, 0, &grammar));

    hegel_settings_t *settings;
    CHECK(hegel_settings_new(ctx, &settings));
    CHECK(hegel_settings_set_test_cases(ctx, settings, 500));
    CHECK(hegel_settings_set_database(ctx, settings, &S("")));
    CHECK(hegel_settings_set_seed(ctx, settings, seed, true));
    CHECK(hegel_settings_set_verbosity(ctx, settings, HEGEL_VERBOSITY_DEBUG));

    hegel_run_t *run;
    CHECK(hegel_run_start(ctx, settings, shrink_summary_only, NULL, &run));

    size_t first = 0, reported = 0, failures = 0, runs_after_first = 0;
    char tail[64] = "";
    for (;;) {
        hegel_test_case_t *tc;
        CHECK(hegel_next_test_case(ctx, run, &tc));
        if (tc == NULL) break;
        if (failures > 0) runs_after_first++;

        hegel_owned_string_t s;
        hegel_result_t rc = hegel_generate_grammar(ctx, tc, grammar, 0, &s);
        if (rc == HEGEL_E_STOP_TEST || rc == HEGEL_E_ASSUME) {
            uint32_t status = rc == HEGEL_E_ASSUME ? HEGEL_STATUS_INVALID : HEGEL_STATUS_OVERRUN;
            CHECK(hegel_mark_complete(ctx, tc, status, NULL, NULL, NULL));
            CHECK(hegel_test_case_free(ctx, tc));
            continue;
        }
        CHECK(rc);

        if (nests_three_deep(s.data, s.len)) {
            if (failures++ == 0) first = s.len;
            /* The last failing test case of a run is the one it reports. */
            reported = s.len;
            snprintf(tail, sizeof tail, "%s", s.data);
            CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_INTERESTING, &S("depth"), &S("depth"),
                                      &S("nests three deep")));
        } else {
            CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_VALID, NULL, NULL, NULL));
        }
        CHECK(hegel_owned_string_free(ctx, &s));
        CHECK(hegel_test_case_free(ctx, tc));
    }

    if (failures == 0) {
        printf("seed %llu: no failure found\n", (unsigned long long)seed);
    } else {
        printf("seed %llu: first failing string %zu chars, reported %zu chars (the minimum is 6), "
               "%zu test runs after the first failure\n",
               (unsigned long long)seed, first, reported, runs_after_first);
        if (reported < sizeof tail) printf("  reported: %s\n", tail);
    }

    CHECK(hegel_run_free(ctx, run));
    CHECK(hegel_settings_free(ctx, settings));
    CHECK(hegel_grammar_free(ctx, grammar));
    CHECK(hegel_grammar_builder_free(ctx, builder));
    hegel_context_free(ctx);
    return 0;
}
```

Commands, from the repository root at fad16118d:

```sh
cargo build --release -p hegeltest-c
cc -O2 -o repro repro.c -Ilibhegel/include -Ltarget/release -lhegel_c \
   -Wl,-rpath,$PWD/target/release
./repro 31
./repro 1
for s in $(seq 0 199); do ./repro $s; done | grep '^seed' | grep -v 'reported 6 chars'
```

Output:

```
$ ./repro 31
  engine: Shrinking made a total of 492949 calls of which 500 shrank. This deleted 0 choices out of 1.
seed 31: first failing string 3080 chars, reported 1286 chars (the minimum is 6), 519 test runs after the first failure
$ ./repro 1
  engine: Shrinking made a total of 1011 calls of which 1 shrank. This deleted 0 choices out of 1.
seed 1: first failing string 3170 chars, reported 6 chars (the minimum is 6), 29 test runs after the first failure
  reported: ((()))
$ for s in $(seq 0 199); do ./repro $s; done | grep '^seed' | grep -v 'reported 6 chars'
seed 31: first failing string 3080 chars, reported 1286 chars (the minimum is 6), 519 test runs after the first failure
seed 90: first failing string 2860 chars, reported 1860 chars (the minimum is 6), 1021 test runs after the first failure
seed 117: first failing string 3058 chars, reported 1194 chars (the minimum is 6), 519 test runs after the first failure
seed 127: first failing string 2980 chars, reported 1020 chars (the minimum is 6), 522 test runs after the first failure
seed 144: first failing string 4936 chars, reported 3078 chars (the minimum is 6), 519 test runs after the first failure
seed 150: first failing string 4374 chars, reported 2578 chars (the minimum is 6), 519 test runs after the first failure
seed 191: first failing string 3590 chars, reported 1770 chars (the minimum is 6), 519 test runs after the first failure
```

`./repro 31` takes 4 to 6 seconds, the whole loop about a minute (on a machine that was doing other work). All seven runs show `of which 500 shrank`.

## Expected behaviour

`((()))` for every seed, as for the other 193. The failing strings of the seven seeds are not harder than the others: the shrinker only has to delete siblings.

## Root cause

A grammar string is one choice, so only `shrink_grammar_strings` (`libhegel/src/native/shrinker/grammar.rs`) acts on it. Each round runs, in this order (`grammar.rs:48-57`):

1. `hoist_rules` (`grammar.rs:100`): for every pair of a rule node and a smaller node of the same rule inside it (`Layout::hoists`, `libhegel/src/native/lark/layout.rs:121`, sorted by outermost ancestor, then smallest descendant, `layout.rs:142`), replace the ancestor's text by the descendant's. After each accepted hoist it starts over from the first pair (`continue 'again`, `grammar.rs:109`).
2. `delete_repetitions` (`grammar.rs:120`): for each repeat, all its repetitions, then windows of 8, 4, 2 and 1 from the back (`grammar.rs:137`).
3. ignored text, smallest rule texts, leaves.

The first failing string of seed 31 is flat: 621 top-level groups of at most six characters, such as `((()))(()())()((()))…`. 213 of them nest three deep, 300 two deep and 108 are `()`. No hoist into the root can succeed (every `start` below the root nests at most two deep). The next pairs have the `start` inside the first group as ancestor: `((()))` becomes `()`, which still fails because other groups nest three deep. That is one accepted improvement, removing four characters, and `hoist_rules` starts over. Then the same in the next group that is not `()` yet (`(()())` and `(())` are flattened too), and so on:

| improvement | test runs | length |
|---|---|---|
| 0 | 2 | 3080 |
| 1 | 21 | 3076 |
| 2 | 22 | 3072 |
| 100 | 120 | 2712 |
| 300 | 320 | 1994 |
| 500 | 520 | 1286 |

500 improvements remove 1,794 characters: four in 397 of them, two in 103. At that point `consider` returns `ShrinkHalt::Stop` (`libhegel/src/native/shrinker/mod.rs:414`), which `Shrinker::shrink` absorbs (`mod.rs:845`). The reported string still has all 621 top-level groups: 500 flattened to `()` one by one, the 108 that were `()` already, and 13 near the end that the hoists had not reached. `delete_repetitions`, which would remove those groups eight at a time, never ran.

Two things make this worse than it has to be:

- **Order.** A sibling the failure does not need is simplified (one improvement each) before the repeat it is a repetition of gets a chance to delete it whole. The generic span passes are scheduled the other way round: `delete_spans` (`mod.rs:703`) before `pass_to_descendant` (`mod.rs:713`).
- **Restart.** After each accepted hoist every earlier pair is proposed again: 492,949 candidates for 500 improvements, 986 per improvement. Nearly all are answered by the execution cache (the test ran 519 times), but each is still built, compared and looked up, which is where the seconds go.

`delete_repetitions` alone would also run out on a longer repeat: its widest window is 8, so a run of more than 4,000 deletable repetitions (a string of `max_size` 8192 can hold 4,096 `()` groups) costs more than 500 improvements. The node deletion passes do not have this limit: `node_program` (`libhegel/src/native/shrinker/deletion.rs:288`) finds the length of a deletable run with `FindInteger`.

### Is it really the cap?

Yes. With `MAX_SHRINKS` raised to 100,000 (one-line change, for the experiment only) seed 31 reaches `((()))` after 590 improvements and seed 144 after 932.

### What Hypothesis does

Hypothesis has the same cap (`MAX_SHRINKS = 500`, `hypothesis/internal/conjecture/engine.py:86` in 6.170.40) and stops the same way (`engine.py:773`). Its `from_lark` records a grammar string as many choices under spans, so the generic passes shrink it, and they are ordered deletion first: `node_program("X" * 5)` … `node_program("X")`, which delete adaptively with `find_integer`, come before `pass_to_descendant` (`shrinker.py:360-365`). I ran the same grammar and property under Hypothesis 6.170.40 for 100 seeds: every run reported `((()))`, but its `from_lark` never drew a failing string longer than 24 characters, so that run says nothing about wide inputs. The comparison that holds is the pass order and the adaptive deletion.

### Not specific to this grammar or property

With the same grammar, seeds 0 to 39 and 500 test cases:

- "at least two top-level groups nest three deep" (minimum 12 characters): 2 of 40 runs stop at the cap, reporting 238 and 1,286 characters;
- "at least 40 top-level groups" (minimum 80 characters): 8 of 40 stop at the cap, reporting 260 to 3,386 characters.

## Proposed fix

A pull request follows: walk the derivation outermost first, hoisting into each rule node and deleting at each repeat in one pass, so that a repeat is reached before the nodes inside its repetitions, and let a deletion window double after each one accepted. All 200 seeds above then report `((()))`, with at most 16 improvements.

## Related

- **No signal that the cap ended the shrink.** `hegel_failure_caveat` is about nondeterminism only, and the engine prints nothing at quiet, normal or verbose verbosity, with or without `show_statistics`. Filed separately.
- **The first element of a separated list is never deleted.** In `"[" [value ("," value)*] "]"` the repetitions are `"," value`, so `[0,null]` cannot lose its `0,` when the failure needs only `null`. This is why JSON-like counterexamples keep fillers such as `{"":0,"":[[0,null]]}`. Unrelated to the cap, and not addressed by the fix.
