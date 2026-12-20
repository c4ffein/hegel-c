/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
#ifndef HEGEL_C_H
#define HEGEL_C_H

#include <stdint.h>
#include <stdio.h>
#include <stdbool.h>
#include <limits.h>
#include <float.h>
#include <stddef.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HEGEL__STR2(x) #x
#define HEGEL__STR(x) HEGEL__STR2(x)

/* ---- Test case handle ---- */

/* Opaque handle — do not dereference in C */
typedef struct HegelTestCase hegel_testcase;

/* ---- Per-case setup and teardown ---- */

/* Register a function called before each test case (fork and nofork).
** Use this to reset global state in the library under test (e.g., RNG
** seeds, caches).  Pass NULL to clear.
**
** Example (Scotch):
**   static void mySetup(void) {
**     SCOTCH_randomSeed (42);
**     SCOTCH_randomReset ();
**   }
**   hegel_set_case_setup (mySetup);
*/
void hegel_set_case_setup (void (*setup_fn)(void));

/* Register a function called after each test case, the partner of
** hegel_set_case_setup: it releases what a case leaves behind outside the
** case's own memory (the library under test's global state, malloc'd
** memory, files, child processes), however the case ended.  Pass NULL to
** clear.  One hook per process, read when a case ends.
**
** When: once per test case, on every orderly end of the test function —
** it returned, HEGEL_ASSERT / hegel_fail failed it, hegel_assume
** discarded it, the engine stopped it (overrun), or it was a health
** failure.  Also when the setup hook itself ended the case that way.
**
** Where: in the process that ran the test function.  Under the fork
** runners that is the case's child (whatever the teardown does to the
** child's memory goes with the child; it matters for what outlives a
** process), under the nofork runners the runner itself.  Never in a
** HEGEL_ISOLATED block's child.
**
** When not: a crash or a timeout kills the process, and no teardown
** runs in it.  Under the fork runners that is the whole case: what such
** a case left outside its process is still there for the next one (so a
** setup hook that clears leftovers is the robust half of the pair).
** Under the nofork runners a crash or timeout inside a HEGEL_ISOLATED
** block kills the block's child only: the case fails in the runner, and
** the teardown runs there.  (A crash outside a block ends the run.)
**
** Order, at the end of a case:
**   1. a state machine's teardown (hegel_state_machine_new), on the
**      same ends as this function;
**   2. this function;
**   3. the case's hegel_alloc blocks are freed — so it may still read
**      them;
**   4. the verdict goes to the engine.  Under the fork runners the
**      teardown is inside the case's deadline (timeout_ms): if it hangs
**      or crashes, the case is a timeout or a crash, whatever the test
**      function's own result was.
**
** What it may not do: the case is over when it runs, and its verdict is
** settled.  It gets no test case; a draw or any other engine call, a
** failed HEGEL_ASSERT, hegel_fail and hegel_assume inside it are health
** failures (the run stops with a message).  Check properties in the
** test function.  hegel_health_fail is allowed: it stops the run.
**
** Example (a library with a global handle table):
**   static void myTeardown (void) { lib_close_all (); }
**   hegel_set_case_teardown (myTeardown);
*/
void hegel_set_case_teardown (void (*teardown_fn)(void));

/* Fork mode for the fork runners (hegel_run_test*, suites, stateful):
**   HEGEL_FORK_FAST  (default) each case is a fork of the runner.  Cheap,
**                    but the child inherits the runner's heap, which differs
**                    case to case: code that touches memory out of bounds
**                    may then fail differently on replay (a
**                    "nondeterministic failure" caveat, worse shrinking).
**   HEGEL_FORK_CLEAN each case re-executes the test binary (fresh process,
**                    ASLR off), so the same input sees the same memory.
**                    main() is re-run with output muted up to the run being
**                    tested, so it must reach the same runs in the same
**                    order every time.  Linux only; ~1 exec per case.
**                    What main() does before the run, each child does
**                    again: a MAP_SHARED | MAP_ANONYMOUS mapping made there
**                    is a new one in the child, not the runner's, and a
**                    file named after getpid () is another file.  To share
**                    memory with the cases, map a descriptor the child
**                    inherits and pass its number in the environment (as
**                    tests/selftest/selftest_shared.h does).
** HEGEL_C_FORK=fast|clean in the environment overrides this. */
typedef enum { HEGEL_FORK_FAST = 0, HEGEL_FORK_CLEAN = 1 } hegel_fork_mode;
void hegel_set_fork_mode (hegel_fork_mode mode);

/* ---- Test runners ---- */

/* Run a property test: test_fn is called once per generated test case.
** Each test case runs in a forked child process (crash-safe).
** On failure, prints the counterexample and calls exit(1). */
void hegel_run_test (void (*test_fn)(hegel_testcase *));
void hegel_run_test_n (void (*test_fn)(hegel_testcase *), uint64_t n_cases);

/* Same semantics but returns 0 on success, 1 on failure instead of
** calling exit().  Allows running multiple tests in one binary. */
int hegel_run_test_result (void (*test_fn)(hegel_testcase *));
int hegel_run_test_result_n (void (*test_fn)(hegel_testcase *), uint64_t n_cases);

/* Same as above but WITHOUT per-case fork isolation: the body runs in
** the runner's own process, so generation is a plain function call into
** the engine.  A crash outside a HEGEL_ISOLATED block kills the run with
** no shrinking — wrap the code under test in HEGEL_ISOLATED (below) to
** get crash isolation exactly where it matters. */
void hegel_run_test_nofork (void (*test_fn)(hegel_testcase *));
void hegel_run_test_nofork_n (void (*test_fn)(hegel_testcase *), uint64_t n_cases);

/* ---- Run options ---- */

/* Per-run settings for the _with runners.  All-zero means the defaults,
** so set only what you need:
**
**   hegel_run_options o = { .test_cases = 1000,
**                           .suppress_health = HEGEL_SUPPRESS_FILTER_TOO_MUCH };
**   int rc = hegel_run_test_with (test_foo, &o);
**
** Settings the code leaves at zero come from the engine: its profile
** (`ci` on a CI server: derandomized), hegel.toml, and the HEGEL_*
** environment variables — HEGEL_TEST_CASES, HEGEL_SEED,
** HEGEL_DERANDOMIZE, HEGEL_DATABASE, ...  A field set here wins over
** those.  (The plain runners behave like all-zero options; the _n ones
** set test_cases.)
**
** The example database (failures remembered across runs, replayed
** first) is OFF unless HEGEL_DATABASE names a directory; each run then
** gets its own key, "<binary>#<run number>". */
typedef struct {
  uint64_t            test_cases;       /* 0: engine default (100) / HEGEL_TEST_CASES */
  uint32_t            suppress_health;  /* HEGEL_SUPPRESS_* bits */
  uint32_t            skip_phases;      /* HEGEL_SKIP_* bits */
  int                 has_seed;         /* nonzero: use seed below */
  uint64_t            seed;
  int                 report_multiple;  /* nonzero: report every distinct failure */
  /* ---- engine settings (see "Engine settings and profiles" below) ---- */
  const char *        profile;          /* NULL: the default profile */
  const char *        settings;         /* "key=value key=value ...", NULL: none */
  int                 derandomize;      /* HEGEL_ON / HEGEL_OFF, 0: profile / env */
  int                 stop_on_first_failure;  /* HEGEL_ON / HEGEL_OFF */
  int                 show_statistics;  /* HEGEL_ON / HEGEL_OFF */
  int                 print_blob;       /* HEGEL_ON / HEGEL_OFF: the reproduce line */
  int                 unbounded_choices;  /* HEGEL_ON / HEGEL_OFF */
  uint32_t            backend;          /* HEGEL_BACKEND_*, 0: profile / env */
  uint32_t            nondeterminism;   /* HEGEL_NONDETERMINISM_*, 0: profile / env */
  const char *        test_file;        /* test location (Antithesis reports), */
  uint32_t            test_line;        /*   NULL test_file: "<binary>", line 0 */
  const char *        test_function;    /* NULL: suite test name, else "run<N>" */
  /* ---- hegel-c's own (see "Timeouts" below) ---- */
  int64_t             timeout_ms;       /* per-case deadline; 0: 10 s, HEGEL_OFF: none */
} hegel_run_options;

/* ---- Timeouts ----
**
** A forked body that is still running after timeout_ms milliseconds is
** killed (SIGKILL) and the case fails, like a crash: it shrinks, and the
** report says "timed out after N ms".  So an infinite loop or a deadlock
** in the code under test is a counterexample, not a hung test run.
**
** What is timed is a forked body's wall time: the whole test case under
** the fork runners (engine time serving its draws included), the block
** under HEGEL_ISOLATED in nofork mode.  Nofork code outside a block has
** no deadline: nothing could kill it but the run itself.
**
** The origin (which bug this is, to the shrinker) is "timeout" for a
** fork-mode case and the block's "HEGEL_ISOLATED at file:line" inside a
** block, so a bug that hangs on some inputs and crashes on others
** shrinks as one failure there.
**
** timeout_ms: 0 is the default, HEGEL_DEFAULT_TIMEOUT_MS (10 s);
** HEGEL_OFF is no deadline; any other value is milliseconds.
** HEGEL_C_TIMEOUT_MS in the environment overrides the option, with 0 for
** no deadline — for a slow machine, an ASan build or a debugger session,
** with no rebuild.  A profile registered with hegel_register_profile
** carries its timeout_ms: a run that leaves the field at 0 takes the one
** of the profile it starts from (`profile`, else the default profile
** named by hegel_set_default_profile or HEGEL_DEFAULT_PROFILE), HEGEL_OFF
** included.  So, lowest to highest: the default, the profile, the run's
** own field, HEGEL_C_TIMEOUT_MS.  The runners without options
** (hegel_run_test, the suite, the state machine runners) use the
** environment, the default profile's or the default.
**
** Cost and limits:
**   - Every execution that hangs costs the whole timeout, and shrinking a
**     hang replays it many times: a test meant to find hangs wants a
**     timeout a few times its slowest honest case (hundreds of ms), not
**     the default.
**   - A case that runs close to the timeout fails on some replays and
**     not on others: the engine then reports the failure with a
**     "nondeterministic" caveat, or the run as flaky.  Raise the timeout.
**   - Only the forked body is killed.  Processes it started itself
**     (MPI_Comm_spawn workers, a shell) are left running. */
#define HEGEL_DEFAULT_TIMEOUT_MS 10000

/* report_multiple: by default a run stops at its first failure (one bug
** per run: a second one stays hidden until the first is fixed).  With it,
** the engine keeps looking and shrinks every failure with a distinct
** origin (each HEGEL_ASSERT's file:line, each crash signal, each
** HEGEL_ISOLATED block); each is reported with its own reproduce line.
** HEGEL_REPORT_MULTIPLE_FAILURES=1 in the environment does the same
** without a code change.  Costs shrinking time per extra bug, and a crash
** whose signal varies counts as several unless HEGEL_C_MERGE_ORIGINS=1. */

/* Health checks a run may suppress (bits, as the engine's). */
#define HEGEL_SUPPRESS_FILTER_TOO_MUCH          (1u << 0)
#define HEGEL_SUPPRESS_TOO_SLOW                 (1u << 1)
#define HEGEL_SUPPRESS_TEST_CASES_TOO_LARGE     (1u << 2)
#define HEGEL_SUPPRESS_LARGE_INITIAL_TEST_CASE  (1u << 3)
#define HEGEL_SUPPRESS_ALL_HEALTH               (0xfu)

/* Engine phases a run may skip (bits, as the engine's). */
#define HEGEL_SKIP_EXPLICIT   (1u << 0)
#define HEGEL_SKIP_REUSE      (1u << 1)         /* database replay */
#define HEGEL_SKIP_GENERATE   (1u << 2)
#define HEGEL_SKIP_TARGET     (1u << 3)         /* hegel_target hill-climbing */
#define HEGEL_SKIP_SHRINK     (1u << 4)         /* report failures unshrunk */

/* ---- Engine settings and profiles ----
**
** The remaining engine settings, as hegel_run_options fields.  Boolean
** ones are tri-state: 0 keeps what the profile / hegel.toml / HEGEL_*
** environment resolved, HEGEL_ON or HEGEL_OFF sets it.
**
**   derandomize            seed from a stable hash instead of fresh
**                          randomness (when no seed is set): every run
**                          of the binary sees the same cases.  The `ci`
**                          profile turns it on.
**   stop_on_first_failure  default ON: generation stops at the first
**                          failure.  OFF spends the whole test_cases
**                          budget first (every failure found is kept;
**                          report_multiple decides how many are shown).
**   show_statistics        the engine prints its statistics block at the
**                          end of the run, on stderr: per hegel_event
**                          label, the fraction of generated cases it
**                          occurred in; per hegel_event_value label, a
**                          distribution summary; then (libhegel >=
**                          0.53.6) per phase its duration, typical case
**                          runtimes, the passing / failing / invalid
**                          counts and the shrinks tried, and why the
**                          run stopped.  Turns the engine's notices on
**                          for the run (see below).
**   print_blob             default ON: each failure report ends with its
**                          `reproduce: HEGEL_C_REPRODUCE=...` line; OFF
**                          leaves it out (replay still works from the
**                          database).  The engine never acts on it.
**   unbounded_choices      lift the 2^20-choices-per-case limit.
**   backend                HEGEL_BACKEND_DEFAULT (a seeded PRNG) or
**                          HEGEL_BACKEND_URANDOM (fresh entropy per draw,
**                          for Antithesis; no reproducible runs).
**   nondeterminism         what a test whose replay diverges gets:
**                          _QUIET (confirm failures by replay, silently;
**                          the default), _WARN (the same with a one-line
**                          notice, which turns the engine's notices on)
**                          or _ERROR (the run errors out).
**
** `settings` passes engine settings as text, the way a hegel.toml profile
** names them: "key=value" pairs separated by spaces, tabs or ';' (a value
** holds no space: "phases=generate,shrink").  Keys: test_cases, seed,
** derandomize, database, verbosity, phases, suppress_health_check,
** report_multiple_failures, stop_on_first_failure, show_statistics,
** print_blob, backend, nondeterminism_strictness, unbounded_choices,
** database_key, observability, observability_phases.  A bad key or value
** fails the run (returns 1) with the engine's message.
**
** Observability (libhegel >= 0.53.6) has no typed field yet: it goes
** through the settings string, hegel.toml or the environment.
** "observability=default" (HEGEL_OBSERVABILITY=1) makes the engine write
** one JSON line per test case to ./.hegel/observed/
** <UTC date>_testcases.jsonl and the run's statistics to
** <UTC date>_info.jsonl; any value but default / true / 1 / disabled /
** false / 0 is the directory to write to.  A record carries the status,
** the timing, the phase, the case's "Draw N:" lines and notes, its
** events and target scores, and for a failure the origin, the message
** and the reproduce blob; the property is named
** "<binary>::<test_function>".  The generate and target phases are
** recorded, plus each final failure; "observability_phases=shrink,..."
** (HEGEL_OBSERVABILITY_PHASES) picks others.  The runner's process
** writes the files, in fork, fork-clean and nofork mode.
** hegel_resolve_options does not report these two settings.
**
** `profile` starts the run from a named profile instead of the default
** one: `base`, `development`, `ci`, `workload`, a [profile] section of
** hegel.toml, or one registered with hegel_register_profile.  An unknown
** name fails the run.
**
** Precedence, lowest to highest:
**   1. the profile: `profile` if set, else the default profile — the one
**      hegel_set_default_profile named, else HEGEL_DEFAULT_PROFILE, else
**      hegel.toml's `default =`, else `ci` on a CI server, else
**      `development` (a named profile layers over the default one,
**      except `base`); hegel.toml's section for it merges over it;
**   2. the HEGEL_* environment variables (HEGEL_TEST_CASES, HEGEL_SEED,
**      HEGEL_DERANDOMIZE, HEGEL_STATISTICS, HEGEL_PRINT_BLOB, ...);
**   3. the `settings` string, pair by pair, left to right;
**   4. the typed fields of hegel_run_options;
**   5. what the runner owns, whatever came before: the verbosity (always
**      NORMAL: the engine keeps a failure's output only then, and says
**      on stderr when it stopped a slow shrink or when a reproduce blob
**      no longer follows the test's draws), the database (off unless HEGEL_DATABASE names a directory;
**      the key is "<binary>#<run>"), report_multiple_failures (off
**      unless report_multiple or HEGEL_REPORT_MULTIPLE_FAILURES), and
**      the test location.  So `verbosity`, `database`, `database_key`
**      and `report_multiple_failures` from a profile or the settings
**      string are overridden.
**
** Test location: where the test lives.  Inside Antithesis the property
** is reported as "<binary>::<test_function> passes properties" at
** test_file:test_line.  Everywhere, an unsatisfiable run's error ends
** with `The test was "<test_function>".` (libhegel >= 0.53.5); without a
** test_function that name is the suite test's name, else "run<N>", N
** being the run's number as in the reproduce line.
** HEGEL_TEST_LOCATION (fn) fills the three fields at the call site:
**
**   hegel_run_options o = { HEGEL_TEST_LOCATION (test_foo), .test_cases = 500 };
*/
#define HEGEL_ON    1
#define HEGEL_OFF (-1)

#define HEGEL_BACKEND_DEFAULT  1u
#define HEGEL_BACKEND_URANDOM  2u

#define HEGEL_NONDETERMINISM_QUIET  1u
#define HEGEL_NONDETERMINISM_WARN   2u
#define HEGEL_NONDETERMINISM_ERROR  3u

#define HEGEL_TEST_LOCATION(fn) \
  .test_file = __FILE__, .test_line = __LINE__, .test_function = #fn

/* Register `opts` as the engine profile `name` (ASCII letters, digits,
** '-' and '_'; not `base` or `default`), process-wide, replacing an
** earlier registration.  The snapshot starts from opts->profile (NULL:
** the default profile) with the environment applied, then opts->settings
** and the typed fields, as a run would.  timeout_ms is part of it too
** (hegel-c keeps it next to the engine's snapshot, see "Timeouts": the
** options' own, else the one of the profile they start from; a
** hegel.toml profile has none, and one that is the default only through
** hegel.toml's `default =` or CI detection is not seen).  The other
** runner-owned fields (report_multiple, the test location) are not part
** of a profile.
** Registering does not change runs by itself: name the profile in
** hegel_run_options.profile, or make it the default.  Returns 0, or 1
** with a message on stderr (bad name, bad settings).  Call it before the
** runs that use it (in main). */
int hegel_register_profile (const char * name, const hegel_run_options * opts);

/* Make `name` the default profile for every later run in the process,
** over HEGEL_DEFAULT_PROFILE, hegel.toml's `default =` and CI detection.
** The name need not exist yet (it must when a run starts).  NULL or ""
** clears an earlier call.  Returns 0, or 1 with a message on stderr. */
int hegel_set_default_profile (const char * name);

/* What a run with `opts` (NULL = defaults) would use: *out gets every
** setting as it resolves through the precedence above, the default
** profile, hegel.toml and the HEGEL_* environment included.
**   test_cases, suppress_health, skip_phases, backend, nondeterminism:
**                      the value in force (never the 0 that means "not set")
**   has_seed, seed     whether a seed is fixed, and it; a run without one
**                      picks a fresh seed, which nothing can read in advance
**   derandomize, stop_on_first_failure, show_statistics, print_blob,
**   unbounded_choices  HEGEL_ON or HEGEL_OFF
**   report_multiple    0 or 1, HEGEL_REPORT_MULTIPLE_FAILURES counted
**   timeout_ms         the per-case deadline in ms (HEGEL_C_TIMEOUT_MS and
**                      the profile's counted), or HEGEL_OFF for none
**   profile, settings, test_file, test_line, test_function: as in opts.
** So a harness can print the configuration it is about to run with, or
** size its own work on it, and a run given *out is the run opts gives.
** Not readable here: the engine's verbosity and the database, which the
** runner sets itself (see "Engine settings and profiles").
**
** Returns 0, or 1 with the message a run would print (unknown profile,
** bad settings string), *out untouched.  Call it in main (): inside a
** test case it is a health failure.  It reads the state of the moment:
** a profile registered or made the default later is not seen. */
int hegel_resolve_options (const hegel_run_options * opts, hegel_run_options * out);

/* The Unicode version the string generators follow, for code under test
** that has its own Unicode tables (a text shaper, a terminal emulator, a
** libc's iswalpha): "15.1.0", any version from 14.0.0 up; one newer than
** the engine knows means its newest.  NULL or "" is the default, the
** engine's newest (17.0.0 in libhegel 0.53).  It decides which characters
** the classes of hegel_draw_regex and of grammar terminals hold (\w, \d,
** \s, word boundaries, case-insensitive matching): a character the
** version does not know is in none.
**
** Process-wide, and read when a run builds its generators: call it in
** main (), before the runs it is for (inside a test case it is a health
** failure).  Returns 0, or 1 with a message on stderr (not a version
** number, or older than 14.0.0). */
int hegel_set_unicode_version (const char * version);

/* Like hegel_run_test_result / the nofork runner, with options (NULL =
** defaults).  Return 0 if the property held, 1 if not. */
int hegel_run_test_with        (void (*test_fn)(hegel_testcase *),
                                const hegel_run_options * opts);
int hegel_run_test_nofork_with (void (*test_fn)(hegel_testcase *),
                                const hegel_run_options * opts);

/* ---- Replaying a failure ----
**
** Every failure report ends with a line like
**
**   reproduce: HEGEL_C_REPRODUCE='2:AAEAAAAACgEAAABl'
**
** Run the same binary with that variable set and run 2 (the second
** property run the binary starts) replays exactly that failing case,
** shrunk, with its notes; the binary's other runs are skipped.  A blob
** that no longer fails reports "did not reproduce" and passes — which is
** how to check a fix.  A bare blob (no "N:") targets run 1. */

/* ---- Primitive draw functions ---- */

/* Draw random values within [min_val, max_val] */
int      hegel_draw_int    (hegel_testcase * tc, int min_val, int max_val);
int64_t  hegel_draw_i64    (hegel_testcase * tc, int64_t min_val, int64_t max_val);
uint64_t hegel_draw_u64    (hegel_testcase * tc, uint64_t min_val, uint64_t max_val);
size_t   hegel_draw_usize  (hegel_testcase * tc, size_t min_val, size_t max_val);
float    hegel_draw_float  (hegel_testcase * tc, float min_val, float max_val);
double   hegel_draw_double (hegel_testcase * tc, double min_val, double max_val);
bool     hegel_draw_bool   (hegel_testcase * tc);

/* Draw a random text string with length in [min_size, max_size].
** Writes a null-terminated string to buf.  Returns the string length
** (not counting null terminator), or 0 if capacity < 1. */
int hegel_draw_text  (hegel_testcase * tc, int min_size, int max_size,
                      char * buf, int capacity);

/* Draw an array of arbitrary bytes (each uniform in [0, 255]) of
** length in [min_size, max_size].  Writes raw bytes to buf — NOT
** null-terminated, treats buf as binary.  Returns the actual length
** written (capped at capacity).
**
** Unlike a per-byte `for` loop of `hegel_draw_int(tc, 0, 255)`, the
** whole array is drawn as a single logical span — the shrinker can
** drop the entire array as a unit, and the byte stream's signal
** isn't fragmented across N anonymous draws.  Use this for
** binary-safe byte buffers (test inputs that may include 0x00). */
int hegel_draw_bytes (hegel_testcase * tc, int min_size, int max_size,
                      uint8_t * buf, int capacity);

/* Draw a string the whole of which matches a regex pattern (Python `re`
** syntax, full match; never contains NUL).  Same return semantics as
** hegel_draw_text. */
int hegel_draw_regex (hegel_testcase * tc, const char * pattern,
                      char * buf, int capacity);

/* ---- Draw shorthands ----
**
** The primitives above, for a test case named `tc` in scope, with the
** range as arguments or none for the type's full range:
**
**     int     x = HEGEL_DRAW_INT    (0, 10);
**     int     y = HEGEL_DRAW_INT    ();           /. INT_MIN..INT_MAX ./
**     int64_t a = HEGEL_DRAW_I64    (-100, 100);
**     double  d = HEGEL_DRAW_DOUBLE (0.0, 1.0);
**     bool    b = HEGEL_DRAW_BOOL   ();
**
** Same choices as the call they expand to, so they shrink the same. */

/* Arg-count dispatch: HEGEL__DISPATCH (NAME, a, b) calls NAME_2 (a, b),
** HEGEL__DISPATCH (NAME) calls NAME_0 ().  Uses __VA_OPT__. */
#define HEGEL__NARG(...) \
  HEGEL__NARG_(_0 __VA_OPT__(,) __VA_ARGS__, 5, 4, 3, 2, 1, 0)
#define HEGEL__NARG_(_0, _1, _2, _3, _4, _5, N, ...) N
#define HEGEL__GLUE(a, b)  HEGEL__GLUE_(a, b)
#define HEGEL__GLUE_(a, b) a##b
#define HEGEL__DISPATCH(name, ...) \
  HEGEL__GLUE(name##_, HEGEL__NARG(__VA_ARGS__))(__VA_ARGS__)

#define HEGEL__DRAW_INT_0()       hegel_draw_int    ((tc), INT_MIN,    INT_MAX)
#define HEGEL__DRAW_INT_2(lo, hi) hegel_draw_int    ((tc), (lo),       (hi))
#define HEGEL_DRAW_INT(...)       HEGEL__DISPATCH (HEGEL__DRAW_INT,    __VA_ARGS__)

#define HEGEL__DRAW_I64_0()       hegel_draw_i64    ((tc), INT64_MIN,  INT64_MAX)
#define HEGEL__DRAW_I64_2(lo, hi) hegel_draw_i64    ((tc), (lo),       (hi))
#define HEGEL_DRAW_I64(...)       HEGEL__DISPATCH (HEGEL__DRAW_I64,    __VA_ARGS__)

#define HEGEL__DRAW_U64_0()       hegel_draw_u64    ((tc), 0,          UINT64_MAX)
#define HEGEL__DRAW_U64_2(lo, hi) hegel_draw_u64    ((tc), (lo),       (hi))
#define HEGEL_DRAW_U64(...)       HEGEL__DISPATCH (HEGEL__DRAW_U64,    __VA_ARGS__)

#define HEGEL__DRAW_FLOAT_0()       hegel_draw_float  ((tc), -FLT_MAX, FLT_MAX)
#define HEGEL__DRAW_FLOAT_2(lo, hi) hegel_draw_float  ((tc), (lo),     (hi))
#define HEGEL_DRAW_FLOAT(...)       HEGEL__DISPATCH (HEGEL__DRAW_FLOAT, __VA_ARGS__)

#define HEGEL__DRAW_DOUBLE_0()       hegel_draw_double ((tc), -DBL_MAX, DBL_MAX)
#define HEGEL__DRAW_DOUBLE_2(lo, hi) hegel_draw_double ((tc), (lo),     (hi))
#define HEGEL_DRAW_DOUBLE(...)       HEGEL__DISPATCH (HEGEL__DRAW_DOUBLE, __VA_ARGS__)

/* Bool takes no range. */
#define HEGEL__DRAW_BOOL_0() hegel_draw_bool ((tc))
#define HEGEL_DRAW_BOOL(...) HEGEL__DISPATCH (HEGEL__DRAW_BOOL, __VA_ARGS__)

/* ---- Float draws with options ----
**
** hegel_draw_float / hegel_draw_double with the engine's four float
** switches.  Zero fields are the plain draws, choice for choice (the same
** values for a seed, the same shrinking), and so is a NULL `opts`.
**
**   allow_nan       The draw may give NaN (about one draw in 60).  Only
**                   with both ends unbounded (min_val = -INFINITY, max_val
**                   = INFINITY): NaN is in no range.  The plain draws
**                   never give one.
**   allow_infinity  0: as the plain draws, an infinite bound is a value
**                   the draw may give ([0, INFINITY] gives INFINITY about
**                   one draw in 40).  HEGEL_OFF: never an infinity; an
**                   infinite bound then only means "no bound on this
**                   side".  HEGEL_ON: the default said out loud, and a
**                   health failure between two finite bounds.  (An int,
**                   not a bool: `false` is 0, the default, not OFF.)
**   exclude_min /   The bound itself is never drawn: the range starts at
**   exclude_max     the next float (double for hegel_draw_double_with)
**                   above min_val, or ends at the one below max_val, and
**                   those two neighbours are drawn.  An excluded zero is
**                   both zeros.  An excluded infinite bound excludes that
**                   infinity (the other one stays, unless excluded too or
**                   allow_infinity is HEGEL_OFF).
**
**     // p in (0, 1), for a function with poles at both ends
**     double p = hegel_draw_double_with (tc, 0.0, 1.0,
**                  &(hegel_float_options){ .exclude_min = true, .exclude_max = true });
**     // any double at all: finite, +-inf, NaN
**     double x = hegel_draw_double_with (tc, -INFINITY, INFINITY,
**                  &(hegel_float_options){ .allow_nan = true });
**     // any finite float
**     float  f = hegel_draw_float_with (tc, -INFINITY, INFINITY,
**                  &(hegel_float_options){ .allow_infinity = HEGEL_OFF });
**
** Health failures, with the engine's message: allow_nan with a finite
** bound; HEGEL_ON with two finite bounds; exclusions that leave no value
** (min_val == max_val, the two zeros, two neighbouring floats with both
** excluded); HEGEL_OFF with min_val = INFINITY or max_val = -INFINITY; a
** NaN bound; min_val > max_val.  And with ours: exclude_min on min_val =
** INFINITY, exclude_max on max_val = -INFINITY (as hegel-rust's floats ();
** the engine alone would draw the excluded infinity).
**
** Shrinking is the plain draws' within what the options leave: toward the
** simplest value allowed (1 in (0, 100]), a finite value before an
** infinity, an infinity before NaN.  See tests/selftest/test_float_options.c,
** test_float_shrink.c, test_float_misuse.c. */
typedef struct {
  bool allow_nan;       /* NaN too; both ends must be unbounded                */
  int  allow_infinity;  /* HEGEL_ON / HEGEL_OFF; 0: on when an end is unbounded */
  bool exclude_min;     /* min_val itself is never drawn                       */
  bool exclude_max;     /* max_val itself is never drawn                       */
} hegel_float_options;

float  hegel_draw_float_with  (hegel_testcase * tc, float min_val, float max_val,
                               const hegel_float_options * opts);
double hegel_draw_double_with (hegel_testcase * tc, double min_val, double max_val,
                               const hegel_float_options * opts);

/* ---- Value draws: dates, times, UUIDs, IP addresses, emails, URLs, domains ----
**
** The engine's own generators for common value types: each is ONE draw
** the engine knows the shape of, so it shrinks toward a simple value of
** that type (a date toward 2000-01-01, a time toward midnight, ...)
** instead of toward whatever a hand-rolled generator's parts shrink to.
** Same fork / nofork behaviour as every other draw. */

/* A proleptic Gregorian calendar date: month 1..12, day 1..days-in-month. */
typedef struct {
  int32_t  year;
  uint8_t  month;
  uint8_t  day;
} hegel_date;

/* A time of day: hour 0..23, minute and second 0..59 (no leap second),
** nanosecond 0..999999999. */
typedef struct {
  uint8_t  hour;
  uint8_t  minute;
  uint8_t  second;
  uint32_t nanosecond;
} hegel_time;

/* A naive datetime (no timezone). */
typedef struct {
  hegel_date date;
  hegel_time time;
} hegel_datetime;

/* 16 bytes, big-endian (bytes[0] is the first hex pair of the canonical
** form; the version is bytes[6] >> 4, the variant the top bits of bytes[8]). */
typedef struct { uint8_t bytes[16]; } hegel_uuid;
/* Network byte order: 192.168.0.1 is { 192, 168, 0, 1 }. */
typedef struct { uint8_t bytes[4]; }  hegel_ipv4;
typedef struct { uint8_t bytes[16]; } hegel_ipv6;

/* Draw a date in [*min, *max] (inclusive).  NULL bounds are the engine
** defaults: min 0001-01-01, max 9999-12-31; given bounds may use years
** -999999..999999.  Shrinks toward 2000-01-01, or the nearest bound when
** that is out of range.  Bounds that are not real dates, or min > max,
** abort the run as a health failure. */
hegel_date hegel_draw_date (hegel_testcase * tc, const hegel_date * min,
                            const hegel_date * max);

/* Draw a time of day in [*min, *max].  NULL bounds: 00:00:00.000000000
** and 23:59:59.999999999.  Shrinks toward min. */
hegel_time hegel_draw_time (hegel_testcase * tc, const hegel_time * min,
                            const hegel_time * max);

/* Draw a datetime in [*min, *max].  NULL bounds: 0001-01-01T00:00:00 and
** 9999-12-31T23:59:59.999999999.  Shrinks toward 2000-01-01T00:00:00, or
** the nearest bound. */
hegel_datetime hegel_draw_datetime (hegel_testcase * tc, const hegel_datetime * min,
                                    const hegel_datetime * max);

/* Draw a UUID.  version 0: any 128 bits except the nil UUID.  version
** 1..15: the RFC 4122 version nibble is forced to it and the variant to
** RFC 4122 (bytes[8] is 10xxxxxx); conventionally 1..5.  Anything else
** is a health failure. */
hegel_uuid hegel_draw_uuid (hegel_testcase * tc, int version);

/* Draw an IPv4 / IPv6 address (any address, special ranges included). */
hegel_ipv4 hegel_draw_ipv4 (hegel_testcase * tc);
hegel_ipv6 hegel_draw_ipv6 (hegel_testcase * tc);

/* Draw an RFC 5321/5322 email address (`local@domain`), an RFC 3986
** http/https URL, or a fully-qualified domain name of at most max_length
** characters (4..255; 0 means 255).  Same return semantics as
** hegel_draw_text: a NUL-terminated string in buf, truncated to
** capacity - 1 bytes, the length written returned (0 if capacity < 1).
** All three are ASCII and never contain NUL.  Truncation cuts a valid
** value into an invalid one, so size buf for the longest value: an email
** is at most 254 characters, a domain max_length; a URL has no bound
** (its path has as many components as the engine draws, each up to ~300
** characters percent-encoded) — 4096 bytes covers what it generates in
** practice, and a return of capacity - 1 means the URL may be cut.
** hegel_draw_url_alloc (below) has no buffer to size. */
int hegel_draw_email  (hegel_testcase * tc, char * buf, int capacity);
int hegel_draw_url    (hegel_testcase * tc, char * buf, int capacity);
int hegel_draw_domain (hegel_testcase * tc, int max_length, char * buf, int capacity);

/* The same URL draw as hegel_draw_url (same choices, so it shrinks the
** same), returned whole: a NUL-terminated string owned by the test case
** (hegel_alloc: freed when the case ends, or earlier with hegel_free),
** never truncated, never NULL. */
char * hegel_draw_url_alloc (hegel_testcase * tc);

/* ---- Temporal draws: options, instants, UTC offsets, durations, calendar spans ----
**
** Options for the date / time / datetime draws above, and four more
** value types of the engine.  Options are structs whose zero fields mean
** the default (NULL = all defaults), so `hegel_draw_date_with (tc, lo,
** hi, NULL)` is `hegel_draw_date (tc, lo, hi)`: same choices, same
** shrinking.  Bad arguments (inverted bounds, a mask or precision that
** leaves no value in the bounds, an unknown precision) are health
** failures carrying the engine's message, as for the draws above; the
** hegel_validate_* functions below ask the same question without
** drawing. */

/* Weekday and month masks of a date draw: OR the days and months to
** allow.  0 = every one (so an empty set can't be asked for). */
#define HEGEL_WEEKDAY_MONDAY     (1u << 0)
#define HEGEL_WEEKDAY_TUESDAY    (1u << 1)
#define HEGEL_WEEKDAY_WEDNESDAY  (1u << 2)
#define HEGEL_WEEKDAY_THURSDAY   (1u << 3)
#define HEGEL_WEEKDAY_FRIDAY     (1u << 4)
#define HEGEL_WEEKDAY_SATURDAY   (1u << 5)
#define HEGEL_WEEKDAY_SUNDAY     (1u << 6)

#define HEGEL_MONTH_JANUARY      (1u << 0)
#define HEGEL_MONTH_FEBRUARY     (1u << 1)
#define HEGEL_MONTH_MARCH        (1u << 2)
#define HEGEL_MONTH_APRIL        (1u << 3)
#define HEGEL_MONTH_MAY          (1u << 4)
#define HEGEL_MONTH_JUNE         (1u << 5)
#define HEGEL_MONTH_JULY         (1u << 6)
#define HEGEL_MONTH_AUGUST       (1u << 7)
#define HEGEL_MONTH_SEPTEMBER    (1u << 8)
#define HEGEL_MONTH_OCTOBER      (1u << 9)
#define HEGEL_MONTH_NOVEMBER     (1u << 10)
#define HEGEL_MONTH_DECEMBER     (1u << 11)

typedef struct {
  uint32_t weekdays;    /* HEGEL_WEEKDAY_* bits; 0 = every weekday */
  uint32_t months;      /* HEGEL_MONTH_* bits; 0 = every month     */
} hegel_date_options;

/* hegel_draw_date restricted to the weekdays and months of *opts.  A
** drawn day outside the masks is moved to the nearest allowed day in the
** bounds, not rejected, and the draw shrinks toward the allowed day
** nearest 2000-01-01 (or nearest the bound closest to it).  Bounds with
** no allowed day in them are a health failure. */
hegel_date hegel_draw_date_with (hegel_testcase * tc, const hegel_date * min,
                                 const hegel_date * max, const hegel_date_options * opts);

/* The unit the time part of a drawn time, datetime, timestamp or duration
** is a whole number of. */
#define HEGEL_PRECISION_NANOSECONDS   0u    /* the default */
#define HEGEL_PRECISION_MICROSECONDS  1u
#define HEGEL_PRECISION_MILLISECONDS  2u
#define HEGEL_PRECISION_SECONDS       3u
#define HEGEL_PRECISION_MINUTES       4u
#define HEGEL_PRECISION_HOURS         5u

typedef struct {
  uint32_t precision;   /* HEGEL_PRECISION_*; 0 = nanoseconds */
} hegel_time_options;

/* hegel_draw_time / hegel_draw_datetime at a precision: every field
** below it is 0 (at HEGEL_PRECISION_MINUTES, second and nanosecond are).
** A time shrinks toward the first such time at or after min.  Bounds
** with no value at the precision between them are a health failure. */
hegel_time     hegel_draw_time_with     (hegel_testcase * tc, const hegel_time * min,
                                         const hegel_time * max,
                                         const hegel_time_options * opts);
hegel_datetime hegel_draw_datetime_with (hegel_testcase * tc, const hegel_datetime * min,
                                         const hegel_datetime * max,
                                         const hegel_time_options * opts);

/* An instant: `second`s since the Unix epoch (negative before 1970) and a
** `nanosecond` 0..999999999 counted FORWARD from that second, so -1.5 s
** is { -2, 500000000 }. */
typedef struct {
  int64_t  second;
  uint32_t nanosecond;
} hegel_timestamp;

/* Draw an instant in [*min, *max].  NULL bounds: 0001-01-01T00:00:00Z
** ({ -62135596800, 0 }) and 9999-12-31T23:59:59.999999999Z
** ({ 253402300799, 999999999 }), the instants of hegel_draw_datetime's
** defaults read as UTC; given bounds may reach years -999999..999999
** (seconds -31619087596800..31494784780799).  At a precision the instant
** is a whole number of that unit since the epoch.  Shrinks toward
** 2000-01-01T00:00:00Z ({ 946684800, 0 }), or the nearest bound. */
hegel_timestamp hegel_draw_timestamp      (hegel_testcase * tc, const hegel_timestamp * min,
                                           const hegel_timestamp * max);
hegel_timestamp hegel_draw_timestamp_with (hegel_testcase * tc, const hegel_timestamp * min,
                                           const hegel_timestamp * max,
                                           const hegel_time_options * opts);

/* A UTC offset: `seconds` east of UT.  `known` is false for the unknown
** offset (RFC 3339's "-00:00"), whose seconds are 0. */
typedef struct {
  int32_t seconds;
  bool    known;
} hegel_offset;

#define HEGEL_OFFSET_MAX  93599             /* 25:59:59, the widest bound */

/* What a drawn offset is a whole number of. */
#define HEGEL_OFFSET_SECONDS        0u      /* the default: any offset in the bounds */
#define HEGEL_OFFSET_MINUTES        1u
#define HEGEL_OFFSET_QUARTER_HOURS  2u
#define HEGEL_OFFSET_HOURS          3u

typedef struct {
  uint32_t granularity;     /* HEGEL_OFFSET_*; 0 = seconds                 */
  bool     allow_unknown;   /* the draw may give the unknown offset too    */
} hegel_offset_options;

/* Draw a UTC offset in [min_seconds, max_seconds], each within
** +-HEGEL_OFFSET_MAX.  Shrinks to a known offset, then toward 0 or the
** nearest bound. */
hegel_offset hegel_draw_offset      (hegel_testcase * tc, int32_t min_seconds,
                                     int32_t max_seconds);
hegel_offset hegel_draw_offset_with (hegel_testcase * tc, int32_t min_seconds,
                                     int32_t max_seconds, const hegel_offset_options * opts);

/* A signed duration: `seconds` plus `nanoseconds` of the SAME sign, the
** latter within +-999999999, so -1.5 s is { -1, -500000000 } (a
** hegel_timestamp splits the other way). */
typedef struct {
  int64_t seconds;
  int32_t nanoseconds;
} hegel_duration;

/* Draw a duration in [*min, *max].  NULL bounds: { INT64_MIN, -999999999 }
** and { INT64_MAX, 999999999 }, every duration the type holds.  Shrinks
** toward zero, or the nearest bound. */
hegel_duration hegel_draw_duration      (hegel_testcase * tc, const hegel_duration * min,
                                         const hegel_duration * max);
hegel_duration hegel_draw_duration_with (hegel_testcase * tc, const hegel_duration * min,
                                         const hegel_duration * max,
                                         const hegel_time_options * opts);

/* A calendar span ("1 year, 2 months and 3 days"): one signed count per
** unit.  Not the structural spans of hegel_start_span. */
typedef struct {
  int64_t years;
  int64_t months;
  int64_t weeks;
  int64_t days;
  int64_t hours;
  int64_t minutes;
  int64_t seconds;
  int64_t milliseconds;
  int64_t microseconds;
  int64_t nanoseconds;
} hegel_span;

/* The units a span draw gives a value to (the others stay 0). */
#define HEGEL_SPAN_UNIT_YEARS         (1u << 0)
#define HEGEL_SPAN_UNIT_MONTHS        (1u << 1)
#define HEGEL_SPAN_UNIT_WEEKS         (1u << 2)
#define HEGEL_SPAN_UNIT_DAYS          (1u << 3)
#define HEGEL_SPAN_UNIT_HOURS         (1u << 4)
#define HEGEL_SPAN_UNIT_MINUTES       (1u << 5)
#define HEGEL_SPAN_UNIT_SECONDS       (1u << 6)
#define HEGEL_SPAN_UNIT_MILLISECONDS  (1u << 7)
#define HEGEL_SPAN_UNIT_MICROSECONDS  (1u << 8)
#define HEGEL_SPAN_UNIT_NANOSECONDS   (1u << 9)
#define HEGEL_SPAN_UNIT_ALL           0x3ffu

/* How the signs of a span's units are drawn. */
#define HEGEL_SPAN_SIGN_UNIFORM      0u     /* the default: one sign for every unit   */
#define HEGEL_SPAN_SIGN_MIXED        1u     /* each unit signed on its own            */
#define HEGEL_SPAN_SIGN_NONNEGATIVE  2u     /* no negative unit: every min must be >= 0 */

/* What a span draw draws: the units in `units`, each within the bounds
** min.<unit>..max.<unit> (inclusive, on the signed value).
**
**   hegel_span_spec s = { .units = HEGEL_SPAN_UNIT_DAYS | HEGEL_SPAN_UNIT_HOURS,
**                         .min = { .days = -30, .hours = -23 },
**                         .max = { .days =  30, .hours =  23 } };
**   hegel_span v = hegel_draw_span (tc, &s);    // -30..30 days and -23..23 hours,
**                                               // both of one sign (uniform)
**
** Under HEGEL_SPAN_SIGN_UNIFORM a negative span draws each unit within
** [min, min (max, 0)] and a non-negative one within [max (min, 0), max],
** so the bounds must leave a sign every unit admits.  A spec with no
** unit, a bound on a unit `units` leaves out, min > max for a unit, an
** unknown sign, or bounds the sign policy can't meet is a health
** failure. */
typedef struct {
  uint32_t   units;     /* HEGEL_SPAN_UNIT_* bits: the units drawn */
  uint32_t   sign;      /* HEGEL_SPAN_SIGN_*; 0 = uniform          */
  hegel_span min, max;  /* bounds of the units in `units`          */
} hegel_span_spec;

/* Draw a calendar span.  NULL spec: every unit within +-INT64_MAX, one
** sign.  Shrinks toward the zero span, or the nearest value to 0 in each
** unit's bounds. */
hegel_span hegel_draw_span (hegel_testcase * tc, const hegel_span_spec * spec);

/* ---- Validators: would the draw accept these arguments? ----
**
** hegel_validate_X (tc, <the arguments of hegel_draw_X_with>, why,
** capacity) makes the checks that draw makes, and nothing else: no draw,
** no choice, nothing recorded.  true = the draw accepts them.  false =
** the draw would abort the run as a health failure, and `why` (when
** capacity > 0) holds the reason the draw would give, NUL-terminated,
** truncated to capacity - 1 bytes ("" when true).  Pass NULL, 0 to only
** get the answer.
**
** The use: bounds or options that are themselves drawn or computed.
**
**   hegel_assume (tc, hegel_validate_date (tc, &lo, &hi, &fridays, NULL, 0));
**   hegel_date d = hegel_draw_date_with (tc, &lo, &hi, &fridays);
**
** They are requests like the draws (the engine answers), so they need a
** test case and can't be called inside HEGEL_ISOLATED. */
bool hegel_validate_date      (hegel_testcase * tc, const hegel_date * min,
                               const hegel_date * max, const hegel_date_options * opts,
                               char * why, int capacity);
bool hegel_validate_time      (hegel_testcase * tc, const hegel_time * min,
                               const hegel_time * max, const hegel_time_options * opts,
                               char * why, int capacity);
bool hegel_validate_datetime  (hegel_testcase * tc, const hegel_datetime * min,
                               const hegel_datetime * max, const hegel_time_options * opts,
                               char * why, int capacity);
bool hegel_validate_timestamp (hegel_testcase * tc, const hegel_timestamp * min,
                               const hegel_timestamp * max, const hegel_time_options * opts,
                               char * why, int capacity);
bool hegel_validate_offset    (hegel_testcase * tc, int32_t min_seconds, int32_t max_seconds,
                               const hegel_offset_options * opts, char * why, int capacity);
bool hegel_validate_duration  (hegel_testcase * tc, const hegel_duration * min,
                               const hegel_duration * max, const hegel_time_options * opts,
                               char * why, int capacity);
bool hegel_validate_span      (hegel_testcase * tc, const hegel_span_spec * spec,
                               char * why, int capacity);

/* ---- Formatters: the engine's canonical text of a temporal value ----
**
** The text every Hegel frontend prints these values as (and the text of
** the "Draw N:" lines of the draws in this section):
**
**   date       2024-03-10; years outside 0..9999 get a sign and six
**              digits: +010000-01-01, -000001-12-31
**   time       02:30:00, or 02:30:00.5 (the nanoseconds as a fraction,
**              trailing zeros dropped) when they aren't 0
**   datetime   2024-03-10T02:30:00
**   timestamp  the UTC datetime and Z: 1969-12-31T23:59:58.5Z
**   offset     +05:30, -00:44:30 (seconds only when not 0), +00:00;
**              the unknown offset is -00:00
**   duration   ISO 8601 hours, minutes, seconds: PT1H30M5.5S, -PT0.5S,
**              PT24H (no day unit), PT0S
**   span       the units that aren't 0, largest first: 1y 2mo 3d (suffixes
**              y mo w d h m s ms µs ns; µ is U+00B5, two bytes of UTF-8);
**              0s for the zero span; one leading - when no unit is
**              positive (-3d 4h is -3 days and -4 hours), a sign on every
**              unit when they differ (+1y -2mo)
**
** Same contract as hegel_draw_text: a NUL-terminated string in buf,
** truncated to capacity - 1 bytes, the length written returned (0 if
** capacity < 1).  HEGEL_FORMAT_MAX bytes hold any value of any of the
** seven types.  A value is never refused: a field outside its range is
** printed as it stands (month 13 as 13), except a nanosecond field above
** 999999999, whose fraction comes out wrong (1000000000 prints as .1),
** and a duration of two signs, printed as its sum ({ 5, -500000000 } as
** PT4.5S).  The text of a value a draw returned is always right.
**
** Requests like the draws: they need a test case and can't be called
** inside HEGEL_ISOLATED (format before the block, hegel_note the text). */
#define HEGEL_FORMAT_MAX 256

int hegel_format_date      (hegel_testcase * tc, hegel_date value, char * buf, int capacity);
int hegel_format_time      (hegel_testcase * tc, hegel_time value, char * buf, int capacity);
int hegel_format_datetime  (hegel_testcase * tc, hegel_datetime value, char * buf,
                            int capacity);
int hegel_format_timestamp (hegel_testcase * tc, hegel_timestamp value, char * buf,
                            int capacity);
int hegel_format_offset    (hegel_testcase * tc, hegel_offset value, char * buf, int capacity);
int hegel_format_duration  (hegel_testcase * tc, hegel_duration value, char * buf,
                            int capacity);
int hegel_format_span      (hegel_testcase * tc, const hegel_span * value, char * buf,
                            int capacity);

/* ---- Fault pause (Antithesis) ----
**
** Inside Antithesis (https://antithesis.com/), ask the fault injector to
** stand down between the two calls, so that a check observes the system
** under test without a fault landing in the middle of it.  Everywhere
** else both are no-ops: the engine runs the program the environment
** variable ANTITHESIS_FAULT_CONTROL names, with --pause and --unpause,
** and does nothing when it is unset.
**
**   hegel_pause_faults (tc);
**   HEGEL_ASSERT (replicas_agree (cluster), "replicas diverged");
**   hegel_unpause_faults (tc);
**
** Pauses nest (only the outermost pair reaches the injector), and a test
** case that ends inside one (a failed assert, a crash, a timeout) is
** resumed when it ends.  hegel_unpause_faults with no pause before it,
** or a fault-control program that fails, is a health failure.  For a
** stateful invariant, declare it with hegel_state_machine_add_invariant_with
** and .pause_faults instead.  Requests like the draws: not inside
** HEGEL_ISOLATED (pause before the block). */
void hegel_pause_faults   (hegel_testcase * tc);
void hegel_unpause_faults (hegel_testcase * tc);

/* ---- Setup complete (Antithesis) ----
**
** Inside Antithesis, say that setup is over: what the process did before
** the call (start the system under test, load its data) runs once and is
** shared by every timeline, what it does after (the runs) happens afresh
** in each.  On tenants with rollouts (Antithesis 69 and later) the call
** then waits for the first one, the start of the fuzzing campaign.
**
**   int main (void) {
**     server_start ();
**     hegel_antithesis_setup_complete ();
**     hegel_run_test (test_server);
**   }
**
** Outside Antithesis (ANTITHESIS_OUTPUT_DIR unset) it does nothing.  The
** engine sends the event as the Antithesis SDKs do (libvoidstar, or a
** line appended to $ANTITHESIS_OUTPUT_DIR/sdk.jsonl); if that fails it
** says so on stderr and returns without waiting.  libhegel >= 0.53.8.
**
** A main ()-level call, made by the process that owns the engine: inside
** a test case it is a health failure, and the fork-clean child, which
** replays main (), skips it (the runner already said it). */
void hegel_antithesis_setup_complete (void);

/* ---- Time zones: zone names, zoned datetimes, zone queries ----
**
** The engine bundles the IANA time zone database (hegel_tzdb_version
** names the release) and draws from it: a zone name, or a wall-clock
** time in a zone together with what that zone makes of it (the offset,
** the instant, whether the clocks skipped or repeated it).  The queries
** below ask the same data directly, so a test can check a library
** against it; "Zone sources" further down replaces the bundled data with
** the data the code under test uses.
**
** Strings: a zone name or an abbreviation the engine hands out is a
** string owned by the test case (hegel_alloc: valid until the case ends,
** never truncated, never NULL), since a truncated name would be another
** zone; text meant to be read (a version, a formatted value) goes to a
** caller buffer, as with hegel_draw_text and the formatters above.
**
** Everything here that takes a test case is a request like the draws:
** it can't be called inside HEGEL_ISOLATED.  Bad arguments (an unknown
** zone name, inverted bounds, a spec that allows no zone, a zone source
** handle that names no source) are health failures carrying the engine's
** message. */

/* A zone source, by handle: { 0 } is the process's default source (the
** bundled database unless hegel_set_default_zone_source set another).
** See "Zone sources" below for the others. */
typedef struct { int64_t id; } hegel_zone_source;

/* The feature tags of a zone (hegel_zone_info.tags), from its data. */
#define HEGEL_TIMEZONE_TAG_FIXED           (1u << 0)   /* no offset change after 1970          */
#define HEGEL_TIMEZONE_TAG_WHOLE_HOUR      (1u << 1)   /* every offset after 1970 in whole hours */
#define HEGEL_TIMEZONE_TAG_FRACTIONAL      (1u << 2)   /* some offset after 1970 has minutes   */
#define HEGEL_TIMEZONE_TAG_SECONDS         (1u << 3)   /* some offset in its history has seconds */
#define HEGEL_TIMEZONE_TAG_DST             (1u << 4)   /* a yearly pair of one-hour transitions */
#define HEGEL_TIMEZONE_TAG_DST_OTHER       (1u << 5)   /* daylight saving of another size      */
#define HEGEL_TIMEZONE_TAG_MULTI           (1u << 6)   /* more than two changes in some year   */
#define HEGEL_TIMEZONE_TAG_BASE_CHANGE     (1u << 7)   /* a change of standard offset          */
#define HEGEL_TIMEZONE_TAG_MIDNIGHT        (1u << 8)   /* a transition at local midnight       */
#define HEGEL_TIMEZONE_TAG_SPANS_MIDNIGHT  (1u << 9)   /* a gap or fold across local midnight  */
#define HEGEL_TIMEZONE_TAG_WHOLE_DAY       (1u << 10)  /* a skipped or doubled whole day       */
#define HEGEL_TIMEZONE_TAG_SAME_OFFSET     (1u << 11)  /* a transition that keeps the offset   */
#define HEGEL_TIMEZONE_TAG_UNDEFINED       (1u << 12)  /* the -00 offset (Factory, Etc/Unknown) */
#define HEGEL_TIMEZONE_TAG_LINK            (1u << 13)  /* a link to another zone's data        */
#define HEGEL_TIMEZONE_TAG_LEGACY          (1u << 14)  /* a legacy name (EST5EDT, US/Eastern)  */
#define HEGEL_TIMEZONE_TAG_INVERTED_SIGN   (1u << 15)  /* Etc/GMT+5, where +5 means UTC-5      */

/* Which zone names a draw may give.  All zero (or NULL): every name of
** the default source, link names (Asia/Calcutta) included, legacy names
** (EST5EDT) and Etc/Unknown left out.
**   names / n_names  an explicit list, each name exactly as the source
**                    spells it, or "Etc/Unknown"; no_links and legacy
**                    don't apply to it.  NULL = no list (names with
**                    n_names 0 is an empty list: a health failure)
**   no_links         leave link names out
**   legacy           include legacy names
**   unknown          include Etc/Unknown, the zone with a known instant
**                    and an unknown offset (its civil time is read as UTC)
**   opaque           accept a listed name the source lacks: an opaque
**                    zone, one only the code under test knows, drawn like
**                    any other and evaluated like Etc/Unknown
**   source           the zone source the names come from, and whose data
**                    a zoned datetime is drawn against ({ 0 } = the default)
** A listed name the source lacks (without `opaque`), or flags that leave
** no name, are a health failure. */
typedef struct {
  const char * const * names;
  size_t               n_names;
  bool                 no_links;
  bool                 legacy;
  bool                 unknown;
  bool                 opaque;
  hegel_zone_source    source;
} hegel_timezone_spec;

/* Draw a zone name.  Half the draws are uniform over the allowed names,
** half weighted by the zones' tags, so a zone with a rare feature turns
** up in a short run.  Shrinks down the rank ladder (hegel_zone_info.rank)
** to UTC when it is allowed.  Returns a case-owned string. */
char * hegel_draw_timezone (hegel_testcase * tc, const hegel_timezone_spec * spec);

/* How a wall-clock time maps to instants in a zone. */
#define HEGEL_TIMEZONE_KIND_UNIQUE  0u    /* exactly one instant           */
#define HEGEL_TIMEZONE_KIND_GAP     1u    /* none: the clocks skipped it   */
#define HEGEL_TIMEZONE_KIND_FOLD    2u    /* two: the clocks repeated it   */

/* What a zoned draw does with a wall time the clocks skipped ... */
#define HEGEL_IMAGINARY_ALLOW  0u   /* the default: draw it, as kind GAP                    */
#define HEGEL_IMAGINARY_AVOID  1u   /* never: redrawn, or moved past the gap when replayed  */
/* ... and which instant it means by one they repeated. */
#define HEGEL_AMBIGUOUS_BOTH     0u   /* the default: either, by a drawn fold  */
#define HEGEL_AMBIGUOUS_EARLIER  1u
#define HEGEL_AMBIGUOUS_LATER    2u

/* The bounds and policies of a zoned datetime draw (all zero or NULL:
** any wall time from 0001-01-01T00:00:00 to 9999-12-31T23:59:59.999999999
** in the drawn zone, nanoseconds, gaps allowed, both folds).
**   civil_min / civil_max      bounds on the wall clock of whatever zone
**                              is drawn; a NULL end is the default's.
**                              They may reach years -999999..999999
**   instant_min / instant_max  bounds on the instant instead; a NULL end
**                              is hegel_draw_timestamp's.  Bounds of both
**                              kinds are a health failure
**   precision                  HEGEL_PRECISION_*: the time of day is a
**                              whole number of that unit
**   imaginary, ambiguous       HEGEL_IMAGINARY_*, HEGEL_AMBIGUOUS_*
** Bounds with no value at the precision, and bounds in which no allowed
** zone has a value, are health failures; a drawn zone with no value in
** bounds where another has one (instant bounds at a precision of minutes
** or hours, bounds inside a gap under HEGEL_IMAGINARY_AVOID) discards
** the test case, like a failed hegel_assume. */
typedef struct {
  const hegel_datetime *  civil_min;
  const hegel_datetime *  civil_max;
  const hegel_timestamp * instant_min;
  const hegel_timestamp * instant_max;
  uint32_t                precision;
  uint32_t                imaginary;
  uint32_t                ambiguous;
} hegel_zoned_spec;

/* A wall-clock time in a zone, resolved against that zone's data. */
typedef struct {
  const char *    zone;           /* the zone's name; a case-owned string            */
  hegel_datetime  civil;          /* the wall-clock time                             */
  hegel_offset    offset;         /* in force at `timestamp`; unknown (and 0) for
                                  ** Etc/Unknown and for an opaque zone              */
  uint32_t        kind;           /* HEGEL_TIMEZONE_KIND_*                           */
  bool            fold;           /* a repeated wall time: the later instant is
                                  ** meant; false for a unique or skipped one        */
  int32_t         offset_before;  /* for a gap or fold, the offsets before and       */
  int32_t         offset_after;   /* after the transition; offset.seconds otherwise  */
  hegel_timestamp timestamp;      /* the instant: the unique one, the one `fold`
                                  ** picks, or for a gap the wall time read with
                                  ** offset_before (so past the gap)                 */
} hegel_zoned_datetime;

/* Draw a zone allowed by `zones` (NULL = any, as hegel_draw_timezone),
** then a wall-clock time in it within `spec` (NULL = the defaults), then
** the fold when that time is ambiguous.  About one draw in twenty aims
** within a second, an hour or a day of a transition of the zone or of an
** instant every zone targets (the epoch, 2000-01-01, the 32-bit limits),
** which is how gaps, both folds and the boundary instants are reached.
** Shrinks down the zone ladder, then toward 2000-01-01T00:00 within the
** bounds, preferring a unique wall time to a repeated one.
**
** To build a value of the library under test, use `civil`, the zone name
** and `fold` (or `timestamp` for a gap), not the offsets: a library with
** another release of the database then disagrees on what the value
** means, never on whether it exists. */
hegel_zoned_datetime hegel_draw_zoned_datetime (hegel_testcase * tc,
                                                const hegel_timezone_spec * zones,
                                                const hegel_zoned_spec * spec);

/* The same draw in a zone the test names (one it chose its own way: an
** earlier draw, a table): only the wall time and the fold are drawn.
** `zone` is a name `source` knows, exactly as it spells it, or
** "Etc/Unknown"; any other is a health failure (never an opaque zone).
** A zone with no value in the bounds discards the test case. */
hegel_zoned_datetime hegel_draw_zoned_datetime_for_zone (hegel_testcase * tc,
                                                         hegel_zone_source source,
                                                         const char * zone,
                                                         const hegel_zoned_spec * spec);

/* Validators, as hegel_validate_date and the others above: would the
** draw accept these arguments?  hegel_validate_timezone builds the set of
** allowed names (asking the source, so a loader may run);
** hegel_validate_zoned_datetime checks both specs, each on its own (that
** some allowed zone has a value in the bounds is only known to the draw). */
bool hegel_validate_timezone       (hegel_testcase * tc, const hegel_timezone_spec * spec,
                                    char * why, int capacity);
bool hegel_validate_zoned_datetime (hegel_testcase * tc, const hegel_timezone_spec * zones,
                                    const hegel_zoned_spec * spec, char * why, int capacity);

/* The engine's text of a zoned datetime, in the form of RFC 9557, and the
** text of its "Draw N:" line: the civil datetime as hegel_format_datetime
** gives it, the offset as hegel_format_offset does (Z in Etc/Unknown,
** -00:00 in an opaque zone), the zone in brackets, then [gap] for a
** skipped wall time, [fold=0] or [fold=1] for a repeated one:
**   2024-03-10T01:30:00-05:00[America/New_York]
**   2024-03-10T02:30:00-04:00[America/New_York][gap]
**   2024-11-03T01:30:00-05:00[America/New_York][fold=1]
**   2000-01-01T00:00:00Z[Etc/Unknown]
** What is printed is value->civil, offset, fold, kind and zone.  Buffer
** contract of the formatters above; HEGEL_FORMAT_MAX bytes hold any value
** in a zone of the bundled database.  A `kind` that is none of
** HEGEL_TIMEZONE_KIND_*, or a NULL zone, is a health failure. */
int hegel_format_zoned_datetime (hegel_testcase * tc, const hegel_zoned_datetime * value,
                                 char * buf, int capacity);

/* ---- Zone queries: what a zone source knows, without drawing ----
**
** Each exists in two forms: plain (the process's default source) and
** _in (a given source; { 0 } = the default).  A query may run the
** source's loader. */

/* The IANA release of the bundled database, e.g. "2026e" (buffer
** contract of hegel_draw_text). */
int hegel_tzdb_version (hegel_testcase * tc, char * buf, int capacity);

/* What a source knows about a name.  Any string may be asked about. */
typedef struct {
  bool         known;         /* the source knows the name (or it is Etc/Unknown);
                              ** the other fields are 0 / "" when it does not  */
  bool         is_link;       /* the name is a link to primary_name             */
  uint16_t     rank;          /* its place on the shrink ladder: UTC is 0, every
                              ** name of the bundled database has its own rank,
                              ** other names share the rank after those, and
                              ** Etc/Unknown has UINT16_MAX                     */
  uint32_t     tags;          /* HEGEL_TIMEZONE_TAG_* bits                      */
  const char * primary_name;  /* the zone whose data applies: the link's target,
                              ** or the name itself; a case-owned string        */
} hegel_zone_info;

hegel_zone_info hegel_timezone_info    (hegel_testcase * tc, const char * name);
hegel_zone_info hegel_timezone_info_in (hegel_testcase * tc, hegel_zone_source source,
                                        const char * name);

/* A wall-clock time classified against a zone and resolved to an instant
** under the rule every library's default agrees on. */
typedef struct {
  uint32_t        kind;           /* HEGEL_TIMEZONE_KIND_*                          */
  int32_t         offset_before;  /* for a gap or fold, the offsets before and      */
  int32_t         offset_after;   /* after the transition; offset.seconds otherwise */
  hegel_offset    offset;         /* in force at `timestamp` (for a gap,
                                  ** offset_after); unknown only in Etc/Unknown     */
  hegel_timestamp timestamp;      /* the unique instant; for a gap the wall time
                                  ** read with offset_before; for a fold the
                                  ** EARLIER instant (the later one is
                                  ** timestamp + offset_before - offset_after)      */
} hegel_zone_resolution;

/* `name` must be one the source knows, or "Etc/Unknown", and `civil` a
** real datetime whose instant is in range: health failures otherwise
** (ask hegel_timezone_info first when the name may be unknown). */
hegel_zone_resolution hegel_timezone_resolve    (hegel_testcase * tc, const char * name,
                                                 hegel_datetime civil);
hegel_zone_resolution hegel_timezone_resolve_in (hegel_testcase * tc, hegel_zone_source source,
                                                 const char * name, hegel_datetime civil);

/* The offset a zone has in force at an instant. */
typedef struct {
  hegel_offset offset;         /* unknown only in Etc/Unknown                       */
  bool         is_dst;         /* the database's DST flag; informational            */
  const char * abbreviation;   /* "EST", "+0530"; "-00" in Etc/Unknown; a
                               ** case-owned string                                 */
} hegel_zone_offset;

/* `name` as for hegel_timezone_resolve; `at` within years -999999..999999. */
hegel_zone_offset hegel_timezone_offset_at    (hegel_testcase * tc, const char * name,
                                               hegel_timestamp at);
hegel_zone_offset hegel_timezone_offset_at_in (hegel_testcase * tc, hegel_zone_source source,
                                               const char * name, hegel_timestamp at);

/* ---- Zone sources: the zone data of the code under test ----
**
** A zone source is a set of zone names with their data (transitions and
** the rule after them), given to the engine so that draws and queries
** classify wall times as the library under test will: its release of
** the database, its own zones, or zones made up for the test.  A spec
** names one (hegel_timezone_spec.source), or it becomes the process's
** default (hegel_set_default_zone_source).
**
**   static hegel_zone_source tz;
**
**   static void prop (hegel_testcase * tc)
**   {
**     hegel_timezone_spec zones = { .source = tz };
**     hegel_zoned_datetime z = hegel_draw_zoned_datetime (tc, &zones, NULL);
**     ...
**   }
**
**   int main (void)
**   {
**     tz = hegel_zone_source_new ();
**     hegel_zone_source_add_tzif (tz, "Europe/Paris", bytes, n);    // a file's contents
**     hegel_zone_source_add_link (tz, "Europe/Monaco", "Europe/Paris");
**     hegel_run_test (prop);
**   }
**
** WHERE AND WHEN.  A source is built OUTSIDE test cases, in main () before
** the run, and lives in the process that owns the engine: the test
** binary's own process, which in fork mode is the parent of every test
** case.  The handle is a number (sources are numbered 1, 2, ... in the
** order hegel_zone_source_new made them), and the number is what a test
** case sends with its draws and queries.  So:
**   - the functions of this section that take no test case (new, free,
**     add_*, declare, set_loader, set_version,
**     hegel_set_default_zone_source) are refused inside a test case, a
**     health failure: build every source first.  A source's data may still
**     arrive late, through a loader;
**   - an oracle's and a loader's callbacks run in that process, never in a
**     forked test case: what they write to globals is seen by main (), and
**     by test bodies only in nofork mode.  Inside one, don't draw, assert,
**     assume or call hegel_fail (the engine is waiting for the callback
**     to return; hegel-c aborts the process): report a failure with
**     hegel_zone_callback_error and a nonzero return;
**   - under HEGEL_FORK_CLEAN the re-executed child runs main () again, and
**     these functions then do nothing there but hand out the same numbers
**     (they return success, and no callback runs): the parent's sources
**     are the ones used.  main () must therefore create its sources in the
**     same order every time, and must not let a failure of one of these
**     calls decide which runs it starts.
**
** The functions return 0, or 1 after printing the engine's reason on
** stderr (hegel_register_profile's convention). */

/* A new, empty source; { 0 } (and a message) if the engine can't be loaded. */
hegel_zone_source hegel_zone_source_new (void);

/* The bundled database as a source, for a spec or a query when the
** default is another source.  It can't be changed or freed. */
hegel_zone_source hegel_zone_source_bundled (void);

/* Release a source made by hegel_zone_source_new (its table of names and
** its loader; the engine keeps zone data for the life of the process).
** Its number is not reused: using it afterwards is a health failure.
** Refused while the source is the process's default. */
int hegel_zone_source_free (hegel_zone_source source);

/* Add zone `name` (not empty, not "Etc/Unknown") from the contents of a
** TZif file (RFC 9636, version 2 or later), such as
** /usr/share/zoneinfo/Europe/Paris.  Data added for a name replaces what
** the source had for it. */
int hegel_zone_source_add_tzif (hegel_zone_source source, const char * name,
                                const uint8_t * bytes, size_t len);

/* A local time type: an offset, its DST flag and its abbreviation. */
typedef struct {
  int32_t      utoff;          /* seconds east of UT, under two days in magnitude */
  bool         is_dst;         /* informational (hegel_zone_offset.is_dst)        */
  const char * abbreviation;   /* "EST"; NULL = ""                                */
} hegel_zone_type;

/* From `instant` (Unix seconds) on, `type` is in force. */
typedef struct {
  int64_t         instant;
  hegel_zone_type type;
} hegel_zone_transition;

/* What a zone has in force after its last transition. */
#define HEGEL_ZONE_AFTER_HOLD   0u   /* the last type (or the initial one), for ever      */
#define HEGEL_ZONE_AFTER_RULE   1u   /* the yearly rule of hegel_zone_data                */
#define HEGEL_ZONE_AFTER_INFER  2u   /* a yearly rule inferred from the last two years of
                                     ** transitions (the last type held if they show none) */

/* How a rule names its day (the forms of a POSIX TZ string). */
#define HEGEL_ZONE_RULE_DAY_JULIAN          0u   /* Jn: day 1..365, February 29 never counted */
#define HEGEL_ZONE_RULE_DAY_ZERO_BASED      1u   /* n: day 0..365, February 29 counted        */
#define HEGEL_ZONE_RULE_DAY_MONTH_WEEK_DAY  2u   /* Mm.w.d                                    */

/* When a yearly transition happens: `time` seconds (within +-167 hours)
** after local midnight of the day named, in the offset in force before it. */
typedef struct {
  uint32_t kind;      /* HEGEL_ZONE_RULE_DAY_*                                   */
  uint16_t day;       /* the day of the year, for the Julian and zero-based forms */
  uint8_t  month;     /* Mm.w.d: 1..12                                           */
  uint8_t  week;      /* Mm.w.d: 1..5, 5 = the last                              */
  uint8_t  weekday;   /* Mm.w.d: 0..6, 0 = SUNDAY (HEGEL_WEEKDAY_* count
                      ** from Monday)                                            */
  int32_t  time;
} hegel_zone_rule_date;

/* A zone's data as fields, the model of a TZif file:
**
**   static const hegel_zone_transition tr[] = {
**     { 1700000000, { 7200, true, "XDT" } },    // an hour forward ...
**     { 1710000000, { 3600, false, "XST" } },   // ... and back
**   };
**   hegel_zone_data d = { .initial = { 3600, false, "XST" },
**                         .transitions = tr, .n_transitions = 2 };
**   hegel_zone_source_add_zone (tz, "Test/X", &d);
*/
typedef struct {
  hegel_zone_type               initial;        /* in force before the first transition */
  const hegel_zone_transition * transitions;    /* strictly ascending by instant        */
  size_t                        n_transitions;
  uint32_t                      after;          /* HEGEL_ZONE_AFTER_*; 0 = hold         */
  /* HEGEL_ZONE_AFTER_RULE: the standard type and, when has_dst, the
  ** daylight type in force from dst_start to dst_end each year.  The rule
  ** must have the last transition's type in force at that transition. */
  hegel_zone_type               standard;
  bool                          has_dst;
  hegel_zone_type               dst;
  hegel_zone_rule_date          dst_start, dst_end;
  /* HEGEL_ZONE_AFTER_INFER: the last year the transitions cover. */
  int32_t                       last_year;
} hegel_zone_data;

int hegel_zone_source_add_zone (hegel_zone_source source, const char * name,
                                const hegel_zone_data * data);

/* An offset oracle: a library that answers "what is the offset at this
** instant" without exposing its tables.  hegel_zone_source_add_oracle
** probes it over the years first_year..last_year, during the call and
** never after, into explicit transitions:
**   offset_at        the type in force at `instant` (Unix seconds), written
**                    to *out; the abbreviation must stay valid until the
**                    next call of the oracle.  Required
**   next_transition  the first instant after `after` at which the type
**                    changes: *found = true and *instant set, or *found
**                    left false when it never changes again.  NULL = find
**                    the transitions by sampling offset_at once a day
**                    and bisecting (two changes within a day are missed)
**   ctx              passed to both
**   after            HEGEL_ZONE_AFTER_HOLD or HEGEL_ZONE_AFTER_INFER (the
**                    range must then span two years)
** Both return 0, or anything else to fail the add (see
** hegel_zone_callback_error).  Before first_year the type at its start
** holds. */
typedef int (*hegel_zone_offset_fn) (int64_t instant, hegel_zone_type * out, void * ctx);
typedef int (*hegel_zone_next_transition_fn) (int64_t after, bool * found, int64_t * instant,
                                              void * ctx);

typedef struct {
  hegel_zone_offset_fn          offset_at;
  hegel_zone_next_transition_fn next_transition;
  void *                        ctx;
  int32_t                       first_year;
  int32_t                       last_year;
  uint32_t                      after;
} hegel_zone_oracle;

int hegel_zone_source_add_oracle (hegel_zone_source source, const char * name,
                                  const hegel_zone_oracle * oracle);

/* Make `name` a link to `target`, whose data then applies to both.  The
** target need not be known yet. */
int hegel_zone_source_add_link (hegel_zone_source source, const char * name,
                                const char * target);

/* Declare names the source knows whose data its loader supplies later,
** so that they can be drawn before any is loaded.  A name the source
** already has keeps what it has. */
int hegel_zone_source_declare (hegel_zone_source source, const char * const * names,
                               size_t n_names);

/* A loader supplies the data of a name the source lacks the first time a
** draw or a query needs it: called with the source, the name and `ctx`,
** it adds that name's zone or link with hegel_zone_source_add_* /
** _declare on `source` (the only source, and the only functions of this
** section, it may use), or adds nothing when it does not know the name,
** which the source then remembers as unknown.  It returns 0, or anything
** else to fail the draw or query as a health failure (see
** hegel_zone_callback_error); a failed hegel_zone_source_add_* inside it
** has already recorded its reason, so `return hegel_zone_source_add_tzif
** (...)` is a complete loader.  A declared name is loaded when it is
** first drawn against or queried, an undeclared one when a spec's list
** or a query names it.
**
** `release`, when not NULL, is called with `ctx` once, when the engine
** drops the loader: replaced or removed by a later set_loader (NULL
** `loader` removes it), or the source freed.  A source that is still
** the default when the process exits is never released. */
typedef int (*hegel_zone_loader_fn) (hegel_zone_source source, const char * name, void * ctx);

int hegel_zone_source_set_loader (hegel_zone_source source, hegel_zone_loader_fn loader,
                                  void * ctx, void (*release) (void * ctx));

/* Inside an oracle's or a loader's callback: the message the engine
** reports when the callback then returns nonzero (without one it reports
** the value returned).  The message must be UTF-8. */
void hegel_zone_callback_error (const char * message);

/* Record which release of its database a source holds ("2025b"). */
int hegel_zone_source_set_version (hegel_zone_source source, const char * version);

/* Make `source` the process's default: the one { 0 } stands for in every
** later draw and query.  { 0 } restores the bundled database. */
int hegel_set_default_zone_source (hegel_zone_source source);

/* Reading a source back, from a test case (requests, like the queries).
** hegel_zone_source_version: what hegel_zone_source_set_version recorded
** ("" if nothing), the bundled release for the bundled database (buffer
** contract of hegel_draw_text).  hegel_zone_source_name_count: how many
** names the source knows (given data or declared; links and legacy names
** included).  hegel_zone_source_name: the index-th of them, in ascending
** byte order, as a case-owned string; an index past the last is a health
** failure.  Ask hegel_timezone_info_in what each one is. */
int    hegel_zone_source_version    (hegel_testcase * tc, hegel_zone_source source,
                                     char * buf, int capacity);
size_t hegel_zone_source_name_count (hegel_testcase * tc, hegel_zone_source source);
char * hegel_zone_source_name       (hegel_testcase * tc, hegel_zone_source source,
                                     size_t index);

/* ---- Test suite ---- */

/* A test suite runs multiple tests in one binary; each test is its own
** engine run.
**
** Example:
**   hegel_suite * s = hegel_suite_new ();
**   hegel_suite_add (s, "test_foo", test_foo);
**   hegel_suite_add (s, "test_bar", test_bar);
**   int rc = hegel_suite_run (s);
**   hegel_suite_free (s);
**   return rc;
*/
typedef struct HegelSuite hegel_suite;

hegel_suite * hegel_suite_new  (void);
void          hegel_suite_add  (hegel_suite * suite, const char * name,
                                void (*test_fn)(hegel_testcase *));
int           hegel_suite_run  (hegel_suite * suite);
void          hegel_suite_free (hegel_suite * suite);

/* ---- Stateful PBT (command-sequence testing) ---- */

/* Stateful tests model the system under test as a state machine.  The
** user supplies:
**   - setup() / teardown(): build and tear down a fresh state per case
**   - rules: actions that can be applied to the state machine.  Each
**     rule may call hegel_draw_int / etc. to draw operands.
**   - invariants: assertions checked after every successful rule
**     application.  Use HEGEL_ASSERT inside an invariant to fail.
**
** The engine's state machine picks the rules (swarm testing included)
** and applies up to ~50 of them per case.  Sequence shrinking (dropping
** rules, simplifying operands) is what makes this kind of test catch
** interesting state-machine bugs that single-shot property tests miss.
** A rule that calls hegel_assume(false), or whose precondition is false,
** is rejected: the step doesn't count and another rule is picked.
**
** Limits: up to 64 rules and 64 invariants per state machine.
**
** Example: integer stack
**   typedef struct { int data[100]; int len; } stk_t;
**   void *setup    (void)        { return calloc (1, sizeof (stk_t)); }
**   void  teardown (void *s)     { free (s); }
**   void  rule_push (void *s, hegel_testcase *tc) {
**     stk_t *st = s;
**     if (st->len < 100) st->data[st->len++] = hegel_draw_int (tc, 0, 99);
**   }
**   void  rule_pop  (void *s, hegel_testcase *tc) {
**     (void) tc; stk_t *st = s; if (st->len > 0) st->len--;
**   }
**   void  inv_len_in_range (const void *s, hegel_testcase *tc) {
**     (void) tc; const stk_t *st = s;
**     HEGEL_ASSERT (st->len >= 0 && st->len <= 100, "len OOB: %d", st->len);
**   }
**
**   hegel_state_machine *sm = hegel_state_machine_new (setup, teardown);
**   hegel_state_machine_add_rule      (sm, "push", rule_push);
**   hegel_state_machine_add_rule      (sm, "pop",  rule_pop);
**   hegel_state_machine_add_invariant (sm, "len",  inv_len_in_range);
**   hegel_state_machine_run_n         (sm, 200);
**   hegel_state_machine_free          (sm);
*/
typedef struct CStateMachine hegel_state_machine;

hegel_state_machine * hegel_state_machine_new (
    void * (*setup)    (void),
    void   (*teardown) (void * state));

void hegel_state_machine_free (hegel_state_machine * sm);

/* Returns 0 on success, -1 if the rule/invariant table is full (64 slots). */
int hegel_state_machine_add_rule (
    hegel_state_machine * sm, const char * name,
    void (*rule_fn) (void * state, hegel_testcase * tc));

/* Add a rule with a precondition.  When the engine picks a rule whose
** precondition is false, the rule is not run and the pick is rejected
** (it doesn't count as a step, and isn't printed in the
** counterexample).  Use this when a rule's applicability is
** state-dependent (e.g. close_seq only when a sequence is open; pop only
** when stack non-empty).  The precondition MUST NOT mutate the state and
** MUST NOT call any hegel_draw_* function — it's a pure observation. */
int hegel_state_machine_add_rule_with_precondition (
    hegel_state_machine * sm, const char * name,
    bool (*precondition_fn) (const void * state),
    void (*rule_fn)         (void * state, hegel_testcase * tc));

/* Add a rule with options (zero fields = defaults; NULL is
** hegel_state_machine_add_rule):
**   weight        How often the engine picks the rule relative to the
**                 others: each step picks among the rules enabled at that
**                 point with probability proportional to their weights.
**                 0 = 1.0, the weight of every rule added without one, so
**                 { .weight = 3 } is three times a plain rule's.  Finite
**                 and positive: a negative, NaN or infinite weight is a
**                 health failure when the machine runs (the engine's
**                 message names the rule and the weight).
**   precondition  As hegel_state_machine_add_rule_with_precondition's
**                 (NULL = always applicable).
**
** Use a weight instead of registering one rule under several names.  It
** is a hint, not a distribution (hegel-rust says the same of its
** `#[rule(weight = w)]`): swarm testing still disables a random subset of
** the rules for whole stretches of a case, whatever their weights, and a
** disabled rule is not picked.  Measured on libhegel 0.53.5 with two
** always-applicable rules at 9:1 (tests/selftest/test_stateful_weights.c):
** where both were enabled the heavy one got 80% to 87% of the picks (48%
** to 53% unweighted), but only 54% to 66% of all the steps of a run (48%
** to 61% unweighted).  With more rules the shift over a run is larger:
** one rule at 10 among four went from about a quarter of the steps to
** about 40%.  Shrinking does not look at weights: a failing sequence
** shrinks to the same steps with or without them. */
typedef struct {
  double weight;                                /* 0 = 1.0 */
  bool (*precondition) (const void * state);    /* NULL = none */
} hegel_rule_options;

int hegel_state_machine_add_rule_with (
    hegel_state_machine * sm, const char * name,
    void (*rule_fn) (void * state, hegel_testcase * tc),
    const hegel_rule_options * opts);

int hegel_state_machine_add_invariant (
    hegel_state_machine * sm, const char * name,
    void (*invariant_fn) (const void * state, hegel_testcase * tc));

/* Add an invariant with options (zero fields = defaults; NULL is
** hegel_state_machine_add_invariant):
**   pause_faults  every check of this invariant (initial state, after
**                 each rule, final state) runs between hegel_pause_faults
**                 and hegel_unpause_faults, so inside Antithesis no fault
**                 lands in the middle of it; resumed too when the check
**                 fails.  No effect outside Antithesis. */
typedef struct {
  bool pause_faults;
} hegel_invariant_options;

int hegel_state_machine_add_invariant_with (
    hegel_state_machine * sm, const char * name,
    void (*invariant_fn) (const void * state, hegel_testcase * tc),
    const hegel_invariant_options * opts);

/* Run the state machine for n_cases, each case in a forked child (a
** crash in a rule body is a shrinkable failure); exit(1) on failure. */
void hegel_state_machine_run_n (hegel_state_machine * sm, uint64_t n_cases);

/* Same without per-case fork isolation (see hegel_run_test_nofork). */
void hegel_state_machine_run_nofork_n (hegel_state_machine * sm, uint64_t n_cases);

/* ---- Debug output ---- */

/* Attach a line to the counterexample report: printed with the minimal
** failing test case only (the engine stamps the executions whose output
** can end up in the report; everything else is dropped) — use this to
** annotate the minimal counterexample with computed values.
** Example:
**   char buf[128];
**   snprintf(buf, sizeof(buf), "computed hash = %u", hash);
**   hegel_note(tc, buf);
*/
void hegel_note (hegel_testcase * tc, const char * msg);

/* hegel_note with a printf format: the line is formatted here, whatever
** its length (no buffer to size, nothing truncated), and only for the
** executions whose output can end up in the report — on every other
** test case the call returns before formatting anything.  The arguments
** are still evaluated on every call, as for any function.
** Example:
**   hegel_notef (tc, "graph: %d vertices, %d edges", g->nvert, g->nedges);
** Like hegel_note it may be called inside HEGEL_ISOLATED, and before a
** call into crash-prone code so that a crash still reports its input. */
void hegel_notef (hegel_testcase * tc, const char * fmt, ...)
  __attribute__ ((format (printf, 2, 3)));

/* ---- Spans ----
**
** Spans group draws together so the shrinker can treat them as one
** structural unit instead of as independent bytes.  Wrap the draws
** that produce a single logical thing — a list element, a struct, a
** oneof variant — between hegel_start_span and hegel_stop_span.
**
** Without spans, the shrinker can only delete or shrink individual
** bytes; with spans, it can drop a whole list element, swap two
** sibling subtrees, or minimize one variant without touching the others.
** Spans nest; always pair start/stop.
**
** Example (manual list of structs):
**   hegel_start_span(tc, HEGEL_SPAN_LIST);
**   int n = hegel_draw_int(tc, 0, 10);
**   for (int i = 0; i < n; i++) {
**     hegel_start_span(tc, HEGEL_SPAN_LIST_ELEMENT);
**     int x = hegel_draw_int(tc, 0, 100);
**     int y = hegel_draw_int(tc, 0, 100);
**     // ... use x, y ...
**     hegel_stop_span(tc, 0);
**   }
**   hegel_stop_span(tc, 0);
**
** `label` identifies the generator that opened the span: the engine
** treats spans with the same label as candidates for swapping and
** duplicating, and does nothing else with them.  Derive labels from
** names with hegel_label("mylib.thing") so differently-shaped
** generators get different labels; the HEGEL_SPAN_* constants are
** small legacy identities kept for existing callers. */

#define HEGEL_SPAN_LIST          1
#define HEGEL_SPAN_LIST_ELEMENT  2
#define HEGEL_SPAN_SET           3
#define HEGEL_SPAN_SET_ELEMENT   4
#define HEGEL_SPAN_MAP           5
#define HEGEL_SPAN_MAP_ENTRY     6
#define HEGEL_SPAN_TUPLE         7
#define HEGEL_SPAN_ONE_OF        8
#define HEGEL_SPAN_OPTIONAL      9
#define HEGEL_SPAN_FIXED_DICT   10
#define HEGEL_SPAN_FLAT_MAP     11
#define HEGEL_SPAN_FILTER       12
#define HEGEL_SPAN_MAPPED       13
#define HEGEL_SPAN_SAMPLED_FROM 14
#define HEGEL_SPAN_ENUM_VARIANT 15
#define HEGEL_SPAN_USER       1024  /* user labels start here */

/* The span label for a generator name: 64-bit FNV-1a of the name's
** bytes, as libhegel's hegel_label_from_name.  Pure — callable anywhere,
** including at file scope via a static initializer function. */
uint64_t hegel_label (const char * name);

/* The span label for a generator built from others: 64-bit FNV-1a over
** the labels' little-endian bytes, in order, as libhegel's
** hegel_label_combine.  Pass the generator's own label first and its
** components' after it, so a list of ints and a list of strings get
** different labels:
**
**   uint64_t parts[] = { hegel_label ("mylib.list"), elem_label };
**   uint64_t label = hegel_label_combine (parts, 2);
**
** Order-sensitive; combining one label does not return it unchanged;
** n = 0 gives the FNV offset basis (labels may be NULL then).  Pure, like
** hegel_label — no engine, no test case. */
uint64_t hegel_label_combine (const uint64_t * labels, size_t n);

void hegel_start_span (hegel_testcase * tc, uint64_t label);

/* End the current span.  Pass 0 for `discard` in normal use.
** Pass non-zero only when the span turned out to be a dead end
** (e.g. filtered out) so the shrinker can ignore its bytes. */
void hegel_stop_span  (hegel_testcase * tc, int discard);

/* ---- Collections ----
**
** For variable-length values the ENGINE decides how many elements to
** produce: loop on hegel_collection_more, drawing one element per true.
** Shrinking then deletes elements directly — prefer this over drawing a
** length and looping.  hegel_collection_reject tells the engine the last
** element was invalid (e.g. a duplicate) so it can draw another.
**
**   hegel_collection c = hegel_collection_new (tc, 0, 10);
**   while (hegel_collection_more (tc, c)) items[n++] = hegel_draw_int (tc, 0, 99);
**   hegel_collection_free (tc, c);
**
** Handles are freed automatically at the end of the test case if the
** body escaped (failure, assume) before freeing them. */

typedef struct { int64_t id; } hegel_collection;

hegel_collection hegel_collection_new    (hegel_testcase * tc, uint64_t min_size,
                                          uint64_t max_size);  /* UINT64_MAX = unbounded */
bool             hegel_collection_more   (hegel_testcase * tc, hegel_collection c);
void             hegel_collection_reject (hegel_testcase * tc, hegel_collection c);
void             hegel_collection_free   (hegel_testcase * tc, hegel_collection c);

/* ---- Repeat loops ----
**
** Run a body as many times as the ENGINE wants — each run an iteration —
** so a failing loop shrinks to the fewest iterations, as a collection
** shrinks to the fewest elements.  For "call this API again and again"
** properties: a stateful object under test, a sequence of operations.
**
**   Counter * k = counter_new ();            // state the iterations share
**   HEGEL_REPEAT (tc) {
**     int n = hegel_draw_int (tc, 0, 10);
**     counter_add (k, n);
**     HEGEL_ASSERT (counter_ok (k), "counter broke after adding %d", n);
**   }
**   counter_free (k);                        // runs once the loop is over
**
** A failure inside an iteration (HEGEL_ASSERT, hegel_fail, a crash in fork
** mode or inside HEGEL_ISOLATED) ends the loop and the case; the runtime
** tells the engine that the iteration failed (hegel_repeat_failed) for
** you, whatever the transport, so the shrinker can cut the iterations
** before it.  The loop starts where hegel_repeat_new / HEGEL_REPEAT is
** reached in the draw sequence; the engine may run the body zero times.
** When the case is replayed for the report, each iteration's output is
** headed by a "Repetition #N" note.
**
** Cost: the loop is "logically infinite", as in every Hegel frontend — a
** passing case typically runs hundreds to tens of thousands of
** iterations, and many run until the case's choice budget (2^20 choices)
** ends it as an overrun.  Every draw is an engine call; under the fork
** runners each one is a pipe round trip, so a passing loop can take
** seconds per case there and trip the engine's too_slow health check.
** Run repeat properties under hegel_run_test_nofork* (HEGEL_ISOLATED
** around crash-prone code) or on few test cases; or stop a raw loop
** yourself (below).
**
** Two forms:
**   - HEGEL_REPEAT (tc) { ... } — a loop statement.  hegel_assume (or an
**     engine-side rejection) in the body discards the WHOLE case.  Don't
**     leave the body with break / return / goto: the loop's handle stays
**     open until the case ends, and a later failure would be blamed on
**     the iteration you left (continue is fine: it ends the iteration).
**   - hegel_repeat_run (tc, body, ctx) — the body as a function, called
**     once per iteration.  A hegel_assume in the body ends only THAT
**     iteration and the loop goes on, the semantics of hegel-rust's
**     tc.repeat.  The body may return early (that ends the iteration).
**     hegel_alloc blocks made in a rejected iteration last until the case
**     ends.
**
** The raw protocol, for loops the forms above don't fit:
**
**   hegel_repeat r = hegel_repeat_new (tc);
**   while (hegel_repeat_more (tc, r)) { ...one iteration... }
**   hegel_repeat_free (tc, r);
**
** hegel_repeat_more decides whether another iteration runs; after false
** the body must not run again.  To stop earlier on your own terms (an
** iteration cap), just leave the loop and hegel_repeat_free the handle —
** freeing also tells the runtime no iteration is open any more.  hegel_repeat_failed tells the engine the
** iteration just run failed and ends the loop; the runtime calls it
** itself when a case fails mid-iteration, so call it only if an iteration
** fails in a way the runtime doesn't see — and fail the case right after.
** Handles are freed automatically at the end of the test case if the
** body escaped before freeing them.  Loops nest (a failure is then
** reported to every open loop, innermost first). */

typedef struct { int64_t id; } hegel_repeat;

hegel_repeat hegel_repeat_new    (hegel_testcase * tc);
bool         hegel_repeat_more   (hegel_testcase * tc, hegel_repeat r);
void         hegel_repeat_failed (hegel_testcase * tc, hegel_repeat r);
void         hegel_repeat_free   (hegel_testcase * tc, hegel_repeat r);

typedef void (*hegel_repeat_fn) (hegel_testcase * tc, void * ctx);

void hegel_repeat_run (hegel_testcase * tc, hegel_repeat_fn body, void * ctx);

/* HEGEL_REPEAT's loop state: the handle and the iteration number. */
typedef struct { hegel_repeat r; uint64_t n; } hegel__repeat_loop;

hegel__repeat_loop hegel__repeat_begin (hegel_testcase * tc);
bool               hegel__repeat_step  (hegel_testcase * tc, hegel__repeat_loop * l);

#define HEGEL_REPEAT(tc) \
  for (hegel__repeat_loop hegel__repeat_ = hegel__repeat_begin (tc); \
       hegel__repeat_step ((tc), &hegel__repeat_); )

/* ---- Recursion ----
**
** One recursive value (a tree, an expression) per hegel_recursion_new;
** the engine owns branch probabilities, depth and leaf budgets, so
** recursive values shrink and distribute like every other Hegel
** frontend's.  Protocol, starting with the root at depth 0:
**   - hegel_recursion_branch(depth): true -> build a branch, drawing its
**     children at depth+1 with this same protocol; false -> a leaf:
**   - hegel_recursion_leaf: 0 -> draw the leaf; 1 -> the attempt
**     outgrew its budget: unwind without drawing anything more, call
**     hegel_recursion_retry (which discards the case once attempts are
**     exhausted), and start again from the root.
**   - hegel_recursion_finish once the root is complete: 0 -> keep the
**     value; 1 -> the engine discarded it: start again from the root
**     (WITHOUT calling retry).
** hegel_draw_recursive (below) runs this loop for you; use the raw calls
** only when you need control it doesn't give. */

typedef struct { int64_t id; } hegel_recursion;

hegel_recursion hegel_recursion_new    (hegel_testcase * tc, uint64_t max_depth,
                                        uint64_t max_leaves);
bool            hegel_recursion_branch (hegel_testcase * tc, hegel_recursion r, uint64_t depth);
int             hegel_recursion_leaf   (hegel_testcase * tc, hegel_recursion r);
void            hegel_recursion_retry  (hegel_testcase * tc, hegel_recursion r);
int             hegel_recursion_finish (hegel_testcase * tc, hegel_recursion r);
void            hegel_recursion_free   (hegel_testcase * tc, hegel_recursion r);

/* ---- Per-case memory: hegel_alloc ----
**
** Memory owned by the test case: freed when the case ends, however it
** ends — return, HEGEL_ASSERT / hegel_fail, hegel_assume, an engine
** overrun, a health failure — so a generator needs no cleanup chain:
**
**   Graph * g   = hegel_alloc (tc, sizeof *g);
**   g->nvert    = hegel_draw_int (tc, 1, 50);
**   g->edges    = hegel_alloc (tc, (size_t) g->nvert * sizeof *g->edges);
**   ...                                   // no free: the case owns them
**
** hegel_alloc returns zeroed memory (calloc-like: no garbage that could
** change from case to case and make a failure flaky), aligned for any
** type.  hegel_realloc grows or shrinks a block (NULL = hegel_alloc;
** bytes past the old size are zeroed); hegel_free releases one early
** (NULL is a no-op).  Out of memory, or a pointer hegel_alloc did not
** return, is a health failure.
**
** Where the memory lives: in the process running the test body — the
** forked child in fork mode (it never travels to the parent), the
** runner in nofork mode, where a jump out of the case would otherwise
** leak it.  In a stateful test the blocks a rule makes last until the
** end of the case (a rule that assumes keeps them: it may have hung them
** on the state); teardown runs before they are freed.  A HEGEL_ISOLATED
** block may read earlier blocks and allocate its own; under the nofork
** runner it is a forked child, which sees the earlier blocks
** copy-on-write and whose own blocks vanish with it, while under the
** fork runners it runs inline and its blocks are the case's.  So don't
** hegel_free an earlier block inside one: it would be gone in one mode
** and not the other.  A recursive generator's abandoned attempts are
** freed as they are abandoned (see hegel_draw_recursive, below).
**
** Don't hand a block to code that will free() it, and don't use one
** after the test function returns. */

void * hegel_alloc   (hegel_testcase * tc, size_t size);
void * hegel_realloc (hegel_testcase * tc, void * p, size_t size);
void   hegel_free    (hegel_testcase * tc, void * p);

/* ---- Recursive values: hegel_draw_recursive ----
**
** The protocol above, run for you.  Write one node function that builds
** ONE node; where the node has a child, it calls hegel_recursive_child,
** which runs the protocol for that sub-value (calling the node function
** again) and returns what it built:
**
**   typedef struct Expr { int op; int val; struct Expr * a, * b; } Expr;
**
**   static void * gen_expr (hegel_testcase * tc, bool leaf, void * ctx)
**   {
**     Expr * e = hegel_alloc (tc, sizeof *e);       // case-owned, zeroed
**     if (leaf) {                                   // no children here
**       e->val = hegel_draw_int (tc, 0, 9);
**       return e;
**     }
**     e->op = hegel_draw_int (tc, 1, 2);            // '+' or '*'
**     e->a = hegel_recursive_child (tc);
**     e->b = hegel_recursive_child (tc);
**     return e;
**   }
**
**   Expr * root = hegel_draw_recursive (tc, HEGEL_RECURSIVE_MAX_DEPTH,
**                                       HEGEL_RECURSIVE_MAX_LEAVES, gen_expr, NULL);
**
** The engine decides, for the root and for every child, whether it is a
** branch (leaf = false: the node may call hegel_recursive_child, any
** number of times — a fixed arity, a drawn one, per optional slot) or a
** leaf (leaf = true: build it without children; returning NULL is fine
** when "leaf" means "absent").  It owns the branch probabilities, the
** depth cap and the leaf budget, as in every Hegel frontend.  When an
** attempt outgrows the leaf budget, hegel_recursive_child does not
** return: it jumps back into hegel_draw_recursive, which frees every
** hegel_alloc block made since the attempt began, has the engine close
** the spans left open, and builds the value again from the root (the
** engine discards the case once attempts run out).  Each sub-value is
** wrapped in its own span, so the shrinker can drop or swap subtrees.
**
** Rules (the price of the unwind):
**   - allocate nodes with hegel_alloc, never malloc: an unwound attempt
**     frees its hegel_alloc blocks; anything else leaks.  The value is
**     the test case's — don't free it (hegel_free is allowed);
**   - across a hegel_recursive_child call, hold nothing the unwind would
**     leak or leave half-done (a malloc'd buffer, a lock, a file, a
**     global you restore afterwards);
**   - call hegel_recursive_child only from inside a node function, and
**     not when leaf is true (both are health failures);
**   - a draw in a node function that discards the case (hegel_assume)
**     discards the whole case, not just the node.
** A node function may run a hegel_draw_recursive of its own (a tree of
** trees); hegel_recursive_child always means the innermost one.
** Defaults: 100 leaves is hegel-rust's recursive-generator budget, 50
** levels the retired schema layer's HEGEL_SELF cap; with them a binary
** tree averages ~80 nodes (tests/selftest/test_recursive_tree.c). */

#define HEGEL_RECURSIVE_MAX_DEPTH   50
#define HEGEL_RECURSIVE_MAX_LEAVES 100

typedef void * (*hegel_recursive_fn) (hegel_testcase * tc, bool leaf, void * ctx);

void * hegel_draw_recursive  (hegel_testcase * tc, uint64_t max_depth, uint64_t max_leaves,
                              hegel_recursive_fn node, void * ctx);
void * hegel_recursive_child (hegel_testcase * tc);

/* ---- Variable pools ----
**
** A pool tracks ids of values the test generated earlier (typically in
** stateful tests: "act on some existing handle").  hegel_pool_add
** returns a fresh id to associate with the value just made;
** hegel_pool_draw lets the engine pick (and shrink) which earlier id to
** reuse — consume=true removes it.  Drawing from an empty pool discards
** the case.  Ids are stable while shrinking. */

typedef struct { int64_t id; } hegel_pool;

hegel_pool hegel_pool_new     (hegel_testcase * tc);
int64_t    hegel_pool_add     (hegel_testcase * tc, hegel_pool p);
int64_t    hegel_pool_draw    (hegel_testcase * tc, hegel_pool p, bool consume);
void       hegel_pool_restore (hegel_testcase * tc, hegel_pool p, int64_t var);
void       hegel_pool_free    (hegel_testcase * tc, hegel_pool p);

/* ---- Grammars: strings from a Lark grammar ----
**
** Draw a string the grammar accepts.  The grammar is in the syntax of
** the Lark parsing library (https://lark-parser.readthedocs.io/en/stable/
** grammar.html): rules, terminals (strings, regexes, priorities),
** %import (Lark's bundled common / python / unicode / lark grammars
** included), %ignore, %declare, %override, %extend, templates.
**
**   static const char * EXPR =
**     "?start: sum\n"
**     "?sum: product | sum \"+\" product\n"
**     "?product: atom | product \"*\" atom\n"
**     "?atom: NUMBER | \"(\" sum \")\"\n"
**     "%import common.NUMBER\n";
**
**   char * s = hegel_draw_grammar (tc, EXPR, NULL);    // NULL = rule "start"
**
** The string is one choice of the test case and shrinks through its
** derivation (to short strings of the grammar).  It is a NUL-terminated
** C string with no NUL inside (terminals never draw one), allocated
** with hegel_alloc: the test case owns it and frees it when the case
** ends (don't free() it; hegel_free is allowed).  It is never truncated,
** which a caller buffer could not promise: a cut-off string would not be
** in the language.  Up to 8192 characters by default (UTF-8, so maybe
** more bytes); set max_size below to keep them short.
**
** The grammar is checked and compiled on its first draw in a run, and
** reused for every later case (in fork mode, by the parent, which owns
** the engine).  A grammar the engine rejects (bad syntax, an undefined
** rule, a rule with no finite string, a cap below the smallest string)
** is a health failure carrying the engine's message.  A draw the engine
** can't complete within its work limit discards the test case.
**
** hegel_draw_grammar_with takes options (zero fields = defaults):
**   start       the rule to generate (NULL = "start");
**   max_size    most characters per string, explicit values included
**               (0 = 8192; at most 1048576);
**   max_depth   how deeply rules may nest (0 = 200; at most 500);
**   import_dir  the directory %import reads from: `%import a.b.X` reads
**               <import_dir>/a/b.lark, Lark's bundled grammars stand in
**               for missing files (NULL = bundled grammars only).  Read
**               by the process that owns the engine — the fork parent,
**               same cwd — once per run;
**   explicit_names / n_explicit, fill / fill_ctx: terminals whose values
**               the TEST draws.  The engine draws the string; for each
**               occurrence of an explicit terminal (in order) it calls
**               fill (tc, i, fill_ctx), i indexing explicit_names, which
**               draws the value with ordinary hegel draws and returns it;
**               hegel-c copies the value right away and splices it in.
**               Every terminal the grammar %declares must be named; a
**               defined terminal may be named to override its pattern.
**               The value must lex as that terminal where it lands (the
**               engine doesn't check it), must be valid UTF-8, and its
**               pointer must survive the callback's return (a static or
**               fill_ctx buffer, or a hegel_alloc block).  If the values
**               push the string over max_size, the engine draws a new
**               string and asks again from its first terminal (so fill
**               may run more times than the result has terminals); after
**               a few such attempts it discards the case.  Each value
**               gets its own span.  Explicit names with no fill, or a fill
**               returning NULL, is a health failure.
**
**   static const char * pick_name (hegel_testcase * tc, size_t i, void * ctx)
**   {
**     static const char * names[] = { "x", "y", "zz" };
**     (void) i; (void) ctx;
**     return names[hegel_draw_int (tc, 0, 2)];
**   }
**   static const char * const vars[] = { "VAR" };
**   hegel_grammar_options o = { .explicit_names = vars, .n_explicit = 1,
**                               .fill = pick_name };
**   char * s = hegel_draw_grammar_with (tc, "start: VAR (\"+\" VAR)*\n"
**                                           "%declare VAR\n", &o);
**
** No grammar draws inside HEGEL_ISOLATED (they are engine calls). */

typedef const char * (*hegel_grammar_fill_fn) (hegel_testcase * tc, size_t terminal,
                                               void * ctx);

typedef struct {
  const char *          start;
  uint64_t              max_size;
  uint32_t              max_depth;
  const char *          import_dir;
  const char * const *  explicit_names;
  size_t                n_explicit;
  hegel_grammar_fill_fn fill;
  void *                fill_ctx;
} hegel_grammar_options;

char * hegel_draw_grammar      (hegel_testcase * tc, const char * grammar, const char * start);
char * hegel_draw_grammar_with (hegel_testcase * tc, const char * grammar,
                                const hegel_grammar_options * opts);

/* ---- Crash isolation for a block: HEGEL_ISOLATED ----
**
** Generate first, then run the code under test in a block that may
** crash without taking the run down:
**
**   Graph * g = gen_graph (tc);              // draws: talk to the engine
**   HEGEL_ISOLATED (tc) {                    // no draws in here
**     int r = graph_build (g);
**     HEGEL_ASSERT (r == 0, "build failed: %d", r);
**   }
**
** Under hegel_run_test_nofork the block runs in a forked child that sees
** every value drawn before it (copy-on-write — nothing is serialized);
** a crash there is a failure whose origin names the block, and it
** shrinks like any other; so is a block still running at the run's
** timeout (hegel_run_options.timeout_ms, 10 s by default), whose child
** is killed.  HEGEL_ASSERT / hegel_assume / hegel_note
** inside the block work as usual.  Under the fork runners the whole case
** is already isolated, so the block runs inline.
**
** The block is one bug: every failure inside it — crash, abort, timeout,
** HEGEL_ASSERT, hegel_fail — reports origin "HEGEL_ISOLATED at file:line"
** (the message still says which).  So code whose one bug shows up as a
** crash on some runs and a bad result on others (memory garbage decides)
** shrinks as one failure: put the call AND its check in the block.  Two
** asserts that witness different bugs belong in different blocks, or
** after the block.  HEGEL_C_MERGE_ORIGINS=1 in the environment does the
** same for a whole run, with no code change (and merges distinct bugs).
**
** Rules: no hegel_draw_* / span / collection calls inside the block (a
** health failure says so), no nesting, and don't leave the block with
** break / return / goto. */

#define HEGEL_ISOLATED(tc) \
  for (int hegel__iso_ = hegel__isolate_enter ((tc), __FILE__ ":" HEGEL__STR (__LINE__)); \
       hegel__iso_; hegel__iso_ = hegel__isolate_leave (tc))

int hegel__isolate_enter (hegel_testcase * tc, const char * site);
int hegel__isolate_leave (hegel_testcase * tc);

/* ---- Assertions and assumptions ---- */

/* If condition is 0, discard this test case (not a failure) */
void hegel_assume (hegel_testcase * tc, int condition);

/* Fail the test with a message — triggers hegel shrinking */
void hegel_fail (const char * msg);

/* Fail with an explicit ORIGIN — the stable identifier the shrinker
** uses to tell distinct bugs apart.  Two failures with the same origin
** are shrunk together; different origins are treated as different
** bugs.  Derive origin from the LOCATION of the failing check (the
** HEGEL_ASSERT macro passes file:line automatically), never from a
** message that embeds drawn values — that would make every draw look
** like a fresh bug and the shrinker would never converge. */
void hegel_fail_with_origin (const char * origin, const char * msg);

/* Record a numeric observation for targeted PBT: the engine biases
** later test cases toward inputs that scored HIGHER under the same
** label.  No-op unless the targeting phase is enabled (it is by
** default).  Label must be non-NULL, stable, and UTF-8.  The target
** phase starts late in a run: with the default 100 test cases it rarely
** gets going — ask for ~1000 (see tests/selftest/test_target.c). */
void hegel_target (hegel_testcase * tc, double value, const char * label);

/* ---- Events: statistics observations ----
**
** Record what a test case exercised, for the engine's end-of-run
** statistics report (like Hypothesis's event()):
**
**   if (n == 0) hegel_event (tc, "empty input");
**   hegel_event_value (tc, "input length", (double) n);
**
** hegel_event: the report shows, per label, the percentage of test cases
** in which the label was recorded at least once (repeats within one case
** count once).  hegel_event_value: the report shows, per label, count,
** min, median, mean, p90 and max of every value recorded (any number per
** case).  Only generation-phase cases that completed (passed or failed)
** are counted: discarded cases (hegel_assume) and shrink / replay cases
** are not.  Events never steer generation or shrinking — unlike
** hegel_target — and cost almost nothing.
**
** The engine prints the report on stderr at the end of each run (fork,
** nofork, suites, stateful), only with its show_statistics setting on:
** HEGEL_STATISTICS=1 in the environment.  Off, events report nothing.
** For example:
**
**   Statistics (over 100 test cases):
**     * empty input: 12.0% of test cases
**     * input length: count 100, min 0, median 4, mean 4.31, p90 8, max 10
**     - during generate phase (0.0425 seconds):
**       - Typical runtimes: < 1ms
**       - 100 passing, 0 failing, and 0 invalid test cases
**
**     - Stopped because settings.test_cases=100
**
** (the lines from "during generate phase" on: libhegel >= 0.53.6)
**
** Label: non-NULL UTF-8.  Value: finite (NaN / infinity is a health
** failure).  Both are engine calls: fine in fork and nofork bodies and in
** stateful rules, a health failure inside a HEGEL_ISOLATED block. */
void hegel_event       (hegel_testcase * tc, const char * label);
void hegel_event_value (hegel_testcase * tc, const char * label, double value);
/* ---- end of events ---- */

/* Assert a condition — if false, fails with message and triggers shrinking */
void hegel_assert (int condition, const char * msg);

/* Emit a HEALTH CHECK failure — a different kind of failure from
** hegel_fail:
**
**   hegel_fail         → the CODE UNDER TEST is broken.  Shrink, show
**                        the user a minimal counterexample.
**   hegel_health_fail  → the TEST SETUP is broken (e.g. a fixture the
**                        test needs could not be built, or a generator
**                        can never produce a valid value).  The user needs to fix the
**                        test, not the code.  Shrinking shouldn't add
**                        signal; the problem is invariant across
**                        inputs.
**
** Emits a message prefixed with "Health check failure: " so downstream
** tooling (CI filters, the selftest Makefile's TESTS_HEALTH category)
** can distinguish health issues from real property failures.
**
** This is a true no-shrink signal: the run aborts immediately after
** the message — no shrinking cycles are spent on a failure that is
** invariant across inputs.  (Historical note: the old Rust-bridge
** implementation could only route this through the normal fail+shrink
** path; the pure-C core aborts the run directly.) */
void hegel_health_fail (const char * msg);

/*
** Convenience macro: HEGEL_ASSERT(cond, fmt, ...) formats a message and
** fails the test. Use this instead of assert() in hegel test functions.
** The failure's shrinker origin is the assert's file:line, so distinct
** asserts are tracked as distinct bugs even when the formatted message
** varies with the drawn values.
*/
#define HEGEL_ASSERT(cond, ...) \
  do { \
    if (!(cond)) { \
      char _hegel_buf[512]; \
      snprintf (_hegel_buf, sizeof (_hegel_buf), __VA_ARGS__); \
      hegel_fail_with_origin ("HEGEL_ASSERT at " __FILE__ ":" HEGEL__STR(__LINE__), \
                              _hegel_buf); \
    } \
  } while (0)

/*
** Comparison asserts: HEGEL_ASSERT_EQ / _NE / _LT / _LE / _GT / _GE (a, b)
** compare two values and, on failure, print both — no format string to
** write:
**
**     HEGEL_ASSERT_EQ (stack_len (&s), n);
**       -> stack_len (&s) == n failed: 3 vs 4
**
** An optional printf-style message adds context; its arguments are
** evaluated only when the assert fails:
**
**     HEGEL_ASSERT_LE (used, cap, "after %d pushes", i);
**       -> used <= cap failed: 9 vs 8 (after 9 pushes)
**
** Operands are integers (any width, either signedness, bool, char),
** floating-point values or pointers; each is evaluated exactly once.
** Integers are compared by value, not by C's conversions: a negative int
** is less than any unsigned value, so HEGEL_ASSERT_EQ (-1, UINT_MAX)
** fails, and comparing a size_t with a literal draws no -Wsign-compare
** warning.  An integer against a floating-point value compares as
** doubles; NaN behaves as in C (equal to nothing).  A long double is
** compared and printed as a double.
**
** HEGEL_ASSERT_STR_EQ (a, b) compares two C strings (NULL equals only
** NULL) and prints both, with the offset of the first difference.
** HEGEL_ASSERT_BYTES_EQ (a, b, n) compares n bytes and prints the first
** differing offset and the two bytes there.
**
** As with HEGEL_ASSERT, the failure's origin is the assert's file:line.
** C only (they rest on _Generic); needs GCC >= 8 or Clang >= 6 for the
** optional message (__VA_OPT__).
*/
#ifndef __cplusplus

enum { HEGEL__VAL_INT, HEGEL__VAL_UINT, HEGEL__VAL_CHAR, HEGEL__VAL_DOUBLE, HEGEL__VAL_PTR };
enum { HEGEL__CMP_EQ, HEGEL__CMP_NE, HEGEL__CMP_LT, HEGEL__CMP_LE, HEGEL__CMP_GT, HEGEL__CMP_GE };

typedef struct {
  int kind;                                   /* HEGEL__VAL_* */
  union { int64_t i; uint64_t u; double d; const void * p; } v;
} hegel__val;

static inline hegel__val hegel__val_int (long long x)
{ hegel__val r = { .kind = HEGEL__VAL_INT, .v.i = x }; return r; }
static inline hegel__val hegel__val_uint (unsigned long long x)
{ hegel__val r = { .kind = HEGEL__VAL_UINT, .v.u = x }; return r; }
static inline hegel__val hegel__val_char (char x)
{ hegel__val r = { .kind = HEGEL__VAL_CHAR, .v.i = x }; return r; }
static inline hegel__val hegel__val_double (long double x)
{ hegel__val r = { .kind = HEGEL__VAL_DOUBLE, .v.d = (double) x }; return r; }
static inline hegel__val hegel__val_ptr (const void * x)
{ hegel__val r = { .kind = HEGEL__VAL_PTR, .v.p = x }; return r; }

#define HEGEL__VAL(x) \
  _Generic ((x), \
    bool: hegel__val_uint, char: hegel__val_char, \
    signed char: hegel__val_int, short: hegel__val_int, int: hegel__val_int, \
    long: hegel__val_int, long long: hegel__val_int, \
    unsigned char: hegel__val_uint, unsigned short: hegel__val_uint, \
    unsigned int: hegel__val_uint, unsigned long: hegel__val_uint, \
    unsigned long long: hegel__val_uint, \
    float: hegel__val_double, double: hegel__val_double, long double: hegel__val_double, \
    default: hegel__val_ptr) (x)

int  hegel__cmp_holds (int op, hegel__val a, hegel__val b);
void hegel__cmp_fail (const char * origin, const char * expr_a, const char * op,
                      const char * expr_b, hegel__val a, hegel__val b, const char * ctx);
int  hegel__str_differ (const char * a, const char * b);
void hegel__str_fail (const char * origin, const char * expr_a, const char * expr_b,
                      const char * a, const char * b, const char * ctx);
void hegel__bytes_fail (const char * origin, const char * expr_a, const char * expr_b,
                        const void * a, const void * b, size_t n, const char * ctx);

#define HEGEL__ASSERT_CMP(name, op, opstr, sa, sb, a, b, ...) \
  do { \
    hegel__val hegel__a = HEGEL__VAL (a); \
    hegel__val hegel__b = HEGEL__VAL (b); \
    if (!hegel__cmp_holds ((op), hegel__a, hegel__b)) { \
      char hegel__ctx[256] = ""; \
      __VA_OPT__ (snprintf (hegel__ctx, sizeof (hegel__ctx), __VA_ARGS__);) \
      hegel__cmp_fail (name " at " __FILE__ ":" HEGEL__STR (__LINE__), \
                       (sa), (opstr), (sb), hegel__a, hegel__b, hegel__ctx); \
    } \
  } while (0)

#define HEGEL_ASSERT_EQ(a, b, ...) \
  HEGEL__ASSERT_CMP ("HEGEL_ASSERT_EQ", HEGEL__CMP_EQ, "==", #a, #b, a, b __VA_OPT__ (,) __VA_ARGS__)
#define HEGEL_ASSERT_NE(a, b, ...) \
  HEGEL__ASSERT_CMP ("HEGEL_ASSERT_NE", HEGEL__CMP_NE, "!=", #a, #b, a, b __VA_OPT__ (,) __VA_ARGS__)
#define HEGEL_ASSERT_LT(a, b, ...) \
  HEGEL__ASSERT_CMP ("HEGEL_ASSERT_LT", HEGEL__CMP_LT, "<", #a, #b, a, b __VA_OPT__ (,) __VA_ARGS__)
#define HEGEL_ASSERT_LE(a, b, ...) \
  HEGEL__ASSERT_CMP ("HEGEL_ASSERT_LE", HEGEL__CMP_LE, "<=", #a, #b, a, b __VA_OPT__ (,) __VA_ARGS__)
#define HEGEL_ASSERT_GT(a, b, ...) \
  HEGEL__ASSERT_CMP ("HEGEL_ASSERT_GT", HEGEL__CMP_GT, ">", #a, #b, a, b __VA_OPT__ (,) __VA_ARGS__)
#define HEGEL_ASSERT_GE(a, b, ...) \
  HEGEL__ASSERT_CMP ("HEGEL_ASSERT_GE", HEGEL__CMP_GE, ">=", #a, #b, a, b __VA_OPT__ (,) __VA_ARGS__)

#define HEGEL_ASSERT_STR_EQ(a, b, ...) \
  do { \
    const char * hegel__a = (a); \
    const char * hegel__b = (b); \
    if (hegel__str_differ (hegel__a, hegel__b)) { \
      char hegel__ctx[256] = ""; \
      __VA_OPT__ (snprintf (hegel__ctx, sizeof (hegel__ctx), __VA_ARGS__);) \
      hegel__str_fail ("HEGEL_ASSERT_STR_EQ at " __FILE__ ":" HEGEL__STR (__LINE__), \
                       #a, #b, hegel__a, hegel__b, hegel__ctx); \
    } \
  } while (0)

#define HEGEL_ASSERT_BYTES_EQ(a, b, n, ...) \
  do { \
    const void * hegel__a = (a); \
    const void * hegel__b = (b); \
    size_t       hegel__n = (n); \
    if (hegel__n > 0 && memcmp (hegel__a, hegel__b, hegel__n) != 0) { \
      char hegel__ctx[256] = ""; \
      __VA_OPT__ (snprintf (hegel__ctx, sizeof (hegel__ctx), __VA_ARGS__);) \
      hegel__bytes_fail ("HEGEL_ASSERT_BYTES_EQ at " __FILE__ ":" HEGEL__STR (__LINE__), \
                         #a, #b, hegel__a, hegel__b, hegel__n, hegel__ctx); \
    } \
  } while (0)

#endif /* !__cplusplus */

#ifdef __cplusplus
}
#endif

#endif /* HEGEL_C_H */
