<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

# Pair 1, minimal: `n` in [0, 100] must fit a 5-slot buffer

`buffer_fits (n)` is false for n >= 5 ([sut.h](sut.h)). One draw, one check.

| file | code lines | of which boilerplate | what it does |
|---|---:|---:|---|
| [lite_minimal.c](lite_minimal.c) | 45 | 33 | finds and shrinks the bug; prints `FAILED: n = 5`, or the engine's message if the run errors |
| [raw_minimal.c](raw_minimal.c) | 73 | 58 | the same, in upstream's `examples/` style: every call checked (`CHECK` aborts with the engine's message), every handle freed; prints the origin, the counterexample (by replaying the failure's blob) and the blob |
| [hc_minimal.c](hc_minimal.c) | 14 | 5 | a full failure report (draw trace, message, `file:line` origin, reproduce line) with no printing code |

Measured over 20 seeds on libhegel 0.53.2 (see [README.md](README.md)): all three shrink to n = 5 on every seed, after 39 executions (median) for lite and hegel-c, 40 for careful (its extra blob replay). 4 ms for lite, 5 ms for careful and for hegel-c nofork, 23 ms in fork mode.

## lite vs careful (45 vs 73 lines)

The engine work is the same. Careful adds what a test you rely on needs:

- **Return codes.** Lite checks only the draw. A failing `hegel_settings_new` or `hegel_run_start` goes unnoticed, and the run loop then reads uninitialized handles.
- **The origin.** Careful names the check (`"buffer_fits (n)"`) and prints it. Since libhegel 0.52 a failure must come with an origin, a one-line summary and a detail, so lite can no longer pass `NULL`: it passes one fixed string (`"property failed"`) as all three, which is fine for one check (see [twobugs.md](twobugs.md) for two). Careful passes its origin three times, as upstream's `examples/failing.c` does.
- **The blob.** Careful prints it, so the failure can be replayed later ([replay.md](replay.md)). Lite prints none.
- **Frees.** Careful frees every handle; lite lets the process exit.

## The pitfall lite has to get right

To print the counterexample, lite prints from the cases the engine stamps for capture (`hegel_test_case_wants_output`, which was `hegel_test_case_should_capture` before libhegel 0.52). The engine stamps more than the final replay: it also stamps the first check of each failure it discovers. Printing every stamped failing case gives this, on seed 1 (the same on 0.50.0 and 0.53.2):

```
FAILED: n = 55
FAILED: n = 55
FAILED: n = 55
FAILED: n = 55
FAILED: n = 5
```

Lite keeps the *last* stamped failing case and prints it after the run. Careful avoids the question by replaying the reported blob (one more execution); hegel-c's runner does what lite does, per origin.

Lite could drop the stamp check entirely (2 lines in every lite file) and just keep the last failing case: in a deterministic run the final replay is the run's last execution, so the output is the same (checked on seeds 1–10 for minimal, graph and tree, and in libhegel 0.50.0's `final_replay`). It doesn't, because that order is how the engine happens to work, not something `hegel.h` documents; the stamp is the documented contract, and following it is part of "correctly".

## What hegel-c adds (14 lines)

The run loop, the result reading, the capture and the report are in the runner. The test is the property and one `hegel_run_test_n` call. `HEGEL_ASSERT`'s `file:line` is the origin, and the reproduce line is printed with every failure. The cost is in fork mode (23 ms here: every draw is a pipe round trip); nofork is as fast as libhegel.
