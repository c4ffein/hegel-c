/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/*
** Test-body runtime: the public primitives (draws, spans, collections,
** recursion, pools, notes, assume/fail, HEGEL_ISOLATED).  Every engine
** operation is a wire request (hegel_internal.h) handed to hegel__call,
** which picks the transport from tc->mode — a direct call into the
** server (INPROC), or the fork parent's pipe (CHILD).  This file never
** touches the engine itself.
*/

#include "hegel_internal.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <time.h>
#include <sys/wait.h>

/* ---- Globals (single active test case per process by design) ---- */

hegel_testcase * hegel__current_tc = NULL;
char hegel__fail_msg[1024];
char hegel__fail_origin[512];
void (*hegel__case_setup)(void) = NULL;
void (*hegel__draws_abandoned)(void) = NULL;
int64_t hegel__case_timeout_ms = 0;

void hegel_set_case_setup (void (*setup_fn)(void))
{
  hegel__case_setup = setup_fn;
}

static void (*case_teardown)(void) = NULL;

void hegel_set_case_teardown (void (*teardown_fn)(void))
{
  case_teardown = teardown_fn;
}

void hegel__case_cleanup_run (hegel_testcase * tc)
{
  void (*fn)(void *) = tc->cleanup;
  if (!fn) return;
  tc->cleanup = NULL;                  /* once, even if it escapes */
  fn (tc->cleanup_arg);
}

void hegel__case_teardown_run (hegel_testcase * tc)
{
  if (!case_teardown || tc->teardown) return;
  tc->teardown = 1;
  case_teardown ();
  tc->teardown = 2;
}

/* ---- Pipe IO ---- */

int hegel__read_full (int fd, void * buf, size_t n)
{
  uint8_t * p = buf;
  while (n > 0) {
    ssize_t r = read (fd, p, n);
    if (r < 0) {
      if (errno == EINTR) continue;
      return -1;
    }
    if (r == 0) return -1;  /* EOF */
    p += r;
    n -= (size_t)r;
  }
  return 0;
}

void hegel__deadline_in (struct timespec * d, int64_t ms)
{
  clock_gettime (CLOCK_MONOTONIC, d);
  d->tv_sec += (time_t) (ms / 1000);
  d->tv_nsec += (long) (ms % 1000) * 1000000L;
  if (d->tv_nsec >= 1000000000L) {
    d->tv_sec ++;
    d->tv_nsec -= 1000000000L;
  }
}

int hegel__read_deadline (int fd, void * buf, size_t n, const struct timespec * deadline)
{
  if (!deadline) return hegel__read_full (fd, buf, n);
  uint8_t * p = buf;
  while (n > 0) {
    struct timespec now;
    clock_gettime (CLOCK_MONOTONIC, &now);
    int64_t left = (int64_t) (deadline->tv_sec - now.tv_sec) * 1000
                 + (int64_t) (deadline->tv_nsec - now.tv_nsec) / 1000000;
    if (left < 0) left = 0;                   /* poll (0): take what is already there */
    struct pollfd pfd = { fd, POLLIN, 0 };
    int ready = poll (&pfd, 1, left > INT_MAX ? INT_MAX : (int) left);
    if (ready < 0) {
      if (errno == EINTR) continue;
      return -1;
    }
    if (ready == 0) return -2;
    ssize_t r = read (fd, p, n);
    if (r < 0) {
      if (errno == EINTR) continue;
      return -1;
    }
    if (r == 0) return -1;  /* EOF */
    p += r;
    n -= (size_t)r;
  }
  return 0;
}

int hegel__write_full (int fd, const void * buf, size_t n)
{
  const uint8_t * p = buf;
  while (n > 0) {
    ssize_t r = write (fd, p, n);
    if (r < 0) {
      if (errno == EINTR) continue;
      return -1;
    }
    p += r;
    n -= (size_t)r;
  }
  return 0;
}

static void write_frame (int fd, uint8_t op, const void * payload, uint32_t len)
{
  hegel_msg_header h = { op, {0,0,0}, len };
  if (hegel__write_full (fd, &h, sizeof h) != 0 ||
      (len && hegel__write_full (fd, payload, len) != 0)) {
    /* Parent vanished — nothing useful left to do. */
    _exit (1);
  }
}

/* ---- Terminal outcomes ---- */

void hegel__send_terminal (int fd, int op)
{
  hegel_buf b;
  hegel__buf_init (&b);
  if (op == HEGEL_OP_FAIL) {
    uint32_t olen = (uint32_t) strlen (hegel__fail_origin);
    HEGEL_BUF_PUT (&b, olen);
    hegel__buf_put (&b, hegel__fail_origin, olen);
    hegel__buf_put (&b, hegel__fail_msg, strlen (hegel__fail_msg));
  } else if (op == HEGEL_OP_HEALTH) {
    hegel__buf_put (&b, hegel__fail_msg, strlen (hegel__fail_msg));
  }
  write_frame (fd, (uint8_t) op, b.data, (uint32_t) b.len);
  hegel__buf_free (&b);
}

static int terminal_op (int code)
{
  switch (code) {
    case HEGEL_ESC_FAIL:   return HEGEL_OP_FAIL;
    case HEGEL_ESC_ASSUME: return HEGEL_OP_ASSUME;
    case HEGEL_ESC_STOP:   return HEGEL_OP_STOPPED;
    case HEGEL_ESC_HEALTH: return HEGEL_OP_HEALTH;
    default:               return HEGEL_OP_DONE;
  }
}

/* A zone-source callback (hegel_server.c, "Zone sources") runs under an
** engine call: the engine can't be re-entered for the test case, and a
** longjmp out would cross its frames.  A callback that tries is a broken
** test setup with no safe way back, so the process ends (as hegel_fail
** outside a test case does). */
static void zone_callback_abort (const char * what)
{
  fprintf (stderr, "hegel-c: a zone-source callback (a loader, an oracle) tried to %s: it may "
           "only add to its source and return (hegel_zone_callback_error and a nonzero return "
           "report a failure)\n", what);
  abort ();
}

/* Escape from the test body with `code`.  In a forked body every code
** except ASSUME-inside-a-rule means "send terminal message and exit";
** in nofork it's a longjmp to whichever handler applies. */
void hegel__escape (hegel_testcase * tc, int code)
{
  if (hegel__zone_callback) zone_callback_abort ("fail, assume or stop the test case");

  /* The case teardown runs when the case's verdict is settled: nothing
  ** it does may change it, only a health failure may stop the run. */
  if (tc->teardown == 1 && code != HEGEL_ESC_HEALTH) {
    snprintf (hegel__fail_msg, sizeof hegel__fail_msg,
              "hegel-c: the case teardown (hegel_set_case_teardown) failed an assertion, "
              "called hegel_fail or assumed: the test case is over when it runs, so it may "
              "only clean up — check in the test body");
    code = HEGEL_ESC_HEALTH;
  }

  /* Rule-level catch: ASSUME inside a stateful rule returns control to
  ** the stateful loop in both modes. */
  if (tc->rule_escape && code == HEGEL_ESC_ASSUME) longjmp (*tc->rule_escape, code);

  if (tc->mode == HEGEL_TC_CHILD || tc->mode == HEGEL_TC_ISO) {
    /* The body's own process ends here: what the case driver runs after
    ** a body that returns, in the same order (an isolated block's child
    ** never ran the body: its parent runs both). */
    if (tc->mode == HEGEL_TC_CHILD) {
      hegel__case_cleanup_run (tc);
      hegel__case_teardown_run (tc);
    }
    fflush (NULL);  /* _exit discards stdio buffers */
    hegel__send_terminal (tc->req_fd, terminal_op (code));
    _exit (0);
  }

  if (tc->escape) longjmp (*tc->escape, code);

  /* No driver registered — direct API misuse. */
  fprintf (stderr, "hegel-c: escape (%d) with no active run loop\n", code);
  abort ();
}

static void escape_health (hegel_testcase * tc, const char * msg)
{
  snprintf (hegel__fail_msg, sizeof hegel__fail_msg, "%s", msg);
  hegel__escape (tc, HEGEL_ESC_HEALTH);
}

/* ---- Transport ---- */

void hegel__send (hegel_testcase * tc, uint8_t op, const void * payload, uint32_t len)
{
  if (tc->mode == HEGEL_TC_INPROC) {
    uint8_t st;
    hegel_outcome dummy;
    hegel__serve_op (tc->srv, op, payload, len, &st, NULL, &dummy);
    return;
  }
  write_frame (tc->req_fd, op, payload, len);
}

int hegel__call (hegel_testcase * tc, uint8_t op, const void * payload, uint32_t len,
                 hegel_buf * resp, int raw)
{
  if (hegel__zone_callback) zone_callback_abort ("draw or query");
  if (tc->iso_site || tc->mode == HEGEL_TC_ISO) {
    char msg[512];
    snprintf (msg, sizeof msg,
              "hegel-c: engine call (op %u) inside HEGEL_ISOLATED at %s — draw everything "
              "before the block (or control left the block via break/return)",
              op, tc->iso_site ? tc->iso_site : "?");
    escape_health (tc, msg);
  }
  if (tc->teardown == 1)
    escape_health (tc, "hegel-c: engine call from the case teardown (hegel_set_case_teardown): "
                       "the test case is over when it runs — no draws or engine queries there");

  hegel_buf scratch;
  hegel__buf_init (&scratch);
  hegel_buf * out = resp ? resp : &scratch;
  out->len = 0;
  uint8_t st;

  if (tc->mode == HEGEL_TC_INPROC) {
    hegel_outcome dummy;
    hegel__serve_op (tc->srv, op, payload, len, &st, out, &dummy);
  } else {
    write_frame (tc->req_fd, op, payload, len);
    hegel_msg_header h;
    if (hegel__read_full (tc->resp_fd, &h, sizeof h) != 0) _exit (1);
    st = h.op;
    uint8_t chunk[256];
    uint32_t left = h.len;
    while (left) {
      uint32_t n = left < sizeof chunk ? left : (uint32_t) sizeof chunk;
      if (hegel__read_full (tc->resp_fd, chunk, n) != 0) _exit (1);
      hegel__buf_put (out, chunk, n);
      left -= n;
    }
  }

  if (!raw) {
    if (st == HEGEL_RESP_STOP) {
      hegel__buf_free (&scratch);
      tc->stop_seen = 1;
      hegel__escape (tc, HEGEL_ESC_STOP);
    }
    if (st == HEGEL_RESP_ASSUME) {
      hegel__buf_free (&scratch);
      hegel__escape (tc, HEGEL_ESC_ASSUME);
    }
    if (st == HEGEL_RESP_ERROR) {
      size_t n = out->len < sizeof hegel__fail_msg - 1 ? out->len : sizeof hegel__fail_msg - 1;
      memcpy (hegel__fail_msg, out->data, n);
      hegel__fail_msg[n] = '\0';
      hegel__buf_free (&scratch);
      hegel__escape (tc, HEGEL_ESC_HEALTH);
    }
  }
  hegel__buf_free (&scratch);
  return st;
}

/* Typed response readers. */
static int64_t resp_i64 (const hegel_buf * b)
{
  int64_t v = 0;
  if (b->len >= sizeof v) memcpy (&v, b->data, sizeof v);
  return v;
}

static int resp_u8 (const hegel_buf * b)
{
  return b->len >= 1 ? b->data[0] : 0;
}

/* Call an op whose payload is `n` int64-sized fields. */
static int call_ids (hegel_testcase * tc, uint8_t op, hegel_buf * resp, int n,
                     int64_t a, int64_t b)
{
  int64_t p[2] = { a, b };
  return hegel__call (tc, op, p, (uint32_t) (n * sizeof (int64_t)), resp, 0);
}

/* ---- Captured output: notes + draw traces ----
**
** One funnel for every line the runtime emits for a stamped (capture)
** test case.  The line goes to the server as a NOTE frame — in fork
** mode that frame is durable in the pipe the moment write() returns, so
** the line survives even if the child segfaults right after.  The
** runner prints a failure's captured lines when it reports it. */

void hegel__emit_line (hegel_testcase * tc, const char * s)
{
  if (!tc->capture) return;
  hegel__send (tc, HEGEL_OP_NOTE, s, (uint32_t) strlen (s));
}

static void trace (hegel_testcase * tc, const char * fmt, ...)
  __attribute__ ((format (printf, 2, 3)));

static void trace (hegel_testcase * tc, const char * fmt, ...)
{
  if (!tc->capture || tc->silent) return;
  char small[256];
  int pre = snprintf (small, sizeof small, "Draw %ld: ", tc->draw_count);
  va_list ap;
  va_start (ap, fmt);
  int n = vsnprintf (small + pre, sizeof small - (size_t) pre, fmt, ap);
  va_end (ap);
  if (pre + n < (int) sizeof small) {
    hegel__emit_line (tc, small);
    return;
  }
  char * big = malloc ((size_t) (pre + n + 1));
  if (!big) return;
  memcpy (big, small, (size_t) pre);
  va_start (ap, fmt);
  vsnprintf (big + pre, (size_t) n + 1, fmt, ap);
  va_end (ap);
  hegel__emit_line (tc, big);
  free (big);
}

/* ---- Public primitive draws ---- */

static int64_t draw_integer (hegel_testcase * tc, int64_t min, int64_t max)
{
  if (!tc->silent) tc->draw_count++;
  hegel_buf r;
  hegel__buf_init (&r);
  call_ids (tc, HEGEL_OP_DRAW_INT, &r, 2, min, max);
  int64_t v = resp_i64 (&r);
  hegel__buf_free (&r);
  trace (tc, "%" PRId64, v);
  return v;
}

int hegel_draw_int (hegel_testcase * tc, int min_val, int max_val)
{
  return (int)draw_integer (tc, min_val, max_val);
}

int64_t hegel_draw_i64 (hegel_testcase * tc, int64_t min_val, int64_t max_val)
{
  return draw_integer (tc, min_val, max_val);
}

uint64_t hegel_draw_u64 (hegel_testcase * tc, uint64_t min_val, uint64_t max_val)
{
  if (!tc->silent) tc->draw_count++;
  hegel_buf r;
  hegel__buf_init (&r);
  call_ids (tc, HEGEL_OP_DRAW_U64, &r, 2, (int64_t) min_val, (int64_t) max_val);
  uint64_t v = (uint64_t) resp_i64 (&r);
  hegel__buf_free (&r);
  trace (tc, "%" PRIu64, v);
  return v;
}

size_t hegel_draw_usize (hegel_testcase * tc, size_t min_val, size_t max_val)
{
  return (size_t)hegel_draw_u64 (tc, min_val, max_val);
}

/* The plain draws (o == NULL) send HEGEL_OP_DRAW_FLOAT; with options it is
** HEGEL_OP_DRAW_FLOAT_WITH, the same payload with the options after the
** width.  Both answer one f64. */
static double draw_floating (hegel_testcase * tc, double min, double max, uint32_t width,
                             const hegel_float_options * o)
{
  if (!tc->silent) tc->draw_count++;
  struct __attribute__ ((packed)) float_req {
    double min, max;
    uint32_t width;
    uint8_t allow_nan;
    int8_t allow_infinity;
    uint8_t exclude_min, exclude_max;
  } p = { min, max, width, 0, 0, 0, 0 };
  uint32_t len = offsetof (struct float_req, allow_nan);
  uint8_t op = HEGEL_OP_DRAW_FLOAT;
  if (o) {
    p.allow_nan = o->allow_nan;
    p.allow_infinity = (int8_t) (o->allow_infinity > 0 ? 1 : o->allow_infinity < 0 ? -1 : 0);
    p.exclude_min = o->exclude_min;
    p.exclude_max = o->exclude_max;
    len = sizeof p;
    op = HEGEL_OP_DRAW_FLOAT_WITH;
  }
  hegel_buf r;
  hegel__buf_init (&r);
  hegel__call (tc, op, &p, len, &r, 0);
  double v = 0;
  if (r.len >= sizeof v) memcpy (&v, r.data, sizeof v);
  hegel__buf_free (&r);
  trace (tc, "%g", v);
  return v;
}

float hegel_draw_float (hegel_testcase * tc, float min_val, float max_val)
{
  return (float)draw_floating (tc, (double)min_val, (double)max_val, 32, NULL);
}

double hegel_draw_double (hegel_testcase * tc, double min_val, double max_val)
{
  return draw_floating (tc, min_val, max_val, 64, NULL);
}

float hegel_draw_float_with (hegel_testcase * tc, float min_val, float max_val,
                             const hegel_float_options * opts)
{
  return (float)draw_floating (tc, (double)min_val, (double)max_val, 32, opts);
}

double hegel_draw_double_with (hegel_testcase * tc, double min_val, double max_val,
                               const hegel_float_options * opts)
{
  return draw_floating (tc, min_val, max_val, 64, opts);
}

bool hegel_draw_bool (hegel_testcase * tc)
{
  if (!tc->silent) tc->draw_count++;
  double p = 0.5;
  hegel_buf r;
  hegel__buf_init (&r);
  hegel__call (tc, HEGEL_OP_DRAW_BOOL, &p, sizeof p, &r, 0);
  bool v = resp_u8 (&r) != 0;
  hegel__buf_free (&r);
  trace (tc, "%s", v ? "true" : "false");
  return v;
}

/* Copy a drawn string into the caller's buffer, capped. */
static int copy_out (const hegel_buf * r, void * buf, int cap, int nul_terminate)
{
  int room = nul_terminate ? (cap > 0 ? cap - 1 : 0) : (cap > 0 ? cap : 0);
  size_t n = r->len < (size_t) room ? r->len : (size_t) room;
  if (n) memcpy (buf, r->data, n);
  if (nul_terminate && cap > 0) ((char *) buf)[n] = '\0';
  return (int) n;
}

int hegel_draw_text (hegel_testcase * tc, int min_size, int max_size,
                     char * buf, int capacity)
{
  if (!tc->silent) tc->draw_count++;
  hegel_buf r;
  hegel__buf_init (&r);
  call_ids (tc, HEGEL_OP_DRAW_TEXT, &r, 2, min_size, max_size);
  int len = copy_out (&r, buf, capacity, 1);
  hegel__buf_free (&r);
  if (capacity > 0) trace (tc, "\"%s\"", buf);
  return len;
}

int hegel_draw_bytes (hegel_testcase * tc, int min_size, int max_size,
                      uint8_t * buf, int capacity)
{
  if (!tc->silent) tc->draw_count++;
  hegel_buf r;
  hegel__buf_init (&r);
  call_ids (tc, HEGEL_OP_DRAW_BYTES, &r, 2, min_size, max_size);
  int len = copy_out (&r, buf, capacity, 0);
  hegel__buf_free (&r);
  trace (tc, "<%d bytes>", len);
  return len;
}

int hegel_draw_regex (hegel_testcase * tc, const char * pattern,
                      char * buf, int capacity)
{
  if (!tc->silent) tc->draw_count++;
  hegel_buf r;
  hegel__buf_init (&r);
  hegel__call (tc, HEGEL_OP_DRAW_REGEX, pattern, (uint32_t) strlen (pattern), &r, 0);
  int len = copy_out (&r, buf, capacity, 1);
  hegel__buf_free (&r);
  if (capacity > 0) trace (tc, "\"%s\"", buf);
  return len;
}

/* ---- Value draws (dates, times, uuids, IPs, emails, URLs, domains) ----
**
** Each is one wire op (HEGEL_OP_DRAW_DATE..DRAW_DOMAIN); dates and times
** travel field by field (see hegel_internal.h), never as raw structs. */

static const hegel_date default_min_date = { 1, 1, 1 };
static const hegel_date default_max_date = { 9999, 12, 31 };
static const hegel_time default_min_time = { 0, 0, 0, 0 };
static const hegel_time default_max_time = { 23, 59, 59, 999999999 };

static void put_date (hegel_buf * b, const hegel_date * d)
{
  HEGEL_BUF_PUT (b, d->year);
  HEGEL_BUF_PUT (b, d->month);
  HEGEL_BUF_PUT (b, d->day);
}

static void put_time (hegel_buf * b, const hegel_time * t)
{
  HEGEL_BUF_PUT (b, t->hour);
  HEGEL_BUF_PUT (b, t->minute);
  HEGEL_BUF_PUT (b, t->second);
  HEGEL_BUF_PUT (b, t->nanosecond);
}

/* Read the next `n` response bytes at *off into `out` (zeros when short). */
static void resp_take (const hegel_buf * r, size_t * off, void * out, size_t n)
{
  if (*off + n <= r->len) memcpy (out, r->data + *off, n);
  else memset (out, 0, n);
  *off += n;
}

static hegel_date take_date (const hegel_buf * r, size_t * off)
{
  hegel_date d;
  memset (&d, 0, sizeof d);
  resp_take (r, off, &d.year, sizeof d.year);
  resp_take (r, off, &d.month, sizeof d.month);
  resp_take (r, off, &d.day, sizeof d.day);
  return d;
}

static hegel_time take_time (const hegel_buf * r, size_t * off)
{
  hegel_time t;
  memset (&t, 0, sizeof t);
  resp_take (r, off, &t.hour, sizeof t.hour);
  resp_take (r, off, &t.minute, sizeof t.minute);
  resp_take (r, off, &t.second, sizeof t.second);
  resp_take (r, off, &t.nanosecond, sizeof t.nanosecond);
  return t;
}

/* "YYYY-MM-DD" / "HH:MM:SS[.nnnnnnnnn]", as the Rust frontend formats them. */
static void fmt_date (char * s, size_t n, hegel_date d)
{
  snprintf (s, n, "%04" PRId32 "-%02u-%02u", d.year, d.month, d.day);
}

static void fmt_time (char * s, size_t n, hegel_time t)
{
  if (t.nanosecond) snprintf (s, n, "%02u:%02u:%02u.%09" PRIu32, t.hour, t.minute, t.second,
                              t.nanosecond);
  else snprintf (s, n, "%02u:%02u:%02u", t.hour, t.minute, t.second);
}

hegel_date hegel_draw_date (hegel_testcase * tc, const hegel_date * min,
                            const hegel_date * max)
{
  if (!tc->silent) tc->draw_count++;
  hegel_buf p, r;
  hegel__buf_init (&p);
  hegel__buf_init (&r);
  put_date (&p, min ? min : &default_min_date);
  put_date (&p, max ? max : &default_max_date);
  hegel__call (tc, HEGEL_OP_DRAW_DATE, p.data, (uint32_t) p.len, &r, 0);
  size_t off = 0;
  hegel_date v = take_date (&r, &off);
  hegel__buf_free (&p);
  hegel__buf_free (&r);
  char s[32];
  fmt_date (s, sizeof s, v);
  trace (tc, "%s", s);
  return v;
}

hegel_time hegel_draw_time (hegel_testcase * tc, const hegel_time * min,
                            const hegel_time * max)
{
  if (!tc->silent) tc->draw_count++;
  hegel_buf p, r;
  hegel__buf_init (&p);
  hegel__buf_init (&r);
  put_time (&p, min ? min : &default_min_time);
  put_time (&p, max ? max : &default_max_time);
  hegel__call (tc, HEGEL_OP_DRAW_TIME, p.data, (uint32_t) p.len, &r, 0);
  size_t off = 0;
  hegel_time v = take_time (&r, &off);
  hegel__buf_free (&p);
  hegel__buf_free (&r);
  char s[32];
  fmt_time (s, sizeof s, v);
  trace (tc, "%s", s);
  return v;
}

hegel_datetime hegel_draw_datetime (hegel_testcase * tc, const hegel_datetime * min,
                                    const hegel_datetime * max)
{
  if (!tc->silent) tc->draw_count++;
  hegel_buf p, r;
  hegel__buf_init (&p);
  hegel__buf_init (&r);
  put_date (&p, min ? &min->date : &default_min_date);
  put_time (&p, min ? &min->time : &default_min_time);
  put_date (&p, max ? &max->date : &default_max_date);
  put_time (&p, max ? &max->time : &default_max_time);
  hegel__call (tc, HEGEL_OP_DRAW_DATETIME, p.data, (uint32_t) p.len, &r, 0);
  size_t off = 0;
  hegel_datetime v;
  v.date = take_date (&r, &off);
  v.time = take_time (&r, &off);
  hegel__buf_free (&p);
  hegel__buf_free (&r);
  char ds[32], ts[32];
  fmt_date (ds, sizeof ds, v.date);
  fmt_time (ts, sizeof ts, v.time);
  trace (tc, "%sT%s", ds, ts);
  return v;
}

/* Fixed-size byte draws: uuid (u32 version payload), ipv4, ipv6. */
static void draw_fixed (hegel_testcase * tc, uint8_t op, const void * payload, uint32_t len,
                        uint8_t * out, size_t n)
{
  if (!tc->silent) tc->draw_count++;
  hegel_buf r;
  hegel__buf_init (&r);
  hegel__call (tc, op, payload, len, &r, 0);
  size_t off = 0;
  resp_take (&r, &off, out, n);
  hegel__buf_free (&r);
}

hegel_uuid hegel_draw_uuid (hegel_testcase * tc, int version)
{
  hegel_uuid u;
  /* Out-of-range versions go to the server as-is, which rejects them. */
  uint32_t v = version < 0 ? UINT32_MAX : (uint32_t) version;
  draw_fixed (tc, HEGEL_OP_DRAW_UUID, &v, sizeof v, u.bytes, sizeof u.bytes);
  const uint8_t * b = u.bytes;
  trace (tc, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
         b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7],
         b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
  return u;
}

hegel_ipv4 hegel_draw_ipv4 (hegel_testcase * tc)
{
  hegel_ipv4 a;
  draw_fixed (tc, HEGEL_OP_DRAW_IPV4, NULL, 0, a.bytes, sizeof a.bytes);
  trace (tc, "%u.%u.%u.%u", a.bytes[0], a.bytes[1], a.bytes[2], a.bytes[3]);
  return a;
}

hegel_ipv6 hegel_draw_ipv6 (hegel_testcase * tc)
{
  hegel_ipv6 a;
  draw_fixed (tc, HEGEL_OP_DRAW_IPV6, NULL, 0, a.bytes, sizeof a.bytes);
  const uint8_t * b = a.bytes;
  trace (tc, "%x:%x:%x:%x:%x:%x:%x:%x",
         (b[0] << 8) | b[1], (b[2] << 8) | b[3], (b[4] << 8) | b[5], (b[6] << 8) | b[7],
         (b[8] << 8) | b[9], (b[10] << 8) | b[11], (b[12] << 8) | b[13], (b[14] << 8) | b[15]);
  return a;
}

static int draw_value_string (hegel_testcase * tc, uint8_t op, const void * payload,
                              uint32_t len, char * buf, int capacity)
{
  if (!tc->silent) tc->draw_count++;
  hegel_buf r;
  hegel__buf_init (&r);
  hegel__call (tc, op, payload, len, &r, 0);
  int n = copy_out (&r, buf, capacity, 1);
  hegel__buf_free (&r);
  if (capacity > 0) trace (tc, "\"%s\"", buf);
  return n;
}

int hegel_draw_email (hegel_testcase * tc, char * buf, int capacity)
{
  return draw_value_string (tc, HEGEL_OP_DRAW_EMAIL, NULL, 0, buf, capacity);
}

int hegel_draw_url (hegel_testcase * tc, char * buf, int capacity)
{
  return draw_value_string (tc, HEGEL_OP_DRAW_URL, NULL, 0, buf, capacity);
}

char * hegel_draw_url_alloc (hegel_testcase * tc)
{
  if (!tc->silent) tc->draw_count++;
  hegel_buf r;
  hegel__buf_init (&r);
  hegel__call (tc, HEGEL_OP_DRAW_URL, NULL, 0, &r, 0);
  char * s = hegel_alloc (tc, r.len + 1);   /* zeroed: the NUL is there */
  if (r.len) memcpy (s, r.data, r.len);
  hegel__buf_free (&r);
  trace (tc, "\"%s\"", s);
  return s;
}

int hegel_draw_domain (hegel_testcase * tc, int max_length, char * buf, int capacity)
{
  /* 0 = the engine default, 255; out-of-range lengths go to the server
  ** as-is, which rejects them. */
  uint64_t m = max_length == 0 ? 255 : max_length < 0 ? 0 : (uint64_t) max_length;
  return draw_value_string (tc, HEGEL_OP_DRAW_DOMAIN, &m, sizeof m, buf, capacity);
}

/* ---- Temporal draws with options, validators, formatters ----
**
** Seven ops (HEGEL_OP_DRAW_DATE_WITH..DRAW_SPAN), each used three ways:
** the draw sends the op with its arguments; the validator sends the same
** arguments under HEGEL_OP_VALIDATE; the formatter sends a value, encoded
** as the draw's response is, under HEGEL_OP_FORMAT.  So each type has one
** args_* function (the draw's payload) and one put_ / take_ pair (the
** value).  Values travel field by field, like dates and times. */

static const hegel_timestamp default_min_timestamp = { -62135596800LL, 0 };
static const hegel_timestamp default_max_timestamp = { 253402300799LL, 999999999 };
static const hegel_duration  default_min_duration = { INT64_MIN, -999999999 };
static const hegel_duration  default_max_duration = { INT64_MAX, 999999999 };

static void put_timestamp (hegel_buf * b, const hegel_timestamp * v)
{
  HEGEL_BUF_PUT (b, v->second);
  HEGEL_BUF_PUT (b, v->nanosecond);
}

static void put_offset (hegel_buf * b, const hegel_offset * v)
{
  uint8_t known = v->known;
  HEGEL_BUF_PUT (b, v->seconds);
  HEGEL_BUF_PUT (b, known);
}

static void put_duration (hegel_buf * b, const hegel_duration * v)
{
  HEGEL_BUF_PUT (b, v->seconds);
  HEGEL_BUF_PUT (b, v->nanoseconds);
}

static void put_span (hegel_buf * b, const hegel_span * v)
{
  HEGEL_BUF_PUT (b, v->years);
  HEGEL_BUF_PUT (b, v->months);
  HEGEL_BUF_PUT (b, v->weeks);
  HEGEL_BUF_PUT (b, v->days);
  HEGEL_BUF_PUT (b, v->hours);
  HEGEL_BUF_PUT (b, v->minutes);
  HEGEL_BUF_PUT (b, v->seconds);
  HEGEL_BUF_PUT (b, v->milliseconds);
  HEGEL_BUF_PUT (b, v->microseconds);
  HEGEL_BUF_PUT (b, v->nanoseconds);
}

static hegel_timestamp take_timestamp (const hegel_buf * r, size_t * off)
{
  hegel_timestamp v;
  memset (&v, 0, sizeof v);
  resp_take (r, off, &v.second, sizeof v.second);
  resp_take (r, off, &v.nanosecond, sizeof v.nanosecond);
  return v;
}

static hegel_offset take_offset (const hegel_buf * r, size_t * off)
{
  hegel_offset v;
  uint8_t known = 0;
  memset (&v, 0, sizeof v);
  resp_take (r, off, &v.seconds, sizeof v.seconds);
  resp_take (r, off, &known, sizeof known);
  v.known = known != 0;
  return v;
}

static hegel_duration take_duration (const hegel_buf * r, size_t * off)
{
  hegel_duration v;
  memset (&v, 0, sizeof v);
  resp_take (r, off, &v.seconds, sizeof v.seconds);
  resp_take (r, off, &v.nanoseconds, sizeof v.nanoseconds);
  return v;
}

static hegel_span take_span (const hegel_buf * r, size_t * off)
{
  hegel_span v;
  memset (&v, 0, sizeof v);
  resp_take (r, off, &v.years, sizeof v.years);
  resp_take (r, off, &v.months, sizeof v.months);
  resp_take (r, off, &v.weeks, sizeof v.weeks);
  resp_take (r, off, &v.days, sizeof v.days);
  resp_take (r, off, &v.hours, sizeof v.hours);
  resp_take (r, off, &v.minutes, sizeof v.minutes);
  resp_take (r, off, &v.seconds, sizeof v.seconds);
  resp_take (r, off, &v.milliseconds, sizeof v.milliseconds);
  resp_take (r, off, &v.microseconds, sizeof v.microseconds);
  resp_take (r, off, &v.nanoseconds, sizeof v.nanoseconds);
  return v;
}

/* The payload of each draw op (hegel_internal.h); NULL = the defaults. */

static void args_date (hegel_buf * p, const hegel_date * min, const hegel_date * max,
                       const hegel_date_options * o)
{
  uint32_t weekdays = o ? o->weekdays : 0, months = o ? o->months : 0;
  put_date (p, min ? min : &default_min_date);
  put_date (p, max ? max : &default_max_date);
  HEGEL_BUF_PUT (p, weekdays);
  HEGEL_BUF_PUT (p, months);
}

static void put_precision (hegel_buf * p, const hegel_time_options * o)
{
  uint32_t precision = o ? o->precision : HEGEL_PRECISION_NANOSECONDS;
  HEGEL_BUF_PUT (p, precision);
}

static void args_time (hegel_buf * p, const hegel_time * min, const hegel_time * max,
                       const hegel_time_options * o)
{
  put_time (p, min ? min : &default_min_time);
  put_time (p, max ? max : &default_max_time);
  put_precision (p, o);
}

static void args_datetime (hegel_buf * p, const hegel_datetime * min,
                           const hegel_datetime * max, const hegel_time_options * o)
{
  put_date (p, min ? &min->date : &default_min_date);
  put_time (p, min ? &min->time : &default_min_time);
  put_date (p, max ? &max->date : &default_max_date);
  put_time (p, max ? &max->time : &default_max_time);
  put_precision (p, o);
}

static void args_timestamp (hegel_buf * p, const hegel_timestamp * min,
                            const hegel_timestamp * max, const hegel_time_options * o)
{
  put_timestamp (p, min ? min : &default_min_timestamp);
  put_timestamp (p, max ? max : &default_max_timestamp);
  put_precision (p, o);
}

static void args_offset (hegel_buf * p, int32_t min_seconds, int32_t max_seconds,
                         const hegel_offset_options * o)
{
  uint32_t granularity = o ? o->granularity : HEGEL_OFFSET_SECONDS;
  uint8_t allow_unknown = o && o->allow_unknown;
  HEGEL_BUF_PUT (p, min_seconds);
  HEGEL_BUF_PUT (p, max_seconds);
  HEGEL_BUF_PUT (p, granularity);
  HEGEL_BUF_PUT (p, allow_unknown);
}

static void args_duration (hegel_buf * p, const hegel_duration * min,
                           const hegel_duration * max, const hegel_time_options * o)
{
  put_duration (p, min ? min : &default_min_duration);
  put_duration (p, max ? max : &default_max_duration);
  put_precision (p, o);
}

static void args_span (hegel_buf * p, const hegel_span_spec * spec)
{
  /* NULL: every unit within +-INT64_MAX, one sign (hegel-rust's spans ()). */
  static const hegel_span_spec any = {
    .units = HEGEL_SPAN_UNIT_ALL,
    .min = { -INT64_MAX, -INT64_MAX, -INT64_MAX, -INT64_MAX, -INT64_MAX,
             -INT64_MAX, -INT64_MAX, -INT64_MAX, -INT64_MAX, -INT64_MAX },
    .max = { INT64_MAX, INT64_MAX, INT64_MAX, INT64_MAX, INT64_MAX,
             INT64_MAX, INT64_MAX, INT64_MAX, INT64_MAX, INT64_MAX }
  };
  if (!spec) spec = &any;
  HEGEL_BUF_PUT (p, spec->sign);
  HEGEL_BUF_PUT (p, spec->units);
  put_span (p, &spec->min);
  put_span (p, &spec->max);
}

/* HEGEL_OP_VALIDATE / HEGEL_OP_FORMAT: `op` names the draw, `body` is
** that draw's payload / value. */
static void call_about (hegel_testcase * tc, uint8_t request, uint8_t op,
                        const hegel_buf * body, hegel_buf * r)
{
  hegel_buf q;
  hegel__buf_init (&q);
  HEGEL_BUF_PUT (&q, op);
  hegel__buf_put (&q, body->data, body->len);
  hegel__call (tc, request, q.data, (uint32_t) q.len, r, 0);
  hegel__buf_free (&q);
}

/* Would draw `op` accept the arguments in `p`?  Frees `p`. */
static bool validate_args (hegel_testcase * tc, uint8_t op, hegel_buf * p, char * why,
                           int capacity)
{
  hegel_buf r;
  hegel__buf_init (&r);
  call_about (tc, HEGEL_OP_VALIDATE, op, p, &r);
  bool ok = resp_u8 (&r) != 0;
  if (capacity > 0) {
    size_t n = r.len > 1 ? r.len - 1 : 0;
    if (n > (size_t) capacity - 1) n = (size_t) capacity - 1;
    if (n) memcpy (why, r.data + 1, n);
    why[n] = '\0';
  }
  hegel__buf_free (&r);
  hegel__buf_free (p);
  return ok;
}

/* The engine's text for the value in `v` (as draw `op` answers it). */
static int format_value (hegel_testcase * tc, uint8_t op, const hegel_buf * v, char * buf,
                         int capacity)
{
  hegel_buf r;
  hegel__buf_init (&r);
  call_about (tc, HEGEL_OP_FORMAT, op, v, &r);
  int n = copy_out (&r, buf, capacity, 1);
  hegel__buf_free (&r);
  return n;
}

/* format_value for a public formatter: frees `v`. */
static int format_owned (hegel_testcase * tc, uint8_t op, hegel_buf * v, char * buf,
                         int capacity)
{
  int n = format_value (tc, op, v, buf, capacity);
  hegel__buf_free (v);
  return n;
}

/* Send draw `op` with the arguments in `p` (freed); the value comes back
** in `r`, and is traced as the engine prints it (a second request, made
** only for the few cases whose output is kept). */
static void draw_temporal (hegel_testcase * tc, uint8_t op, hegel_buf * p, hegel_buf * r)
{
  if (!tc->silent) tc->draw_count++;
  hegel__buf_init (r);
  hegel__call (tc, op, p->data, (uint32_t) p->len, r, 0);
  hegel__buf_free (p);
  if (tc->capture && !tc->silent) {
    char s[HEGEL_FORMAT_MAX];
    format_value (tc, op, r, s, sizeof s);
    trace (tc, "%s", s);
  }
}

hegel_date hegel_draw_date_with (hegel_testcase * tc, const hegel_date * min,
                                 const hegel_date * max, const hegel_date_options * opts)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  args_date (&p, min, max, opts);
  draw_temporal (tc, HEGEL_OP_DRAW_DATE_WITH, &p, &r);
  size_t off = 0;
  hegel_date v = take_date (&r, &off);
  hegel__buf_free (&r);
  return v;
}

hegel_time hegel_draw_time_with (hegel_testcase * tc, const hegel_time * min,
                                 const hegel_time * max, const hegel_time_options * opts)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  args_time (&p, min, max, opts);
  draw_temporal (tc, HEGEL_OP_DRAW_TIME_WITH, &p, &r);
  size_t off = 0;
  hegel_time v = take_time (&r, &off);
  hegel__buf_free (&r);
  return v;
}

hegel_datetime hegel_draw_datetime_with (hegel_testcase * tc, const hegel_datetime * min,
                                         const hegel_datetime * max,
                                         const hegel_time_options * opts)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  args_datetime (&p, min, max, opts);
  draw_temporal (tc, HEGEL_OP_DRAW_DATETIME_WITH, &p, &r);
  size_t off = 0;
  hegel_datetime v;
  v.date = take_date (&r, &off);
  v.time = take_time (&r, &off);
  hegel__buf_free (&r);
  return v;
}

hegel_timestamp hegel_draw_timestamp_with (hegel_testcase * tc, const hegel_timestamp * min,
                                           const hegel_timestamp * max,
                                           const hegel_time_options * opts)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  args_timestamp (&p, min, max, opts);
  draw_temporal (tc, HEGEL_OP_DRAW_TIMESTAMP, &p, &r);
  size_t off = 0;
  hegel_timestamp v = take_timestamp (&r, &off);
  hegel__buf_free (&r);
  return v;
}

hegel_timestamp hegel_draw_timestamp (hegel_testcase * tc, const hegel_timestamp * min,
                                      const hegel_timestamp * max)
{
  return hegel_draw_timestamp_with (tc, min, max, NULL);
}

hegel_offset hegel_draw_offset_with (hegel_testcase * tc, int32_t min_seconds,
                                     int32_t max_seconds, const hegel_offset_options * opts)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  args_offset (&p, min_seconds, max_seconds, opts);
  draw_temporal (tc, HEGEL_OP_DRAW_OFFSET, &p, &r);
  size_t off = 0;
  hegel_offset v = take_offset (&r, &off);
  hegel__buf_free (&r);
  return v;
}

hegel_offset hegel_draw_offset (hegel_testcase * tc, int32_t min_seconds, int32_t max_seconds)
{
  return hegel_draw_offset_with (tc, min_seconds, max_seconds, NULL);
}

hegel_duration hegel_draw_duration_with (hegel_testcase * tc, const hegel_duration * min,
                                         const hegel_duration * max,
                                         const hegel_time_options * opts)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  args_duration (&p, min, max, opts);
  draw_temporal (tc, HEGEL_OP_DRAW_DURATION, &p, &r);
  size_t off = 0;
  hegel_duration v = take_duration (&r, &off);
  hegel__buf_free (&r);
  return v;
}

hegel_duration hegel_draw_duration (hegel_testcase * tc, const hegel_duration * min,
                                    const hegel_duration * max)
{
  return hegel_draw_duration_with (tc, min, max, NULL);
}

hegel_span hegel_draw_span (hegel_testcase * tc, const hegel_span_spec * spec)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  args_span (&p, spec);
  draw_temporal (tc, HEGEL_OP_DRAW_SPAN, &p, &r);
  size_t off = 0;
  hegel_span v = take_span (&r, &off);
  hegel__buf_free (&r);
  return v;
}

bool hegel_validate_date (hegel_testcase * tc, const hegel_date * min, const hegel_date * max,
                          const hegel_date_options * opts, char * why, int capacity)
{
  hegel_buf p;
  hegel__buf_init (&p);
  args_date (&p, min, max, opts);
  return validate_args (tc, HEGEL_OP_DRAW_DATE_WITH, &p, why, capacity);
}

bool hegel_validate_time (hegel_testcase * tc, const hegel_time * min, const hegel_time * max,
                          const hegel_time_options * opts, char * why, int capacity)
{
  hegel_buf p;
  hegel__buf_init (&p);
  args_time (&p, min, max, opts);
  return validate_args (tc, HEGEL_OP_DRAW_TIME_WITH, &p, why, capacity);
}

bool hegel_validate_datetime (hegel_testcase * tc, const hegel_datetime * min,
                              const hegel_datetime * max, const hegel_time_options * opts,
                              char * why, int capacity)
{
  hegel_buf p;
  hegel__buf_init (&p);
  args_datetime (&p, min, max, opts);
  return validate_args (tc, HEGEL_OP_DRAW_DATETIME_WITH, &p, why, capacity);
}

bool hegel_validate_timestamp (hegel_testcase * tc, const hegel_timestamp * min,
                               const hegel_timestamp * max, const hegel_time_options * opts,
                               char * why, int capacity)
{
  hegel_buf p;
  hegel__buf_init (&p);
  args_timestamp (&p, min, max, opts);
  return validate_args (tc, HEGEL_OP_DRAW_TIMESTAMP, &p, why, capacity);
}

bool hegel_validate_offset (hegel_testcase * tc, int32_t min_seconds, int32_t max_seconds,
                            const hegel_offset_options * opts, char * why, int capacity)
{
  hegel_buf p;
  hegel__buf_init (&p);
  args_offset (&p, min_seconds, max_seconds, opts);
  return validate_args (tc, HEGEL_OP_DRAW_OFFSET, &p, why, capacity);
}

bool hegel_validate_duration (hegel_testcase * tc, const hegel_duration * min,
                              const hegel_duration * max, const hegel_time_options * opts,
                              char * why, int capacity)
{
  hegel_buf p;
  hegel__buf_init (&p);
  args_duration (&p, min, max, opts);
  return validate_args (tc, HEGEL_OP_DRAW_DURATION, &p, why, capacity);
}

bool hegel_validate_span (hegel_testcase * tc, const hegel_span_spec * spec, char * why,
                          int capacity)
{
  hegel_buf p;
  hegel__buf_init (&p);
  args_span (&p, spec);
  return validate_args (tc, HEGEL_OP_DRAW_SPAN, &p, why, capacity);
}

int hegel_format_date (hegel_testcase * tc, hegel_date value, char * buf, int capacity)
{
  hegel_buf v;
  hegel__buf_init (&v);
  put_date (&v, &value);
  return format_owned (tc, HEGEL_OP_DRAW_DATE_WITH, &v, buf, capacity);
}

int hegel_format_time (hegel_testcase * tc, hegel_time value, char * buf, int capacity)
{
  hegel_buf v;
  hegel__buf_init (&v);
  put_time (&v, &value);
  return format_owned (tc, HEGEL_OP_DRAW_TIME_WITH, &v, buf, capacity);
}

int hegel_format_datetime (hegel_testcase * tc, hegel_datetime value, char * buf, int capacity)
{
  hegel_buf v;
  hegel__buf_init (&v);
  put_date (&v, &value.date);
  put_time (&v, &value.time);
  return format_owned (tc, HEGEL_OP_DRAW_DATETIME_WITH, &v, buf, capacity);
}

int hegel_format_timestamp (hegel_testcase * tc, hegel_timestamp value, char * buf,
                            int capacity)
{
  hegel_buf v;
  hegel__buf_init (&v);
  put_timestamp (&v, &value);
  return format_owned (tc, HEGEL_OP_DRAW_TIMESTAMP, &v, buf, capacity);
}

int hegel_format_offset (hegel_testcase * tc, hegel_offset value, char * buf, int capacity)
{
  hegel_buf v;
  hegel__buf_init (&v);
  put_offset (&v, &value);
  return format_owned (tc, HEGEL_OP_DRAW_OFFSET, &v, buf, capacity);
}

int hegel_format_duration (hegel_testcase * tc, hegel_duration value, char * buf, int capacity)
{
  hegel_buf v;
  hegel__buf_init (&v);
  put_duration (&v, &value);
  return format_owned (tc, HEGEL_OP_DRAW_DURATION, &v, buf, capacity);
}

int hegel_format_span (hegel_testcase * tc, const hegel_span * value, char * buf, int capacity)
{
  hegel_buf v;
  hegel__buf_init (&v);
  put_span (&v, value);
  return format_owned (tc, HEGEL_OP_DRAW_SPAN, &v, buf, capacity);
}

/* ---- Antithesis fault pause ---- */

void hegel_pause_faults (hegel_testcase * tc)
{
  hegel__call (tc, HEGEL_OP_PAUSE_FAULTS, NULL, 0, NULL, 0);
}

void hegel_unpause_faults (hegel_testcase * tc)
{
  hegel__call (tc, HEGEL_OP_UNPAUSE_FAULTS, NULL, 0, NULL, 0);
}

/* ---- Time zones: draws, validators, the zoned formatter, queries ----
**
** Three draw ops (HEGEL_OP_DRAW_TIMEZONE, DRAW_ZONED, DRAW_ZONED_FOR_ZONE)
** on the pattern of the temporal ones: args_timezone and args_zoned are
** the two specs' payloads, sent with the draw or under HEGEL_OP_VALIDATE;
** a zoned value goes to HEGEL_OP_FORMAT as DRAW_ZONED answers it, the zone
** name last.  A zone source is its handle's number and nothing more on
** this side: the sources themselves are the server's (hegel_server.c,
** "Zone sources"). */

static void put_lstr (hegel_buf * b, const char * s);

/* The bytes [p, p + n) as a C string owned by the test case. */
static char * case_string (hegel_testcase * tc, const uint8_t * p, size_t n)
{
  char * s = hegel_alloc (tc, n + 1);   /* zeroed: the NUL is there */
  if (n) memcpy (s, p, n);
  return s;
}

/* hegel__call for a request that may be large (a list of zone names) and
** may escape (STOP, ASSUME, a health failure): the payload is handed to
** the test case first, so that a nofork escape does not leak it. */
static void call_owned (hegel_testcase * tc, uint8_t op, hegel_buf * p, hegel_buf * r)
{
  uint32_t n = (uint32_t) p->len;
  uint8_t * q = hegel_alloc (tc, p->len + 1);
  if (n) memcpy (q, p->data, n);
  hegel__buf_free (p);
  hegel__call (tc, op, q, n, r, 0);
  hegel_free (tc, q);
}

static void args_timezone (hegel_testcase * tc, hegel_buf * p, const hegel_timezone_spec * s)
{
  static const hegel_timezone_spec any;
  if (!s) s = &any;
  if (s->n_names && !s->names) {
    hegel__buf_free (p);
    escape_health (tc, "hegel-c: hegel_timezone_spec: n_names without names");
  }
  uint8_t flags = (uint8_t) ((s->no_links ? HEGEL_TZSPEC_NO_LINKS : 0)
                             | (s->legacy ? HEGEL_TZSPEC_LEGACY : 0)
                             | (s->unknown ? HEGEL_TZSPEC_UNKNOWN : 0)
                             | (s->opaque ? HEGEL_TZSPEC_OPAQUE : 0)
                             | (s->names ? HEGEL_TZSPEC_NAMES : 0));
  uint32_t n = s->names ? (uint32_t) s->n_names : 0;
  HEGEL_BUF_PUT (p, s->source.id);
  HEGEL_BUF_PUT (p, flags);
  HEGEL_BUF_PUT (p, n);
  for (uint32_t i = 0; i < n; i++) {
    if (!s->names[i]) {
      hegel__buf_free (p);
      escape_health (tc, "hegel-c: hegel_timezone_spec: a NULL zone name in names");
    }
    put_lstr (p, s->names[i]);
  }
}

static void args_zoned (hegel_buf * p, const hegel_zoned_spec * s)
{
  static const hegel_zoned_spec any;
  if (!s) s = &any;
  /* Wall-clock bounds unless only instant bounds were given: no bound at
  ** all means the wall-clock range of hegel_draw_datetime, not the
  ** engine's (years -999999..999999).  Both kinds go through as given,
  ** for the engine to refuse. */
  bool instant = s->instant_min || s->instant_max;
  bool civil = s->civil_min || s->civil_max || !instant;
  uint8_t bounds = (uint8_t) ((civil ? 1 : 0) | (instant ? 2 : 0));
  HEGEL_BUF_PUT (p, bounds);
  put_date (p, s->civil_min ? &s->civil_min->date : &default_min_date);
  put_time (p, s->civil_min ? &s->civil_min->time : &default_min_time);
  put_date (p, s->civil_max ? &s->civil_max->date : &default_max_date);
  put_time (p, s->civil_max ? &s->civil_max->time : &default_max_time);
  put_timestamp (p, s->instant_min ? s->instant_min : &default_min_timestamp);
  put_timestamp (p, s->instant_max ? s->instant_max : &default_max_timestamp);
  HEGEL_BUF_PUT (p, s->precision);
  HEGEL_BUF_PUT (p, s->imaginary);
  HEGEL_BUF_PUT (p, s->ambiguous);
}

/* A "zoned" (hegel_internal.h) without its zone name, both ways. */
static void put_zoned (hegel_buf * b, const hegel_zoned_datetime * v)
{
  uint8_t fold = v->fold;
  put_date (b, &v->civil.date);
  put_time (b, &v->civil.time);
  put_offset (b, &v->offset);
  HEGEL_BUF_PUT (b, fold);
  HEGEL_BUF_PUT (b, v->kind);
  HEGEL_BUF_PUT (b, v->offset_before);
  HEGEL_BUF_PUT (b, v->offset_after);
  put_timestamp (b, &v->timestamp);
}

static hegel_zoned_datetime take_zoned (const hegel_buf * r, size_t * off)
{
  hegel_zoned_datetime v;
  uint8_t fold = 0;
  memset (&v, 0, sizeof v);
  v.civil.date = take_date (r, off);
  v.civil.time = take_time (r, off);
  v.offset = take_offset (r, off);
  resp_take (r, off, &fold, sizeof fold);
  v.fold = fold != 0;
  resp_take (r, off, &v.kind, sizeof v.kind);
  resp_take (r, off, &v.offset_before, sizeof v.offset_before);
  resp_take (r, off, &v.offset_after, sizeof v.offset_after);
  v.timestamp = take_timestamp (r, off);
  return v;
}

/* "Draw N:" for a zoned datetime, as the engine prints it. */
static void trace_zoned (hegel_testcase * tc, const hegel_zoned_datetime * v)
{
  if (!tc->capture || tc->silent) return;
  char s[HEGEL_FORMAT_MAX];
  hegel_format_zoned_datetime (tc, v, s, sizeof s);
  trace (tc, "%s", s);
}

char * hegel_draw_timezone (hegel_testcase * tc, const hegel_timezone_spec * spec)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  args_timezone (tc, &p, spec);
  if (!tc->silent) tc->draw_count++;
  hegel__buf_init (&r);
  call_owned (tc, HEGEL_OP_DRAW_TIMEZONE, &p, &r);
  char * name = case_string (tc, r.data, r.len);
  hegel__buf_free (&r);
  trace (tc, "%s", name);
  return name;
}

hegel_zoned_datetime hegel_draw_zoned_datetime (hegel_testcase * tc,
                                                const hegel_timezone_spec * zones,
                                                const hegel_zoned_spec * spec)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  args_timezone (tc, &p, zones);
  args_zoned (&p, spec);
  if (!tc->silent) tc->draw_count++;
  hegel__buf_init (&r);
  call_owned (tc, HEGEL_OP_DRAW_ZONED, &p, &r);
  size_t off = 0;
  hegel_zoned_datetime v = take_zoned (&r, &off);
  v.zone = case_string (tc, r.data + (off < r.len ? off : r.len), off < r.len ? r.len - off : 0);
  hegel__buf_free (&r);
  trace_zoned (tc, &v);
  return v;
}

hegel_zoned_datetime hegel_draw_zoned_datetime_for_zone (hegel_testcase * tc,
                                                         hegel_zone_source source,
                                                         const char * zone,
                                                         const hegel_zoned_spec * spec)
{
  if (!zone) escape_health (tc, "hegel-c: hegel_draw_zoned_datetime_for_zone with a NULL zone");
  hegel_buf p, r;
  hegel__buf_init (&p);
  HEGEL_BUF_PUT (&p, source.id);
  put_lstr (&p, zone);
  args_zoned (&p, spec);
  if (!tc->silent) tc->draw_count++;
  hegel__buf_init (&r);
  call_owned (tc, HEGEL_OP_DRAW_ZONED_FOR_ZONE, &p, &r);
  size_t off = 0;
  hegel_zoned_datetime v = take_zoned (&r, &off);
  v.zone = case_string (tc, (const uint8_t *) zone, strlen (zone));
  hegel__buf_free (&r);
  trace_zoned (tc, &v);
  return v;
}

bool hegel_validate_timezone (hegel_testcase * tc, const hegel_timezone_spec * spec,
                              char * why, int capacity)
{
  hegel_buf p;
  hegel__buf_init (&p);
  args_timezone (tc, &p, spec);
  return validate_args (tc, HEGEL_OP_DRAW_TIMEZONE, &p, why, capacity);
}

bool hegel_validate_zoned_datetime (hegel_testcase * tc, const hegel_timezone_spec * zones,
                                    const hegel_zoned_spec * spec, char * why, int capacity)
{
  hegel_buf p;
  hegel__buf_init (&p);
  args_timezone (tc, &p, zones);
  args_zoned (&p, spec);
  return validate_args (tc, HEGEL_OP_DRAW_ZONED, &p, why, capacity);
}

int hegel_format_zoned_datetime (hegel_testcase * tc, const hegel_zoned_datetime * value,
                                 char * buf, int capacity)
{
  if (!value->zone) escape_health (tc, "hegel-c: hegel_format_zoned_datetime: NULL zone name");
  /* Not format_value: this formatter can refuse its value (a bad kind). */
  uint8_t op = HEGEL_OP_DRAW_ZONED;
  hegel_buf q, r;
  hegel__buf_init (&q);
  HEGEL_BUF_PUT (&q, op);
  put_zoned (&q, value);
  hegel__buf_put (&q, value->zone, strlen (value->zone));
  hegel__buf_init (&r);
  call_owned (tc, HEGEL_OP_FORMAT, &q, &r);
  int n = copy_out (&r, buf, capacity, 1);
  hegel__buf_free (&r);
  return n;
}

/* A query: `p` is its payload after the source, `name` (when not NULL) the
** zone asked about, which ends the payload.  Frees `p`. */
static void zone_query (hegel_testcase * tc, uint8_t op, const char * fn,
                        hegel_zone_source source, hegel_buf * p, const char * name,
                        hegel_buf * r)
{
  if (fn && !name) {
    char msg[128];
    hegel__buf_free (p);
    snprintf (msg, sizeof msg, "hegel-c: %s with a NULL zone name", fn);
    escape_health (tc, msg);
  }
  hegel_buf q;
  hegel__buf_init (&q);
  HEGEL_BUF_PUT (&q, source.id);
  hegel__buf_put (&q, p->data, p->len);
  if (name) hegel__buf_put (&q, name, strlen (name));
  hegel__buf_free (p);
  hegel__buf_init (r);
  call_owned (tc, op, &q, r);
}

int hegel_tzdb_version (hegel_testcase * tc, char * buf, int capacity)
{
  hegel_buf r;
  hegel__buf_init (&r);
  hegel__call (tc, HEGEL_OP_TZDB_VERSION, NULL, 0, &r, 0);
  int n = copy_out (&r, buf, capacity, 1);
  hegel__buf_free (&r);
  return n;
}

hegel_zone_info hegel_timezone_info_in (hegel_testcase * tc, hegel_zone_source source,
                                        const char * name)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  zone_query (tc, HEGEL_OP_TZ_INFO, "hegel_timezone_info", source, &p, name, &r);
  hegel_zone_info v;
  uint8_t known = 0, is_link = 0;
  size_t off = 0;
  memset (&v, 0, sizeof v);
  resp_take (&r, &off, &known, sizeof known);
  resp_take (&r, &off, &is_link, sizeof is_link);
  resp_take (&r, &off, &v.rank, sizeof v.rank);
  resp_take (&r, &off, &v.tags, sizeof v.tags);
  v.known = known != 0;
  v.is_link = is_link != 0;
  v.primary_name = case_string (tc, r.data + (off < r.len ? off : r.len),
                                off < r.len ? r.len - off : 0);
  hegel__buf_free (&r);
  return v;
}

hegel_zone_info hegel_timezone_info (hegel_testcase * tc, const char * name)
{
  return hegel_timezone_info_in (tc, (hegel_zone_source){ 0 }, name);
}

hegel_zone_resolution hegel_timezone_resolve_in (hegel_testcase * tc, hegel_zone_source source,
                                                 const char * name, hegel_datetime civil)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  put_date (&p, &civil.date);
  put_time (&p, &civil.time);
  zone_query (tc, HEGEL_OP_TZ_RESOLVE, "hegel_timezone_resolve", source, &p, name, &r);
  hegel_zone_resolution v;
  size_t off = 0;
  memset (&v, 0, sizeof v);
  resp_take (&r, &off, &v.kind, sizeof v.kind);
  resp_take (&r, &off, &v.offset_before, sizeof v.offset_before);
  resp_take (&r, &off, &v.offset_after, sizeof v.offset_after);
  v.offset = take_offset (&r, &off);
  v.timestamp = take_timestamp (&r, &off);
  hegel__buf_free (&r);
  return v;
}

hegel_zone_resolution hegel_timezone_resolve (hegel_testcase * tc, const char * name,
                                              hegel_datetime civil)
{
  return hegel_timezone_resolve_in (tc, (hegel_zone_source){ 0 }, name, civil);
}

hegel_zone_offset hegel_timezone_offset_at_in (hegel_testcase * tc, hegel_zone_source source,
                                               const char * name, hegel_timestamp at)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  put_timestamp (&p, &at);
  zone_query (tc, HEGEL_OP_TZ_OFFSET_AT, "hegel_timezone_offset_at", source, &p, name, &r);
  hegel_zone_offset v;
  uint8_t is_dst = 0;
  size_t off = 0;
  memset (&v, 0, sizeof v);
  v.offset = take_offset (&r, &off);
  resp_take (&r, &off, &is_dst, sizeof is_dst);
  v.is_dst = is_dst != 0;
  v.abbreviation = case_string (tc, r.data + (off < r.len ? off : r.len),
                                off < r.len ? r.len - off : 0);
  hegel__buf_free (&r);
  return v;
}

hegel_zone_offset hegel_timezone_offset_at (hegel_testcase * tc, const char * name,
                                            hegel_timestamp at)
{
  return hegel_timezone_offset_at_in (tc, (hegel_zone_source){ 0 }, name, at);
}

int hegel_zone_source_version (hegel_testcase * tc, hegel_zone_source source, char * buf,
                               int capacity)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  zone_query (tc, HEGEL_OP_ZSRC_VERSION, NULL, source, &p, NULL, &r);
  int n = copy_out (&r, buf, capacity, 1);
  hegel__buf_free (&r);
  return n;
}

size_t hegel_zone_source_name_count (hegel_testcase * tc, hegel_zone_source source)
{
  hegel_buf p, r;
  hegel__buf_init (&p);
  zone_query (tc, HEGEL_OP_ZSRC_NAME_COUNT, NULL, source, &p, NULL, &r);
  size_t n = (size_t) (uint64_t) resp_i64 (&r);
  hegel__buf_free (&r);
  return n;
}

char * hegel_zone_source_name (hegel_testcase * tc, hegel_zone_source source, size_t index)
{
  hegel_buf p, r;
  uint64_t i = index;
  hegel__buf_init (&p);
  HEGEL_BUF_PUT (&p, i);
  zone_query (tc, HEGEL_OP_ZSRC_NAME, NULL, source, &p, NULL, &r);
  char * name = case_string (tc, r.data, r.len);
  hegel__buf_free (&r);
  return name;
}

/* ---- Spans ---- */

uint64_t hegel_label (const char * name)
{
  uint64_t h = 0xcbf29ce484222325ULL;   /* FNV-1a, as hegel_label_from_name */
  for (const unsigned char * p = (const unsigned char *) name; *p; p++) {
    h ^= *p;
    h *= 0x100000001b3ULL;
  }
  return h;
}

uint64_t hegel_label_combine (const uint64_t * labels, size_t n)
{
  uint64_t h = 0xcbf29ce484222325ULL;   /* FNV-1a over LE bytes, as hegel_label_combine */
  for (size_t i = 0; i < n; i++)
    for (int k = 0; k < 8; k++) {
      h ^= (labels[i] >> (8 * k)) & 0xff;
      h *= 0x100000001b3ULL;
    }
  return h;
}

void hegel_start_span (hegel_testcase * tc, uint64_t label)
{
  hegel__call (tc, HEGEL_OP_SPAN_START, &label, sizeof label, NULL, 0);
}

void hegel_stop_span (hegel_testcase * tc, int discard)
{
  uint8_t d = discard != 0;
  hegel__call (tc, HEGEL_OP_SPAN_STOP, &d, sizeof d, NULL, 0);
}

/* ---- Collections ---- */

hegel_collection hegel_collection_new (hegel_testcase * tc, uint64_t min_size,
                                       uint64_t max_size)
{
  hegel_buf r;
  hegel__buf_init (&r);
  call_ids (tc, HEGEL_OP_COLL_NEW, &r, 2, (int64_t) min_size, (int64_t) max_size);
  hegel_collection c = { resp_i64 (&r) };
  hegel__buf_free (&r);
  return c;
}

bool hegel_collection_more (hegel_testcase * tc, hegel_collection c)
{
  hegel_buf r;
  hegel__buf_init (&r);
  call_ids (tc, HEGEL_OP_COLL_MORE, &r, 1, c.id, 0);
  bool more = resp_u8 (&r) != 0;
  hegel__buf_free (&r);
  return more;
}

void hegel_collection_reject (hegel_testcase * tc, hegel_collection c)
{
  call_ids (tc, HEGEL_OP_COLL_REJECT, NULL, 1, c.id, 0);
}

void hegel_collection_free (hegel_testcase * tc, hegel_collection c)
{
  call_ids (tc, HEGEL_OP_COLL_FREE, NULL, 1, c.id, 0);
}

/* ---- Repeat loops ----
**
** The server remembers which loops are mid-iteration (their last
** hegel_repeat_more said true) and calls hegel_repeat_failed on them if
** the case ends as a failure, so neither the assert path nor a crashed
** fork child has to. */

hegel_repeat hegel_repeat_new (hegel_testcase * tc)
{
  hegel_buf r;
  hegel__buf_init (&r);
  hegel__call (tc, HEGEL_OP_REPEAT_NEW, NULL, 0, &r, 0);
  hegel_repeat rp = { resp_i64 (&r) };
  hegel__buf_free (&r);
  return rp;
}

bool hegel_repeat_more (hegel_testcase * tc, hegel_repeat rp)
{
  hegel_buf r;
  hegel__buf_init (&r);
  call_ids (tc, HEGEL_OP_REPEAT_MORE, &r, 1, rp.id, 0);
  bool more = resp_u8 (&r) != 0;
  hegel__buf_free (&r);
  return more;
}

void hegel_repeat_failed (hegel_testcase * tc, hegel_repeat rp)
{
  call_ids (tc, HEGEL_OP_REPEAT_FAILED, NULL, 1, rp.id, 0);
}

void hegel_repeat_free (hegel_testcase * tc, hegel_repeat rp)
{
  call_ids (tc, HEGEL_OP_REPEAT_FREE, NULL, 1, rp.id, 0);
}

static void repeat_heading (hegel_testcase * tc, uint64_t n)
{
  if (!tc->capture) return;
  char line[64];
  snprintf (line, sizeof line, "Repetition #%" PRIu64, n);
  hegel__emit_line (tc, line);
}

hegel__repeat_loop hegel__repeat_begin (hegel_testcase * tc)
{
  hegel__repeat_loop l = { hegel_repeat_new (tc), 0 };
  return l;
}

bool hegel__repeat_step (hegel_testcase * tc, hegel__repeat_loop * l)
{
  if (!hegel_repeat_more (tc, l->r)) {
    hegel_repeat_free (tc, l->r);
    return false;
  }
  repeat_heading (tc, ++l->n);
  return true;
}

/* One iteration under an ASSUME catch, as a stateful rule runs (see
** run_rule in hegel_stateful.c): a rejected iteration is over, the loop
** goes on.  FAIL / STOP / HEALTH still end the case. */
static void repeat_iteration (hegel_testcase * tc, hegel_repeat_fn body, void * ctx)
{
  jmp_buf env;
  jmp_buf * saved = tc->rule_escape;
  struct hegel__recursive * saved_rec = tc->recursive;
  tc->rule_escape = &env;
  if (setjmp (env) != 0) {
    tc->rule_escape = saved;
    tc->recursive = saved_rec;
    if (hegel__draws_abandoned) hegel__draws_abandoned ();
    return;
  }
  body (tc, ctx);
  tc->rule_escape = saved;
}

void hegel_repeat_run (hegel_testcase * tc, hegel_repeat_fn body, void * ctx)
{
  hegel_repeat rp = hegel_repeat_new (tc);
  uint64_t n = 0;
  while (hegel_repeat_more (tc, rp)) {
    repeat_heading (tc, ++n);
    repeat_iteration (tc, body, ctx);
  }
  hegel_repeat_free (tc, rp);
}

/* ---- Recursion ---- */

hegel_recursion hegel_recursion_new (hegel_testcase * tc, uint64_t max_depth,
                                     uint64_t max_leaves)
{
  hegel_buf r;
  hegel__buf_init (&r);
  call_ids (tc, HEGEL_OP_REC_NEW, &r, 2, (int64_t) max_depth, (int64_t) max_leaves);
  hegel_recursion rec = { resp_i64 (&r) };
  hegel__buf_free (&r);
  return rec;
}

bool hegel_recursion_branch (hegel_testcase * tc, hegel_recursion rec, uint64_t depth)
{
  hegel_buf r;
  hegel__buf_init (&r);
  call_ids (tc, HEGEL_OP_REC_BRANCH, &r, 2, rec.id, (int64_t) depth);
  bool b = resp_u8 (&r) != 0;
  hegel__buf_free (&r);
  return b;
}

int hegel_recursion_leaf (hegel_testcase * tc, hegel_recursion rec)
{
  return call_ids (tc, HEGEL_OP_REC_LEAF, NULL, 1, rec.id, 0) == HEGEL_RESP_RETRY;
}

void hegel_recursion_retry (hegel_testcase * tc, hegel_recursion rec)
{
  call_ids (tc, HEGEL_OP_REC_RETRY, NULL, 1, rec.id, 0);
}

int hegel_recursion_finish (hegel_testcase * tc, hegel_recursion rec)
{
  return call_ids (tc, HEGEL_OP_REC_FINISH, NULL, 1, rec.id, 0) == HEGEL_RESP_RETRY;
}

void hegel_recursion_free (hegel_testcase * tc, hegel_recursion rec)
{
  call_ids (tc, HEGEL_OP_REC_FREE, NULL, 1, rec.id, 0);
}

/* ---- Pools ---- */

hegel_pool hegel_pool_new (hegel_testcase * tc)
{
  hegel_buf r;
  hegel__buf_init (&r);
  hegel__call (tc, HEGEL_OP_POOL_NEW, NULL, 0, &r, 0);
  hegel_pool p = { resp_i64 (&r) };
  hegel__buf_free (&r);
  return p;
}

int64_t hegel_pool_add (hegel_testcase * tc, hegel_pool p)
{
  hegel_buf r;
  hegel__buf_init (&r);
  call_ids (tc, HEGEL_OP_POOL_ADD, &r, 1, p.id, 0);
  int64_t v = resp_i64 (&r);
  hegel__buf_free (&r);
  return v;
}

int64_t hegel_pool_draw (hegel_testcase * tc, hegel_pool p, bool consume)
{
  struct __attribute__ ((packed)) { int64_t id; uint8_t consume; } req = { p.id, consume };
  hegel_buf r;
  hegel__buf_init (&r);
  hegel__call (tc, HEGEL_OP_POOL_DRAW, &req, sizeof req, &r, 0);
  int64_t v = resp_i64 (&r);
  hegel__buf_free (&r);
  return v;
}

void hegel_pool_restore (hegel_testcase * tc, hegel_pool p, int64_t var)
{
  call_ids (tc, HEGEL_OP_POOL_RESTORE, NULL, 2, p.id, var);
}

void hegel_pool_free (hegel_testcase * tc, hegel_pool p)
{
  call_ids (tc, HEGEL_OP_POOL_FREE, NULL, 1, p.id, 0);
}

/* ---- Grammars ----
**
** The grammar lives in the server (compiled once per run, cached by
** the spec's bytes); the body sends the spec with each draw.  With
** explicit terminals the draw is a loop of requests: NEXT answers with
** the terminal whose value is due (the body draws it through `fill`,
** with ordinary requests, and PROVIDEs it) or with the finished string.
** An escape mid-loop leaves the server's draw handle to the case-end
** sweep. */

static void put_lstr (hegel_buf * b, const char * s)
{
  uint32_t l = s ? (uint32_t) strlen (s) : 0;
  HEGEL_BUF_PUT (b, l);
  hegel__buf_put (b, s, l);
}

/* The drawn string as a case-owned C string; health failure on a NUL. */
static char * grammar_string (hegel_testcase * tc, const uint8_t * p, size_t n)
{
  if (memchr (p, '\0', n))
    escape_health (tc, "hegel-c: grammar draw produced a string containing NUL");
  char * s = hegel_alloc (tc, n + 1);
  if (n) memcpy (s, p, n);
  return s;
}

char * hegel_draw_grammar_with (hegel_testcase * tc, const char * grammar,
                                const hegel_grammar_options * opts)
{
  hegel_grammar_options none;
  if (!opts) {
    memset (&none, 0, sizeof none);
    opts = &none;
  }
  if (!grammar) escape_health (tc, "hegel-c: hegel_draw_grammar with a NULL grammar");
  if (opts->n_explicit && !opts->fill)
    escape_health (tc, "hegel-c: hegel_draw_grammar_with: explicit terminals need a fill "
                       "callback");
  if (opts->n_explicit && !opts->explicit_names)
    escape_health (tc, "hegel-c: hegel_draw_grammar_with: n_explicit without explicit_names");

  hegel_buf spec;
  hegel__buf_init (&spec);
  uint32_t nexp = (uint32_t) opts->n_explicit;
  HEGEL_BUF_PUT (&spec, opts->max_size);
  HEGEL_BUF_PUT (&spec, opts->max_depth);
  HEGEL_BUF_PUT (&spec, nexp);
  put_lstr (&spec, grammar);
  put_lstr (&spec, opts->start);
  put_lstr (&spec, opts->import_dir);
  for (uint32_t i = 0; i < nexp; i++) put_lstr (&spec, opts->explicit_names[i]);

  hegel_buf r;
  hegel__buf_init (&r);
  char * s;
  if (!nexp) {
    hegel__call (tc, HEGEL_OP_GRAMMAR_DRAW, spec.data, (uint32_t) spec.len, &r, 0);
    hegel__buf_free (&spec);
    s = grammar_string (tc, r.data, r.len);
  } else {
    /* One span over the whole draw (labelled from the grammar's shape, as
    ** hegel-rust's from_lark), one per explicit value. */
    uint64_t parts[3] = { hegel_label ("hegel_c.from_lark"), hegel_label (grammar),
                          hegel_label (opts->start ? opts->start : "start") };
    hegel_start_span (tc, hegel_label_combine (parts, 3));
    hegel__call (tc, HEGEL_OP_GRAMMAR_NEW, spec.data, (uint32_t) spec.len, &r, 0);
    hegel__buf_free (&spec);
    int64_t id = resp_i64 (&r);
    for (;;) {
      hegel__call (tc, HEGEL_OP_GRAMMAR_NEXT, &id, sizeof id, &r, 0);
      if (resp_u8 (&r)) {
        s = grammar_string (tc, r.data + 1, r.len - 1);
        break;
      }
      uint64_t term = 0;
      if (r.len >= 1 + sizeof term) memcpy (&term, r.data + 1, sizeof term);
      if (term >= nexp) escape_health (tc, "hegel-c: engine asked for an unknown terminal");
      uint64_t tparts[2] = { hegel_label ("hegel_c.from_lark.explicit"),
                             hegel_label (opts->explicit_names[term]) };
      hegel_start_span (tc, hegel_label_combine (tparts, 2));
      const char * v = opts->fill (tc, (size_t) term, opts->fill_ctx);
      hegel_stop_span (tc, 0);
      if (!v) {
        char msg[300];
        snprintf (msg, sizeof msg, "hegel-c: grammar fill callback returned NULL for "
                  "terminal %.200s", opts->explicit_names[term]);
        escape_health (tc, msg);
      }
      hegel_buf p;
      hegel__buf_init (&p);
      HEGEL_BUF_PUT (&p, id);
      hegel__buf_put (&p, v, strlen (v));
      hegel__call (tc, HEGEL_OP_GRAMMAR_PROVIDE, p.data, (uint32_t) p.len, NULL, 0);
      hegel__buf_free (&p);
    }
    hegel_stop_span (tc, 0);
  }
  hegel__buf_free (&r);
  if (!tc->silent) tc->draw_count++;
  trace (tc, "\"%s\"", s);
  return s;
}

char * hegel_draw_grammar (hegel_testcase * tc, const char * grammar, const char * start)
{
  hegel_grammar_options o;
  memset (&o, 0, sizeof o);
  o.start = start;
  return hegel_draw_grammar_with (tc, grammar, &o);
}

/* ---- Notes, assume, fail ---- */

void hegel_note (hegel_testcase * tc, const char * msg)
{
  hegel__emit_line (tc, msg);
}

void hegel_notef (hegel_testcase * tc, const char * fmt, ...)
{
  if (!tc->capture) return;             /* not a reported execution: nothing to format */
  char small[256];
  va_list ap;
  va_start (ap, fmt);
  int n = vsnprintf (small, sizeof small, fmt, ap);
  va_end (ap);
  if (n < 0) return;
  if (n < (int) sizeof small) {
    hegel__emit_line (tc, small);
    return;
  }
  char * big = malloc ((size_t) n + 1);
  if (!big) {
    hegel__emit_line (tc, small);       /* its first 255 bytes rather than nothing */
    return;
  }
  va_start (ap, fmt);
  vsnprintf (big, (size_t) n + 1, fmt, ap);
  va_end (ap);
  hegel__emit_line (tc, big);
  free (big);
}

void hegel_assume (hegel_testcase * tc, int condition)
{
  if (condition) return;
  hegel__escape (tc, HEGEL_ESC_ASSUME);
}

void hegel_fail_with_origin (const char * origin, const char * msg)
{
  hegel_testcase * tc = hegel__current_tc;
  snprintf (hegel__fail_msg, sizeof hegel__fail_msg, "%s", msg ? msg : "(no message)");
  /* Inside a HEGEL_ISOLATED block the block is the origin: an assert there
  ** and a crash there are the same bug, so they shrink as one. */
  if (tc && tc->iso_site)
    snprintf (hegel__fail_origin, sizeof hegel__fail_origin, "HEGEL_ISOLATED at %s",
              tc->iso_site);
  else
    snprintf (hegel__fail_origin, sizeof hegel__fail_origin, "%s",
              origin ? origin : "hegel_fail");
  if (!tc) {
    fprintf (stderr, "hegel-c: hegel_fail outside a test case: %s\n", hegel__fail_msg);
    abort ();
  }
  if (tc->capture) {
    char line[1100];
    snprintf (line, sizeof line, "Property test failed: %s", hegel__fail_msg);
    hegel__emit_line (tc, line);
  }
  hegel__escape (tc, HEGEL_ESC_FAIL);
}

void hegel_fail (const char * msg)
{
  hegel_fail_with_origin ("hegel_fail", msg);
}

void hegel_assert (int condition, const char * msg)
{
  if (condition) return;
  hegel_fail (msg);
}

/* ---- Comparison asserts (HEGEL_ASSERT_EQ and friends) ---- */

/* The value as a double, for a comparison with a floating-point operand. */
static double hegel__val_as_double (hegel__val x)
{
  switch (x.kind) {
    case HEGEL__VAL_DOUBLE: return x.v.d;
    case HEGEL__VAL_UINT:   return (double) x.v.u;
    case HEGEL__VAL_PTR:    return (double) (uintptr_t) x.v.p;
    default:                return (double) x.v.i;
  }
}

/* Integers and pointers by value: -1, 0 or 1.  A negative signed value is
** below every unsigned one, whatever C's conversions would say. */
static int hegel__val_order (hegel__val a, hegel__val b)
{
  int      a_neg = (a.kind == HEGEL__VAL_INT || a.kind == HEGEL__VAL_CHAR) && a.v.i < 0;
  int      b_neg = (b.kind == HEGEL__VAL_INT || b.kind == HEGEL__VAL_CHAR) && b.v.i < 0;
  uint64_t ua = a.kind == HEGEL__VAL_PTR ? (uint64_t) (uintptr_t) a.v.p : a.v.u;
  uint64_t ub = b.kind == HEGEL__VAL_PTR ? (uint64_t) (uintptr_t) b.v.p : b.v.u;

  if (a_neg != b_neg) return a_neg ? -1 : 1;
  if (a_neg) return a.v.i < b.v.i ? -1 : a.v.i > b.v.i;
  return ua < ub ? -1 : ua > ub;
}

int hegel__cmp_holds (int op, hegel__val a, hegel__val b)
{
  if (a.kind == HEGEL__VAL_DOUBLE || b.kind == HEGEL__VAL_DOUBLE) {
    double x = hegel__val_as_double (a), y = hegel__val_as_double (b);
    switch (op) {
      case HEGEL__CMP_EQ: return x == y;
      case HEGEL__CMP_NE: return x != y;
      case HEGEL__CMP_LT: return x < y;
      case HEGEL__CMP_LE: return x <= y;
      case HEGEL__CMP_GT: return x > y;
      default:            return x >= y;
    }
  }
  int c = hegel__val_order (a, b);
  switch (op) {
    case HEGEL__CMP_EQ: return c == 0;
    case HEGEL__CMP_NE: return c != 0;
    case HEGEL__CMP_LT: return c < 0;
    case HEGEL__CMP_LE: return c <= 0;
    case HEGEL__CMP_GT: return c > 0;
    default:            return c >= 0;
  }
}

static void hegel__val_format (char * buf, size_t size, hegel__val x)
{
  switch (x.kind) {
    case HEGEL__VAL_INT:  snprintf (buf, size, "%lld", (long long) x.v.i); break;
    case HEGEL__VAL_UINT: snprintf (buf, size, "%llu", (unsigned long long) x.v.u); break;
    case HEGEL__VAL_CHAR:
      if (x.v.i >= 0x20 && x.v.i < 0x7f) snprintf (buf, size, "'%c' (%lld)", (int) x.v.i,
                                                   (long long) x.v.i);
      else snprintf (buf, size, "%lld", (long long) x.v.i);
      break;
    case HEGEL__VAL_DOUBLE:
      /* the shortest of %g / %.17g that reads back as the same double */
      snprintf (buf, size, "%g", x.v.d);
      if (strtod (buf, NULL) != x.v.d && x.v.d == x.v.d) snprintf (buf, size, "%.17g", x.v.d);
      break;
    default:
      if (x.v.p) snprintf (buf, size, "%p", x.v.p);
      else snprintf (buf, size, "NULL");
  }
}

/* "<what> failed: <detail>" plus the caller's context in parentheses. */
static void hegel__assert_fail (const char * origin, const char * what, const char * detail,
                                const char * ctx)
{
  char msg[1024];
  if (ctx && ctx[0]) snprintf (msg, sizeof msg, "%s failed: %s (%s)", what, detail, ctx);
  else snprintf (msg, sizeof msg, "%s failed: %s", what, detail);
  hegel_fail_with_origin (origin, msg);
}

void hegel__cmp_fail (const char * origin, const char * expr_a, const char * op,
                      const char * expr_b, hegel__val a, hegel__val b, const char * ctx)
{
  char va[64], vb[64], what[400], detail[160];
  hegel__val_format (va, sizeof va, a);
  hegel__val_format (vb, sizeof vb, b);
  snprintf (what, sizeof what, "%s %s %s", expr_a, op, expr_b);
  snprintf (detail, sizeof detail, "%s vs %s", va, vb);
  hegel__assert_fail (origin, what, detail, ctx);
}

int hegel__str_differ (const char * a, const char * b)
{
  if (!a || !b) return a != b;
  return strcmp (a, b) != 0;
}

/* A string for a report: quoted, at most 60 bytes of it, bytes outside
** printable ASCII as \xNN. */
static void hegel__str_quote (char * buf, size_t size, const char * s)
{
  size_t o = 0;
  if (!s) { snprintf (buf, size, "NULL"); return; }
  buf[o++] = '"';
  for (size_t i = 0; s[i] && o + 12 < size; i++) {
    unsigned char c = (unsigned char) s[i];
    if (i == 60) { o += (size_t) snprintf (buf + o, size - o, "..."); break; }
    if (c == '"' || c == '\\') { buf[o++] = '\\'; buf[o++] = (char) c; }
    else if (c >= 0x20 && c < 0x7f) buf[o++] = (char) c;
    else o += (size_t) snprintf (buf + o, size - o, "\\x%02x", c);
  }
  buf[o++] = '"';
  buf[o] = 0;
}

void hegel__str_fail (const char * origin, const char * expr_a, const char * expr_b,
                      const char * a, const char * b, const char * ctx)
{
  char qa[300], qb[300], what[400], detail[700];
  hegel__str_quote (qa, sizeof qa, a);
  hegel__str_quote (qb, sizeof qb, b);
  snprintf (what, sizeof what, "%s == %s (strings)", expr_a, expr_b);
  if (a && b) {
    size_t i = 0;
    while (a[i] && a[i] == b[i]) i++;
    snprintf (detail, sizeof detail, "%s vs %s, first difference at byte %zu", qa, qb, i);
  } else
    snprintf (detail, sizeof detail, "%s vs %s", qa, qb);
  hegel__assert_fail (origin, what, detail, ctx);
}

void hegel__bytes_fail (const char * origin, const char * expr_a, const char * expr_b,
                        const void * a, const void * b, size_t n, const char * ctx)
{
  const unsigned char * pa = a, * pb = b;
  char   what[400], detail[160];
  size_t i = 0;
  while (i + 1 < n && pa[i] == pb[i]) i++;
  snprintf (what, sizeof what, "%s == %s (%zu bytes)", expr_a, expr_b, n);
  snprintf (detail, sizeof detail, "first difference at byte %zu: 0x%02x vs 0x%02x",
            i, pa[i], pb[i]);
  hegel__assert_fail (origin, what, detail, ctx);
}

void hegel_health_fail (const char * msg)
{
  hegel_testcase * tc = hegel__current_tc;
  snprintf (hegel__fail_msg, sizeof hegel__fail_msg, "%s", msg ? msg : "(no message)");
  if (!tc) {
    fprintf (stderr, "Health check failure: %s\n", hegel__fail_msg);
    exit (1);
  }
  hegel__escape (tc, HEGEL_ESC_HEALTH);
}

/* ---- Targeting ---- */

void hegel_target (hegel_testcase * tc, double value, const char * label)
{
  hegel_buf p;
  hegel__buf_init (&p);
  HEGEL_BUF_PUT (&p, value);
  hegel__buf_put (&p, label, strlen (label));
  hegel__call (tc, HEGEL_OP_TARGET, p.data, (uint32_t) p.len, NULL, 0);
  hegel__buf_free (&p);
}

/* ---- Events (statistics observations) ---- */

static void event_label_check (hegel_testcase * tc, const char * fn, const char * label)
{
  if (label) return;
  char msg[96];
  snprintf (msg, sizeof msg, "hegel-c: %s with a NULL label", fn);
  escape_health (tc, msg);
}

void hegel_event (hegel_testcase * tc, const char * label)
{
  event_label_check (tc, "hegel_event", label);
  hegel__call (tc, HEGEL_OP_EVENT, label, (uint32_t) strlen (label), NULL, 0);
}

void hegel_event_value (hegel_testcase * tc, const char * label, double value)
{
  event_label_check (tc, "hegel_event_value", label);
  hegel_buf p;
  hegel__buf_init (&p);
  HEGEL_BUF_PUT (&p, value);
  hegel__buf_put (&p, label, strlen (label));
  hegel__call (tc, HEGEL_OP_EVENT_VALUE, p.data, (uint32_t) p.len, NULL, 0);
  hegel__buf_free (&p);
}

/* ---- HEGEL_ISOLATED ----
**
** The block's body runs where a crash can't take the run down with it:
**
**   nofork (INPROC) — fork here.  The child runs the body (mode ISO:
**     notes and a verdict only) and the parent waits, relaying the
**     child's notes into the capture and re-raising its verdict; a
**     crash becomes a failure whose origin names the block.  The child
**     inherits the whole address space copy-on-write, so the values
**     drawn before the block are simply there — nothing is serialized.
**   fork (CHILD) — the body already runs in a disposable child; run it
**     inline, after telling the parent which block we're in so a crash
**     is still attributed to it.
**
** In both modes an engine call inside the block is an authoring error
** (health failure): the parent can't see draws made in a process that
** may not survive. */

static void report_iso_crash (hegel_testcase * tc, const char * site, int wstatus,
                              int64_t timed_out_ms)
{
  if (timed_out_ms) {
    /* The block is the origin, as for a crash: a bug that hangs on some
    ** inputs and crashes on others shrinks as one. */
    snprintf (hegel__fail_origin, sizeof hegel__fail_origin, "HEGEL_ISOLATED at %s", site);
    snprintf (hegel__fail_msg, sizeof hegel__fail_msg,
              "HEGEL_ISOLATED block at %s timed out after %lld ms (killed)",
              site, (long long) timed_out_ms);
  } else if (WIFSIGNALED (wstatus)) {
    int sig = WTERMSIG (wstatus);
    snprintf (hegel__fail_origin, sizeof hegel__fail_origin, "HEGEL_ISOLATED at %s", site);
    snprintf (hegel__fail_msg, sizeof hegel__fail_msg,
              "HEGEL_ISOLATED block at %s crashed with signal %d (%s)",
              site, sig, strsignal (sig));
  } else {
    int code = WIFEXITED (wstatus) ? WEXITSTATUS (wstatus) : -1;
    snprintf (hegel__fail_origin, sizeof hegel__fail_origin, "HEGEL_ISOLATED at %s", site);
    snprintf (hegel__fail_msg, sizeof hegel__fail_msg,
              "HEGEL_ISOLATED block at %s exited without a verdict (exit code %d)",
              site, code);
  }
  if (tc->capture) {
    char line[1100];
    snprintf (line, sizeof line, "Property test failed: %s", hegel__fail_msg);
    hegel__emit_line (tc, line);
  }
  hegel__escape (tc, HEGEL_ESC_FAIL);
}

int hegel__isolate_enter (hegel_testcase * tc, const char * site)
{
  if (tc->iso_site || tc->mode == HEGEL_TC_ISO) {
    char msg[512];
    snprintf (msg, sizeof msg, "hegel-c: nested HEGEL_ISOLATED at %s (outer block: %s)",
              site, tc->iso_site ? tc->iso_site : "?");
    escape_health (tc, msg);
  }

  if (tc->mode == HEGEL_TC_CHILD) {
    hegel__send (tc, HEGEL_OP_ISO_SITE, site, (uint32_t) strlen (site));
    tc->iso_site = site;
    return 1;
  }

  int fds[2];
  if (pipe (fds) != 0) {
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
    close (fds[0]);
    tc->mode = HEGEL_TC_ISO;
    tc->req_fd = fds[1];
    tc->iso_site = site;
    tc->escape = NULL;
    tc->rule_escape = NULL;
    tc->cleanup = NULL;
    return 1;
  }

  /* Parent: relay notes, collect the verdict — or kill a child that is
  ** still running at the deadline. */
  close (fds[1]);
  int64_t timeout_ms = hegel__case_timeout_ms, timed_out_ms = 0;
  struct timespec deadline;
  if (timeout_ms) hegel__deadline_in (&deadline, timeout_ms);
  const struct timespec * dl = timeout_ms ? &deadline : NULL;
  hegel_outcome out;
  memset (&out, 0, sizeof out);
  out.status = -1;
  for (;;) {
    hegel_msg_header h;
    int rd = hegel__read_deadline (fds[0], &h, sizeof h, dl);
    if (rd == -2) timed_out_ms = timeout_ms;
    if (rd != 0) break;
    uint8_t * payload = malloc (h.len ? h.len : 1);
    if (!payload) abort ();
    rd = h.len ? hegel__read_deadline (fds[0], payload, h.len, dl) : 0;
    if (rd == -2) timed_out_ms = timeout_ms;
    if (rd != 0) { free (payload); break; }
    int done = 0;
    /* Only notes and the terminal verdicts (DONE .. HEALTH) come from an
    ** isolated child; ops numbered after HEALTH are ordinary requests. */
    if (h.op == HEGEL_OP_NOTE || (h.op >= HEGEL_OP_DONE && h.op <= HEGEL_OP_HEALTH)) {
      uint8_t st;
      done = hegel__serve_op (tc->srv, h.op, payload, h.len, &st, NULL, &out) == 2;
    }
    free (payload);
    if (done) break;
  }
  close (fds[0]);
  if (timed_out_ms) kill (pid, SIGKILL);
  int wstatus = 0;
  while (waitpid (pid, &wstatus, 0) < 0) { /* EINTR */ }

  switch (out.status) {
    case -1:
      report_iso_crash (tc, site, wstatus, timed_out_ms);
      break;
    case HG_STATUS_VALID:
      return 0;
    case HG_STATUS_INTERESTING:
      /* The child already captured its "Property test failed" line. */
      snprintf (hegel__fail_origin, sizeof hegel__fail_origin, "%s", out.origin);
      snprintf (hegel__fail_msg, sizeof hegel__fail_msg, "%s", out.msg);
      hegel__escape (tc, HEGEL_ESC_FAIL);
      break;
    default:
      if (out.health) escape_health (tc, out.msg);
      hegel__escape (tc, HEGEL_ESC_ASSUME);
  }
  return 0;
}

int hegel__isolate_leave (hegel_testcase * tc)
{
  if (tc->mode == HEGEL_TC_ISO) {
    fflush (NULL);
    hegel__send_terminal (tc->req_fd, HEGEL_OP_DONE);
    _exit (0);
  }
  tc->iso_site = NULL;
  hegel__send (tc, HEGEL_OP_ISO_SITE, "", 0);
  return 0;
}
