<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft pull request for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-10 against libhegel 0.53.5 (`main` at fad16118d).
The change is `fix.patch` next to this file (`git apply` it on that commit).
Everything below the line is the text to post.

---

# Delete the repetitions of a grammar string before hoisting into them

Fixes the issue "A string drawn from a grammar can be reported far from minimal: one accepted hoist per sibling uses up the 500-improvement cap".

Base: `main` at fad16118d (libhegel 0.53.5). libhegel only; the frontends are untouched.

## The problem

`shrink_grammar_node` ran `hoist_rules` until no hoist was accepted, and only then `delete_repetitions`. On a wide derivation (hundreds of sibling subtrees under one repeat, most of them irrelevant to the failure) every sibling that could be simplified took one accepted hoist, and `MAX_SHRINKS` (500) was reached before a single repetition had been deleted. With `start: ("(" start ")")*` and "nests three deep", seed 31 went from 3,080 to 1,286 characters and stopped; the minimum is `((()))`.

`delete_repetitions` had a limit of its own: its widest window is 8, so more than 4,000 deletable repetitions cost more than 500 accepted deletions.

## What changes

`libhegel/src/native/shrinker/grammar.rs`:

- `hoist_rules` and `delete_repetitions` become one walk of the derivation in pre-order, `hoist_and_delete`. At a rule node it tries that node's hoists (`hoist_into`, smallest descendant first, as before). At a repeat it deletes all the repetitions (`delete_every_repetition`), then windows (`delete_windows`). The walk reaches a repeat before the nodes inside its repetitions, so a subtree the failure does not need is deleted with its neighbours instead of being hoisted into first.
- After an accepted hoist the walk looks again at the node now in that place, rather than starting over from the first pair of the whole derivation. The outer loop of `shrink_grammar_node` still runs rounds until one changes nothing, so earlier nodes are tried again in the next round.
- `delete_windows` keeps the base widths 8, 4, 2, 1 from the back. A window that was accepted is followed by one twice as wide; when a wider one is rejected the width goes back to the base width at the same position. A run of `n` deletable repetitions costs about `log2(n/8)` accepted deletions rather than `n/8`.

`libhegel/src/native/lark/layout.rs`: `Layout::repetitions(index)` gives the repetitions of one repeat node; `Layout::repeats()` is now built on it and returns what it did.

`libhegel/docs/grammar-strings.md` and the module documentation describe the new order. `libhegel/RELEASE/grammar-shrink-siblings.md` is the release note (`RELEASE_TYPE: patch`).

## Why this is safe

- **No new kind of edit.** Every candidate is one the two old passes could propose: a pair from `Layout::hoists`, all the repetitions of a repeat, or a run of consecutive repetitions (a wider window is what several accepted windows of the base width added up to). Each is still a splice judged by the parser and then by the test.
- **Same fixed points.** A round that changes nothing has tried every hoist pair, every whole-repeat deletion and every window of 8, 4, 2 and 1 at every position, exactly the candidates the old passes tried in a round that changed nothing. The set of strings the pass can stop at is unchanged. Which of them a given run reaches can differ, because the order of the accepted edits differs (see "Differences in what is reported").
- **Hoists still come first along a path.** The hoist into a node is tried before any deletion below it, so "the whole text is replaced by a small part of itself" still happens in one step (test `a_hoist_into_a_rule_comes_before_the_deletions_inside_it`). What changed is the order between a repeat and the nodes inside its repetitions.
- **No extra work where nothing is accepted.** The candidates of a round without progress are the same, so a string that is already minimal costs what it did. With progress, the walk proposes far fewer candidates, because it no longer starts over after each accepted hoist (seed 31: 492,949 candidates before, 1,403 after).

## Tests

New, in `libhegel/tests/embedded/native/shrinker_grammar_tests.rs`:

- `siblings_the_text_can_do_without_are_deleted_before_they_are_hoisted_into`: 600 groups `(()())` and one `((()))` in the middle shrink to `((()))` in fewer than 40 improvements.
- `siblings_that_all_fail_are_deleted_down_to_one`: 600 groups `((()))`, through `Shrinker::shrink`, same result.
- `a_long_run_of_repetitions_is_deleted_in_windows_that_double`: 5,000 `a` under "at least three" shrink to `aaa` in fewer than 40 improvements.
- `a_hoist_into_a_rule_comes_before_the_deletions_inside_it`: guards the order that was kept.

In `libhegel/tests/embedded/native/lark/layout_tests.rs`: `repetitions_are_those_of_the_repeat_at_a_node_and_none_elsewhere`.

`a_repeat_that_goes_with_its_repetitions_does_not_hide_the_next` now calls `hoist_and_delete`.

The first three fail on the unmodified shrinker: I ran them with `grammar.rs` and `layout.rs` as at fad16118d. Two end with `Err(Stop)` (the improvement cap), the third with hundreds of groups flattened to `()` and the rest still `((()))`, where `((()))` alone is expected.

What was run, on the patched tree, Linux x86-64, rustc 1.99.0:

| command | result |
|---|---|
| `cargo build -p hegeltest-c` then `RUST_BACKTRACE=1 cargo test -p hegeltest-c` (what `just libhegel::test` runs) | unit tests: 2838 passed, 0 failed, 3 ignored. Integration tests: all 15 binaries passed (193 tests). |
| `cargo test -p hegeltest --test test_lark` (Rust frontend, grammar tests) | 25 passed |
| `cargo fmt --all --check` | clean |
| `cargo clippy -p hegeltest-c --all-features --all-targets -- -D warnings` | clean |
| `scripts/check-nocov-style.py`, `scripts/check-test-modules.py`, `scripts/check-internal-asserts.py` | pass |
| `check_release_files` of `.github/scripts/release.py` on the changed paths | no problems |

Not run: the coverage job (no `cargo-llvm-cov` on this machine; the new branches are each reached by one of the tests above by my reading, which CI will confirm or not), clippy for the whole workspace, the rest of the Rust frontend's suite, the Python and other frontends, Miri, conformance.

## Before and after

Release builds of fad16118d and of the patched tree, driven through the C ABI. "Test runs" are executions of the test after the first failure; "candidates" is the count in the shrinker's debug summary ("a total of N calls"). Wall times are from a machine that was doing other work, so treat them as rough; the counts are exact and repeatable.

### The reproducer of the issue, seeds 0 to 199

Grammar `start: ("(" start ")")*`, property "nests three deep", 500 test cases, default `max_size`.

| | before | after |
|---|---|---|
| runs not reporting `((()))` | 7 (1,020 to 3,078 characters) | 0 |
| improvements, median / max | 1 / 500 | 1 / 16 |
| test runs after the first failure, median / max / total | 31 / 1,021 / 11,873 | 31 / 47 / 6,317 |
| candidates, median / max / total | 887 / 1,000,263 / 5,292,739 | 797 / 2,580 / 163,352 |
| wall time of the whole run, median / max / total | 0.03 s / 12.6 s / 69.8 s | 0.03 s / 0.19 s / 6.5 s |

Seed 31: 3,080 → 1,286 characters in 500 improvements, 519 test runs and 4 to 6 s before; 3,080 → 6 in 7 improvements, 35 test runs and 0.12 s after.

### Other grammars and properties

Nine scenarios (source in `bench.c`, attached; `bench <scenario> <seed>`, built like the reproducer): the parentheses grammar with four properties, a JSON grammar with two, an arithmetic grammar with left-recursive rules, a statement list, and a right-recursive list. 40 seeds for the first four, 240 for the others.

| scenario | reported length, mean | runs shorter / longer | runs at the cap | improvements, max | test runs, total | candidates, total |
|---|---|---|---|---|---|---|
| parens, nests 3 deep | 38.0 → 6.0 | 1 / 0 | 1 → 0 | 500 → 7 | 2,173 → 1,260 | 592,244 → 25,768 |
| parens, nests 8 deep | 16.0 → 16.0 | 0 / 0 | 0 → 0 | 419 → 14 | 10,781 → 5,184 | 713,638 → 51,683 |
| parens, two groups nest 3 deep | 49.5 → 12.0 | 2 / 0 | 2 → 0 | 500 → 18 | 4,705 → 2,425 | 1,239,510 → 33,851 |
| parens, 40 top-level groups | 484.1 → 80.0 | 8 / 0 | 8 → 0 | 500 → 62 | 12,114 → 7,281 | 7,369,361 → 83,733 |
| JSON, a `null` nested 3 deep | 15.80 → 15.86 | 0 / 5 | 0 → 0 | 382 → 21 | 65,183 → 54,631 | 810,311 → 105,453 |
| JSON, `true` and `false` in two elements (237 runs, see below) | 33.48 → 33.67 | 44 / 50 | 0 → 0 | 383 → 24 | 149,408 → 91,529 | 2,920,410 → 182,719 |
| arithmetic, a `/` inside two parentheses | 12.91 → 12.91 | 0 / 0 | 0 → 0 | 26 → 26 | 64,046 → 59,007 | 135,790 → 89,465 |
| statements, nests 3 deep | 11.50 → 11.45 | 65 / 63 | 0 → 0 | 230 → 18 | 32,495 → 20,431 | 59,172 → 37,375 |
| right-recursive list, a `b` nested 2 deep | 6.31 → 6.31 | 0 / 0 | 0 → 0 | 6 → 6 | 12,083 → 12,067 | 44,886 → 44,288 |

Every run that stopped at the cap before now reaches the minimum of its scenario. No scenario runs the test more often than before.

### Differences in what is reported

Where the shrinker already stopped at a local minimum that is not the global one, the order of edits decides which local minimum, and the fix changes the order:

- **JSON, `null` nested three deep:** 5 of 240 runs report a string 2 to 5 characters longer, none a shorter one (mean +0.06 characters). For example `{"":0,"":[[null]]}` before and `{"":0,"":{"":[null]}}` after, or `[0,[[null]]]` before and `[0,[0,[null]]]` after. All five keep a filler element at the head of a list, which no pass can delete (the repetitions of `value ("," value)*` are `"," value`, so the first `value` is not one). 220 of the 240 runs are above the smallest length of the scenario both before and after, for the same reason.
- **JSON, two elements:** 44 runs shorter, 50 longer, mean +0.19 characters with a standard error of 0.23.
- **Statements:** 65 shorter, 63 longer, mean −0.04.

I read these as noise between local minima, with a small one-sided effect in the first scenario. They are not the cap: improvements stay below 25.

Three seeds of the JSON two-element scenario (87, 196 and 226) are left out of its row: before and after alike they make one improvement and then run into the 300-second shrinking deadline with a string of 3,616 to 6,324 characters. That is a different problem (each candidate takes about 0.3 s) which this change neither causes nor fixes.

## Not in this change

- A signal that shrinking stopped at a budget (the improvement cap, the stall guard or the deadline). Requested separately.
- Deleting the first element of a separated list.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
