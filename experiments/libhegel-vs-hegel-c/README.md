<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

# libhegel directly vs hegel-c

What does hegel-c add over writing tests directly against libhegel's C ABI
(`hegel.h`)? Each property here is written three times, with the same
bounds, the same 100-case budget, the same function under test (`sut.h`,
shared and not counted) and **the same engine file**:

- `lite_<pair>.c`: the shortest libhegel program that does the job
  correctly (finds the bug, shrinks it, prints the minimal counterexample
  once, says why a run errored), with no defensive extras;
- `raw_<pair>.c`: the careful libhegel program, in upstream
  `libhegel/examples/` style (every call checked, everything freed, the
  origin and the blob printed);
- `hc_<pair>.c`: the same property on `hegel_c.h`.

Each pair's `<pair>.md` compares its three files: what each does and
doesn't do, the measured results, and the pitfalls.

| pair | lite | careful | hegel-c | write-up |
|---|---|---|---|---|
| 1 minimal | [lite_minimal.c](lite_minimal.c) | [raw_minimal.c](raw_minimal.c) | [hc_minimal.c](hc_minimal.c) | [minimal.md](minimal.md) |
| 2 crash | [lite_crash.c](lite_crash.c) | [raw_crash.c](raw_crash.c), [raw_crash_fork.c](raw_crash_fork.c) | [hc_crash.c](hc_crash.c), [hc_crash_iso.c](hc_crash_iso.c) | [crash.md](crash.md) |
| 3 graph | [lite_graph.c](lite_graph.c) | [raw_graph.c](raw_graph.c) | [hc_graph.c](hc_graph.c) | [graph.md](graph.md) |
| 4 tree | [lite_tree.c](lite_tree.c) | [raw_tree.c](raw_tree.c) | [hc_tree.c](hc_tree.c) | [tree.md](tree.md) |
| 5 two bugs | [lite_twobugs.c](lite_twobugs.c) | [raw_twobugs.c](raw_twobugs.c) | [hc_twobugs.c](hc_twobugs.c) | [twobugs.md](twobugs.md) |
| 6 misuse | [lite_misuse.c](lite_misuse.c) | [raw_misuse.c](raw_misuse.c) | [hc_misuse.c](hc_misuse.c) | [misuse.md](misuse.md) |
| 7 replay | [lite_replay.c](lite_replay.c) | [raw_replay.c](raw_replay.c) | [hc_minimal.c](hc_minimal.c) | [replay.md](replay.md) |

```
make -C experiments/libhegel-vs-hegel-c run LIBHEGEL_SO=/path/to/libhegel.so \
     [HEGEL_C_ROOT=<hegel-c tree>] [SEEDS="1 2 3"]
```

`run` builds everything, runs every program once per seed (`HEGEL_SEED`),
prints the table below, replays a blob each way and runs a leak check;
`make loc` gives the line counts only. Not part of `make test`.

## Setup of the measured run (2026-11-06)

**Re-run on 2026-11-30 on libhegel 0.53.2**: every number in this file and
in the pair write-ups is that run. Engine: `build/libhegel-0.53.2-source.so`
(built from the `deps/hegel` submodule at `libhegel/0.53.2`, sha256
`cfc81b77…e362ee1`); hegel-c: commit e101e84 plus the then-uncommitted
port to 0.53.2; `include/hegel.h` is 0.53.2's header; same machine, gcc
14.2, 20 seeds. The programs changed with the ABI:

- libhegel 0.52 replaced `hegel_test_case_should_capture` with
  `hegel_test_case_wants_output` (lite: a rename);
- `hegel_mark_complete` takes a summary and a detail after the origin, and
  rejects a failure without an origin. Careful passes its origin three
  times, as upstream's `examples/failing.c` now does (+2 lines a file).
  Lite passed NULL before; it now needs a string (+2 lines a file, none in
  lite_twobugs.c, which already had two);
- a NULL output callback now means "print nothing", so careful passes
  `hegel_output_stderr` to `hegel_run_start`, as upstream's examples do.

What moved against the 0.50.0 run, and why (each traced by running
instrumented copies of `lite_tree.c` and `lite_graph.c` on every release
from 0.50.0 to 0.53.2, 20 seeds each; the numbers are per run, shrink phase
only, means over the seeds):

| libhegel | tree: executions | tree: nodes built | nodes / execution | graph: executions |
|---|---:|---:|---:|---:|
| 0.50.0 to 0.51.3 | 2016 | 43360 | 21.5 | 2385 |
| 0.51.4 to 0.53.1 | 2405 | 70392 | 29.3 | 2385 |
| 0.53.2 | 1219 | 65709 | 53.9 | 1430 |

- **Fewer executions (both pairs): libhegel 0.53.2.** Its mutation shrink
  pass drops a candidate once five of its random continuations in a row
  run out of data, skipping the candidate's remaining continuations and
  its follow-up probes (upstream commit `7144f16eb`). Overruns per tree
  run went from 2026 to 841; the counterexamples and blobs are unchanged.
- **A different tree blob, and more work per tree run: libhegel 0.51.4**
  (`44b6c91b3`, "Shrink recursive values past their abandoned attempts").
  `hegel_recursion_finish` now records its accept / regenerate verdict as
  a boolean choice, so the choice sequence of every recursive value
  changed, and the shrinker can flip that choice: executions that build
  the tree more than once went from 125 to 268 a run, and the nodes built
  while shrinking from 43k to 70k. The graph pair, which has no recursion,
  did not move.
- **"A tree execution costs twice as much"** is those two together: 0.51.4
  added 62% more node-building, then 0.53.2 removed half of the
  executions, the cheap ones (an overrun stops early), leaving the total
  about where it was (-7%). Per execution that is 21.5 -> 53.9 nodes, and
  every node is 4 or 5 engine calls, each a pipe round trip in fork mode:
  hegel-c fork on seeds 1-6 takes 3.8 ms a case on 0.53.1 and 6.0 on
  0.53.2, for 56 s and 45 s in total. So 0.53.2 made the tree pair faster
  in every mode; only the per-case figure rose.
- On one seed of the tree pair lite no longer runs as many executions as
  the others: a libhegel bug, see "Exploration is identical" below.

The notes below describe the first run.

**Re-run on 2026-11-08** with the `lite_*` files added: the tables under "Results" and "Lines" are that run, on the same engine file, with hegel-c's working tree of that day (generator helpers, multiple-failure reporting and the new libhegel coverage included). The notes below describe the first run; nothing they say changed.

- Engine: libhegel 0.50.0, `libhegel-linux-amd64.so`, sha256
  `e290467d…fce56298` (matches the release's `.sha256`). raw_* link it
  directly (`-Wl,-rpath`); hc_* load it through
  `HEGEL_LIBHEGEL_PATH`.
- hegel-c: the main checkout's working tree as of today, built into a
  scratch copy and passed as `HEGEL_C_ROOT`. The worktree's commit
  (11b87e3) has no `hegel_alloc` / `hegel_draw_recursive` yet, so
  `hc_graph.c` and `hc_tree.c` don't build against it; the default
  `HEGEL_C_ROOT` (this repo) works once those land.
- `include/hegel.h`: libhegel 0.50.0's header copied unchanged (MIT,
  Antithesis, LLC; `include/hegel.h.license` carries the REUSE notice).
- gcc 14.2, -O2, 8 cores, Debian 13. 20 seeds (1..20) for every program.
- Stateful testing is not compared: hegel-c's stateful driver crashes on
  0.50.0 until the port in progress lands.

How things are measured:

- **execs**: executions of the property body, counted by `count_exec()`
  (`common.h`) appending one byte to a file, so executions inside fork
  children are counted too.
- **ms**: wall time of the whole process, median over the seeds.
- **lines**: non-blank lines once comments are removed (`loc.sh`);
  **boilerplate**: the lines between `/* B{ */` and `/* }B */` markers
  (run loop, settings, result reading, error-code mapping, frees,
  hand-written fork). Lines that mix a draw with its error check
  (`if ((rc = hegel_generate_integer (…)) != HEGEL_OK) return rc;`) are
  counted as property code, not boilerplate, which flatters the raw side.
  **chars**: non-whitespace characters outside comments.

How the raw side is written: as `libhegel/examples/failing.c` and
`spans_collections.c` do it (a `CHECK` macro for calls that can only fail
by misuse, any non-OK draw ends the case as OVERRUN), plus what a user
needs on failure that the examples don't print: the counterexample's
values, obtained by replaying the failure's blob with
`hegel_test_case_from_blob` and a `show` flag (the route `hegel.h`
describes), and the blob. Each raw file is self-contained, like the
examples; the ~54-line `main` is the same in all of them (see "Lines").

## Pairs

| # | property | function under test (bug) |
|---|----------|---------------------------|
| 1 minimal | n in [0, 100] fits a 5-slot buffer | `buffer_fits`: false for n >= 5 |
| 2 crash | `name_len (id) > 0`, id in [0, 100] | `name_of` returns NULL for id >= 42, `name_len` dereferences it (SIGSEGV) |
| 3 graph | nvert in [1, 20], edges via the collection protocol (max 40), endpoints < nvert, span per graph and per edge; `adj_build` stores 2 entries per edge | 3-slot adjacency rows silently drop the 4th neighbour |
| 4 tree | `+`/`-` tree, leaves 0..9, depth 50 / leaves 100, recursion protocol; `eval (simplify (e)) == eval (e)` | `simplify` rewrites `0 - b` to `b` |
| 5 twobugs | `midpoint (lo, hi)` over the full int range: A in [lo, hi]; B equals floor((lo+hi)/2) | A: `lo + hi` wraps; B: C division rounds toward zero |
| 6 misuse | len in [0, 10], then idx in [0, len - 1] | a bug in the **test**: len = 0 asks for [0, -1] |
| 7 replay | pair 1's blob replayed, then a blob that no longer fails | — |

Variants: `raw_crash_fork.c` (raw with hand-rolled isolation: draw in the
engine's process, fork for the code under test, signal = INTERESTING),
`hc_crash_iso.c` and `hc_graph_iso.c` (nofork + `HEGEL_ISOLATED`: one
draw per case, and a draw-heavy generator), `hcn_*` (the hc_*.c
sources built with `-Dhegel_run_test_n=hegel_run_test_nofork_n`, i.e.
hegel-c without per-case fork), `raw_replay.c` (raw_minimal + a `REPRO`
env var for `hegel_run_start_blob`).

## Results (20 seeds)

```
pair       side                       env    exits       execs med    [range] ms   rep  counterexample (seed 1)
------------------------------------------------------------------------------------------------------------------------
1 minimal  libhegel lite                     20x1        39           [38-42] 4    1    FAILED: n = 5
1 minimal  libhegel                          20x1        40           [39-43] 5    1    n = 5
1 minimal  hegel-c fork                      20x1        39           [38-42] 23   1    Draw 1: 5
1 minimal  hegel-c nofork                    20x1        39           [38-42] 5    1    Draw 1: 5
2 crash    libhegel lite (own fork)          20x1        58           [49-63] 17   1    FAILED: id = 42
2 crash    libhegel                          20x139      2            [2-5]  2    0    (none: Segmentation fault)
2 crash    libhegel + own fork               20x1        59           [50-64] 17   1    id = 42
2 crash    hegel-c fork                      20x1        58           [49-63] 31   1    Draw 1: 42
2 crash    hegel-c nofork                    20x139      2            [2-5]  3    0    (none: Segmentation fault)
2 crash    hegel-c nofork+ISOLATED           20x1        58           [49-63] 18   1    Draw 1: 42
3 graph    libhegel lite                     20x1        1434         [1337-1745] 51   1    FAILED: graph: nvert=1 nedge=2 edges=[(0,0) (0,0)]
3 graph    libhegel                          20x1        1435         [1338-1746] 47   1    graph: nvert=1 nedge=2 edges=[(0,0) (0,0)]
3 graph    hegel-c fork                      20x1        1434         [1337-1745] 1202 1    graph: nvert=1 nedge=2 edges=[(0,0) (0,0)]
3 graph    hegel-c nofork                    20x1        1434         [1337-1745] 53   1    graph: nvert=1 nedge=2 edges=[(0,0) (0,0)]
3 graph    hegel-c nofork+ISOLATED           20x1        1434         [1337-1745] 321  1    graph: nvert=1 nedge=2 edges=[(0,0) (0,0)]
4 tree     libhegel lite                     20x1        1225         [645-1707] 102  1    FAILED: expr = (0 - 1)
4 tree     libhegel                          20x1        1295         [646-1708] 125  1    expr = (0 - 1)
4 tree     hegel-c fork                      20x1        1294         [645-1707] 6819 1    expr = (0 - 1)
4 tree     hegel-c nofork                    20x1        1294         [645-1707] 137  1    expr = (0 - 1)
5 twobugs  libhegel lite                     20x1        54           [48-113] 5    1    FAILED: lo = -1, hi = 0, midpoint = 0
5 twobugs  libhegel                          20x1        55           [49-114] 5    1    lo = -1, hi = 0, midpoint = 0
5 twobugs  hegel-c fork                      20x1        54           [48-113] 29   1    lo = -1, hi = 0, midpoint = 0
5 twobugs  libhegel lite              multi  20x1        137          [119-607] 8    1    FAILED: lo = -1, hi = 0, midpoint = 0
5 twobugs  libhegel                   multi  20x1        139          [121-609] 8    2    lo = -2147483648, hi = -1, midpoint = 1073741823 ; lo = -1, hi = 0, mi
5 twobugs  hegel-c fork               multi  20x1        137          [119-607] 74   2    lo = -2147483648, hi = -1, midpoint = 1073741823 ; lo = -1, hi = 0, mi
6 misuse   libhegel lite                     20x1        1            [1-1]  3    0    run error: FailedHealthCheck: LargeInitialTestCase — the smallest na
6 misuse   libhegel                          20x1        1            [1-1]  3    0    run error: FailedHealthCheck: LargeInitialTestCase — the smallest na
6 misuse   hegel-c fork                      20x1        1            [1-1]  3    0    Health check failure: hegel-c: integer draw with min > max
```

`multi` = `HEGEL_REPORT_MULTIPLE_FAILURES=1`. `rep` = failures reported.

Per execution (ms / execs, medians): graph 0.033 raw, 0.037 hegel-c
nofork, 0.22 nofork + `HEGEL_ISOLATED`, 0.84 hegel-c fork; tree 0.097 raw,
0.106 nofork, 5.27 fork.

**Exploration is identical.** On every one of the 20 seeds of pairs 1-5,
the raw program ran exactly one body execution more than hegel-c (its
blob replay for display; hegel-c prints from the engine's own stamped
final replay), and hegel-c fork and nofork ran the same count. Lite ran
exactly as many as hegel-c on every seed of every pair but one: on seed 11
of the tree pair it ran 919 against 1640, and reached the same
counterexample. The cause is the value of its span label, through a
libhegel bug. `hegel.h` says labels "have no meaning beyond identity", but
the generation phase's span mutation (`try_span_mutation` in
`native/test_runner.rs`) groups spans in a hash map keyed by label and
picks a group by random index into the map's iteration order, which
depends on the labels' hash values. A different label therefore mutates
different spans, and the run generates different test cases: on seed 11
the first failure is case 16 with label 1 and case 22 with label 7 or
with hegel-c's hashed label, and shrinking starts from a different tree.
It needs a generation phase long enough for mutation to matter, which
among these 20 seeds only seed 11 has (the others fail within 5 cases).
The code is the same in 0.50.0; there the counts happened to match.
Checked with a 0.53.2 build that orders the groups by first appearance
instead: six label values (1, 2, 7, 12345 and two 64-bit constants) then
give the same count on all 20 seeds (1045 on seed 11), against two
different counts on the released engine. (libhegel 0.53.4 released that
ordering. On 0.53.5, 2026-12-08, lite, hegel-c fork and hegel-c nofork run
the same count on each of the 20 seeds of the tree pair, 1045 on seed 11;
the other numbers in this file were not re-measured.) The
reproduce blobs are byte-identical between the two sides (pair 3:
`AXic42AAAi5GIMHIyAhhQPkMGHwGAActAEY=`, pair 4:
`AXic42BgYGBkYGRk4GIEsYAEmMEAYwBFAAP6ADI=` on all seeds), including
pair 4, where the raw side runs the recursion protocol by hand and
hegel-c runs `hegel_draw_recursive`. hegel-c changes nothing about what
is generated or how it shrinks; every difference below is in the code
the user writes, what the user sees, and what it costs.

Leak check (`make leaks`, ASan + LSan, nofork for hegel-c): none of
raw_graph, raw_tree, hcn_graph, hcn_tree leaks — the raw side only after
care (below).

## Lines

```
file                lines  boilerplate   property   chars
lite_minimal.c         45           33         12    1378
raw_minimal.c          73           58         15    2077
hc_minimal.c           14            5          9     228
lite_crash.c           51           33         18    1516
raw_crash.c            73           58         15    2077
raw_crash_fork.c       88           70         18    2378
hc_crash.c             14            5          9     232
hc_crash_iso.c         16            5         11     259
lite_graph.c           68           33         35    2035
raw_graph.c           108           63         45    3270
hc_graph.c             38            5         33     920
hc_graph_iso.c         40            5         35     947
lite_tree.c            82           32         50    2467
raw_tree.c            138           76         62    3882
hc_tree.c              35            5         30     703
lite_twobugs.c         53           32         21    1718
raw_twobugs.c          80           59         21    2351
hc_twobugs.c           19            5         14     422
lite_misuse.c          46           33         13    1445
raw_misuse.c           74           59         15    2147
hc_misuse.c            15            5         10     261
lite_replay.c          50           36         14    1614
raw_replay.c           80           65         15    2356
raw_check.h            18            0         18     440
```

Of each raw file's boilerplate, ~56 lines are the same `main` (context,
settings, run loop, `mark_complete`, result and failure reading, blob
replay for display, five frees). A user with several tests would move it
into a harness once (≈ 60 lines, with a property callback and an origin
out-parameter, as here); per test that leaves the "property" column plus
the error-code plumbing woven into the generators: minimal 15 vs 9
property lines, graph 45 vs 33, tree 62 vs 30 (whole files: 3.6x the
characters for graph, 5.5x for tree).

## What the user sees (seed 1, trimmed)

Pair 1:

```
libhegel                                  hegel-c
FAILED: buffer_fits (n)                   Draw 1: 5
n = 5                                     Property test failed: n = 5 does not fit
blob: AAEAAAAACgEAAAAF
                                          === hegel-c: property test FAILED ===
                                          origin: HEGEL_ASSERT at hc_minimal.c:15
                                          message: n = 5 does not fit
                                          reproduce: HEGEL_C_REPRODUCE='1:AAEAAAAACgEAAAAF'
```

With no printing code of its own, the raw program reports nothing: the
engine prints nothing at the default verbosity, and the result carries
only origin, blob and caveat. The `n = 5` line exists because the raw
test replays the blob with a `show` flag (~10 lines in `main`).

Pair 2 (crash):

```
libhegel (natural)             libhegel + own fork        hegel-c fork / nofork+ISOLATED
Segmentation fault  (shell)    FAILED: crash: Segmentation fault   Draw 1: 42
exit 139, nothing else         id = 42                    Property test failed: test case crashed with
                               crash: Segmentation fault    signal 11 (Segmentation fault)
                               blob: AAEAAAAACgEAAAAq     origin: crash: signal 11 (Segmentation fault)
                                                          reproduce: HEGEL_C_REPRODUCE='1:AAEAAAAACgEAAAAq'
                                                          [ISOLATED: origin: HEGEL_ISOLATED at hc_crash_iso.c:17]
```

The natural raw program dies on the 2nd-5th case: no shrink, no input
shown, no blob. hegel-c nofork without `HEGEL_ISOLATED` behaves exactly
the same. With 15 lines of fork/waitpid (raw_crash_fork.c) the raw side
gets the same minimal input (42), the same blob, and the same execution
count; what it doesn't get is a channel from the child (an assert's
message, notes printed in the child, assume) — hegel-c's ISOLATED child
has one.

Pair 3 (graph):

```
libhegel                                        hegel-c
FAILED: adj_build stores 2 entries per edge     Draw 1: 1
graph: nvert=1 nedge=2 edges=[(0,0) (0,0)]      Draw 2: 0  (… Draw 5: 0)
stored 3 of 4 adjacency entries                 graph: nvert=1 nedge=2 edges=[(0,0) (0,0)]
blob: AXic42AAAi5GIMHIyAhhQPkMGHwGAActAEY=      Property test failed: stored 3 of 4 adjacency entries
                                                origin: HEGEL_ASSERT at hc_graph.c:43
                                                reproduce: HEGEL_C_REPRODUCE='1:AXic42AAAi5…'
```

For a structured value hegel-c's `Draw N:` trace (raw draws, no
collection decisions) is not readable on its own; both sides need a
printer. hegel-c's `hegel_note` takes a string, so the test formats into a
buffer (`fmemopen`, 5 lines in hc_graph.c and hc_tree.c).

Pair 5 (two bugs), with `HEGEL_REPORT_MULTIPLE_FAILURES=1`:

```
libhegel                                            hegel-c
FAILED: midpoint in [lo, hi]                        Draw 1: 0
lo = -2147483648, hi = -1, midpoint = 1073741823    Draw 2: -1
blob: AAIAAAAACgEAAAD/AAoEAAAAAAAAgA==              Property test failed: lo = -1, hi = 0, midpoint = 0
FAILED: midpoint is floor ((lo + hi) / 2)           origin: HEGEL_ASSERT at hc_twobugs.c:21
lo = -1, hi = 0, midpoint = 0
blob: AXicY2IAAi5GBjj1HwACBAEY
```

At the engine default both sides report one bug, B (the smaller one), on
all 20 seeds; the overflow bug A never shows until B is fixed. libhegel
reports both when asked (setting or env var). hegel-c, when this was
measured, set `report_multiple_failures` off after reading the environment
and had no option for it, so it could not report A. Fixed on 2026-11-06:
`hegel_run_options.report_multiple` or `HEGEL_REPORT_MULTIPLE_FAILURES=1`
now reports both, each shrunk (to 501 and -501 in
`tests/selftest/test_report_multiple.c`) with its own reproduce line.

Pair 6 (misuse in the test):

```
libhegel   run error: FailedHealthCheck: LargeInitialTestCase — the smallest natural input for this
           test is very large, … suppress the LargeInitialTestCase health check …
hegel-c    Health check failure: hegel-c: integer draw with min > max
```

With the examples' "any non-OK draw is an overrun" pattern, the raw test
turns `HEGEL_E_INVALID_ARG` into an overrun and the engine then blames
the input size — a misleading diagnosis. The engine's own diagnostic is
better than either (`generate_integer requires min_value <= max_value,
got [0, -1]`, measured by printing `hegel_context_last_error` in a
scratch variant), and a raw user who prints it gets it. hegel-c names the
cause but drops the bounds and gives no location.

Pair 7 (replay): both replay the n = 5 blob to the same failure and both
say a passing blob "did not reproduce" (exit 0). Raw needs 7 more lines
(`hegel_run_start_blob`, plus re-using the given blob for display since
a replayed failure carries none); hegel-c's line is printed with every
failure and needs no code. hegel-c's `N:` prefix also selects one run in
a multi-run binary.

## Conclusion

Where hegel-c adds value (measured here):

- **Crashes.** The natural libhegel test dies with the first crashing
  input (exit 139, 2-5 cases, no input, no blob). hegel-c fork mode or
  `HEGEL_ISOLATED` turns it into a shrunk failure (id = 42) with a
  reproduce line, at 0 extra lines. A raw user can get the same result
  with ~15 lines of fork/waitpid, but has no channel for asserts, notes
  or assume from inside the child.
- **Code volume**, against two libhegel baselines. Against the shortest
  correct libhegel program (lite), hegel-c is 1.8x (graph) to 3.6x
  (crash) fewer lines: the lite run loop is about 32 lines, the same in
  every file, and the generators keep their error-code checks (every
  engine call can end the case). Against the careful program, it is
  2.8x (graph) to 5.2x (minimal) fewer lines and 3.6x to 9.1x fewer
  characters. After factoring a run loop into a harness, the libhegel
  property code is still 1.1x (graph, lite) to 2.1x (tree, careful) the
  lines: error-code propagation and memory release.
- **Recursion.** The raw generator takes 55 lines (arena, node function,
  retry loop) against hegel-c's 13-line node function, and it is easy
  to get wrong. My first raw draft called `hegel_recursion_retry` after
  a mispriced `recursion_finish` (`hegel.h` forbids that) and leaked the
  nodes `simplify` unlinks. I caught both by rereading `hegel.h`; no
  tool or test flagged them. Both versions draw exactly the same choices.
- **Memory.** `hegel_alloc` / `hegel_realloc` remove every free path
  (graph: the raw side frees on 2 exit paths; tree: an arena). Both
  sides are leak-free under LSan; the raw side only by construction.
- **Reports.** A failure report (input trace, message, file:line origin,
  reproduce line) with no printing code; the raw side prints nothing
  unless the user writes the blob replay.
- **Distinct origins** come for free from `HEGEL_ASSERT`'s file:line; the
  raw side has to name an origin per check (here: 2 string literals).

Where it adds little:

- **Generation and shrinking**: identical. Same choices, same
  counterexamples, same blobs, same execution counts (±1) on all 20
  seeds; hegel-c's spans/collections/recursion calls are thin wrappers.
- **Simple properties** without crashes: the difference is boilerplate
  that a ~60-line harness absorbs once.
- **Structured counterexamples**: both sides need a printer; hegel-c's
  string-only `hegel_note` costs a `fmemopen` dance.

What hegel-c costs or hides:

- **Fork mode time**: 26x (graph) to 55x (tree) the raw wall time,
  0.84 / 5.27 ms per case against 0.03 / 0.10 ms; the per-case cost
  grows with the number of engine calls (every draw is a pipe round
  trip). Nofork costs 1.1x raw — and loses crash isolation unless
  the code under test is in `HEGEL_ISOLATED`, which costs about what a
  hand-rolled fork does (18 ms vs 17 ms on pair 2). On the graph pair,
  whose generator makes ~100 engine calls a case, nofork +
  `HEGEL_ISOLATED` takes 321 ms: 6.8x raw, against 26x for fork mode,
  because the block forks once per case and the draws stay in-process.
- **Multiple failures**: forced off, no option (pair 5: bug A is
  invisible). libhegel reports both on request. *Fixed since:*
  `report_multiple` / `HEGEL_REPORT_MULTIPLE_FAILURES=1` (opt-in; the
  default is still one failure per run).
- **Engine output**: verbosity forced to QUIET (`HEGEL_VERBOSITY=verbose`
  shows the engine's phase/case trace for raw, nothing for hegel-c).
  *Since 2026-11-08:* `hegel_event` / `hegel_event_value` are bound, and
  `show_statistics` (or `HEGEL_STATISTICS=1`) prints the engine's
  statistics.
- **Diagnostics**: misuse messages drop the engine's details (pair 6).
- **ABI coverage**: when measured, hegel-c bound 69 of libhegel 0.50.0's
  157 functions. *Since 2026-11-08:* 111, the other 46 classified in
  `tools/libhegel-coverage.toml` (`make check-libhegel-coverage`). *On
  0.53.2:* 111 of 233, the 76 new ones (time zones, more date and time
  values) classified, none bound. Still
  not reachable from hegel-c: test-case clones (multi-threaded
  generation) and the pretty printer.
- **Fork mode semantics**: state the body changes in the process doesn't
  survive the case; counting executions here needed an `O_APPEND` file
  for that reason.
