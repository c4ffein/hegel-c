<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

# TODO

## Choices to make (2026-12-10)

Each waits for a decision, not for work.

1. **The engine's printer.** Mark the 27 printing functions (25 printer,
   `hegel_test_case_block`, `hegel_test_case_set_worker`) as deliberate in
   `tools/libhegel-coverage.toml` and keep `hegel_test_case_clone` as the one
   gap? And add a printf-style note (`hegel_notef`), maybe a name on each
   `Draw N:` line, as the cheap fix for unreadable reports? (C has no
   reflection, so binding the printer means test authors hand-write a
   formatter per struct, which `snprintf` + `hegel_note` already does.)
2. **The blind benchmark: here or in c4ffein/bugs?** Leaning bugs: it
   measures the hunting method, not the library, and the answer key
   (`docs/corpus.toml`, judge briefs, past reports) would then be out of the
   hunter's checkout by construction. Would move: the corpus, the blind and
   hunt runs of `docs/runs.toml`, `tools/rediscovery-workflow.js` and the
   staging tools, probably the `hegel-bughunt` skill. Stays: the library,
   the pins and their runs, the `hegel` skill. No blind re-run from here
   until this is settled; the two skill validations below wait on it.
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

## Next up (2026-10-21)

- **First tag (v0.1.0), which c4ffein/bugs waits for**: every hegel-c pin is
  a witness there with `ref = "pending"`; with a tag, its PLAN Phase 5 can
  run them on each new upstream release. The engine pin is libhegel 0.53.5,
  committed (3c2256a), with every Scotch and Linux pin re-run on it (runs
  `2026-12-08-*-pins-libhegel-0-53-5`). Left: tag, say so in the README,
  and point the witnesses at the tag in c4ffein/bugs.
- **Follow-ups of the 2026-11-12 series** (bool + `hegel_draw_url_alloc`,
  per-case timeout, graph bench row) **and of the libhegel 0.51.1 bump**:
  - Commit `5b87b45` is the per-case timeout but carries the message of
    `6c6dd6c` ("hegel_draw_url_alloc: ..."). It is pushed: rewording it
    rewrites main. Decide, or leave it and let this line be the record.
- **libhegel coverage.** hegel-c binds 182 of libhegel 0.53.5's 233
  functions; `tools/libhegel-coverage.toml` lists the 51 others, 23 as
  deliberate (most getters, our own context / label / note / replay, the
  Unicode version, grammar placeholder markers, the engine-kept failure
  output) and 28 as gaps. `make check-libhegel-coverage` fails on a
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
  - *Multi-threaded generation* (`test_case_clone` / `set_worker` / `block`):
    needs a design for fork mode, where the engine lives in the parent and
    a clone can't be handed to another process. Nofork could use it as is.
  - *Pretty printer* (25 functions): the engine's counterexample printer;
    hegel-c prints its own report. Bind it, or list it as deliberate.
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
- **Stateful teardown in fork mode (found 2026-12-10).** A state machine's
  own teardown does not run in fork mode when the case ends by a failure, a
  discard or an overrun (a probe: 377 teardowns for 1152 cases, against
  1195 of 1195 in nofork); the comments say "every exit path". Run
  `tc->cleanup` in the child branch of `hegel__escape`, as
  `hegel_set_case_teardown` now does for the case hook.
- **A CI job for `HEGEL_C_FORK=clean make selftest-test`**: the suite
  passes under clean fork since 2026-12-10 (`tests/selftest/selftest_shared.h`),
  and nothing keeps it that way.
- **Skill references for the 2026-12 API**: `.claude/skills/hegel/references/c/`
  does not mention case teardown, float options, rule weights, the temporal
  draws beyond `hegel_draw_date`, or time zones, and `porting.md` maps
  theft's `_post_run` to `hegel_set_case_setup`.
- **Skill update for the missed bug classes** (2026-05-25 rediscovery,
  targets in `docs/corpus.toml`, pins in `tests/irl/linux/pins/`). Done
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
  `docs/runs.toml`.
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
  Prove one bug end to end on `uml` before wiring more. (From the July 2026
  `tests/irl/repro-driver` draft; its shim example became the `group_cpus`
  pin, its MPI example duplicated `tests/mpi`.)
- **Grow the rediscovery corpus** with the deferred filesystem picks: ext4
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
2026-11-13, weighted rules (2 votes; `hegel_state_machine_add_rule_with`) on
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
