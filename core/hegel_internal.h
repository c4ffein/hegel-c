/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/*
** Internal shared definitions for the pure-C hegel-c core.
**
** === Architecture ===
**
** The HOST side owns the engine: libhegel (dlopen'd, see
** hegel_engine.h) runs the generate/shrink loop in-process.  Every
** engine operation a test body performs is a framed REQUEST executed
** by one server function, hegel__serve_op (hegel_server.c), against
** the host's per-case state.  The test body reaches that server through
** a TRANSPORT selected by tc->mode:
**
**   INPROC — nofork mode: the request is served by a direct function
**            call; failures escape via longjmp back to the run loop.
**   CHILD  — fork mode (the default): the body runs in a forked child
**            and requests travel over a pipe pair; the parent serves
**            them.  A crash in the child is caught by waitpid and
**            reported as an interesting (failing) test case.
**   ISO    — the forked child of a HEGEL_ISOLATED block (nofork mode):
**            may only send notes and a terminal verdict; drawing there
**            is an authoring error.
**
** Because both real transports go through the same message set, the
** protocol is the binding's one engine surface: fixed little-header
** framing, no shared memory, no fd passing.  The same messages can
** later run over a serial link / TCP socket to a remote target
** (embedded board) — the server doesn't care what is on the other end.
*/

#ifndef HEGEL_INTERNAL_H
#define HEGEL_INTERNAL_H

#include "hegel_engine.h"
#include "../hegel_c.h"

#include <setjmp.h>
#include <stdint.h>
#include <time.h>

/* ---- Escape codes (longjmp values / terminal outcomes) ---- */

#define HEGEL_ESC_FAIL    1   /* property failed (hegel_fail / HEGEL_ASSERT) */
#define HEGEL_ESC_ASSUME  2   /* assume(false) — discard the case            */
#define HEGEL_ESC_STOP    3   /* engine choice budget exhausted — overrun    */
#define HEGEL_ESC_HEALTH  4   /* hegel_health_fail — abort the whole run     */

/* ---- Wire protocol ----
**
** Request frame:  { uint8 op; uint8 pad[3]; uint32 len; uint8 payload[len] }
** Response frame: { uint8 status; uint8 pad[3]; uint32 len; uint8 payload[len] }
**
** Payload fields are native-endian, packed back to back in the order
** listed (parent and child are the same machine; a remote transport
** would pin endianness at the framing layer).  "id" is a server-side
** handle id (collection / recursion / pool / state machine).  "str" is
** raw bytes running to the end of the payload. */

/* Draws */
#define HEGEL_OP_DRAW_INT      1   /* i64 min, i64 max                 -> i64     */
#define HEGEL_OP_DRAW_U64      2   /* u64 min, u64 max                 -> u64     */
#define HEGEL_OP_DRAW_FLOAT    3   /* f64 min, f64 max, u32 width      -> f64     */
#define HEGEL_OP_DRAW_BOOL     4   /* f64 p                            -> u8      */
#define HEGEL_OP_DRAW_TEXT     5   /* u64 min, u64 max                 -> str     */
#define HEGEL_OP_DRAW_BYTES    6   /* u64 min, u64 max                 -> str     */
#define HEGEL_OP_DRAW_REGEX    7   /* str pattern (full match)         -> str     */
/* Structure */
#define HEGEL_OP_SPAN_START   10   /* u64 label                                   */
#define HEGEL_OP_SPAN_STOP    11   /* u8 discard                                  */
#define HEGEL_OP_COLL_NEW     12   /* u64 min, u64 max                 -> i64 id  */
#define HEGEL_OP_COLL_MORE    13   /* i64 id                           -> u8      */
#define HEGEL_OP_COLL_REJECT  14   /* i64 id                                      */
#define HEGEL_OP_COLL_FREE    15   /* i64 id                                      */
#define HEGEL_OP_REC_NEW      16   /* u64 max_depth, u64 max_leaves    -> i64 id  */
#define HEGEL_OP_REC_BRANCH   17   /* i64 id, u64 depth                -> u8      */
#define HEGEL_OP_REC_LEAF     18   /* i64 id                     (OK | RETRY)     */
#define HEGEL_OP_REC_RETRY    19   /* i64 id                     (OK | ASSUME)    */
#define HEGEL_OP_REC_FINISH   20   /* i64 id                     (OK | RETRY)     */
#define HEGEL_OP_REC_FREE     21   /* i64 id                                      */
/* Stateful */
#define HEGEL_OP_POOL_NEW     30   /*                                  -> i64 id  */
#define HEGEL_OP_POOL_ADD     31   /* i64 id                           -> i64 var */
#define HEGEL_OP_POOL_DRAW    32   /* i64 id, u8 consume               -> i64 var */
#define HEGEL_OP_POOL_RESTORE 33   /* i64 id, i64 var                             */
#define HEGEL_OP_POOL_FREE    34   /* i64 id                                      */
#define HEGEL_OP_SM_NEW       35   /* u32 nrules, u32 ninvs, i64 steps,
                                   ** nrules x f64 weight, then nrules+ninvs x
                                   ** (u32 len, bytes) names           -> i64 id  */
#define HEGEL_OP_SM_GROUP     36   /* i64 id                           -> i64     */
#define HEGEL_OP_SM_RULE      37   /* i64 id                           -> i64     */
#define HEGEL_OP_SM_REJECTED  38   /* i64 id                                      */
#define HEGEL_OP_SM_CHECK_INV 39   /* i64 id, i64 inv                  -> u8      */
#define HEGEL_OP_SM_FREE      40   /* i64 id                                      */
/* Reporting */
#define HEGEL_OP_TARGET       50   /* f64 value, str label                        */
#define HEGEL_OP_NOTE         51   /* str line — NO response (fire-and-forget).
                                   ** Captured lines (notes, draw traces) live in
                                   ** the SERVER, so they survive a child crash: a
                                   ** pipe frame is durable once write() returns,
                                   ** child stdio buffers are not. */
#define HEGEL_OP_ISO_SITE     52   /* str site ("" = left the block) — NO response.
                                   ** Lets the server attribute a crash to the
                                   ** HEGEL_ISOLATED block it happened in. */
/* Terminal messages — no response; the sender exits after sending. */
#define HEGEL_OP_DONE         60   /* body completed: VALID                       */
#define HEGEL_OP_STOPPED      61   /* body aborted after STOP: OVERRUN            */
#define HEGEL_OP_ASSUME       62   /* assume(false): INVALID                      */
#define HEGEL_OP_FAIL         63   /* u32 olen, origin, msg: INTERESTING          */
#define HEGEL_OP_MAIN_RESULT  53   /* u32 k -> the bytes the runner's k-th main()-
                                   ** level engine query returned (settings
                                   ** resolved, a version set).  Sent by a fork-
                                   ** clean child while it replays main(), before
                                   ** it becomes the test case; served by the
                                   ** runner itself, not by hegel__serve_op.     */
#define HEGEL_OP_HEALTH       64   /* str msg: abort run, health failure          */
/* Events — statistics observations (hegel_event / hegel_event_value).  They
** have a response, like TARGET: a bad label or value is a health failure. */
#define HEGEL_OP_EVENT        70   /* str label                                   */
#define HEGEL_OP_EVENT_VALUE  71   /* f64 value, str label                        */
/* Value draws (libhegel value generators).  "date" is { i32 year, u8 month,
** u8 day } (6 bytes), "time" is { u8 hour, u8 minute, u8 second,
** u32 nanosecond } (7 bytes), "datetime" is date then time. */
#define HEGEL_OP_DRAW_DATE     72  /* date min, date max               -> date    */
#define HEGEL_OP_DRAW_TIME     73  /* time min, time max               -> time    */
#define HEGEL_OP_DRAW_DATETIME 74  /* datetime min, datetime max       -> datetime */
#define HEGEL_OP_DRAW_UUID     75  /* u32 version (0 = any, else 1..15) -> 16 bytes */
#define HEGEL_OP_DRAW_IPV4     76  /*                                  -> 4 bytes  */
#define HEGEL_OP_DRAW_IPV6     77  /*                                  -> 16 bytes */
#define HEGEL_OP_DRAW_EMAIL    78  /*                                  -> str      */
#define HEGEL_OP_DRAW_URL      79  /*                                  -> str      */
#define HEGEL_OP_DRAW_DOMAIN   80  /* u64 max_length (4..255)          -> str      */
/* Temporal draws with options and the libhegel 0.53 value types.
** "timestamp" is { i64 second, u32 nanosecond } (12 bytes), "offset"
** { i32 seconds, u8 known } (5 bytes), "duration" { i64 seconds,
** i32 nanoseconds } (12 bytes), "span" ten i64 (years, months, weeks,
** days, hours, minutes, seconds, milliseconds, microseconds,
** nanoseconds).  Masks, precision, granularity and sign carry the public
** values of hegel_c.h (HEGEL_WEEKDAY_*, HEGEL_PRECISION_*, ...). */
#define HEGEL_OP_DRAW_DATE_WITH     90  /* date min, date max, u32 weekdays,
                                        ** u32 months (0 = every one)  -> date      */
#define HEGEL_OP_DRAW_TIME_WITH     91  /* time min, time max, u32 precision -> time */
#define HEGEL_OP_DRAW_DATETIME_WITH 92  /* datetime min, datetime max,
                                        ** u32 precision               -> datetime  */
#define HEGEL_OP_DRAW_TIMESTAMP     93  /* timestamp min, timestamp max,
                                        ** u32 precision               -> timestamp */
#define HEGEL_OP_DRAW_OFFSET        94  /* i32 min, i32 max, u32 granularity,
                                        ** u8 allow_unknown            -> offset    */
#define HEGEL_OP_DRAW_DURATION      95  /* duration min, duration max,
                                        ** u32 precision               -> duration  */
#define HEGEL_OP_DRAW_SPAN          96  /* u32 sign, u32 units (bit i = unit i),
                                        ** span min, span max          -> span      */
/* The argument checks of a draw without the draw, and a value's canonical
** text.  Both name one of the seven ops above: VALIDATE takes that op's
** payload, FORMAT that op's response.  Neither touches the test case. */
#define HEGEL_OP_VALIDATE           97  /* u8 op, its payload  -> u8 ok, str message
                                        ** (the rejection, "" when ok)              */
#define HEGEL_OP_FORMAT             98  /* u8 op, its value                -> str   */
/* Antithesis fault pause.  The server counts the pauses of a case (only
** the outermost reaches the engine) and resumes at case end if the body
** did not (a failed assert, a crash). */
#define HEGEL_OP_PAUSE_FAULTS       99  /*                                          */
#define HEGEL_OP_UNPAUSE_FAULTS    100  /*                                          */
/* A float draw with options: allow_infinity is 0 (yes when an end is
** unbounded, as HEGEL_OP_DRAW_FLOAT), 1 (HEGEL_ON) or -1 (HEGEL_OFF). */
#define HEGEL_OP_DRAW_FLOAT_WITH   101  /* f64 min, f64 max, u32 width, u8 allow_nan,
                                        ** i8 allow_infinity, u8 exclude_min,
                                        ** u8 exclude_max                  -> f64   */
/* Time zones.  "source" is an i64 zone-source handle: 0 = the process's
** default source, -1 = the bundled database, n > 0 = the n-th source
** hegel_zone_source_new made (they live in the server's process, see
** "Zone sources" in hegel_server.c).  "lstr" is (u32 len, bytes).
** "tzspec" = source, u8 flags (HEGEL_TZSPEC_*), u32 n, n x lstr name.
** "zspec" = u8 bounds (bit 0: civil, bit 1: instant), datetime min,
** datetime max, timestamp min, timestamp max, u32 precision,
** u32 imaginary, u32 ambiguous (the public HEGEL_PRECISION_* /
** HEGEL_IMAGINARY_* / HEGEL_AMBIGUOUS_* values).  "zoned" = datetime
** civil, offset, u8 fold, u32 kind, i32 offset_before, i32 offset_after,
** timestamp (39 bytes).  HEGEL_OP_VALIDATE takes the payload of
** DRAW_TIMEZONE and DRAW_ZONED too, HEGEL_OP_FORMAT the response of
** DRAW_ZONED. */
#define HEGEL_OP_DRAW_TIMEZONE       120  /* tzspec                       -> str name */
#define HEGEL_OP_DRAW_ZONED          121  /* tzspec, zspec          -> zoned, str zone */
#define HEGEL_OP_DRAW_ZONED_FOR_ZONE 122  /* source, lstr zone, zspec     -> zoned    */
/* Queries: they read zone data (which may call a source's loader) and
** never touch the test case. */
#define HEGEL_OP_TZ_INFO             123  /* source, str name -> u8 known, u8 is_link,
                                          ** u16 rank, u32 tags, str primary name     */
#define HEGEL_OP_TZ_RESOLVE          124  /* source, datetime civil, str name -> u32 kind,
                                          ** i32 offset_before, i32 offset_after,
                                          ** offset, timestamp                        */
#define HEGEL_OP_TZ_OFFSET_AT        125  /* source, timestamp, str name -> offset,
                                          ** u8 is_dst, str abbreviation              */
#define HEGEL_OP_TZDB_VERSION        126  /*                              -> str      */
#define HEGEL_OP_ZSRC_VERSION        127  /* source                       -> str      */
#define HEGEL_OP_ZSRC_NAME_COUNT     128  /* source                       -> u64      */
#define HEGEL_OP_ZSRC_NAME           129  /* source, u64 index            -> str      */

#define HEGEL_TZSPEC_NO_LINKS  (1u << 0)
#define HEGEL_TZSPEC_LEGACY    (1u << 1)
#define HEGEL_TZSPEC_UNKNOWN   (1u << 2)
#define HEGEL_TZSPEC_OPAQUE    (1u << 3)
#define HEGEL_TZSPEC_NAMES     (1u << 4)  /* an explicit list (n may be 0: refused) */
/* Repeat loops */
#define HEGEL_OP_REPEAT_NEW    81  /*                                  -> i64 id  */
#define HEGEL_OP_REPEAT_MORE   82  /* i64 id                           -> u8      */
#define HEGEL_OP_REPEAT_FAILED 83  /* i64 id                                      */
#define HEGEL_OP_REPEAT_FREE   84  /* i64 id                                      */
/* Grammars (Lark).  "spec" = u64 max_size, u32 max_depth, u32 nexplicit,
** then (u32 len, bytes) x (3 + nexplicit): grammar text, start rule
** ("" = start), import dir ("" = none), each explicit terminal name.
** The server compiles a spec once per run (cached by its exact bytes)
** and reads %import files itself, from the import dir. */
#define HEGEL_OP_GRAMMAR_DRAW    85   /* spec (nexplicit = 0)          -> str     */
#define HEGEL_OP_GRAMMAR_NEW     86   /* spec                          -> i64 id  */
#define HEGEL_OP_GRAMMAR_NEXT    87   /* i64 id   -> u8 done; done: str result (id
                                      ** freed), else u64 explicit-terminal index */
#define HEGEL_OP_GRAMMAR_PROVIDE 88   /* i64 id, str value                        */

typedef struct {
  uint8_t  op;
  uint8_t  pad[3];
  uint32_t len;
} hegel_msg_header;

#define HEGEL_RESP_OK     0
#define HEGEL_RESP_STOP   1   /* engine budget exhausted — abort the body     */
#define HEGEL_RESP_ASSUME 2   /* engine rejected the case — discard it         */
#define HEGEL_RESP_RETRY  3   /* recursion: restart the value from the root    */
#define HEGEL_RESP_ERROR  4   /* misuse (bad bounds, bad pattern...): payload =
                              ** message; the body aborts the run as a health
                              ** failure — the test setup is broken. */

/* ---- Growable byte buffer (request/response payloads) ---- */

typedef struct {
  uint8_t * data;
  size_t    len;
  size_t    cap;
  uint8_t   small[256];
} hegel_buf;

void hegel__buf_init  (hegel_buf * b);
void hegel__buf_free  (hegel_buf * b);
void hegel__buf_put   (hegel_buf * b, const void * p, size_t n);
#define HEGEL_BUF_PUT(b, v) hegel__buf_put ((b), &(v), sizeof (v))

/* ---- Server side (hegel_server.c) ---- */

typedef struct hegel_case_srv hegel_case_srv;

/* Outcome of one test case, assembled by the server from terminal
** messages (and by the runner from a crash). */
typedef struct {
  int  status;        /* HG_STATUS_*, or -1 = no terminal message (crash?) */
  int  health;        /* hegel_health_fail fired — abort the whole run     */
  char origin[512];
  char msg[1024];
} hegel_outcome;

/* Per-test-case server state: the engine's test case, the handle table
** for engine objects the body created, and the captured output. */
hegel_case_srv * hegel__srv_case_new  (const hg_engine * e, hg_tc * htc, int capture);
void             hegel__srv_case_free (hegel_case_srv * c);  /* frees leaked handles too */
int              hegel__srv_capture   (const hegel_case_srv * c);
int              hegel__srv_stop_seen (const hegel_case_srv * c);
const char *     hegel__srv_iso_site  (const hegel_case_srv * c);
/* Captured lines, '\n'-separated; ownership moves to the caller. */
/* Replace every byte of `s` that is not part of well-formed UTF-8 by '?'
** (the engine takes strings as UTF-8 and rejects the call otherwise). */
void             hegel__utf8_clean     (char * s);
void             hegel__srv_add_line   (hegel_case_srv * c, const char * line, size_t len);

/* The case ended INTERESTING (an assert, hegel_fail, a crash): tell every
** repeat loop still inside an iteration that the iteration failed
** (hegel_repeat_failed), innermost first, before the case is marked
** complete.  If the engine runs out of choices doing so, `out` becomes
** OVERRUN. */
void             hegel__srv_repeat_case_failed (hegel_case_srv * c, hegel_outcome * out);

/* Serve one request.  Fills `resp_status` / `resp` for ops that answer.
** Returns 0 = answered, 1 = no response (fire-and-forget), 2 = terminal
** message (outcome filled in). */
int hegel__serve_op (hegel_case_srv * c, uint8_t op, const uint8_t * payload, uint32_t len,
                     uint8_t * resp_status, hegel_buf * resp, hegel_outcome * out);

/* Release run-scoped caches (string generators, compiled grammars). */
void hegel__srv_run_end (void);

/* Nonzero while a zone-source callback (a loader, an oracle) is running
** under an engine call (hegel_server.c, "Zone sources").  The body-side
** entry points refuse to run then: a draw would re-enter the engine, and
** an escape would longjmp across its frames. */
extern int hegel__zone_callback;

/* ---- The test case handle (public opaque type hegel_testcase) ---- */

typedef enum {
  HEGEL_TC_INPROC = 0,  /* nofork: requests served by direct call       */
  HEGEL_TC_CHILD  = 1,  /* fork-mode child: requests go over the pipe    */
  HEGEL_TC_ISO    = 2   /* HEGEL_ISOLATED child: notes + verdict only    */
} hegel_tc_mode;

struct HegelTestCase {
  hegel_tc_mode     mode;

  /* inproc */
  hegel_case_srv  * srv;

  /* child / iso */
  int               req_fd;    /* body writes requests here    */
  int               resp_fd;   /* body reads responses here    */

  /* shared */
  int               capture;       /* engine stamped this case for capture */
  long              draw_count;    /* user-visible draws, for "Draw N:" traces */
  int               silent;        /* internal draws (stateful bookkeeping) — no trace */
  int               stop_seen;     /* a draw returned STOP; case must end as OVERRUN  */
  const char      * iso_site;      /* inside a HEGEL_ISOLATED block (file:line) */
  int               teardown;      /* case teardown hook: 0 not run, 1 running, 2 done */

  /* Case-level escape: set by the nofork run loop (fork children
  ** terminate by sending a message and _exit instead).  Non-NULL only
  ** in inproc mode. */
  jmp_buf         * escape;

  /* Rule-level escape: set around stateful rule bodies in BOTH modes
  ** so ASSUME inside a rule returns control to the stateful loop
  ** instead of ending the case.  FAIL never uses this — it always
  ** propagates to the case level. */
  jmp_buf         * rule_escape;

  /* Per-case cleanup hook, run by the case driver on EVERY exit path
  ** (normal return or escape).  Cleared after invocation. */
  void           (* cleanup)(void * arg);
  void            * cleanup_arg;

  /* hegel_alloc'd blocks of this case (hegel_alloc.c), newest first, and
  ** the serial the next block gets.  They live in the BODY's process
  ** (the fork child, or the runner in nofork mode) and never cross the
  ** wire.  Released by the case driver after `cleanup`. */
  struct hegel__alloc_hdr * allocs;
  uint64_t                  alloc_serial;

  /* Innermost hegel_draw_recursive running (hegel_alloc.c); its record
  ** is itself a hegel_alloc block. */
  struct hegel__recursive * recursive;
};

/* ---- Cross-file internals (hegel_runtime.c) ---- */

/* The test case currently being driven — used by hegel_fail (whose
** public signature has no tc parameter).  Single active case per
** process by design. */
extern hegel_testcase * hegel__current_tc;

/* Pending failure message + origin, filled in by the fail path before
** escaping, read by the case driver. */
extern char hegel__fail_msg[1024];
extern char hegel__fail_origin[512];

/* Registered per-case setup hook (hegel_set_case_setup). */
extern void (*hegel__case_setup)(void);

/* Run the case's cleanup hook (tc->cleanup: a state machine's teardown),
** at most once per case, in the process that runs the body, on every
** orderly end of a case: the case drivers after a body that returns,
** hegel__escape before a fork child sends its verdict. */
void hegel__case_cleanup_run (hegel_testcase * tc);

/* Run the registered per-case teardown hook (hegel_set_case_teardown),
** once per case: the case drivers call it in the process that ran the
** body, on every orderly end of a case — after tc->cleanup, before the
** case's hegel_alloc blocks are released and before the verdict leaves
** a fork child.  While it runs, an engine request or an escape other
** than a health failure is misuse (a health failure). */
void hegel__case_teardown_run (hegel_testcase * tc);

/* Set by a generation layer built on the runtime (the schema layer in
** experiments/schema-with-callbacks sets it on its first draw); run
** wherever the runtime recovers from a non-local exit (end of a nofork
** case, a stateful rule that assumed) to free the draws that exit
** abandoned. */
extern void (*hegel__draws_abandoned)(void);

/* Per-case allocations (hegel_alloc.c).  hegel__alloc_release frees
** every block with a serial >= mark (blocks made since tc->alloc_serial
** read `mark`); mark 0 frees them all — the case drivers call that once
** the case is over. */
void hegel__alloc_release (hegel_testcase * tc, uint64_t mark);

/* Terminal-outcome helpers shared by runtime + runner + stateful. */
void hegel__escape (hegel_testcase * tc, int code);          /* longjmp or send+_exit */
void hegel__send_terminal (int fd, int op);
void hegel__emit_line (hegel_testcase * tc, const char * s); /* captured output line */

/* Send a request and read its response (any transport).  Returns the
** response status; RESP_STOP / RESP_ASSUME / RESP_ERROR escape the body
** instead of returning unless `raw` is set.  `resp` may be NULL for
** ops without a payload. */
int hegel__call (hegel_testcase * tc, uint8_t op, const void * payload, uint32_t len,
                 hegel_buf * resp, int raw);
/* Fire-and-forget (NOTE / ISO_SITE). */
void hegel__send (hegel_testcase * tc, uint8_t op, const void * payload, uint32_t len);

/* Robust full-buffer pipe IO (EINTR-safe).  Return 0 on success,
** -1 on EOF/error. */
int hegel__read_full  (int fd, void * buf, size_t n);
int hegel__write_full (int fd, const void * buf, size_t n);

/* ---- Per-case deadline for forked bodies ----
**
** How long a forked body (a fork-mode case, a HEGEL_ISOLATED block's
** child) may run before its parent kills it, in milliseconds; 0 = no
** deadline.  Set by the run driver when a run starts (hegel_run_options
** .timeout_ms / HEGEL_C_TIMEOUT_MS), read by whichever process forks. */
extern int64_t hegel__case_timeout_ms;

/* `d` = now + ms, on the monotonic clock. */
void hegel__deadline_in (struct timespec * d, int64_t ms);

/* hegel__read_full that gives up at `deadline` (NULL = never).  Returns
** 0 on success, -1 on EOF/error, -2 when the deadline passed first. */
int hegel__read_deadline (int fd, void * buf, size_t n, const struct timespec * deadline);

/* Run drivers (hegel_runner.c) with a custom body (stateful). */
int hegel__run_property (void (*test_fn)(hegel_testcase *), uint64_t n_cases, int use_fork);

/* True in a fork-clean child that is replaying main() and has not reached
** its run yet (hegel_runner.c): main-time engine work is the parent's. */
int hegel__clean_child_replaying (void);

#endif /* HEGEL_INTERNAL_H */
