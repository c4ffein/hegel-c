<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

# libhegel vs hegel-c, side by side

The same property written three times, against the same function under test
([`sut.h`](../experiments/libhegel-vs-hegel-c/sut.h)) and the same engine file:

- **lite libhegel**: the shortest program on libhegel's C ABI (`hegel.h`) that
  does the job correctly (finds the bug, shrinks it, prints the minimal
  counterexample once, says why a run errored), with no defensive extras;
- **careful libhegel**: upstream `libhegel/examples/` style, every call
  checked, everything freed, origin and blob printed;
- **hegel-c** (`hegel_c.h`).

Each pair's write-up (the "compared in" column) explains what each file does and
doesn't do. Lines are non-blank, non-comment. Measured on libhegel 0.53.2,
20 seeds, 2026-11-30 (first measured on 0.50.0, 2026-11-08); method and full output in
[`experiments/libhegel-vs-hegel-c/README.md`](../experiments/libhegel-vs-hegel-c/README.md)
(`make -C experiments/libhegel-vs-hegel-c run` reruns it).

| pair | lite libhegel | careful libhegel | hegel-c | compared in | the difference that matters |
|---|---|---|---|---|---|
| minimal | [lite_minimal.c](../experiments/libhegel-vs-hegel-c/lite_minimal.c)<br>45 lines | [raw_minimal.c](../experiments/libhegel-vs-hegel-c/raw_minimal.c)<br>73 lines | [hc_minimal.c](../experiments/libhegel-vs-hegel-c/hc_minimal.c)<br>14 lines | [minimal.md](../experiments/libhegel-vs-hegel-c/minimal.md) | all shrink to n = 5; lite must print only the *last* stamped failing case, or it prints the first-check replays too |
| crash | [lite_crash.c](../experiments/libhegel-vs-hegel-c/lite_crash.c)<br>51 lines | [raw_crash_fork.c](../experiments/libhegel-vs-hegel-c/raw_crash_fork.c)<br>88 lines | [hc_crash.c](../experiments/libhegel-vs-hegel-c/hc_crash.c)<br>14 lines | [crash.md](../experiments/libhegel-vs-hegel-c/crash.md) | without its own fork a libhegel test dies on the first SIGSEGV ([raw_crash.c](../experiments/libhegel-vs-hegel-c/raw_crash.c)); with one, lite matches `HEGEL_ISOLATED`'s speed |
| graph | [lite_graph.c](../experiments/libhegel-vs-hegel-c/lite_graph.c)<br>68 lines | [raw_graph.c](../experiments/libhegel-vs-hegel-c/raw_graph.c)<br>108 lines | [hc_graph.c](../experiments/libhegel-vs-hegel-c/hc_graph.c)<br>38 lines | [graph.md](../experiments/libhegel-vs-hegel-c/graph.md) | every engine call in the generator can end the case, so even lite checks them all; careful frees on 2 paths |
| tree | [lite_tree.c](../experiments/libhegel-vs-hegel-c/lite_tree.c)<br>82 lines | [raw_tree.c](../experiments/libhegel-vs-hegel-c/raw_tree.c)<br>138 lines | [hc_tree.c](../experiments/libhegel-vs-hegel-c/hc_tree.c)<br>35 lines | [tree.md](../experiments/libhegel-vs-hegel-c/tree.md) | the recursion retry loop has two RETRY cases that must not be mixed up; `hegel_draw_recursive` runs it |
| two bugs | [lite_twobugs.c](../experiments/libhegel-vs-hegel-c/lite_twobugs.c)<br>53 lines | [raw_twobugs.c](../experiments/libhegel-vs-hegel-c/raw_twobugs.c)<br>80 lines | [hc_twobugs.c](../experiments/libhegel-vs-hegel-c/hc_twobugs.c)<br>19 lines | [twobugs.md](../experiments/libhegel-vs-hegel-c/twobugs.md) | two origins needed even in lite (and they must outlive the case); with multiple failures on, lite prints one of two |
| misuse | [lite_misuse.c](../experiments/libhegel-vs-hegel-c/lite_misuse.c)<br>46 lines | [raw_misuse.c](../experiments/libhegel-vs-hegel-c/raw_misuse.c)<br>74 lines | [hc_misuse.c](../experiments/libhegel-vs-hegel-c/hc_misuse.c)<br>15 lines | [misuse.md](../experiments/libhegel-vs-hegel-c/misuse.md) | `[0, -1]` bounds: both libhegel versions blame LargeInitialTestCase; hegel-c names `min > max` |
| replay | [lite_replay.c](../experiments/libhegel-vs-hegel-c/lite_replay.c)<br>50 lines | [raw_replay.c](../experiments/libhegel-vs-hegel-c/raw_replay.c)<br>80 lines | [hc_minimal.c](../experiments/libhegel-vs-hegel-c/hc_minimal.c)<br>14 lines | [replay.md](../experiments/libhegel-vs-hegel-c/replay.md) | lite can replay a blob but never prints one; hegel-c prints the reproduce line with every failure |

**Same results:** all three versions shrink to the same counterexample on
every pair. Careful runs one execution more than hegel-c on every seed (its blob
replay). Lite runs exactly as many as hegel-c on every seed but one (tree,
seed 11: its span label is a different constant; `bugs:259bd571-1d96-4dec-a913-830fbecbb993`,
hegeldev/hegel#127, fixed in libhegel 0.53.4). Careful's and hegel-c's blobs are
byte-identical.

**Lines:** hegel-c is 1.8x (graph) to 3.6x (crash) fewer lines than lite, and
2.8x to 5.2x fewer than careful. About 32 lines of each lite file are the same
run loop, and about 56 of each careful one; a project would write that once,
as a harness.

**Cost:** hegel-c fork mode runs 26x (graph) to 55x (tree) the careful libhegel
wall time (every draw is a pipe round trip); nofork is 1.0x to 1.1x, and nofork
with the code under test in `HEGEL_ISOLATED` 6.8x on the graph pair.

**Coverage:** hegel-c binds 111 of libhegel 0.53.2's 233 functions; the other
122 are classified in [`tools/libhegel-coverage.toml`](../tools/libhegel-coverage.toml)
(`make check-libhegel-coverage`, gaps in [`TODO.md`](../TODO.md)).
