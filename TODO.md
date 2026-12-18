<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

# TODO

## Choices to make (2026-12-10)

Each waits for a decision, not for work.

1. **The engine's printer.** Decided 2026-12-13: the 27 printing functions
   (25 printer, `hegel_test_case_block`, `hegel_test_case_set_worker`) are
   deliberate in `tools/libhegel-coverage.toml`, `hegel_test_case_clone` is
   the one gap, and `hegel_notef` is the formatter
   (`tests/selftest/test_notef.c`). Still open: a name on each `Draw N:`
   line (the draw functions take no name, so it needs new API).
2. **The blind benchmark: here or in c4ffein/bugs?** Decided 2026-12-14:
   hunting leaves, replay stays. Moved to `benchmark/` in c4ffein/bugs: the
   corpus, the blind-recall and hunt runs with their briefs, the corpus
   tools, `pick-target.py`, `stage-rediscovery.py` and
   `rediscovery-workflow.js`. Stays: the library, the pins and harnesses,
   the pin and harness runs (`docs/runs.toml`), both skills, sashiko's pin
   and `docs/sashiko-gap-analysis.md` (the `hegel-bughunt` skill points at
   it). Git history here still holds the corpus, so a blind hunter gets an
   arena (`stage-rediscovery.py`), never a clone. The two skill validations
   below are recorded there (`benchmark/runs.toml`) when they run. The
   hunting backlog further down this file has not been moved.
3. **Committing the 2026-12-09/10 work** (uncommitted: about 3,900 added
   lines, 62 changed and 26 new files). Proposed split, each green alone:
   sanitizer build and CI job with the two test fixes; the `maple_prealloc`
   keyspace fix with its run; temporal values and fault pause; time zones;
   runner items (profile timeout, clean-fork suite, database test, case
   teardown); float options and rule weights; Linux harness rebuild;
   `docs/upstream/` drafts; TODO. Straight to main or a branch, and v0.1.0
   right after? The two quick-win diffs are kept apart in
   `.claude/worktrees/qw-a` and `qw-b` (gitignored) until then.
4. **The four engine reports in `docs/upstream/`**: post them (issue, then
   pull request) and give each its entry in c4ffein/bugs. Listed under
   "Engine reports waiting to be sent" below.
5. **Two old questions**: is the review-readiness packet (below) still
   wanted, and should the line about commit `5b87b45` go?
6. **A real kernel as the code under test** (`experiments/uml/`, a spike
   of 2026-12-14, two targets). A User-Mode Linux kernel is booted per
   case on a generated filesystem image. Both targets reach the
   criterion on three seeds: red without the upstream fix with its
   symptom, green with it, the failure shrunk to one changed field, the
   red blob not reproducing on the fixed kernel.
   - `fs/minix` `8c97a6ddc956` (a UBSAN shift in `statfs`), and `fs/adfs`
     `dd9d3e16c2d5` (a boot block with `nzones = 0`; the kernel faults,
     no sanitizer needed). About 29 ms per boot and 2,000 cases a minute
     on a quiet machine, 2.5 times slower with KASAN; the shrink costs
     1,200 to 2,100 boots.
   - The second target needed no new idea: 362 lines of its own (314 the
     image generator) on 1,155 shared.
   - **By-catch**: the adfs kernel with the fix has three more reports,
     each shrunk to one field (`README.md` there, "Three more reports").
     Two are already on the kernel list without a merged fix (the
     division in `adfs_statfs`, June 2026; the out-of-bounds map read,
     March 2026). The third, a shift by an unvalidated `log2bpmb`
     (`fs/adfs/adfs.h:194`), was not found there in a short search: to
     check on lore, then an entry in c4ffein/bugs and a report if new.
   - **To decide; recommended 2026-12-14: not a pin kind yet.** A pin of this kind is two
     kernel builds (about 5 minutes, 3.6 GB), the fix's own commit may not
     build as UML (one of two here needed an upstream build fix), and the
     verdict depends on wall time: under a load average above 200 a
     green run failed on a boot deadline. Next: one target that is not a
     superblock validator (`fs/squashfs` `fdb24a820a58` is the
     candidate), then decide; if promoted, as its own project
     (`tests/irl/linux-uml/`), with the ten things `pin-worktree.sh` and
     `pin-run.sh` would have to learn listed in that README.
   - What it asked of the library, none done:
     - the fork-mode pipe descriptors are not close-on-exec, so a body
       that execs a program hands them over (the harness closes them
       itself; fork-clean passes them through an exec on purpose, so the
       flag has to be cleared there);
     - `timeout_ms` kills the forked body, not a process the body started;
     - about 80 lines of "run this argv with a deadline, tell me how it
       ended, give me its output": written once for both targets, so a
       cost per pattern, still a candidate helper;
     - no integer draw biased by magnitude: `hegel_draw_u64 (tc, 0, 255)`
       is 0 about once in seventy draws, and a bug that needs "exactly 0"
       in one field of sixty took thousands of cases until the harness
       drew a bit count first;
     - no way to say "these origins are known, keep generating": the run
       stops at the first failing origin, so the harness passes and
       counts the known ones itself.

## Next up (2026-10-21)

- **First tag (v0.1.0), which c4ffein/bugs waits for**: every hegel-c pin is
  a witness there with `ref = "pending"`; with a tag, its PLAN Phase 5 can
  run them on each new upstream release. The engine pin is libhegel 0.53.7
  (bumped 2026-12-17), with every Scotch and Linux pin re-run on it (runs
  `2026-12-17-*-pins-libhegel-0-53-7`). Left: tag, say so in the README,
  and point the witnesses at the tag in c4ffein/bugs.
- **Follow-ups of the 2026-11-12 series** (bool + `hegel_draw_url_alloc`,
  per-case timeout, graph bench row) **and of the libhegel 0.51.1 bump**:
  - Commit `5b87b45` is the per-case timeout but carries the message of
    `6c6dd6c` ("hegel_draw_url_alloc: ..."). It is pushed: rewording it
    rewrites main. Decide, or leave it and let this line be the record.
- **libhegel coverage.** hegel-c binds 195 of libhegel 0.53.7's 243
  functions; `tools/libhegel-coverage.toml` lists the 48 others, 37 as
  deliberate (the verbosity and database getters, our own context / label
  / replay, grammar placeholder markers, the stderr callback, the pretty
  printer) and 11 as gaps (`hegel_test_case_clone` and the 10
  observability functions of 0.53.6). `make check-libhegel-coverage` fails on a
  function in neither list, so a bump can't add an unclassified one
  (`LIBHEGEL_VERSION=<new>` runs it against the new header before bumping).
  The gaps:
  - *Arguments passed as constants* (audit of 2026-12-10; the functions are
    bound, the options are not reachable from `hegel_c.h`):
    - text: `hegel_draw_text` takes sizes only; the engine's generator also
      takes a codec (`"ascii"`, `"latin-1"`, `"utf-8"`), a codepoint range,
      Unicode categories to keep or drop, and characters to include or
      exclude. The largest of these gaps: ASCII-only or alphabet-restricted
      strings need a regex today.
    - regex: always full-match over every non-NUL character; the engine
      also does search-style matching and takes an alphabet.
    - booleans: `hegel_draw_bool` is always p = 0.5; the engine takes p.
    - floats: no smallest nonzero magnitude (hegel-rust's `allow_subnormal`).
    - stateful: every invariant is `always_check` (the engine can sample
      them), every rule is in one group, concurrency is fixed at 1 (the
      last two go with multi-threaded generation).
    - collections: `hegel_collection_reject` passes no reason.
  - *Observability* (libhegel 0.53.6, classified 2026-12-17; 10
    functions). The files work unbound: `HEGEL_OBSERVABILITY=1`,
    hegel.toml or `settings = "observability=<dir>"` write a JSON line per
    test case and the run statistics, in fork, fork-clean and nofork
    mode, with our `Draw N:` lines and notes as the case's
    representation (checked by hand on 0.53.7; no selftest yet). Not
    reachable from `hegel_c.h`:
    - a typed `hegel_run_options` field for the directory and the
      observed phases, with their `hegel_resolve_options` read-back (the
      four settings functions);
    - records in memory: the per-run callback and the cross-run
      listeners. In fork mode they would run in the runner, never in the
      body, like zone-source callbacks;
    - what a frontend adds to a record: `arguments` (a JSON object of
      the drawn values, empty today: hegel-c has no names for draws) and
      `generate:<name>` / `execute:test` timings (without them the
      engine fills `execute:test` with its own measure of the case),
      behind `hegel_test_case_wants_observation`.
    An observed case asks for its output, so with observability on every
    recorded case sends its draw lines and notes to the engine, not only
    the replays of a failure.
  - *Multi-threaded generation* (`hegel_test_case_clone`). **Not merged
    (decided 2026-12-14, after an adversarial round).** A proof of concept
    exists, uncommitted, in the worktree
    `.claude/worktrees/agent-a72f4430506fff199` (`562c0b8` plus the work
    of 2026-12-14): `hegel_parallel (tc, n, fn, ctx)` runs n threads of
    one case, each on its own clone; about 460 lines in `core/`, six
    selftests, passing under nofork, fork and fork-clean, clean under
    ASan + UBSan and TSan. In fork mode a clone is an entry of the
    parent's handle table and a wrapper op (`HEGEL_OP_ON_STREAM`) says
    which stream a request draws from; one mutex covers the pipe round
    trip (fork) or the whole server (nofork); worker lines reach the
    engine through the clone, which orders them (`[worker N] Draw 1: 8`,
    the same bytes under every schedule). The challenge (`challenge/` in
    that worktree, `make -C challenge run`; about 7,000 runs) held on
    verdicts, hooks, reports, blobs, the database, leaks and sanitizers,
    and found why it stays out:
    - the engine does not keep clones deterministic for every draw:
      temporal and zoned draws depend on which clone drew first
      (`docs/upstream/clone-draw-order/`, reproduced on raw libhegel), and
      pools made by two workers get ids from one counter, so a failing
      case carries a `nondeterministic failure` caveat (5 of 10 runs
      nofork, 10 of 10 fork; not reduced to raw libhegel yet);
    - in the one realistic test (three clients of a locked map), workers
      gave nothing over drawing on the root and starting plain threads:
      the data bug shrank the same, and a real race was found less often
      (14 and 2 of 20 runs against 17 and 20), never shrunk in either;
    - bugs of its own, each with a reproducer there: `hegel_free` on a
      block another worker allocated corrupts the heap (`unlink_free`
      has no owner check); an assume inside `hegel_repeat_run` in a
      worker discards the case instead of ending the iteration; an
      engine rejection in one worker hides a sibling's failed assert; a
      hang in one worker while siblings draw does not finish shrinking;
    - shrinking costs more than the same draws on the root (9,744
      executions against 1,444 on one property), and values coupled
      across workers stop above the minimum (`a0 + a1 > 100` at pairs
      like 45/56).
    To reopen: the engine fix for the clone draw order, and a target
    where per-thread generation beats "draw on the root, then start
    threads".
- **SIGPIPE in the fork parent (found by that PoC).** The parent dies of
  SIGPIPE (exit 141) when it writes a response to a child that is gone.
  No single-threaded child can cause it (it has stopped asking by then);
  a body whose own threads draw from the one test case can, and that use
  is undefined today (segfaults and garbage messages in 20 of 20 runs,
  with or without the PoC). The PoC's fix blocks SIGPIPE around each
  response write in `core/hegel_runner.c` (fork mode about 5% slower per
  draw on medians, ranges overlapping). Worth doing together with a
  clear health failure for draws from a second thread, blocking the
  signal once per case rather than per write.
- **Span-label follow-up.** A span label's value used to change what a seed
  generates (`bugs:259bd571-1d96-4dec-a913-830fbecbb993`, hegeldev/hegel#127,
  fixed in libhegel 0.53.4, which hegel-c pins since the 0.53.5 bump). Left:
  re-run the whole of `experiments/libhegel-vs-hegel-c` on 0.53.5 (its
  numbers and its `include/hegel.h` are still 0.53.2's), drop the label
  caveat from its README ("Exploration is identical"), and record the
  upstream state in c4ffein/bugs.
- **Engine reports waiting to be sent (2026-12-10).** Drafts in
  `docs/upstream/`, each with a reproducer against raw libhegel 0.53.5,
  none posted, none with an entry in c4ffein/bugs yet:
  - `grammar-shrink-cap/`: a grammar string reported far from minimal at
    the 500-improvement cap (issue, patch, and a request for a per-failure
    "shrink stopped at a budget" signal). Until a release has the fix,
    `tests/selftest/test_grammar_shrinks.c` caps `max_size` at 200.
  - `format-nanosecond/`: a nanosecond above 999999999 ending in zero
    prints as a valid one (issue, patch).
  - `float-exclusive-infinity/`: `exclude_min` on `+inf` returns `+inf`
    (issue, patch). `hegel__serve_op` refuses the two cases itself; drop
    that once the engine does.
  - `clone-draw-order/` (2026-12-14): two clones of one test case draw
    different dates, times and offsets depending on which clone drew
    first, against what `hegel.h` says of `hegel_test_case_clone` (issue
    with the cause, `datetime_parameters` in `core/state.rs`; no patch).
    hegel-c does not bind clones, so nothing here depends on it.
  - `temporal-shrink/`: three shrink-quality reports, a leap day (issue
    only), a skipped wall time and a date/time pair (issue and patch each).
    `tests/selftest/test_temporal_shrink.c` and `test_timezone_shrink.c`
    assert what the engine does today; tighten them when fixes land.
- **Scotch props: port the `goto cleanup` chains to `hegel_alloc`** where
  the memory isn't handed to Scotch.
- **An average-size knob for collections:** the engine aims for ~5
  elements whatever the max (`length_p_continue` in libhegel's
  `native/core/state.rs` derives the average from min/max only), and
  `hegel_new_collection` takes no average. Issue drafted in
  `docs/upstream/collection-average-size.md` (not posted); until then a
  drawn length is the way to get large lists.
- **Remote-board transport.** The wire protocol in `core/hegel_internal.h`
  is transport-shaped on purpose: run it over serial/TCP with a board in
  the child's role and a watchdog reset in fork's.
- **hegel-skill C reference.** Add C to the canonical Agent Skill
  (`inspiration/hegel/hegel-skill`, see its CLAUDE.md), local first,
  upstream PR once settled.
- **Skill references for the 2026-12 API**: `.claude/skills/hegel/references/c/`
  does not mention case teardown, float options, rule weights, the temporal
  draws beyond `hegel_draw_date`, or time zones, and `porting.md` maps
  theft's `_post_run` to `hegel_set_case_setup`.
- **Skill update for the missed bug classes** (2026-05-25 rediscovery,
  targets in c4ffein/bugs' `benchmark/corpus.toml`, pins in `tests/irl/linux/pins/`). Done
  2026-10-26 in `.claude/skills/hegel/SKILL.md`, not yet validated:
  - diagnostic content (bootconfig `39ebc8d7f561`): the skill no longer says
    not to check what errors say; "Diagnostic content" property added.
  - reader across teardown (maple_destroy_walk `ea9b77f98d94`, RCU race):
    not a concurrency limit after all, the July run hit it single-threaded by
    holding `rcu_read_lock` across `mtree_destroy`; added as a bug pattern.
  - maple_prealloc (`fba46a5d83ca`): no lesson yet. Its harness reaches
    the bug since 2026-11 and its pin is red on seeds 1-12 since the
    keyspace fix (run `2026-12-09-linux-pins-maple-prealloc-keyspace`: at
    64 keys the tree was full after 50 steps and 1.6% of cases reached the
    bug, 10.4% at 256). What the blind miss teaches is still to be worked
    out: "draw bookkeeping-state mutators" is a guess.
  The skill text stays generic (no kernel examples): hunters read it, so
  naming a target there would void its blind re-run.
  Validate: re-run bootconfig and maple_destroy_walk blind (fresh agents,
  harnesses scrubbed of hints) against the updated skill, record in
  c4ffein/bugs' `benchmark/runs.toml`.
- **Required reachability triage in `hegel-bughunt`.** Every finding gets
  a caller survey ("can any in-tree caller trigger it?") and a "harness
  artifact?" check (re-run against the reference semantics, not only our
  stubs). Every July 2026 finding was real but latent; the prealloc one
  was a stub artifact.
- **Aim hunts at untrusted-input code** (on-disk formats, network buffers,
  decompressors on adversarial data) rather than internal helpers — that's
  where reachable bugs are. Say so in the skill's target-selection step.
- **Research bets, in order:** (1) a prototype auto-harness generator,
  scoped to self-contained code (codecs, parsers, pure helpers); (2) several
  models as decorrelated hunters over one shared executable judge — only
  after the benchmark is rebuilt leak-free, or it measures noise.
- **Reach beyond leaf code: the forked child as any runtime.** Our Linux
  harnesses all run kernel code natively against hand-written shims, so they
  only reach leaf data structures and algorithms. The fork protocol already
  says "the board takes the child's role"; the same holds for a kernel:
  - `uml`: an `ARCH=um` kernel as a userspace process, a KUnit module fed
    draws over the pipe, KASAN; a crash is a SIGSEGV `waitpid` sees. Reaches
    page cache, mm, fs, core net. First target: lib/buildid.c (needs
    `filemap_read_folio`; the SHA this line carried, `29fb415a6a72`, is a
    btrfs raid56 commit, so the sashiko entry has to be looked up again); then ext4 `do_split`
    (`94824ac9a8aa`) and minix statfs (`8c97a6ddc956`).
  - `qemu`: the `.qemu` VM (validated with libnftables 2026-04-30), a guest
    agent over serial, VM reset as crash isolation. Reaches the syscall and
    netlink surface (nft, net/sched).
  Prove one bug end to end on `uml` before wiring more: done 2026-12-14 for
  two filesystem bugs, with an image per boot and no KUnit module
  (`experiments/uml/`, choice 6 above). (From the July 2026
  `tests/irl/repro-driver` draft; its shim example became the `group_cpus`
  pin, its MPI example duplicated `tests/mpi`.)
- **Grow the rediscovery corpus** (c4ffein/bugs, `benchmark/corpus.toml`;
  the pins come here) with the deferred filesystem picks: ext4
  do_split, minix superblock, ADFS nzones, squashfs negative offset, UDF
  lengthAllocDescs, HFS+ catalog record, lib/crypto/mpi underflow (2–6 h
  of stubs each, as pins).
- **Patch pipeline: a guardrailed path from finding to mailing list — human
  review is the point.** The goal is better patches, not more of them: the
  pipeline raises the quality bar and NEVER sends anything itself. It refuses
  to produce a series without (1) a red/green pin (buggy red, fixed green),
  (2) a human `Signed-off-by` (an AI never adds one, per the kernel's
  coding-assistants rules) and (3) `Assisted-by:` disclosure. It runs the
  checks we did by hand — lore search for prior reports, `checkpatch.pl
  --strict`, `get_maintainer.pl` (needs `scripts/`, which our sparse checkouts
  lack), `Fixes:` sha exists — builds the cover letter from the ledger
  entries, and writes `.eml` files for the human to read and send (`sm
  send-patches` or `b4`/`git send-email`). Says all of this up front. Build on
  `b4` rather than beside it; keep the submission entries in c4ffein/bugs
  (`data/submissions/`) in step.
- **Sashiko integration in that pipeline.** Run a Sashiko review of our own
  series *before* sending (akpm pointed us at Sashiko's review of sg_split v1
  and v2: it found the zero-nents OOB and bug 4 — both pre-existing — that our
  testing hadn't), fetch Sashiko's review of what we sent
  (`sashiko.dev/api/patchset?id=<msgid>`), and turn its concerns into
  properties: a Sashiko finding we can't make a pin go red on is either wrong
  or a gap in our generators (bug 4 was the latter: zeros excluded by
  construction). Sashiko is pinned under `inspiration/kernel-review/`
  (`docs/sashiko-gap-analysis.md`); the pipeline should fetch it on demand at
  that pin rather than as a submodule. Gate = every Sashiko finding triaged
  (fixed / refuted with a reason / named out of scope), not "zero findings".
- **Gates keyed to the patch content.** Each gate result (pin red/green,
  property runs with seed and case count, Sashiko, checkpatch) records the hash
  of the patch it checked; amending a patch turns its greens stale. Every
  red-only check carries one must-pass anchor (the July ladder printed six
  green "OK (red)" on builds that never compiled).
- **Green gates aren't enough: measure whether the properties are adequate.**
  The real failure mode: the model writes some properties, they pass, it calls
  the patch done, and a missing property hides the next bug. Mutation testing
  of the patched function is the mechanical signal. Measured 2026-10-23 on
  sg_split with a 60-line script (relational / `&&`↔`||` / ±1 mutants):
  v3 against its v3-era contract test → 8 of 24 mutants survive, one of them
  `skip > sglen` → `skip >= sglen`, the exact line of bug 5, which a
  cold-context session only found later by hand. v4a against today's full
  suite → 1 of 25 survives (an off-by-one writing past `out[]`), which
  points at the setup gap: property runs aren't built with ASan. Gate: every
  surviving mutant is killed by a new property, or marked equivalent with a
  reason, or names a setup gap (sanitizers) that gets fixed. Survivors are
  the to-do list of missing properties, so they go to a fresh, cold-context
  session that never saw the patch's tests, not back to the author. Other
  sources of properties to fold in: a differential property against the
  unpatched function (outside the bug's precondition, old == new: the patch
  changes only what it claims), a property-family checklist per function
  (contract boundaries, output well-formedness, conservation, error path
  leaves outputs untouched; bug 4 and bug 5 were each a missing family), and
  each claim in the commit message mapped to the property that backs it.
- **Make the sg_split v3-agent evidence rerunnable.** The tests behind
  `data/submissions/linux-sg-split-series/v3-agent/REPORT.md` in c4ffein/bugs
  are archived in its `evidence/` as they ran in a throwaway sandbox (comments say `work/v3x/`).
  Wire them into `tests/irl/linux/sg_split/` as a target that applies a
  version folder's patches to the pin worktree and runs the extended suite,
  the fake-page / i386 properties (needs an i386 sysroot: fetch the Debian
  debs like `build32.sh` says) and the mutation run. Then any version folder
  can be re-checked after a container loss.
- **`make check-pins-upstream`: re-run each bug's pin against upstream** (mainline +
  linux-next for Linux, master for Scotch) and report what changed ("no longer
  reproduces upstream: probably fixed, go look"). Needs a shared, refreshed
  checkout at upstream's latest commit (the ~15 s per new kernel commit adds up),
  and pins for the bugs that have none (maple rewalk NULL deref, most Scotch
  entries). The checks recorded in the bugs' files were by hand (2026-10-22);
  c4ffein/bugs plans the same from its side (PLAN Phase 5, witnesses run).
- **Re-verify the Scotch bugs imported from `memory` / `transcript` sources**
  (in c4ffein/bugs) against current Scotch (line numbers moved since April),
  and give the real ones pins here.
- **Real harness for `mab_calc_split`** (`4f6a6bed0bfe`, corpus candidate):
  a buggy snapshot at the fix's parent (the fix spans several functions, so
  no single-line revert) and a stateful property that drives node splits and
  calls `mt_validate()` after every op. `tests/irl/linux/maple_tree` is not
  it — that pin runs on v7.1 (already fixed) and never calls the validator.

## From FP

- lance combien de fois? parametrisable ou?
- HEGEL protocol?
- dependency typo?
- bien preciser version de scotch
- verifier que les liens sont bons dans le README

## High-leverage next work

### Review-readiness packet

| Item | Status |
|---|---|
| Embedded-systems demo | **TODO** — pick a target (Modbus / ring buffer / MQTT-SN / reviewer's choice), write 2–3 generators, host-compiled |
| `docs/review-framing.md` (one-page packet) | **TODO** — per-reviewer specific questions |

## API polish

### Friction backlog from real tests (2026-05-01 burst)

Five subagents wrote tests against diverse kernel targets (BQL, kfifo,
bitmap, maple tree, ts_kmp) to collect API friction, not bugs. Votes =
how many of them hit it independently. `hegel_draw_bytes` (2 votes) shipped
then, the comparison asserts (`HEGEL_ASSERT_EQ` and friends, 2 votes) on
2026-11-13, `hegel_notef` on 2026-12-13, weighted rules (2 votes; `hegel_state_machine_add_rule_with`) on
2026-12-10; the rest is open. Gen-layer items from that list are gone with the
old gen layer.

- **Invariant context:** let an invariant know which rule just ran (name,
  index) for its message — 2 votes.
- **Doc: dynamic bounds** — 2 votes: `hegel_draw_int(tc, 0, state->n - 1)`
  works directly; testers reached for draw + clamp + assume first.
- 1 vote each: pick the k-th present item (`hegel_draw_index_of`);
  `hegel_draw_one_of(tc, n)` as a self-documenting int + switch; K-of-N
  subsets; byte draws from a non-contiguous alphabet; a precondition shared
  by several rules; per-test case count in suites (`hegel_suite_add_n`); a
  `_ctype` table and `scnprintf` stub for the radix-tree harness (parsers
  fail to link without them).

### A test table: names for function pointers (idea, 2026-12-08)

Not started, not decided. `hegel_run_test (test_foo)` gets a pointer, so
the runner knows a test's name only from `hegel_suite_add` or
`HEGEL_TEST_LOCATION`; every other run is `run<N>` (`set_test_location`
in `core/hegel_runner.c`). In `tests/` that is about 200 run calls against
18 `hegel_suite_add` and one file using `HEGEL_TEST_LOCATION`. Since
libhegel 0.53.5 the name shows in unsatisfiable errors (`The test was
"run1".`), before that only inside Antithesis.

- **Shape:** an optional definition macro, `HEGEL_TEST (test_foo) { ... }`,
  that defines the function and adds one record `{ name, fn, file, line }`
  to a table (a linker section with its start and stop symbols: works for
  `static` functions, no init order; GCC and Clang on ELF only). One table
  serves both lookups by linear scan: pointer to name and name to pointer.
- **Optional and compatible:** the runners stay functions.
  `hegel_run_test (fn)` looks the pointer up and keeps `run<N>` for a test
  not declared with the macro. (The alternative, runners as macros that
  stringify their argument, breaks taking their address and the
  `-Dhegel_run_test_n=hegel_run_test_nofork_n` of
  `experiments/libhegel-vs-hegel-c`.)
- **Where the value is:** pointer to name alone buys a name in two rarely
  seen places. Name to pointer is what would justify it: run one test by
  name (`HEGEL_C_ONLY=test_foo`), list a binary's tests, a `hegel_main ()`
  that runs every registered test with no hand-written `main`, and
  reproduce lines and database keys that survive reordering (today
  `N:<blob>` and `<binary>#<N>` are numbered by call order).
- **Catches:** a name is not a run (`test_run_options.c` and
  `test_settings.c` run one function several times with different options),
  so name alone can't replace N as the identity; `static` functions can
  share a name across files, so the record needs the file; moving
  reproduce and database keys to names invalidates stored ones and is its
  own decision.
- **Smaller pieces, with or without the table:** a selftest that pins the
  three names an unsatisfiable error can carry (`HEGEL_TEST_LOCATION`'s,
  the suite test's, `run<N>`), which nothing tests today.

## Cleanup

### Extract or generalize `graph_gen.h` / `scotch_helpers.h`

Currently these live in `tests/irl/scotch/` as test-harness
helpers — CSR graph builders, strategy string generators, Scotch
error-code decoders.  They're Scotch-specific in their current
form, which is why they're sitting in the test harness rather
than in hegel-c proper.

But the *patterns* they encode are general:

- CSR construction from a logical `(nvert, edges[])` list is a
  reusable pattern anyone wiring a graph-library test would
  need — a library helper that takes a drawn logical graph and
  produces a canonical CSR.
- The strategy string generator is a focused example of
  building a valid DSL string from draws — useful as a
  pattern reference even if the specific DSL is Scotch's.
- Symmetry / dedup / self-loop-free post-processing is a
  recurring "structural invariant across array elements"
  pattern.

Decision to make: extract into hegel-c as library helpers, keep
them Scotch-specific but document the patterns in `docs/`, or
leave alone entirely.  Leaning toward
documenting the patterns first (cheap) and only extracting once
a second IRL target hits the same needs and we can see the real
shape of the abstraction.

Was previously listed as a "design decision" in the README; it's
really an open cleanup task, not a settled choice.

## Infrastructure

### Parallel test execution

Currently tests run sequentially. For suites with dozens of tests,
parallelization (across binaries or across cases within a binary)
would meaningfully cut CI time.

### Port more hegel-rust tests

See `tests/from-hegel-rust/manifest.md`. The exclusive-bound and NaN /
infinity tests are ported (2026-12-10). Left: `float_nastiness`'s exclusion
and infinity cases (portable now, they overlap the selftests), the
`allow_subnormal` ones (no such option here), `with_min` / `with_max`,
`pbtkit_floats`, `test_shrink_quality/floats.rs`, and the Rust-specific ones.

### More IRL tests

- More Scotch IRL tests: strategy string fuzzing against the real parser,
  mesh partitioning.
- More IRL targets beyond Scotch in `tests/irl/`.
