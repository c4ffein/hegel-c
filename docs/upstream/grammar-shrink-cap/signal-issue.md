<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft issue (feature request) for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-10 against libhegel 0.53.5 (`main` at fad16118d).
The reproducer is also `repro.c` next to this file.
Everything below the line is the text to post.

---

# libhegel: a run result does not say that shrinking stopped at a budget

**Version:** libhegel 0.53.5 (`main` at fad16118d).

## Problem

Three budgets can end the shrinking of a failure before the shrinker has reached a fixed point:

1. **The improvement cap.** After `MAX_SHRINKS` = 500 accepted improvements (`libhegel/src/native/core/mod.rs:114`), `Shrinker::consider`, `consider_reshaped` and `probe` return `ShrinkHalt::Stop` (`libhegel/src/native/shrinker/mod.rs:414`, `:452`, `:498`, and `shrinker/mutation.rs:165`). `Shrinker::shrink` absorbs it (`mod.rs:845`, `absorb_stop`) and the run goes on to report whatever the shrink target was at that point.
2. **The stall guard.** Once `calls - calls_at_last_shrink >= max_stall`, `consider` and `probe` answer "not an improvement" without running the candidate (`mod.rs:417-422`, `:501-506`). The passes then see every remaining candidate rejected, and the scheduler reads the quiet iteration as a fixed point (the doc comment of `fixate_shrink_passes` in `shrinker/scheduling.rs` describes this).
3. **The wall-clock deadline.** After `MAX_SHRINKING_SECONDS` = 300 (`core/mod.rs:121`) every execution method returns `ShrinkHalt::Stop` and `Shrinker::timed_out` is latched.

Only the third leaves a trace, and only as text: `shrink_origin` returns `shrinker.timed_out` (`libhegel/src/native/test_runner.rs:1970`) and the runner prints `slow_shrink_warning()` through the output callback unless the run is quiet (`test_runner.rs:840-842`). For the first two nothing is recorded: `Shrinker::improvements` and `max_improvements` are not read after `shrink()` returns.

What a caller of the C ABI can read off a failed run is `hegel_run_result_status`, and per failure `hegel_failure_origin`, `hegel_failure_reproduction_blob`, `hegel_failure_caveat`, `hegel_failure_output` and `hegel_failure_diagnostic`. The caveat is about nondeterminism only (`hegel.h`: "its standing under the run's nondeterministic handling ... or NULL for a deterministic failure"). So a frontend cannot tell a counterexample that is a fixed point of the shrinker from one that is whatever was left when a budget ran out, and cannot print "this may not be minimal".

I checked on 0.53.5 what the output callback receives for a shrink that stops at the improvement cap (the reproducer of the grammar issue, seed 31, where a 3,080-character failing string is reported at 1,286 characters and the minimum is 6):

- quiet, normal and verbose verbosity, with and without `show_statistics`: nothing about the shrink (verbose prints the phase markers and each test case's summary);
- debug verbosity: the shrink profile, whose first line is `Shrinking made a total of 492949 calls of which 500 shrank.` The cap can be inferred from the number 500, by someone who knows it.

A caller that runs quiet (a frontend that prints its own report) also never sees the deadline warning.

## What Hypothesis does

Hypothesis has the same two limits (`MAX_SHRINKS = 500` and `MAX_SHRINKING_SECONDS = 300`, `hypothesis/internal/conjecture/engine.py`) and records which one ended the run as an `ExitReason`: `max_shrinks` ("shrunk test case 500 times") or `very_slow_shrinking` ("shrinking was very slow"). The statistics report prints it as `Stopped because ...` (`hypothesis/statistics.py:132` in 6.170.40).

## Related work in this repository

Draft PR #130 ("Port Hypothesis observability to libhegel", open) adds a `stop_reason` to the run statistics with the same two strings, printed in the statistics block and carried in the final `info` observability record. Its `FINDINGS.md` lists, under "Still missing", a per-pass-invocation record with "why it stopped (`finished`, `improved`, `stalled`, `improvement_cap`, `deadline`)". Both are run-level and for people or log processing: they need `show_statistics` or the observability setting, they are text, and with several failures in one run (`report_multiple_failures`) they do not say which failure's shrink was cut short. I found no issue or PR about a per-failure signal.

## Proposal

Record, per failure, how its shrink ended, and expose it next to the other `hegel_failure_*` accessors:

<!-- /ignore upstream draft: libhegel code, not hegel-c; the files are next to this one -->
```c
typedef enum hegel_shrink_outcome_t {
    /* The shrinker ran until no pass could improve the counterexample. */
    HEGEL_SHRINK_OUTCOME_COMPLETE = 0,
    /* No shrink ran: the shrink phase is off, or the failure comes from a blob replay. */
    HEGEL_SHRINK_OUTCOME_NOT_RUN = 1,
    /* Stopped after the maximum number of accepted improvements. */
    HEGEL_SHRINK_OUTCOME_IMPROVEMENT_CAP = 2,
    /* Stopped at the wall-clock budget for shrinking. */
    HEGEL_SHRINK_OUTCOME_DEADLINE = 3,
} hegel_shrink_outcome_t;

hegel_result_t hegel_failure_shrink_outcome(hegel_context_t *ctx,
                                            const hegel_failure_t *f,
                                            hegel_shrink_outcome_t *out_outcome);
```

Notes on the shape:

- The value is per failure because `shrink_origin` runs once per origin, each with its own `Shrinker`.
- The deadline is shared by all origins of a run (`shrink_deadline`), so an origin whose shrink never started because an earlier one used the budget would also report `DEADLINE`.
- Whether the stall guard deserves a value of its own is a judgment call. It is a heuristic for "no more progress is likely" and fires on healthy shrinks too, so reporting it would mark many minimal results as doubtful. If it is exposed, a count is probably more useful than a flag (candidates skipped by the guard in the final iteration).
- The nondeterministic path shrinks with `GraphShrinker`, which has a `timed_out` flag and no improvement cap; it would report `COMPLETE` or `DEADLINE`.
- A frontend that prints its own report would turn `IMPROVEMENT_CAP` and `DEADLINE` into a line such as "shrinking stopped early; this counterexample may not be minimal".

Independently of the accessor, a one-line notice for the improvement cap, printed like the existing `slow_shrink_warning()` when the run is not quiet, would make the two limits consistent for callers that show the engine's output.

Plumbing, as far as I traced it: latch a flag in `Shrinker` where the three `improvements >= max_improvements` checks return `Stop`; return it from `shrink_origin` with `timed_out`; keep it on the origin's counterexample; copy it into `backend::Failure` (`libhegel/src/backend.rs:464`) and the C failure snapshot (`libhegel/src/lib.rs`, next to `caveat`); regenerate `include/hegel.h`. I have not written this patch: it is a C ABI addition that every frontend would want to surface, and it overlaps with what #130 is building, so the shape should be agreed first.
