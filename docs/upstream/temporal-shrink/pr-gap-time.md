<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft pull request for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-10 against libhegel 0.53.5 (`main` at fad16118d).
The change is `fix-gap-time.patch` next to this file (`git apply` it on that commit).
Everything below the line is the text to post.

---

# Zoned datetimes: record a targeted draw's time of day as an untargeted draw does

Patch: `fix-gap-time.patch`, against `main` at `fad16118d` (libhegel 0.53.5). Issue text: `issue-gap-time.md`.

## Problem

A test failing on every skipped wall time in `America/New_York` shrinks to `2000-04-02T02:59:58.999999999`, one second and one nanosecond before the end of the gap, on 20 of 20 seeds. The first skipped wall time, `2000-04-02T02:00:00`, is nearer the origin and has a shorter choice sequence.

A targeted draw recorded `target index · half-width index · date · time`, the date and time counted inside the window `target ± half-width`. With every choice at its minimum the half-width is the narrowest (1 s + 1 unit) and the time is the window's first value, which is one second before the transition's later wall time: inside the gap, at its far end.

## Change

`libhegel/src/native/draws/zoned.rs`:

- The half-width is no longer a choice. A targeted draw records `target index · date · time`.
- The date choice is a day offset from the target's day, in the days the bounds hold within one day of the target (`draw_near`).
- The time choice is the one an untargeted draw records on that day: a count of units from the first value of the bounds on that day (`draw_time_on`, shared with `draw_datetime_in`).
- Fresh generation still picks a half-width of a second, an hour or a day with equal probability and samples the day and the time uniformly within it of the target, clamped into the bounds. That now happens inside the samplers. `Sampling::Uniform` carries the sub-range to sample.

So the distribution of what a targeted draw generates is meant to be the same as before (same half-widths, same uniform sampling within them), and a shrunk targeted draw moves toward the start of the target's day as an untargeted one does.

`libhegel/docs/datetime.md` §6.2: the node sequence and steps 4 and 5 describe the new choices.

## What it does not change

- The target index choice stays, so a failure on any transition still shrinks to the transition nearest 2000-01-01. Without bounds, the reproducer's `gap-wide` mode ends on the year 2000 gap on 20 of 20 seeds. Dropping the index as well (targets as sampling only) would make a targeted and an untargeted draw the same sequence, but the reported transition would then be the one generation found; I did not build that variant.
- A failure found by a targeted draw still cannot turn into an untargeted one, and its zone cannot step down the ladder, because the target index names a different instant in another zone. The reproducer's `pair-zoned` mode, seed 8, ends in `America/Matamoros` before and after this patch, which I attribute to this (from the code, not from the recorded choices).

## Compatibility

The choices of a targeted zoned draw change:

- The test cases a seed generates from `hegel_generate_zoned_datetime` and `hegel_generate_zoned_datetime_for_zone` change once.
- A database entry or reproduce blob holding a targeted zoned draw replays to another value, or as invalid when the sequence no longer fits. I did not test the stale-entry path beyond what the engine suite covers.

The release note says both. It is marked `patch`, as 0.53.4 was for a change of what seeds generate; make it `minor` if the blob change calls for that.

## Before and after

`temporal_shrink.c` (in the issue), 20 seeds, 1000 test cases, release build. "Shrink cases" is the mean number of test cases run after the first failure.

| mode | `fad16118d` | with this patch |
|---|---|---|
| `gap` (bounds = year 2000) | 0 of 20 on `2000-04-02T02:00:00`, 900 shrink cases | 20 of 20, 291 |
| `gap-wide` (no bounds) | 0 of 20, 984 | 20 of 20, 393 |
| `pair-zoned` | 0 of 20 on `2038-01-19T03:14:08+00:00[UTC]`, 330 | 0 of 20, 319 |
| `leap`, `pair`, `pair-after` (no zoned draw) | 7, 0, 20 of 20 | same output |

`pair-zoned` is the subject of the other patch (`fix-datetime-pair.patch`); the two are independent and apply in either order.

Output of `./temporal_shrink gap` with this patch:

```
seed  0: 2000-04-02T02:00:00             minimal     (found at test case 146, 294 more to shrink)
seed  1: 2000-04-02T02:00:00             minimal     (found at test case 57, 292 more to shrink)
seed  2: 2000-04-02T02:00:00             minimal     (found at test case 52, 292 more to shrink)
seed  3: 2000-04-02T02:00:00             minimal     (found at test case 6, 290 more to shrink)
seed  4: 2000-04-02T02:00:00             minimal     (found at test case 137, 289 more to shrink)
seed  5: 2000-04-02T02:00:00             minimal     (found at test case 66, 294 more to shrink)
seed  6: 2000-04-02T02:00:00             minimal     (found at test case 23, 288 more to shrink)
seed  7: 2000-04-02T02:00:00             minimal     (found at test case 143, 294 more to shrink)
seed  8: 2000-04-02T02:00:00             minimal     (found at test case 69, 293 more to shrink)
seed  9: 2000-04-02T02:00:00             minimal     (found at test case 98, 290 more to shrink)
seed 10: 2000-04-02T02:00:00             minimal     (found at test case 190, 289 more to shrink)
seed 11: 2000-04-02T02:00:00             minimal     (found at test case 286, 291 more to shrink)
seed 12: 2000-04-02T02:00:00             minimal     (found at test case 23, 291 more to shrink)
seed 13: 2000-04-02T02:00:00             minimal     (found at test case 275, 290 more to shrink)
seed 14: 2000-04-02T02:00:00             minimal     (found at test case 224, 291 more to shrink)
seed 15: 2000-04-02T02:00:00             minimal     (found at test case 377, 290 more to shrink)
seed 16: 2000-04-02T02:00:00             minimal     (found at test case 180, 294 more to shrink)
seed 17: 2000-04-02T02:00:00             minimal     (found at test case 224, 292 more to shrink)
seed 18: 2000-04-02T02:00:00             minimal     (found at test case 9, 290 more to shrink)
seed 19: 2000-04-02T02:00:00             minimal     (found at test case 37, 294 more to shrink)
gap: 20 of 20 failing seeds end on 2000-04-02T02:00:00
```

## Tests

In `libhegel/tests/embedded/native/draws/zoned_tests.rs`:

- new `a_failure_at_a_transition_shrinks_to_its_first_wall_time_nearest_the_origin`: in `America/New_York`, a gap failure shrinks to `2000-04-02T02:00:00` and a fold failure to `1999-10-31T01:00:00`, with the default spec and with bounds 1990..2030;
- new `a_targeted_draw_records_a_day_near_the_target_and_a_time_of_that_day`: the recorded choices and their ranges;
- `a_target_past_the_bounds_is_clamped_to_their_edge` rewritten: it replayed a half-width choice. It now checks over 60 seeds that a targeted draw lands within two seconds of the edge at about the rate of the narrowest half-width, and replays the new sequence;
- `targeted_draws_fire_at_their_rate_and_reach_transitions`, `every_zone_targets_the_interesting_instants`, `avoid_redraws_a_gap_time_within_the_sampler`: one choice fewer in the sequences they build or count.

## What was run

On this patch alone, on top of `fad16118d`:

- `cargo build -p hegeltest-c && RUST_BACKTRACE=1 cargo test -p hegeltest-c` (the two commands of `just libhegel::check-tests`): all pass, 2835 unit tests, 3 ignored as on `main`, and every integration test binary.

On this patch together with `fix-datetime-pair.patch`:

- `cargo fmt --all --check`, `cargo clippy -p hegeltest-c --all-features --all-targets -- -D warnings`: clean.
- `scripts/check-nocov-style.py`, `check-test-modules.py`, `check-internal-asserts.py`, `check-settings-env.py`, `check-workflow-timeouts.py`, `.github/scripts/test_release.py`: pass.
- `cargo test -p hegeltest-c`: all pass (2839 unit tests).
- The Rust frontend, since it has shrink tests over these draws: `RUST_BACKTRACE=1 cargo test -p hegeltest -p hegeltest-macros` (2465 passed, 0 failed, 94 ignored) and the same with `--all-features` (2891 passed, 0 failed, 94 ignored), the two commands of `just rust::check-tests` and `check-tests-all-features`.

Not run:

- `just check-coverage`: `cargo-llvm-cov` is not installed here. The new functions are small and the new tests go through both the fresh-generation and the replay path, but the 100% line check has not been confirmed.
- The other frontends' suites (Python, TypeScript, C++, Java, C#, OCaml, Go), the wasm build and Miri.
- `just` itself: the installed `just` (1.40) does not parse the root justfile's module syntax, so the recipes were run as their commands.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
