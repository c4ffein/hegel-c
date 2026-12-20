/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/*
** Run drivers: the host-side loop over libhegel's run API, with two
** test-body transports —
**
**   fork mode (default): each test case runs in a freshly forked
**   child; the parent serves its requests over a pipe pair and converts
**   the child's terminal message (or its crash) into a test-case status
**   for the engine.
**
**   nofork mode: the body runs in-process and calls the server
**   directly; failures longjmp back here.  No crash isolation (outside
**   HEGEL_ISOLATED blocks).
**
** Failure output is kept by the engine: only test cases whose output it
** wants (hegel_test_case_wants_output: the ones it stamps for capture,
** and since libhegel 0.53.6 every case it records for observability)
** send their notes and draw traces, each line as an engine note
** (hegel__srv_add_line); the engine keeps the lines and the failure
** message of the last such execution of each origin (the final replay of
** the minimal example) and the report reads them back from the failure
** (hegel_failure_output, hegel_failure_diagnostic).  It keeps nothing in
** a quiet run, so runs are at normal verbosity.
*/

#include "hegel_internal.h"

#include <errno.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <sys/wait.h>
#include <fcntl.h>
#ifdef __linux__
#include <sys/personality.h>
#endif


/* ---- What main() learned from the engine, kept for fork-clean children ----
**
** A fork-clean child executes the test binary again and replays main()
** up to its run, but the engine and everything main() told it (profiles,
** the default profile, a Unicode version) are in the runner.  So a call
** in main() that returns something the engine said records the result
** here, in call order, and the child's k-th such call asks the runner for
** record k over the request pipe it was born with (HEGEL_OP_MAIN_RESULT):
** it gets exactly what the runner's main() got at that call, whatever
** main() did to the engine afterwards. */

static hegel_buf g_main_log;            /* per call: u32 size, then the bytes */
static uint32_t  g_main_calls;          /* such calls made by this process    */

static void main_result_record (const void * data, uint32_t size)
{
  if (!g_main_log.data) hegel__buf_init (&g_main_log);
  hegel__buf_put (&g_main_log, &size, sizeof size);
  hegel__buf_put (&g_main_log, data, size);
  g_main_calls ++;
}

/* The runner's answer to HEGEL_OP_MAIN_RESULT; returns the status. */
static uint8_t main_result_serve (const uint8_t * payload, uint32_t len, hegel_buf * resp)
{
  uint32_t k = 0, size;
  size_t at = 0;
  if (len != sizeof k) return HEGEL_RESP_ERROR;
  memcpy (&k, payload, sizeof k);
  for (uint32_t i = 0; at + sizeof size <= g_main_log.len; i++) {
    memcpy (&size, g_main_log.data + at, sizeof size);
    at += sizeof size;
    if (i == k) {
      hegel__buf_put (resp, g_main_log.data + at, size);
      return HEGEL_RESP_OK;
    }
    at += size;
  }
  return HEGEL_RESP_ERROR;
}

/* ---- Fork-mode parent: serve one child's requests ---- */

/* Returns 1 when the child was still running at `deadline` (NULL = no
** deadline) — the caller kills it — and 0 otherwise. */
static int serve_child (hegel_case_srv * srv, int req_fd, int resp_fd, hegel_outcome * out,
                        const struct timespec * deadline)
{
  hegel_buf payload, resp;
  int timed_out = 0;
  hegel__buf_init (&payload);
  hegel__buf_init (&resp);

  for (;;) {
    hegel_msg_header h;
    int rd = hegel__read_deadline (req_fd, &h, sizeof h, deadline);
    if (rd == -2) timed_out = 1;
    if (rd != 0) break;                       /* EOF: crash */
    payload.len = 0;
    uint8_t chunk[4096];
    uint32_t left = h.len;
    int eof = 0;
    while (left) {
      uint32_t n = left < sizeof chunk ? left : (uint32_t) sizeof chunk;
      rd = hegel__read_deadline (req_fd, chunk, n, deadline);
      if (rd == -2) timed_out = 1;
      if (rd != 0) { eof = 1; break; }
      hegel__buf_put (&payload, chunk, n);
      left -= n;
    }
    if (eof) break;

    resp.len = 0;
    uint8_t st = 0;
    int kind = 0;
    if (h.op == HEGEL_OP_MAIN_RESULT)
      st = main_result_serve (payload.data, h.len, &resp);
    else
      kind = hegel__serve_op (srv, h.op, payload.data, h.len, &st, &resp, out);
    if (kind == 2) break;          /* terminal */
    if (kind == 1) continue;       /* fire-and-forget */
    hegel_msg_header rh = { st, {0,0,0}, (uint32_t) resp.len };
    if (hegel__write_full (resp_fd, &rh, sizeof rh) != 0
        || (resp.len && hegel__write_full (resp_fd, resp.data, resp.len) != 0))
      break;
  }
  hegel__buf_free (&payload);
  hegel__buf_free (&resp);
  return timed_out;
}

/* `timed_out_ms`: nonzero when the runner killed the child at its
** deadline (wstatus is then our own SIGKILL, and says nothing). */
static void crash_outcome (hegel_case_srv * srv, int wstatus, int64_t timed_out_ms,
                           hegel_outcome * out)
{
  const char * site = hegel__srv_iso_site (srv);
  char where[300] = "";
  if (site) snprintf (where, sizeof where, " in HEGEL_ISOLATED at %s", site);
  out->status = HG_STATUS_INTERESTING;
  if (site)   /* the block is the origin, whatever the crash (see hegel_fail_with_origin) */
    snprintf (out->origin, sizeof out->origin, "HEGEL_ISOLATED at %s", site);
  if (timed_out_ms) {
    if (!site)
      snprintf (out->origin, sizeof out->origin, "timeout");
    snprintf (out->msg, sizeof out->msg, "test case timed out after %lld ms (killed)%s",
              (long long) timed_out_ms, where);
  } else if (WIFSIGNALED (wstatus)) {
    int sig = WTERMSIG (wstatus);
    if (!site)
      snprintf (out->origin, sizeof out->origin, "crash: signal %d (%s)", sig, strsignal (sig));
    snprintf (out->msg, sizeof out->msg, "test case crashed with signal %d (%s)%s",
              sig, strsignal (sig), where);
  } else {
    int code = WIFEXITED (wstatus) ? WEXITSTATUS (wstatus) : -1;
    if (!site)
      snprintf (out->origin, sizeof out->origin, "crash: exit %d", code);
    snprintf (out->msg, sizeof out->msg,
              "test case exited without a verdict (exit code %d)%s", code, where);
  }
  char line[1100];
  int n = snprintf (line, sizeof line, "Property test failed: %s", out->msg);
  hegel__srv_add_line (srv, line, (size_t) n);
}

/* Run one test case in a forked child; fill `out`. */
/* ---- Fork modes: fast (fork) and clean (fork + exec) ----
**
** fast:  the child is a fork of the runner, so it inherits the runner's
**        heap — engine allocations included, different on every case.
**        Code that reads or writes past its buffers then sees different
**        neighbours from case to case, and its outcome can change on
**        replay (the engine reports a "nondeterministic failure" caveat
**        and shrinks worse).
** clean: the child execs the test binary again (/proc/self/exe, same
**        argv, ASLR off), so every case starts from the same pristine
**        process.  The re-exec'd binary runs main() from the top with
**        stdout/stderr muted; each hegel run it reaches before the target
**        returns "passed" at once, and the target run becomes the child,
**        talking over the inherited pipe.  main() must therefore reach
**        the same runs in the same order each time (it does, unless it
**        branches on time, input or randomness before the run).  Costs
**        one exec + main() prologue per case.  Linux only.
**
** Choose with hegel_set_fork_mode() or HEGEL_C_FORK=fast|clean (the
** environment wins). */

#define CLEAN_ENV "HEGEL_C__CLEAN_CHILD"

static hegel_fork_mode g_fork_mode = HEGEL_FORK_FAST;
static uint64_t        g_run_index;           /* runs started by this process */
static char            g_results[4096];       /* '0'/'1' per finished run, in order */

static struct {
  int      active;                            /* this process is a re-exec'd child   */
  uint64_t target;                            /* ... for this run index              */
  int      req_fd, resp_fd, capture;
  int      out_fd, err_fd;                    /* the real stdout/stderr while muted  */
  char     results[4096];                     /* the parent's results of earlier runs */
} g_clean;

void hegel_set_fork_mode (hegel_fork_mode mode)
{
  g_fork_mode = mode;
}

int hegel__clean_child_replaying (void)
{
  return g_clean.active;
}

static hegel_fork_mode fork_mode (void)
{
  const char * e = getenv ("HEGEL_C_FORK");
  if (e && strcmp (e, "clean") == 0) return HEGEL_FORK_CLEAN;
  if (e && strcmp (e, "fast") == 0) return HEGEL_FORK_FAST;
  if (e && *e) {
    fprintf (stderr, "hegel-c: HEGEL_C_FORK must be 'fast' or 'clean', got '%s'\n", e);
    exit (1);
  }
  return g_fork_mode;
}

static void clean_child_unreached (void)
{
  if (!g_clean.active) return;
  dup2 (g_clean.err_fd, 2);
  snprintf (hegel__fail_msg, sizeof hegel__fail_msg,
            "fork-clean: the re-executed test binary exited before reaching hegel run #%llu "
            "(main() must reach the same runs in the same order every time)",
            (unsigned long long) g_clean.target);
  hegel__send_terminal (g_clean.req_fd, HEGEL_OP_HEALTH);
}

__attribute__((constructor))
static void clean_child_init (void)
{
  const char * e = getenv (CLEAN_ENV);
  unsigned long long target;
  int req, resp, cap, used = 0;
  if (!e || sscanf (e, "%llu:%d:%d:%d:%n", &target, &req, &resp, &cap, &used) != 4 || !used) return;
  snprintf (g_clean.results, sizeof g_clean.results, "%s", e + used);
  unsetenv (CLEAN_ENV);                       /* not for the test's own subprocesses */
  g_clean.active = 1;
  g_clean.target = target;
  g_clean.req_fd = req;
  g_clean.resp_fd = resp;
  g_clean.capture = cap;
  g_clean.out_fd = dup (1);
  g_clean.err_fd = dup (2);
  int null = open ("/dev/null", O_WRONLY);
  if (null >= 0) { dup2 (null, 1); dup2 (null, 2); close (null); }
  atexit (clean_child_unreached);
}

/* In a re-exec'd child replaying main(): the result of its next main()-
** level engine query, from the runner (see main_result_record).  Never
** returns without it: a main() that asks something else than the runner's
** did is not replaying. */
static void main_result_replay (void * data, uint32_t size)
{
  uint32_t k = g_main_calls ++;
  hegel_msg_header h = { HEGEL_OP_MAIN_RESULT, {0,0,0}, sizeof k };
  if (hegel__write_full (g_clean.req_fd, &h, sizeof h) != 0
      || hegel__write_full (g_clean.req_fd, &k, sizeof k) != 0
      || hegel__read_full (g_clean.resp_fd, &h, sizeof h) != 0)
    _exit (1);
  if (h.op == HEGEL_RESP_OK && h.len == size) {
    if (hegel__read_full (g_clean.resp_fd, data, size) != 0) _exit (1);
    return;
  }
  snprintf (hegel__fail_msg, sizeof hegel__fail_msg,
            "fork-clean: the re-executed test binary's main() made engine query #%u "
            "(hegel_resolve_options, hegel_set_unicode_version) that the runner's main() "
            "did not make at that point (main() must do the same things in the same order "
            "every time)", k + 1);
  g_clean.active = 0;                         /* said here: not by clean_child_unreached */
  hegel__send_terminal (g_clean.req_fd, HEGEL_OP_HEALTH);
  _exit (0);
}

/* In a re-exec'd child: replay the result of each run before the target
** (as the parent got it, so main() takes the same path), become the child
** at the target. */
static int clean_child_run (uint64_t index, void (*test_fn)(hegel_testcase *))
{
  if (index != g_clean.target)
    return index <= strlen (g_clean.results) && g_clean.results[index - 1] == '1';
  fflush (stdout);
  fflush (stderr);
  dup2 (g_clean.out_fd, 1);
  dup2 (g_clean.err_fd, 2);
  g_clean.active = 0;

  hegel_testcase tc;
  memset (&tc, 0, sizeof tc);
  tc.mode = HEGEL_TC_CHILD;
  tc.req_fd = g_clean.req_fd;
  tc.resp_fd = g_clean.resp_fd;
  tc.capture = g_clean.capture;
  hegel__current_tc = &tc;
  if (hegel__case_setup) hegel__case_setup ();
  test_fn (&tc);
  hegel__case_cleanup_run (&tc);
  hegel__case_teardown_run (&tc);
  hegel__alloc_release (&tc, 0);
  fflush (NULL);
  hegel__send_terminal (tc.req_fd, tc.stop_seen ? HEGEL_OP_STOPPED : HEGEL_OP_DONE);
  _exit (0);
}

/* In the forked child (clean mode): exec ourselves.  Never returns. */
static void clean_child_exec (uint64_t index, int req_fd, int resp_fd, int capture)
{
  char env[128 + sizeof g_results];
  snprintf (env, sizeof env, "%llu:%d:%d:%d:%s", (unsigned long long) index,
            req_fd, resp_fd, capture, g_results);
  setenv (CLEAN_ENV, env, 1);

  /* argv from /proc/self/cmdline: NUL-separated. */
  static char buf[65536];
  char * argv[1024];
  int n = 0;
  int fd = open ("/proc/self/cmdline", O_RDONLY);
  ssize_t len = fd >= 0 ? read (fd, buf, sizeof buf - 1) : -1;
  if (fd >= 0) close (fd);
  for (ssize_t i = 0; len > 0 && i < len && n < 1023; i += (ssize_t) strlen (buf + i) + 1)
    argv[n ++] = buf + i;
  argv[n] = NULL;
#ifdef __linux__
  personality (ADDR_NO_RANDOMIZE);            /* same addresses every case; best effort */
#endif
  if (n > 0) execv ("/proc/self/exe", argv);
  snprintf (hegel__fail_msg, sizeof hegel__fail_msg,
            "fork-clean: cannot re-execute the test binary via /proc/self/exe "
            "(Linux only; use HEGEL_C_FORK=fast)");
  hegel__send_terminal (req_fd, HEGEL_OP_HEALTH);
  _exit (127);
}

static void run_case_forked (hegel_case_srv * srv, void (*test_fn)(hegel_testcase *),
                             hegel_outcome * out)
{
  int clean = fork_mode () == HEGEL_FORK_CLEAN;
  int req[2], resp[2];
  if (pipe (req) != 0 || pipe (resp) != 0) {
    fprintf (stderr, "hegel-c: pipe() failed\n");
    exit (1);
  }

  fflush (stdout);
  fflush (stderr);
  pid_t pid = fork ();
  if (pid < 0) {
    fprintf (stderr, "hegel-c: fork() failed\n");
    exit (1);
  }

  if (pid == 0) {
    /* Child: run the body, requests go over the pipe. */
    close (req[0]);
    close (resp[1]);
    if (clean) clean_child_exec (g_run_index, req[1], resp[0], hegel__srv_capture (srv));
    hegel_testcase tc;
    memset (&tc, 0, sizeof tc);
    tc.mode = HEGEL_TC_CHILD;
    tc.req_fd = req[1];
    tc.resp_fd = resp[0];
    tc.capture = hegel__srv_capture (srv);
    hegel__current_tc = &tc;
    if (hegel__case_setup) hegel__case_setup ();
    test_fn (&tc);
    hegel__case_cleanup_run (&tc);
    hegel__case_teardown_run (&tc);
    /* Before the verdict, as in nofork mode.  An escape (_exit) skips
    ** this (hegel__escape runs the cleanup hook and the case teardown
    ** itself): the process is going, and its heap with it. */
    hegel__alloc_release (&tc, 0);
    fflush (NULL);
    hegel__send_terminal (tc.req_fd, tc.stop_seen ? HEGEL_OP_STOPPED : HEGEL_OP_DONE);
    _exit (0);
  }

  /* Parent */
  close (req[1]);
  close (resp[0]);
  int64_t timeout_ms = hegel__case_timeout_ms;
  struct timespec deadline;
  if (timeout_ms) hegel__deadline_in (&deadline, timeout_ms);
  int timed_out = serve_child (srv, req[0], resp[1], out, timeout_ms ? &deadline : NULL);
  close (req[0]);
  close (resp[1]);

  /* Still running at the deadline (an infinite loop, a deadlock): kill it.
  ** Only the child itself: processes it started are not ours to find. */
  if (timed_out) kill (pid, SIGKILL);
  int wstatus = 0;
  while (waitpid (pid, &wstatus, 0) < 0) { /* EINTR */ }

  if (out->status == -1) crash_outcome (srv, wstatus, timed_out ? timeout_ms : 0, out);
}

/* Run one test case in-process; fill `out`. */
static void run_case_inproc (hegel_case_srv * srv, void (*test_fn)(hegel_testcase *),
                             hegel_outcome * out)
{
  hegel_testcase tc;
  memset (&tc, 0, sizeof tc);
  tc.mode = HEGEL_TC_INPROC;
  tc.srv = srv;
  tc.capture = hegel__srv_capture (srv);

  jmp_buf env;
  tc.escape = &env;
  hegel__current_tc = &tc;

  int code = setjmp (env);
  if (code == 0) {
    if (hegel__case_setup) hegel__case_setup ();
    test_fn (&tc);
    if (tc.mode == HEGEL_TC_ISO) {
      /* A HEGEL_ISOLATED child returned out of the test function. */
      fflush (NULL);
      hegel__send_terminal (tc.req_fd, HEGEL_OP_DONE);
      _exit (0);
    }
    out->status = tc.stop_seen ? HG_STATUS_OVERRUN : HG_STATUS_VALID;
  }

  /* Per-case cleanup runs on every exit path (normal or escape). */
  if (hegel__draws_abandoned) hegel__draws_abandoned ();
  hegel__case_cleanup_run (&tc);
  hegel__case_teardown_run (&tc);
  /* After the cleanup hook and the case teardown: a stateful teardown may
  ** still read blocks its rules hung on the state. */
  hegel__alloc_release (&tc, 0);
  tc.recursive = NULL;

  switch (code) {
    case 0: break;
    case HEGEL_ESC_FAIL:
      out->status = HG_STATUS_INTERESTING;
      snprintf (out->origin, sizeof out->origin, "%s", hegel__fail_origin);
      snprintf (out->msg, sizeof out->msg, "%s", hegel__fail_msg);
      break;
    case HEGEL_ESC_ASSUME:
      out->status = HG_STATUS_INVALID;
      break;
    case HEGEL_ESC_STOP:
      out->status = HG_STATUS_OVERRUN;
      break;
    case HEGEL_ESC_HEALTH:
      out->status = HG_STATUS_INVALID;
      out->health = 1;
      snprintf (out->msg, sizeof out->msg, "%s", hegel__fail_msg);
      break;
  }
  hegel__current_tc = NULL;
}

/* ---- The run loop ---- */

static void print_str (FILE * f, const char * label, const hg_str * s)
{
  if (s && s->len) fprintf (f, "%s%.*s\n", label, (int) s->len, s->data);
}

/* The line a failure report ends with: paste it in front of the same
** binary to replay that failure (see HEGEL_C_REPRODUCE in hegel_c.h). */
static void print_reproduce (const hg_str * blob, uint64_t run_index)
{
  if (blob && blob->len)
    fprintf (stderr, "reproduce: HEGEL_C_REPRODUCE='%llu:%.*s'\n",
             (unsigned long long) run_index, (int) blob->len, blob->data);
}

static int report (const hg_engine * e, const hg_result * result, uint64_t run_index,
                   bool print_blob)
{
  uint32_t status = HG_RUN_PASSED;
  e->result_status (e->ctx, result, &status);
  if (status == HG_RUN_PASSED) return 0;

  if (status == HG_RUN_ERROR) {
    uint32_t kind = 0, hc = 0;
    const hg_str * msg = NULL;
    e->result_error_kind (e->ctx, result, &kind, &hc);
    e->result_error (e->ctx, result, &msg);
    const char * prefix =
        kind == HG_RUN_ERROR_HEALTH_CHECK     ? "Health check failure: "
      : kind == HG_RUN_ERROR_FLAKY            ? "hegel-c: flaky test: "
      : kind == HG_RUN_ERROR_NONDETERMINISTIC ? "hegel-c: nondeterministic generation: "
      : kind == HG_RUN_ERROR_UNSATISFIABLE    ? "Health check failure: unsatisfiable: "
      : kind == HG_RUN_ERROR_USAGE            ? "hegel-c: engine usage error: "
      :                                         "hegel-c: engine internal error: ";
    fprintf (stderr, "%s%.*s\n", prefix, msg ? (int) msg->len : 0, msg ? msg->data : "");
    return 1;
  }

  size_t nf = 0;
  e->result_failure_count (e->ctx, result, &nf);
  for (size_t i = 0; i < nf; i++) {
    hg_failure * f = NULL;
    if (e->result_failure (e->ctx, result, i, &f) != HG_OK) continue;
    hg_str origin = { "", 0 };
    const hg_str * blob = NULL, * caveat = NULL;
    e->failure_origin (e->ctx, f, &origin);
    e->failure_blob (e->ctx, f, &blob);
    e->failure_caveat (e->ctx, f, &caveat);

    const hg_str * lines = NULL, * message = NULL;
    e->failure_output (e->ctx, f, &lines);
    e->failure_diagnostic (e->ctx, f, &message);
    if (lines && lines->len) {
      fwrite (lines->data, 1, lines->len, stdout);
      if (lines->data[lines->len - 1] != '\n') fputc ('\n', stdout);
      fflush (stdout);
    }
    if (nf > 1)
      fprintf (stderr, "\n=== hegel-c: property test FAILED (failure %zu of %zu) ===\n",
               i + 1, nf);
    else
      fprintf (stderr, "\n=== hegel-c: property test FAILED ===\n");
    fprintf (stderr, "origin: %.*s\n", (int) origin.len, origin.data);
    if (message && message->len)
      fprintf (stderr, "message: %.*s\n", (int) message->len, message->data);
    print_str (stderr, "caveat: ", caveat);
    if (print_blob) print_reproduce (blob, run_index);
    e->failure_free (e->ctx, f);
  }
  return 1;
}

/* The engine takes strings as UTF-8 and rejects the call otherwise; a
** message can carry any byte the test formatted into it. */
void hegel__utf8_clean (char * s)
{
  unsigned char * p = (unsigned char *) s;
  while (*p) {
    int n = *p < 0x80 ? 1 : (*p >= 0xC2 && *p <= 0xDF) ? 2 : (*p >= 0xE0 && *p <= 0xEF) ? 3
          : (*p >= 0xF0 && *p <= 0xF4) ? 4 : 0;
    int ok = n > 0;
    for (int i = 1; ok && i < n; i++) ok = (p[i] & 0xC0) == 0x80;
    if (ok && n == 3) ok = !(p[0] == 0xE0 && p[1] < 0xA0) && !(p[0] == 0xED && p[1] > 0x9F);
    if (ok && n == 4) ok = !(p[0] == 0xF0 && p[1] < 0x90) && !(p[0] == 0xF4 && p[1] > 0x8F);
    if (ok) {
      p += n;
    } else {
      *p++ = '?';
    }
  }
}

/* What the engine requires of a failure's origin: UTF-8, not empty.
** Done before the origin keys the captured lines, so the origin the
** engine hands back in its report is the one they were stored under.
** The message stays as the test wrote it, for our report. */
static void clean_failure (hegel_outcome * out)
{
  hegel__utf8_clean (out->origin);
  if (!out->origin[0]) snprintf (out->origin, sizeof out->origin, "failure");
  if (!out->msg[0]) snprintf (out->msg, sizeof out->msg, "%s", out->origin);
}

/* Hand a finished case to the engine.  A failure goes with its origin
** (which bug), a one-line summary and the whole message: libhegel 0.52
** requires the last two for the cases whose output it wants, and
** accepts them for the others.  We print our own report, so the engine
** shows them only in its verbose and debug output. */
static int complete_case (const hg_engine * e, hg_tc * htc, const hegel_outcome * out)
{
  if (out->status != HG_STATUS_INTERESTING)
    return e->mark_complete (e->ctx, htc, (uint32_t) out->status, NULL, NULL, NULL);

  char summary[sizeof out->msg], detail[sizeof out->msg];
  snprintf (detail, sizeof detail, "%s", out->msg);
  hegel__utf8_clean (detail);
  size_t first = strcspn (detail, "\r\n");
  snprintf (summary, sizeof summary, "%.*s", (int) first, detail);
  if (!summary[0]) snprintf (summary, sizeof summary, "%s", "test case failed");
  hg_str o = HG_STR_Z (out->origin), sm = HG_STR_Z (summary), d = HG_STR_Z (detail);
  return e->mark_complete (e->ctx, htc, (uint32_t) out->status, &o, &sm, &d);
}

static int run_property_inner (void (*test_fn)(hegel_testcase *),
                               const hegel_run_options * o, int use_fork, uint64_t run_index,
                               const char * blob, size_t blob_len);

/* HEGEL_C_REPRODUCE="N:blob" (or a bare blob = run 1): which run replays,
** and the blob.  Returns 0 when the variable is unset. */
static int reproduce_target (uint64_t * run, const char ** blob, size_t * len)
{
  const char * v = getenv ("HEGEL_C_REPRODUCE");
  if (!v || !*v) return 0;
  const char * colon = strchr (v, ':');
  *run = 1;
  *blob = v;
  if (colon) {
    char * end = NULL;
    unsigned long long n = strtoull (v, &end, 10);
    if (end == colon && n > 0) {
      *run = n;
      *blob = colon + 1;
    }
  }
  *len = strlen (*blob);
  return 1;
}

/* ---- What a registered profile carries besides engine settings ----
**
** The engine's profile is a snapshot of engine settings; timeout_ms is
** hegel-c's own, so hegel_register_profile keeps it here, by name.  A run
** finds it through the profile it starts from: opts->profile, else the
** default profile as far as hegel-c can name it: hegel_set_default_profile,
** then HEGEL_DEFAULT_PROFILE, in the engine's order.  A registered profile
** that is the default only through hegel.toml's `default =` or the
** engine's CI detection is not seen (hegel-c reads neither). */

typedef struct {
  char *  name;
  int64_t timeout_ms;                         /* 0: the profile sets none */
} profile_extra;

static profile_extra * g_profile_extras;
static size_t          g_n_profile_extras;
static char *          g_default_profile;     /* hegel_set_default_profile's, or NULL */

static const char * profile_of (const hegel_run_options * o)
{
  if (o->profile && strcmp (o->profile, "default") != 0) return o->profile;
  if (g_default_profile) return g_default_profile;
  const char * e = getenv ("HEGEL_DEFAULT_PROFILE");
  return e && *e ? e : NULL;
}

/* timeout_ms as these options resolve it without the environment: their
** own, else their profile's; 0 = neither sets one. */
static int64_t options_timeout_ms (const hegel_run_options * o)
{
  if (o->timeout_ms) return o->timeout_ms;
  const char * name = profile_of (o);
  for (size_t i = 0; name && i < g_n_profile_extras; i++)
    if (strcmp (g_profile_extras[i].name, name) == 0) return g_profile_extras[i].timeout_ms;
  return 0;
}

static void profile_extra_set (const char * name, int64_t timeout_ms)
{
  for (size_t i = 0; i < g_n_profile_extras; i++)
    if (strcmp (g_profile_extras[i].name, name) == 0) {
      g_profile_extras[i].timeout_ms = timeout_ms;
      return;
    }
  g_profile_extras = realloc (g_profile_extras,
                              (g_n_profile_extras + 1) * sizeof *g_profile_extras);
  if (!g_profile_extras) abort ();
  profile_extra * x = &g_profile_extras[g_n_profile_extras ++];
  x->name = strdup (name);
  if (!x->name) abort ();
  x->timeout_ms = timeout_ms;
}

/* The per-case deadline of a run, in ms (0 = none): HEGEL_C_TIMEOUT_MS if
** set (as with HEGEL_C_FORK, the environment wins, so a slow machine or a
** debugger session needs no rebuild), else the run option, else the
** profile's, else the default. */
static int64_t case_timeout_ms (const hegel_run_options * o)
{
  const char * e = getenv ("HEGEL_C_TIMEOUT_MS");
  if (e && *e) {
    char * end = NULL;
    errno = 0;
    long long v = strtoll (e, &end, 10);
    if (errno || *end || v < 0) {
      fprintf (stderr, "hegel-c: HEGEL_C_TIMEOUT_MS must be a number of milliseconds "
                       "(0 = no timeout), got '%s'\n", e);
      exit (1);
    }
    return v;
  }
  int64_t ms = options_timeout_ms (o);
  if (ms < 0) return 0;                       /* HEGEL_OFF */
  return ms ? ms : HEGEL_DEFAULT_TIMEOUT_MS;
}

/* Every run goes through here: numbered, and its result recorded so a
** fork-clean child can replay main() exactly (see clean_child_run). */
static int run_property (void (*test_fn)(hegel_testcase *), const hegel_run_options * o,
                         int use_fork)
{
  static const hegel_run_options defaults;
  uint64_t run_index = ++ g_run_index;
  if (g_clean.active) return clean_child_run (run_index, test_fn);
  if (!o) o = &defaults;

  uint64_t target = 0;
  const char * blob = NULL;
  size_t blob_len = 0;
  int rc;
  if (reproduce_target (&target, &blob, &blob_len) && target != run_index) {
    fprintf (stderr, "hegel-c: run %llu skipped (HEGEL_C_REPRODUCE replays run %llu)\n",
             (unsigned long long) run_index, (unsigned long long) target);
    rc = 0;
  } else {
    rc = run_property_inner (test_fn, o, use_fork, run_index, blob, blob_len);
  }
  size_t n = strlen (g_results);
  if (n + 1 < sizeof g_results) { g_results[n] = rc ? '1' : '0'; g_results[n + 1] = 0; }
  return rc;
}

/* Database key for HEGEL_DATABASE runs: the binary and the run number,
** stable as long as main() starts its runs in the same order. */
static void database_key (char * buf, size_t n, uint64_t run_index)
{
  char exe[512];
  ssize_t len = readlink ("/proc/self/exe", exe, sizeof exe - 1);
  const char * name = "hegel-c";
  if (len > 0) {
    exe[len] = 0;
    const char * slash = strrchr (exe, '/');
    name = slash ? slash + 1 : exe;
  }
  snprintf (buf, n, "%s#%llu", name, (unsigned long long) run_index);
}

/* ---- Engine settings: profiles, the settings string, typed fields ----
**
** Settings live in the runner (the parent in fork mode) and are applied
** before the run starts; nothing crosses the wire.  Precedence (hegel_c.h,
** "Engine settings and profiles"): profile < HEGEL_* env (both applied by
** the engine when the handle is made) < opts->settings < typed fields <
** what run_property_inner forces after (verbosity, database, report
** multiple, test location). */

static const char * g_suite_test_name;   /* the suite test running, if any */

static int is_settings_sep (char c)
{
  return c == ' ' || c == '\t' || c == '\n' || c == ';';
}

/* opts->settings: "key=value" pairs separated by blanks or ';'. */
static int apply_settings_string (const hg_engine * e, hg_settings * s, const char * text)
{
  const char * p = text;
  for (;;) {
    while (is_settings_sep (*p)) p++;
    if (!*p) return 0;
    const char * end = p;
    while (*end && !is_settings_sep (*end)) end++;
    const char * eq = memchr (p, '=', (size_t) (end - p));
    if (!eq || eq == p) {
      fprintf (stderr, "hegel-c: settings: \"%.*s\" is not key=value\n", (int) (end - p), p);
      return 1;
    }
    hg_str key = { p, (size_t) (eq - p) };
    hg_str val = { eq + 1, (size_t) (end - eq - 1) };
    if (e->settings_set_from_string (e->ctx, s, key, val) != HG_OK) {
      fprintf (stderr, "hegel-c: settings: %.*s: %s\n", (int) (end - p), p, hg_last_error (e));
      return 1;
    }
    p = end;
  }
}

/* A handle from opts->profile (or the default profile), with the settings
** string and the typed fields applied.  NULL (message printed) on error. */
static hg_settings * settings_from_options (const hg_engine * e, const hegel_run_options * o)
{
  hg_context * x = e->ctx;
  hg_settings * s = NULL;
  int rc = o->profile ? e->settings_new_for_profile (x, HG_STR_Z (o->profile), &s)
                      : e->settings_new (x, &s);
  if (rc != HG_OK) {
    if (o->profile)
      fprintf (stderr, "hegel-c: settings: profile \"%s\": %s\n", o->profile, hg_last_error (e));
    else
      fprintf (stderr, "hegel-c: settings: %s\n", hg_last_error (e));
    return NULL;
  }
  if (o->settings && apply_settings_string (e, s, o->settings)) {
    e->settings_free (x, s);
    return NULL;
  }
  /* Only what the caller set overrides the profile / env. */
  if (o->test_cases) e->settings_set_test_cases (x, s, o->test_cases);
  if (o->has_seed) e->settings_set_seed (x, s, o->seed, true);
  if (o->suppress_health) e->settings_set_suppress_health_check (x, s, o->suppress_health);
  if (o->skip_phases) e->settings_set_phases (x, s, HG_PHASE_ALL & ~o->skip_phases);
  if (o->derandomize) e->settings_set_derandomize (x, s, o->derandomize > 0);
  if (o->stop_on_first_failure)
    e->settings_set_stop_on_first_failure (x, s, o->stop_on_first_failure > 0);
  if (o->show_statistics) e->settings_set_show_statistics (x, s, o->show_statistics > 0);
  if (o->print_blob) e->settings_set_print_blob (x, s, o->print_blob > 0);
  if (o->unbounded_choices) e->settings_set_unbounded_choices (x, s, o->unbounded_choices > 0);
  if (o->backend && e->settings_set_backend (x, s, o->backend) != HG_OK) {
    fprintf (stderr, "hegel-c: settings: backend %u: %s\n", o->backend, hg_last_error (e));
    e->settings_free (x, s);
    return NULL;
  }
  if (o->nondeterminism
      && e->settings_set_nondeterminism_strictness (x, s, o->nondeterminism - 1) != HG_OK) {
    fprintf (stderr, "hegel-c: settings: nondeterminism %u: %s\n", o->nondeterminism,
             hg_last_error (e));
    e->settings_free (x, s);
    return NULL;
  }
  return s;
}

/* Where the test lives (the engine reports it inside Antithesis, and
** names the function in an unsatisfiable run's error): the options'
** location, else the binary, line 0, and the suite test's name or
** "run<N>". */
static void set_test_location (const hg_engine * e, hg_settings * s,
                               const hegel_run_options * o, uint64_t run_index)
{
  char exe[512], fn[64];
  ssize_t len = readlink ("/proc/self/exe", exe, sizeof exe - 1);
  exe[len > 0 ? len : 0] = 0;
  const char * slash = strrchr (exe, '/');
  const char * binary = slash ? slash + 1 : exe[0] ? exe : "hegel-c";
  const char * file = o->test_file ? o->test_file : exe[0] ? exe : binary;
  const char * func = o->test_function ? o->test_function : g_suite_test_name;
  if (!func) {
    snprintf (fn, sizeof fn, "run%llu", (unsigned long long) run_index);
    func = fn;
  }
  e->settings_set_test_location (e->ctx, s, HG_STR_Z (file), o->test_file ? o->test_line : 0,
                                 HG_STR_Z (binary), HG_STR_Z (func));
}

/* The engine's own output (its notices, the statistics block): stderr. */
static void engine_output (void * user, const char * line, size_t len)
{
  (void) user;
  fprintf (stderr, "%.*s\n", (int) len, line);
}

/* One failure per run unless asked: the run option, or the engine's own
** HEGEL_REPORT_MULTIPLE_FAILURES (left as hegel_settings_new read it). */
static void set_report_multiple (const hg_engine * e, hg_settings * s,
                                 const hegel_run_options * o)
{
  const char * multi_env = getenv ("HEGEL_REPORT_MULTIPLE_FAILURES");
  if (o->report_multiple)
    e->settings_set_report_multiple_failures (e->ctx, s, true);
  else if (!(multi_env && *multi_env))
    e->settings_set_report_multiple_failures (e->ctx, s, false);
}

/* A main()-level query: not from a test case (the engine is the
** runner's, and what a body needs it draws or is given). */
static void main_level_only (const char * fn)
{
  char msg[256];
  if (!hegel__current_tc) return;
  snprintf (msg, sizeof msg, "hegel-c: %s inside a test case: call it in main (), before "
            "the run (it asks the process that owns the engine)", fn);
  hegel_health_fail (msg);
}

/* What hegel_resolve_options returns and fills, as one record. */
typedef struct {
  int               rc;
  hegel_run_options o;                        /* its pointers mean nothing here */
} resolved_options;

int hegel_resolve_options (const hegel_run_options * opts, hegel_run_options * out)
{
  static const hegel_run_options defaults;
  resolved_options r;
  main_level_only ("hegel_resolve_options");
  if (!opts) opts = &defaults;
  memset (&r, 0, sizeof r);

  if (g_clean.active) {
    main_result_replay (&r, sizeof r);
  } else {
    const hg_engine * e = hg_engine_get ();
    hg_settings * s = e ? settings_from_options (e, opts) : NULL;
    r.rc = s ? 0 : 1;
    if (s) {
      hg_context * x = e->ctx;
      bool b = false, has_seed = false;
      uint32_t u = 0;
      set_report_multiple (e, s, opts);
      e->settings_get_test_cases (x, s, &r.o.test_cases);
      e->settings_get_seed (x, s, &r.o.seed, &has_seed);
      r.o.has_seed = has_seed;
      if (!has_seed) r.o.seed = 0;
      e->settings_get_suppress_health_check (x, s, &r.o.suppress_health);
      e->settings_get_phases (x, s, &u);
      r.o.skip_phases = HG_PHASE_ALL & ~u;
      e->settings_get_report_multiple_failures (x, s, &b);
      r.o.report_multiple = b;
#define TRI(get, field) (b = false, e->get (x, s, &b), r.o.field = b ? HEGEL_ON : HEGEL_OFF)
      TRI (settings_get_derandomize, derandomize);
      TRI (settings_get_stop_on_first_failure, stop_on_first_failure);
      TRI (settings_get_show_statistics, show_statistics);
      TRI (settings_get_print_blob, print_blob);
      TRI (settings_get_unbounded_choices, unbounded_choices);
#undef TRI
      e->settings_get_backend (x, s, &r.o.backend);
      u = 0;
      e->settings_get_nondeterminism_strictness (x, s, &u);
      r.o.nondeterminism = u + 1;             /* as settings_from_options maps it */
      int64_t ms = case_timeout_ms (opts);
      r.o.timeout_ms = ms ? ms : HEGEL_OFF;
      e->settings_free (x, s);
    }
    main_result_record (&r, sizeof r);
  }

  if (r.rc == 0 && out) {
    r.o.profile = opts->profile;              /* as given: the caller's own strings */
    r.o.settings = opts->settings;
    r.o.test_file = opts->test_file;
    r.o.test_line = opts->test_line;
    r.o.test_function = opts->test_function;
    *out = r.o;
  }
  return r.rc;
}

int hegel_set_unicode_version (const char * version)
{
  int rc;
  main_level_only ("hegel_set_unicode_version");
  if (g_clean.active) {
    main_result_replay (&rc, sizeof rc);
    return rc;
  }
  const hg_engine * e = hg_engine_get ();
  if (!version) version = "";
  rc = e ? e->set_unicode_version (e->ctx, HG_STR_Z (version)) != HG_OK : 1;
  if (e && rc)
    fprintf (stderr, "hegel-c: hegel_set_unicode_version (\"%s\"): %s\n", version,
             hg_last_error (e));
  main_result_record (&rc, sizeof rc);
  return rc;
}

void hegel_antithesis_setup_complete (void)
{
  main_level_only ("hegel_antithesis_setup_complete");
  if (g_clean.active) return;               /* the runner's main() said it; this is its replay */
  const hg_engine * e = hg_engine_get ();
  if (e) e->antithesis_setup_complete (e->ctx);
}

int hegel_register_profile (const char * name, const hegel_run_options * opts)
{
  static const hegel_run_options defaults;
  if (g_clean.active) return 0;             /* the fork-clean child replays main() */
  const hg_engine * e = hg_engine_get ();
  if (!e) return 1;
  if (!name) {
    fprintf (stderr, "hegel-c: hegel_register_profile: NULL name\n");
    return 1;
  }
  if (!opts) opts = &defaults;
  hg_settings * s = settings_from_options (e, opts);
  if (!s) return 1;
  int rc = e->settings_register_profile (e->ctx, HG_STR_Z (name), s);
  if (rc != HG_OK)
    fprintf (stderr, "hegel-c: hegel_register_profile (\"%s\"): %s\n", name, hg_last_error (e));
  else   /* a whole snapshot, as the engine's: the timeout these options resolve to */
    profile_extra_set (name, options_timeout_ms (opts));
  e->settings_free (e->ctx, s);
  return rc != HG_OK;
}

int hegel_set_default_profile (const char * name)
{
  if (g_clean.active) return 0;
  const hg_engine * e = hg_engine_get ();
  if (!e) return 1;
  if (!name) name = "";
  if (e->set_default_profile (e->ctx, HG_STR_Z (name)) != HG_OK) {
    fprintf (stderr, "hegel-c: hegel_set_default_profile (\"%s\"): %s\n", name,
             hg_last_error (e));
    return 1;
  }
  free (g_default_profile);
  g_default_profile = *name ? strdup (name) : NULL;
  return 0;
}

/* ---- end engine settings ---- */

static int run_property_inner (void (*test_fn)(hegel_testcase *),
                               const hegel_run_options * o, int use_fork, uint64_t run_index,
                               const char * blob, size_t blob_len)
{
  const hg_engine * e = hg_engine_get ();
  if (!e) return 1;
  hg_context * x = e->ctx;
  const char * merge_env = getenv ("HEGEL_C_MERGE_ORIGINS");
  int merge_origins = merge_env && *merge_env && strcmp (merge_env, "0") != 0;

  hg_settings * s = settings_from_options (e, o);
  if (!s) return 1;
  /* Normal, never quiet: a quiet run keeps no output for its failures.
  ** What the engine itself says at this level goes to stderr through
  ** engine_output: the statistics block, the nondeterminism notice, and
  ** its warnings that shrinking was stopped for being slow or that a
  ** reproduce blob's replay left the recorded choices. */
  e->settings_set_verbosity (x, s, HG_VERBOSITY_NORMAL);
  set_test_location (e, s, o, run_index);
  bool print_blob = true;
  e->settings_get_print_blob (x, s, &print_blob);
  set_report_multiple (e, s, o);
  /* The example database is opt-in (HEGEL_DATABASE): replaying stored
  ** failures first would make runs depend on what earlier runs saw. */
  const char * db_env = getenv ("HEGEL_DATABASE");
  if (db_env && *db_env && strcmp (db_env, "disabled") != 0) {
    char key[600];
    database_key (key, sizeof key, run_index);
    hg_str k = HG_STR_Z (key);
    e->settings_set_database_key (x, s, &k);
  } else {
    hg_str no_db = { "", 0 };
    e->settings_set_database (x, s, &no_db);
  }

  hg_run * run = NULL;
  int started;
  if (blob) {
    hg_str b = { blob, blob_len };
    started = e->run_start_blob (x, s, b, engine_output, NULL, &run);
  } else {
    started = e->run_start (x, s, engine_output, NULL, &run);
  }
  if (started != HG_OK) {
    fprintf (stderr, "hegel-c: %s failed: %s\n", blob ? "replaying HEGEL_C_REPRODUCE" : "hegel_run_start",
             hg_last_error (e));
    e->settings_free (x, s);
    return 1;
  }

  hegel__case_timeout_ms = case_timeout_ms (o);

  int rc = 0;
  int health_failed = 0;
  for (;;) {
    hg_tc * htc = NULL;
    if (e->next_test_case (x, run, &htc) != HG_OK) {
      fprintf (stderr, "hegel-c: run loop error: %s\n", hg_last_error (e));
      rc = 1;
      break;
    }
    if (!htc) break;

    bool capture = false;
    e->test_case_wants_output (x, htc, &capture);
    hegel_case_srv * srv = hegel__srv_case_new (e, htc, capture);

    hegel_outcome out;
    memset (&out, 0, sizeof out);
    out.status = -1;
    if (use_fork)
      run_case_forked (srv, test_fn, &out);
    else
      run_case_inproc (srv, test_fn, &out);
    /* A failure inside a repeat iteration ends that loop: tell the engine. */
    if (out.status == HG_STATUS_INTERESTING && !out.health)
      hegel__srv_repeat_case_failed (srv, &out);

    /* HEGEL_C_MERGE_ORIGINS=1: every failure is the same bug to the engine,
    ** so a test whose one bug shows up as a crash OR a bad result (heap
    ** garbage decides) shrinks deterministically.  Distinct bugs merge too:
    ** the report shows only the one the engine settled on. */
    if (merge_origins && out.status == HG_STATUS_INTERESTING)
      snprintf (out.origin, sizeof out.origin, "%s", "any failure (HEGEL_C_MERGE_ORIGINS)");
    if (out.status == HG_STATUS_INTERESTING) clean_failure (&out);
    hegel__srv_case_free (srv);

    int marked = complete_case (e, htc, &out);
    e->test_case_free (x, htc);
    if (marked != HG_OK) {
      fprintf (stderr, "hegel-c: hegel_mark_complete failed: %s\n", hg_last_error (e));
      rc = 1;
      break;
    }

    if (out.health) {
      fprintf (stderr, "Health check failure: %s\n", out.msg);
      health_failed = 1;
      break;
    }
  }

  if (health_failed) {
    rc = 1;
  } else if (rc == 0) {
    hg_result * result = NULL;
    if (e->run_result (x, run, &result) != HG_OK) {
      fprintf (stderr, "hegel-c: hegel_run_result failed: %s\n", hg_last_error (e));
      rc = 1;
    } else {
      rc = report (e, result, run_index, print_blob);
      if (blob && rc == 0)
        fprintf (stderr, "hegel-c: HEGEL_C_REPRODUCE: run %llu did not reproduce the failure "
                         "(passes)\n", (unsigned long long) run_index);
      e->run_result_free (x, result);
    }
  }

  hegel__srv_run_end ();
  e->run_free (x, run);
  e->settings_free (x, s);
  return rc;
}

/* ---- Public runners ---- */

static int run_n (void (*test_fn)(hegel_testcase *), uint64_t n_cases, int use_fork)
{
  hegel_run_options o = { .test_cases = n_cases };
  return run_property (test_fn, &o, use_fork);
}

void hegel_run_test (void (*test_fn)(hegel_testcase *))
{
  if (run_property (test_fn, NULL, 1)) exit (1);
}

void hegel_run_test_n (void (*test_fn)(hegel_testcase *), uint64_t n_cases)
{
  if (run_n (test_fn, n_cases, 1)) exit (1);
}

int hegel_run_test_result (void (*test_fn)(hegel_testcase *))
{
  return run_property (test_fn, NULL, 1);
}

int hegel_run_test_result_n (void (*test_fn)(hegel_testcase *), uint64_t n_cases)
{
  return run_n (test_fn, n_cases, 1);
}

void hegel_run_test_nofork (void (*test_fn)(hegel_testcase *))
{
  if (run_property (test_fn, NULL, 0)) exit (1);
}

void hegel_run_test_nofork_n (void (*test_fn)(hegel_testcase *), uint64_t n_cases)
{
  if (run_n (test_fn, n_cases, 0)) exit (1);
}

int hegel_run_test_with (void (*test_fn)(hegel_testcase *), const hegel_run_options * opts)
{
  return run_property (test_fn, opts, 1);
}

int hegel_run_test_nofork_with (void (*test_fn)(hegel_testcase *), const hegel_run_options * opts)
{
  return run_property (test_fn, opts, 0);
}

int hegel__run_property (void (*test_fn)(hegel_testcase *), uint64_t n_cases, int use_fork)
{
  return run_n (test_fn, n_cases, use_fork);
}

/* ---- Suite ---- */

struct HegelSuite {
  const char * names[256];
  void (*fns[256])(hegel_testcase *);
  int count;
};

hegel_suite * hegel_suite_new (void)
{
  hegel_suite * s = calloc (1, sizeof *s);
  if (!s) abort ();
  return s;
}

void hegel_suite_add (hegel_suite * suite, const char * name,
                      void (*test_fn)(hegel_testcase *))
{
  if (suite->count >= 256) {
    fprintf (stderr, "hegel-c: suite is full (256 tests)\n");
    abort ();
  }
  suite->names[suite->count] = name;
  suite->fns[suite->count] = test_fn;
  suite->count++;
}

int hegel_suite_run (hegel_suite * suite)
{
  int failures = 0;
  for (int i = 0; i < suite->count; i++) {
    printf ("[suite] %s\n", suite->names[i]);
    fflush (stdout);
    g_suite_test_name = suite->names[i];
    int rc = hegel_run_test_result (suite->fns[i]);
    g_suite_test_name = NULL;
    printf ("[suite] %s: %s\n", suite->names[i], rc == 0 ? "PASS" : "FAIL");
    fflush (stdout);
    if (rc != 0) failures++;
  }
  if (failures)
    printf ("[suite] %d/%d tests failed\n", failures, suite->count);
  return failures ? 1 : 0;
}

void hegel_suite_free (hegel_suite * suite)
{
  free (suite);
}
