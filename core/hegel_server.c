/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

/*
** The engine-side request server: hegel__serve_op executes one wire
** request (hegel_internal.h) against libhegel for the current test
** case.  It is the ONLY code that touches the engine on a test body's
** behalf — nofork bodies call it directly, fork-mode children reach it
** through the parent's pipe loop (hegel_runner.c), and a future remote
** target would reach it through a serial / TCP link.
*/

#include "hegel_internal.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- Byte buffer ---- */

void hegel__buf_init (hegel_buf * b)
{
  b->data = b->small;
  b->len = 0;
  b->cap = sizeof b->small;
}

void hegel__buf_free (hegel_buf * b)
{
  if (b->data != b->small) free (b->data);
  hegel__buf_init (b);
}

void hegel__buf_put (hegel_buf * b, const void * p, size_t n)
{
  if (b->len + n > b->cap) {
    size_t cap = b->cap * 2;
    while (cap < b->len + n) cap *= 2;
    uint8_t * d = malloc (cap);
    if (!d) abort ();
    memcpy (d, b->data, b->len);
    if (b->data != b->small) free (b->data);
    b->data = d;
    b->cap = cap;
  }
  if (n) memcpy (b->data + b->len, p, n);
  b->len += n;
}

/* ---- Per-case state ---- */

enum { H_FREE = 0, H_COLL, H_REC, H_POOL, H_SM, H_REPEAT, H_GDRAW };

typedef struct {
  int    kind;
  void * ptr;
  int    in_iter;   /* H_REPEAT: the last hegel_repeat_more said true */
} srv_handle;

struct hegel_case_srv {
  const hg_engine * e;
  hg_tc           * htc;
  int               capture;
  int               stop_seen;
  srv_handle      * handles;
  int               n_handles;
  int               cap_handles;
  char              iso_site[256];
  int               faults_paused;   /* hegel_pause_faults calls not yet undone */
};

hegel_case_srv * hegel__srv_case_new (const hg_engine * e, hg_tc * htc, int capture)
{
  hegel_case_srv * c = calloc (1, sizeof *c);
  if (!c) abort ();
  c->e = e;
  c->htc = htc;
  c->capture = capture;
  return c;
}

static void free_handle (hegel_case_srv * c, srv_handle * h)
{
  const hg_engine * e = c->e;
  switch (h->kind) {
    case H_COLL: e->collection_free (e->ctx, h->ptr); break;
    case H_REC:  e->recursion_free (e->ctx, h->ptr);  break;
    case H_POOL: e->pool_free (e->ctx, h->ptr);       break;
    case H_SM:   e->sm_free (e->ctx, h->ptr);         break;
    case H_REPEAT: e->repeat_free (e->ctx, h->ptr);   break;
    case H_GDRAW: e->grammar_draw_free (e->ctx, h->ptr); break;
  }
  h->in_iter = 0;
  h->kind = H_FREE;
  h->ptr = NULL;
}

void hegel__srv_case_free (hegel_case_srv * c)
{
  if (!c) return;
  /* The body ended inside a fault pause (a failed invariant, a crash, a
  ** missing hegel_unpause_faults): resume, as hegel-rust's guard does
  ** when an invariant unwinds. */
  if (c->faults_paused && c->e->unpause_faults (c->e->ctx, c->htc) != HG_OK)
    fprintf (stderr, "hegel-c: hegel_unpause_faults at case end: %s\n", hg_last_error (c->e));
  for (int i = 0; i < c->n_handles; i++)
    if (c->handles[i].kind != H_FREE) free_handle (c, &c->handles[i]);
  free (c->handles);
  free (c);
}

int hegel__srv_capture (const hegel_case_srv * c)   { return c->capture; }
int hegel__srv_stop_seen (const hegel_case_srv * c) { return c->stop_seen; }

const char * hegel__srv_iso_site (const hegel_case_srv * c)
{
  return c->iso_site[0] ? c->iso_site : NULL;
}

/* A line of the test case's output (a draw trace, a note): the engine
** keeps the lines of the cases it stamped and hands them back with the
** failure (hegel_failure_output).  It is given the line as it arrives,
** so a body that crashes right after noting has still said it.  The
** engine takes UTF-8 only: other bytes become '?'. */
void hegel__srv_add_line (hegel_case_srv * c, const char * line, size_t len)
{
  if (!c->capture) return;
  char small[512];
  char * s = len < sizeof small ? small : malloc (len + 1);
  if (!s) abort ();
  memcpy (s, line, len);
  s[len] = '\0';
  for (size_t i = 0; i < len; i++)
    if (!s[i]) s[i] = '?';                    /* a NUL would end hegel__utf8_clean early */
  hegel__utf8_clean (s);
  hg_str text = { s, len };
  if (c->e->note (c->e->ctx, c->htc, text) != HG_OK)
    fprintf (stderr, "hegel-c: hegel_note: %s\n", hg_last_error (c->e));
  if (s != small) free (s);
}

static int64_t add_handle (hegel_case_srv * c, int kind, void * ptr)
{
  if (c->n_handles == c->cap_handles) {
    c->cap_handles = c->cap_handles ? 2 * c->cap_handles : 16;
    c->handles = realloc (c->handles, (size_t) c->cap_handles * sizeof *c->handles);
    if (!c->handles) abort ();
  }
  c->handles[c->n_handles].kind = kind;
  c->handles[c->n_handles].ptr = ptr;
  c->handles[c->n_handles].in_iter = 0;
  return c->n_handles++;
}

/* Look up a live handle of `kind`, or NULL for a stale / wrong id. */
static void * get_handle (hegel_case_srv * c, int64_t id, int kind)
{
  if (id < 0 || id >= c->n_handles || c->handles[id].kind != kind) return NULL;
  return c->handles[id].ptr;
}

/* An iteration that ends on anything but a failed assumption ends its
** loop, and the engine wants to hear it (hegel_repeat_failed draws the
** mark that separates the iterations before the failure from the one
** that failed).  The server knows which loops are mid-iteration whatever
** the transport, so a crash in a fork child is reported the same way as
** an assert.  Innermost first: a nested loop was created later. */
void hegel__srv_repeat_case_failed (hegel_case_srv * c, hegel_outcome * out)
{
  const hg_engine * e = c->e;
  for (int i = c->n_handles - 1; i >= 0; i--) {
    srv_handle * h = &c->handles[i];
    if (h->kind != H_REPEAT || !h->in_iter) continue;
    h->in_iter = 0;
    int rc = e->repeat_failed (e->ctx, c->htc, h->ptr);
    if (rc == HG_E_STOP_TEST) {
      c->stop_seen = 1;
      out->status = HG_STATUS_OVERRUN;
      return;
    }
    if (rc != HG_OK)
      fprintf (stderr, "hegel-c: hegel_repeat_failed at case end (rc=%d): %s\n", rc,
               hg_last_error (e));
  }
}

/* ---- Run-scoped string-generator caches ----
**
** Generators are immutable and engine-validated at construction, so
** one per distinct (bounds) / (pattern) is built and reused across test
** cases.  Text never contains NUL: drawn strings are C strings, and an
** embedded '\0' would silently truncate them. */

typedef struct {
  uint64_t    min, max;
  char      * pattern;     /* NULL for text generators */
  hg_strgen * gen;
} strgen_entry;

static strgen_entry * g_strgens = NULL;
static int            g_n_strgens = 0;
static hg_strgen    * g_no_nul_alphabet = NULL;

static int make_text_gen (const hg_engine * e, uint64_t min, uint64_t max, hg_strgen ** out)
{
  hg_str none = { NULL, 0 };
  return e->string_generator_text (e->ctx, min, max, NULL, 1, UINT32_MAX,
                                   NULL, 0, NULL, 0, none, none, out);
}

static void remember (uint64_t min, uint64_t max, char * pattern, hg_strgen * gen)
{
  g_strgens = realloc (g_strgens, (size_t) (g_n_strgens + 1) * sizeof *g_strgens);
  if (!g_strgens) abort ();
  g_strgens[g_n_strgens].min = min;
  g_strgens[g_n_strgens].max = max;
  g_strgens[g_n_strgens].pattern = pattern;
  g_strgens[g_n_strgens].gen = gen;
  g_n_strgens++;
}

static int text_gen (const hg_engine * e, uint64_t min, uint64_t max, hg_strgen ** out)
{
  for (int i = 0; i < g_n_strgens; i++)
    if (!g_strgens[i].pattern && g_strgens[i].min == min && g_strgens[i].max == max) {
      *out = g_strgens[i].gen;
      return HG_OK;
    }
  int rc = make_text_gen (e, min, max, out);
  if (rc == HG_OK) remember (min, max, NULL, *out);
  return rc;
}

static int regex_gen (const hg_engine * e, const uint8_t * pat, uint32_t plen, hg_strgen ** out)
{
  for (int i = 0; i < g_n_strgens; i++)
    if (g_strgens[i].pattern && strlen (g_strgens[i].pattern) == plen
        && memcmp (g_strgens[i].pattern, pat, plen) == 0) {
      *out = g_strgens[i].gen;
      return HG_OK;
    }
  if (!g_no_nul_alphabet) {
    int rc = make_text_gen (e, 0, 1, &g_no_nul_alphabet);
    if (rc != HG_OK) return rc;
  }
  int rc = e->string_generator_regex (e->ctx, (hg_str){ (const char *) pat, plen }, true,
                                      g_no_nul_alphabet, out);
  if (rc != HG_OK) return rc;
  char * p = malloc (plen + 1);
  if (!p) abort ();
  memcpy (p, pat, plen);
  p[plen] = '\0';
  remember (0, 0, p, *out);
  return HG_OK;
}

static void value_strgens_free (const hg_engine * e);
static void grammar_cache_free (const hg_engine * e);

void hegel__srv_run_end (void)
{
  const hg_engine * e = hg_engine_get ();
  value_strgens_free (e);
  grammar_cache_free (e);
  for (int i = 0; i < g_n_strgens; i++) {
    if (e) e->string_generator_free (e->ctx, g_strgens[i].gen);
    free (g_strgens[i].pattern);
  }
  free (g_strgens);
  g_strgens = NULL;
  g_n_strgens = 0;
  if (e && g_no_nul_alphabet) e->string_generator_free (e->ctx, g_no_nul_alphabet);
  g_no_nul_alphabet = NULL;
}

/* ---- Request decoding ---- */

typedef struct {
  const uint8_t * p;
  uint32_t        left;
  int             bad;
} rd;

static void rd_get (rd * r, void * out, size_t n)
{
  if (r->left < n) { r->bad = 1; memset (out, 0, n); return; }
  memcpy (out, r->p, n);
  r->p += n;
  r->left -= (uint32_t) n;
}

#define RD(r, T) ({ T _v; rd_get ((r), &_v, sizeof _v); _v; })

/* ---- Serving ---- */

/* Map an engine return code to a response status (ERROR carries the
** engine diagnostic). */
static uint8_t eng_status (hegel_case_srv * c, int rc, const char * what, hegel_buf * resp)
{
  switch (rc) {
    case HG_OK:          return HEGEL_RESP_OK;
    case HG_E_STOP_TEST: c->stop_seen = 1; return HEGEL_RESP_STOP;
    case HG_E_ASSUME:    return HEGEL_RESP_ASSUME;
    case HG_E_RETRY:     return HEGEL_RESP_RETRY;
    default: {
      char msg[2300];
      int n = snprintf (msg, sizeof msg, "hegel-c: %s rejected by the engine (rc=%d): %s",
                        what, rc, hg_last_error (c->e));
      resp->len = 0;
      hegel__buf_put (resp, msg, (size_t) (n < (int) sizeof msg ? n : (int) sizeof msg - 1));
      return HEGEL_RESP_ERROR;
    }
  }
}

static uint8_t usage_error (hegel_buf * resp, const char * msg)
{
  resp->len = 0;
  hegel__buf_put (resp, msg, strlen (msg));
  return HEGEL_RESP_ERROR;
}

/* Unsigned 64-bit draw: the engine's int64 entry point covers ranges
** inside INT64_MAX; beyond that the big-integer entry point takes
** two's-complement little-endian bounds (9 bytes keeps them positive). */
static int draw_u64 (const hg_engine * e, hg_tc * t, uint64_t min, uint64_t max, uint64_t * out)
{
  if (max <= (uint64_t) INT64_MAX) {
    int64_t v;
    int rc = e->generate_integer (e->ctx, t, (int64_t) min, (int64_t) max, &v);
    *out = (uint64_t) v;
    return rc;
  }
  uint8_t lo[9], hi[9], val[9] = {0};
  for (int i = 0; i < 8; i++) {
    lo[i] = (uint8_t) (min >> (8 * i));
    hi[i] = (uint8_t) (max >> (8 * i));
  }
  lo[8] = hi[8] = 0;
  size_t vlen;
  int rc = e->generate_integer_big (e->ctx, t, lo, 9, hi, 9, val, 9, &vlen);
  uint64_t v = 0;
  for (int i = 0; i < 8; i++) v |= (uint64_t) val[i] << (8 * i);
  *out = v;
  return rc;
}

/* allow_infinity is the public tri-state: 0 = infinities when an end is
** unbounded, > 0 (HEGEL_ON) = asked for, < 0 (HEGEL_OFF) = never.  The
** plain draws pass no option: never NaN, inclusive bounds. */
static int draw_float (const hg_engine * e, hg_tc * t, double min, double max, uint32_t width,
                       bool allow_nan, int allow_infinity, bool exclude_min, bool exclude_max,
                       double * out)
{
  bool allow_inf = allow_infinity ? allow_infinity > 0 : isinf (min) || isinf (max);
  double tiny = width == 32 ? 1.401298464324817e-45 : 5e-324;
  return e->generate_float (e->ctx, t, width, min, max, allow_nan, allow_inf, exclude_min,
                            exclude_max, tiny, out);
}

/* ---- Value draws (dates, times, uuids, IPs, emails, URLs, domains) ----
**
** Wire encodings (hegel_internal.h): a date is { i32 year, u8 month,
** u8 day }, a time { u8 hour, u8 minute, u8 second, u32 nanosecond },
** packed field by field so struct padding never crosses the wire.  The
** email / url / domain string generators are run-scoped like text and
** regex ones: one email, one url, one domain per distinct max_length.
** Their alphabets are ASCII (a URL fragment percent-encodes anything
** else, NUL included), so the strings are safe as C strings. */

static hg_strgen * g_email_gen = NULL;
static hg_strgen * g_url_gen = NULL;
static struct { uint64_t max_length; hg_strgen * gen; } g_domain_gens[256];
static int         g_n_domain_gens = 0;

static void value_strgens_free (const hg_engine * e)
{
  if (e) {
    if (g_email_gen) e->string_generator_free (e->ctx, g_email_gen);
    if (g_url_gen) e->string_generator_free (e->ctx, g_url_gen);
    for (int i = 0; i < g_n_domain_gens; i++)
      e->string_generator_free (e->ctx, g_domain_gens[i].gen);
  }
  g_email_gen = g_url_gen = NULL;
  g_n_domain_gens = 0;
}

static int value_strgen (const hg_engine * e, uint8_t op, uint64_t max_length, hg_strgen ** out)
{
  int rc;
  if (op == HEGEL_OP_DRAW_EMAIL || op == HEGEL_OP_DRAW_URL) {
    hg_strgen ** slot = op == HEGEL_OP_DRAW_EMAIL ? &g_email_gen : &g_url_gen;
    if (!*slot) {
      rc = op == HEGEL_OP_DRAW_EMAIL ? e->string_generator_email (e->ctx, slot)
                                     : e->string_generator_url (e->ctx, slot);
      if (rc != HG_OK) { *slot = NULL; return rc; }
    }
    *out = *slot;
    return HG_OK;
  }
  for (int i = 0; i < g_n_domain_gens; i++)
    if (g_domain_gens[i].max_length == max_length) {
      *out = g_domain_gens[i].gen;
      return HG_OK;
    }
  rc = e->string_generator_domain (e->ctx, max_length, out);
  if (rc == HG_OK) {    /* max_length is 4..255, so at most 252 entries */
    g_domain_gens[g_n_domain_gens].max_length = max_length;
    g_domain_gens[g_n_domain_gens].gen = *out;
    g_n_domain_gens++;
  }
  return rc;
}

static hg_date rd_date (rd * r)
{
  hg_date d;
  d.year = RD (r, int32_t);
  d.month = RD (r, uint8_t);
  d.day = RD (r, uint8_t);
  return d;
}

static hg_time rd_time (rd * r)
{
  hg_time t;
  t.hour = RD (r, uint8_t);
  t.minute = RD (r, uint8_t);
  t.second = RD (r, uint8_t);
  t.nanosecond = RD (r, uint32_t);
  return t;
}

static void put_date (hegel_buf * b, hg_date d)
{
  HEGEL_BUF_PUT (b, d.year);
  HEGEL_BUF_PUT (b, d.month);
  HEGEL_BUF_PUT (b, d.day);
}

static void put_time (hegel_buf * b, hg_time t)
{
  HEGEL_BUF_PUT (b, t.hour);
  HEGEL_BUF_PUT (b, t.minute);
  HEGEL_BUF_PUT (b, t.second);
  HEGEL_BUF_PUT (b, t.nanosecond);
}

/* Serve one value-draw op (the HEGEL_OP_DRAW_DATE..DRAW_DOMAIN range). */
static uint8_t serve_value_op (hegel_case_srv * c, uint8_t op, rd * r, hegel_buf * resp)
{
  const hg_engine * e = c->e;
  hg_context * x = e->ctx;
  hg_tc * t = c->htc;
  uint8_t st;
  int rc;

  switch (op) {
    case HEGEL_OP_DRAW_DATE: {
      hg_date min = rd_date (r), max = rd_date (r), v = { 0, 0, 0 };
      if (r->bad) return HEGEL_RESP_OK;   /* reported as truncated by the caller */
      rc = e->generate_date (x, t, min, max, NULL, &v);
      if ((st = eng_status (c, rc, "date draw", resp)) == HEGEL_RESP_OK) put_date (resp, v);
      return st;
    }
    case HEGEL_OP_DRAW_TIME: {
      hg_time min = rd_time (r), max = rd_time (r), v = { 0, 0, 0, 0 };
      if (r->bad) return HEGEL_RESP_OK;
      rc = e->generate_time (x, t, min, max, HG_PRECISION_NANOSECONDS, &v);
      if ((st = eng_status (c, rc, "time draw", resp)) == HEGEL_RESP_OK) put_time (resp, v);
      return st;
    }
    case HEGEL_OP_DRAW_DATETIME: {
      hg_datetime min, max, v = { { 0, 0, 0 }, { 0, 0, 0, 0 } };
      min.date = rd_date (r);
      min.time = rd_time (r);
      max.date = rd_date (r);
      max.time = rd_time (r);
      if (r->bad) return HEGEL_RESP_OK;
      rc = e->generate_datetime (x, t, min, max, HG_PRECISION_NANOSECONDS, &v);
      if ((st = eng_status (c, rc, "datetime draw", resp)) == HEGEL_RESP_OK) {
        put_date (resp, v.date);
        put_time (resp, v.time);
      }
      return st;
    }
    case HEGEL_OP_DRAW_UUID:
    case HEGEL_OP_DRAW_IPV4:
    case HEGEL_OP_DRAW_IPV6: {
      uint8_t v[16] = { 0 };
      size_t n = 16;
      if (op == HEGEL_OP_DRAW_UUID) {
        uint32_t version = RD (r, uint32_t);
        if (r->bad) return HEGEL_RESP_OK;
        if (version > 15)
          return usage_error (resp, "hegel-c: uuid version must be 0 (any) or 1..15");
        rc = e->generate_uuid (x, t, (uint8_t) version, version != 0, v);
      } else if (op == HEGEL_OP_DRAW_IPV4) {
        rc = e->generate_ipv4 (x, t, v);
        n = 4;
      } else {
        rc = e->generate_ipv6 (x, t, v);
      }
      if ((st = eng_status (c, rc, op == HEGEL_OP_DRAW_UUID ? "uuid draw" : "ip address draw",
                            resp)) == HEGEL_RESP_OK)
        hegel__buf_put (resp, v, n);
      return st;
    }
    case HEGEL_OP_DRAW_EMAIL:
    case HEGEL_OP_DRAW_URL:
    case HEGEL_OP_DRAW_DOMAIN: {
      uint64_t max_length = 0;
      if (op == HEGEL_OP_DRAW_DOMAIN) {
        max_length = RD (r, uint64_t);
        if (r->bad) return HEGEL_RESP_OK;
        if (max_length < 4 || max_length > 255)
          return usage_error (resp, "hegel-c: domain max_length must be in 4..255 (0 = 255)");
      }
      hg_strgen * g = NULL;
      rc = value_strgen (e, op, max_length, &g);
      if ((st = eng_status (c, rc, op == HEGEL_OP_DRAW_EMAIL ? "email generator"
                                 : op == HEGEL_OP_DRAW_URL   ? "url generator"
                                                             : "domain generator", resp)))
        return st;
      hg_str s = { NULL, 0 };
      rc = e->generate_string (x, t, g, &s);
      if ((st = eng_status (c, rc, "string draw", resp)) == HEGEL_RESP_OK) {
        hegel__buf_put (resp, s.data, s.len);
        e->owned_string_free (x, &s);
      }
      return st;
    }
  }
  return usage_error (resp, "hegel-c: unknown value draw op");
}

/* ---- Temporal draws with options, validators, formatters ----
**
** The ops HEGEL_OP_DRAW_DATE_WITH..DRAW_SPAN each have one reader of
** their arguments, temporal_call, which serves two requests: the draw,
** and HEGEL_OP_VALIDATE, the same arguments given to the engine's
** validator instead (so the two can't disagree on what was asked).
** temporal_format reads a value in the encoding the draw answered with,
** for HEGEL_OP_FORMAT.
**
** The engine's builder objects (date options, a span spec) are made and
** freed within the one call that needs them.  A rejection's text is
** copied out at once: freeing the builder is another call on the context
** that holds it. */

#define TEMPORAL_USAGE 1   /* refused by hegel-c itself: `err` is the whole message */

static const char * const span_unit_names[HG_SPAN_UNITS] = {
  "years", "months", "weeks", "days", "hours", "minutes", "seconds", "milliseconds",
  "microseconds", "nanoseconds"
};

static hg_timestamp rd_timestamp (rd * r)
{
  hg_timestamp v;
  v.second = RD (r, int64_t);
  v.nanosecond = RD (r, uint32_t);
  return v;
}

static hg_offset rd_offset (rd * r)
{
  hg_offset v;
  v.seconds = RD (r, int32_t);
  v.known = RD (r, uint8_t) != 0;
  return v;
}

static hg_duration rd_duration (rd * r)
{
  hg_duration v;
  v.seconds = RD (r, int64_t);
  v.nanoseconds = RD (r, int32_t);
  return v;
}

static hg_span rd_span (rd * r)
{
  hg_span v;
  for (int i = 0; i < HG_SPAN_UNITS; i++) v.unit[i] = RD (r, int64_t);
  return v;
}

/* The engine's granularity for a public HEGEL_OFFSET_* one.  The public
** values run finest first, so that 0, the default, is "any offset"; the
** engine's run coarsest first.  An unknown value goes through as it is,
** for the engine to refuse by its number. */
static uint32_t offset_granularity (uint32_t g)
{
  return g <= HG_OFFSET_GRANULARITY_SECONDS ? HG_OFFSET_GRANULARITY_SECONDS - g : g;
}

/* Run temporal op `op` on the arguments in `r`: draw from them (the value
** is appended to `val`), or, when `validate`, only check them (`t` and
** `val` unused).  Returns the engine's code; for anything but OK,
** STOP_TEST and ASSUME the reason is in `err`.  A truncated request
** returns OK with r->bad set. */
static int temporal_call (const hg_engine * e, hg_tc * t, uint8_t op, rd * r, int validate,
                          hegel_buf * val, char * err, size_t errcap)
{
  hg_context * x = e->ctx;
  int rc = HG_OK;
  err[0] = '\0';

  switch (op) {
    case HEGEL_OP_DRAW_DATE_WITH: {
      hg_date min = rd_date (r), max = rd_date (r), v = { 0, 0, 0 };
      uint32_t weekdays = RD (r, uint32_t), months = RD (r, uint32_t);
      if (r->bad) return HG_OK;
      hg_dateopts * o = NULL;               /* NULL = every weekday and month */
      if (weekdays || months) {
        rc = e->date_options_new (x, &o);
        if (rc == HG_OK && weekdays) rc = e->date_options_set_weekdays (x, o, weekdays);
        if (rc == HG_OK && months) rc = e->date_options_set_months (x, o, months);
      }
      if (rc == HG_OK)
        rc = validate ? e->validate_date (x, min, max, o)
                      : e->generate_date (x, t, min, max, o, &v);
      if (rc != HG_OK) snprintf (err, errcap, "%s", hg_last_error (e));
      e->date_options_free (x, o);
      if (rc == HG_OK && !validate) put_date (val, v);
      return rc;
    }
    case HEGEL_OP_DRAW_TIME_WITH: {
      hg_time min = rd_time (r), max = rd_time (r), v = { 0, 0, 0, 0 };
      uint32_t precision = RD (r, uint32_t);
      if (r->bad) return HG_OK;
      rc = validate ? e->validate_time (x, min, max, precision)
                    : e->generate_time (x, t, min, max, precision, &v);
      if (rc == HG_OK && !validate) put_time (val, v);
      break;
    }
    case HEGEL_OP_DRAW_DATETIME_WITH: {
      hg_datetime min, max, v = { { 0, 0, 0 }, { 0, 0, 0, 0 } };
      min.date = rd_date (r);
      min.time = rd_time (r);
      max.date = rd_date (r);
      max.time = rd_time (r);
      uint32_t precision = RD (r, uint32_t);
      if (r->bad) return HG_OK;
      rc = validate ? e->validate_datetime (x, min, max, precision)
                    : e->generate_datetime (x, t, min, max, precision, &v);
      if (rc == HG_OK && !validate) {
        put_date (val, v.date);
        put_time (val, v.time);
      }
      break;
    }
    case HEGEL_OP_DRAW_TIMESTAMP: {
      hg_timestamp min = rd_timestamp (r), max = rd_timestamp (r), v = { 0, 0 };
      uint32_t precision = RD (r, uint32_t);
      if (r->bad) return HG_OK;
      rc = validate ? e->validate_timestamp (x, min, max, precision)
                    : e->generate_timestamp (x, t, min, max, precision, &v);
      if (rc == HG_OK && !validate) {
        HEGEL_BUF_PUT (val, v.second);
        HEGEL_BUF_PUT (val, v.nanosecond);
      }
      break;
    }
    case HEGEL_OP_DRAW_OFFSET: {
      int32_t min = RD (r, int32_t), max = RD (r, int32_t);
      uint32_t granularity = offset_granularity (RD (r, uint32_t));
      bool allow_unknown = RD (r, uint8_t) != 0;
      hg_offset v = { 0, true };
      if (r->bad) return HG_OK;
      rc = validate ? e->validate_offset (x, min, max, granularity, allow_unknown)
                    : e->generate_offset (x, t, min, max, granularity, allow_unknown, &v);
      if (rc == HG_OK && !validate) {
        uint8_t known = v.known;
        HEGEL_BUF_PUT (val, v.seconds);
        HEGEL_BUF_PUT (val, known);
      }
      break;
    }
    case HEGEL_OP_DRAW_DURATION: {
      hg_duration min = rd_duration (r), max = rd_duration (r), v = { 0, 0 };
      uint32_t precision = RD (r, uint32_t);
      if (r->bad) return HG_OK;
      rc = validate ? e->validate_duration (x, min, max, precision)
                    : e->generate_duration (x, t, min, max, precision, &v);
      if (rc == HG_OK && !validate) {
        HEGEL_BUF_PUT (val, v.seconds);
        HEGEL_BUF_PUT (val, v.nanoseconds);
      }
      break;
    }
    case HEGEL_OP_DRAW_SPAN: {
      uint32_t sign = RD (r, uint32_t), units = RD (r, uint32_t);
      hg_span min = rd_span (r), max = rd_span (r), v;
      memset (&v, 0, sizeof v);
      if (r->bad) return HG_OK;
      /* A bound on a unit the mask leaves out is a forgotten bit, not a
      ** unit to drop quietly. */
      for (int i = 0; i < HG_SPAN_UNITS; i++)
        if (!(units >> i & 1) && (min.unit[i] || max.unit[i])) {
          snprintf (err, errcap, "hegel-c: span spec bounds %s, but its units mask does not "
                    "enable them (HEGEL_SPAN_UNIT_* bit %d)", span_unit_names[i], i);
          return TEMPORAL_USAGE;
        }
      hg_spanspec * s = NULL;
      rc = e->span_spec_new (x, &s);
      if (rc == HG_OK) rc = e->span_spec_set_sign (x, s, sign);
      for (uint32_t i = 0; rc == HG_OK && i < 32; i++)    /* a bit past the ten units: */
        if (units >> i & 1)                               /* the engine names it       */
          rc = e->span_spec_set_unit_bounds (x, s, i, i < HG_SPAN_UNITS ? min.unit[i] : 0,
                                             i < HG_SPAN_UNITS ? max.unit[i] : 0);
      if (rc == HG_OK)
        rc = validate ? e->span_spec_validate (x, s) : e->generate_span (x, t, s, &v);
      if (rc != HG_OK) snprintf (err, errcap, "%s", hg_last_error (e));
      e->span_spec_free (x, s);
      if (rc == HG_OK && !validate) hegel__buf_put (val, v.unit, sizeof v.unit);
      return rc;
    }
    default:
      snprintf (err, errcap, "hegel-c: unknown temporal op %u", op);
      return TEMPORAL_USAGE;
  }
  if (rc != HG_OK) snprintf (err, errcap, "%s", hg_last_error (e));
  return rc;
}

/* The response status for a temporal draw's code (see eng_status). */
static uint8_t temporal_status (hegel_case_srv * c, int rc, const char * what, const char * err,
                                hegel_buf * resp)
{
  if (rc == HG_OK || rc == HG_E_STOP_TEST || rc == HG_E_ASSUME)
    return eng_status (c, rc, what, resp);
  if (rc == TEMPORAL_USAGE) return usage_error (resp, err);
  char msg[2300];
  int n = snprintf (msg, sizeof msg, "hegel-c: %s rejected by the engine (rc=%d): %s", what, rc,
                    err);
  resp->len = 0;
  hegel__buf_put (resp, msg, (size_t) (n < (int) sizeof msg ? n : (int) sizeof msg - 1));
  return HEGEL_RESP_ERROR;
}

static const char * temporal_what (uint8_t op)
{
  switch (op) {
    case HEGEL_OP_DRAW_DATE_WITH:     return "date draw";
    case HEGEL_OP_DRAW_TIME_WITH:     return "time draw";
    case HEGEL_OP_DRAW_DATETIME_WITH: return "datetime draw";
    case HEGEL_OP_DRAW_TIMESTAMP:     return "timestamp draw";
    case HEGEL_OP_DRAW_OFFSET:        return "offset draw";
    case HEGEL_OP_DRAW_DURATION:      return "duration draw";
    default:                          return "span draw";
  }
}

/* The engine's text for a value of temporal op `op`, read from `r` in the
** encoding that op answers with.  `out` is the engine's, to free. */
static int temporal_format (const hg_engine * e, uint8_t op, rd * r, hg_str * out)
{
  hg_context * x = e->ctx;
  switch (op) {
    case HEGEL_OP_DRAW_DATE_WITH: {
      hg_date v = rd_date (r);
      return r->bad ? HG_OK : e->format_date (x, v, out);
    }
    case HEGEL_OP_DRAW_TIME_WITH: {
      hg_time v = rd_time (r);
      return r->bad ? HG_OK : e->format_time (x, v, out);
    }
    case HEGEL_OP_DRAW_DATETIME_WITH: {
      hg_datetime v;
      v.date = rd_date (r);
      v.time = rd_time (r);
      return r->bad ? HG_OK : e->format_datetime (x, v, out);
    }
    case HEGEL_OP_DRAW_TIMESTAMP: {
      hg_timestamp v = rd_timestamp (r);
      return r->bad ? HG_OK : e->format_timestamp (x, v, out);
    }
    case HEGEL_OP_DRAW_OFFSET: {
      hg_offset v = rd_offset (r);
      return r->bad ? HG_OK : e->format_offset (x, v, out);
    }
    case HEGEL_OP_DRAW_DURATION: {
      hg_duration v = rd_duration (r);
      return r->bad ? HG_OK : e->format_duration (x, v, out);
    }
    default: {
      hg_span v = rd_span (r);
      return r->bad ? HG_OK : e->format_span (x, &v, out);
    }
  }
}

/* ---- Zone sources ----
**
** A zone source is custom zone data given to the engine, part of it
** through callbacks (an oracle's, a loader's).  A callback can only run
** in the process that owns the engine, which in fork mode is the parent
** of every test case, so sources are not per-case objects: they live in
** this process-wide table, are built by direct engine calls made OUTSIDE
** any test case (main (), like hegel_register_profile), and a test body
** names one by its index, which is all that crosses the wire:
**
**   0    the process's default source (the engine resolves it)
**   -1   the bundled database (a handle made on first use)
**   n    g_zsources[n - 1], the n-th source hegel_zone_source_new made
**
** The three ways a body runs:
**   nofork      the table is in the body's own process; the building
**               functions still refuse to run inside a test case, so the
**               rules are the same in every mode.
**   fork        the child inherits a copy of the table it never reads
**               (the parent resolves the index); a loader runs in the
**               parent, when the parent serves the draw that needs it.
**   fork-clean  the re-executed child runs main () again: there the
**               building functions do nothing but count, so that
**               hegel_zone_source_new hands out the same indices as in
**               the parent, whose table is the one used.  No engine call,
**               no callback in the child.
**
** While a callback runs the engine is in the middle of a call, in nofork
** mode one made for the test case: hegel__zone_callback tells the body
** side (hegel__call, hegel__escape) to refuse to re-enter the engine or
** longjmp across it, and the building functions accept only what a
** loader is for, adding to the source it loads, through the context and
** the borrowed handle the engine gave it. */

int hegel__zone_callback = 0;

typedef struct {
  int64_t                id;        /* the source the loader belongs to */
  hegel_zone_loader_fn   fn;
  void                 * ctx;
  void                (* release) (void * ctx);
} zone_loader;

/* The callback running (the innermost: a loader may probe an oracle). */
typedef struct {
  hg_context * ctx;       /* the context the engine handed it                   */
  hg_zsource * source;    /* a loader: the source to add to; NULL in an oracle  */
  int64_t      id;        /* ... and its index                                  */
} zone_cb;

static hg_zsource ** g_zsources = NULL;       /* NULL once freed */
static int64_t       g_n_zsources = 0;
static int64_t       g_default_zsource = 0;   /* index made the default; 0 = the bundled one */
static hg_zsource *  g_bundled_zsource = NULL;
static zone_cb       g_zone_cb;

static hg_str zstr (const char * s)
{
  return (hg_str){ s ? s : "", s ? strlen (s) : 0 };
}

static zone_cb zone_cb_enter (hg_context * ctx, hg_zsource * source, int64_t id)
{
  zone_cb saved = g_zone_cb;
  g_zone_cb = (zone_cb){ ctx, source, id };
  hegel__zone_callback++;
  return saved;
}

static void zone_cb_leave (zone_cb saved)
{
  hegel__zone_callback--;
  g_zone_cb = saved;
}

void hegel_zone_callback_error (const char * message)
{
  if (!hegel__zone_callback) {
    fprintf (stderr, "hegel-c: hegel_zone_callback_error outside a zone-source callback: %s\n",
             message ? message : "(no message)");
    return;
  }
  const hg_engine * e = hg_engine_get ();
  if (e->context_set_error (g_zone_cb.ctx, zstr (message)) != HG_OK)
    e->context_set_error (g_zone_cb.ctx, HG_STR_Z ("hegel-c: a zone-source callback failed "
                                                   "(its message was not UTF-8)"));
}

#define ZS_GO      0   /* make the engine call                                  */
#define ZS_FAILED  1   /* refused: return 1                                     */
#define ZS_REPLAY  2   /* a fork-clean child replaying main (): return success  */

/* Where is building function `fn` called from, and may it run?  Inside a
** loader only `in_loader` functions may, on the source being loaded
** (ZS_GO with the loader's context and handle).  Inside a test case:
** a health failure (no return).  Otherwise ZS_GO with the process context
** and no source yet (zsource_begin looks it up). */
static int zsource_site (const char * fn, hegel_zone_source source, int in_loader,
                         const hg_engine ** e, hg_context ** x, hg_zsource ** src)
{
  char msg[256];
  *src = NULL;
  if (hegel__zone_callback) {
    *e = hg_engine_get ();
    if (in_loader && g_zone_cb.source && source.id == g_zone_cb.id) {
      *x = g_zone_cb.ctx;
      *src = g_zone_cb.source;
      return ZS_GO;
    }
    snprintf (msg, sizeof msg, "hegel-c: %s inside a zone-source callback: a loader may only "
              "add zones, links and declarations to the source it was called for", fn);
    (*e)->context_set_error (g_zone_cb.ctx, HG_STR_Z (msg));
    return ZS_FAILED;
  }
  if (hegel__current_tc) {
    snprintf (msg, sizeof msg, "hegel-c: %s inside a test case: zone sources are built in "
              "main (), before the run (they live in the process that owns the engine)", fn);
    hegel_health_fail (msg);
  }
  if (hegel__clean_child_replaying ()) return ZS_REPLAY;
  *e = hg_engine_get ();
  if (!*e) return ZS_FAILED;
  *x = (*e)->ctx;
  return ZS_GO;
}

/* zsource_site for a function that works on an existing source. */
static int zsource_begin (const char * fn, hegel_zone_source source, int in_loader,
                          const hg_engine ** e, hg_context ** x, hg_zsource ** src)
{
  int site = zsource_site (fn, source, in_loader, e, x, src);
  if (site != ZS_GO || *src) return site;
  if (source.id < 1 || source.id > g_n_zsources || !g_zsources[source.id - 1]) {
    fprintf (stderr, "hegel-c: %s: zone source handle %lld is not a source "
             "hegel_zone_source_new made (or it was freed)\n", fn, (long long) source.id);
    return ZS_FAILED;
  }
  *src = g_zsources[source.id - 1];
  return ZS_GO;
}

/* The result of a building function's engine call.  Inside a loader the
** engine's reason is already on the loader's context, where the engine
** will look for it; elsewhere it is printed. */
static int zsource_end (const hg_engine * e, int rc, const char * fn, const char * name)
{
  if (rc == HG_OK) return 0;
  if (!hegel__zone_callback)
    fprintf (stderr, "hegel-c: %s (\"%s\"): %s\n", fn, name ? name : "", hg_last_error (e));
  return 1;
}

hegel_zone_source hegel_zone_source_new (void)
{
  static const char fn[] = "hegel_zone_source_new";
  hegel_zone_source none = { 0 }, any = { 0 };
  const hg_engine * e;
  hg_context * x;
  hg_zsource * src;
  int site = zsource_site (fn, any, 0, &e, &x, &src);
  if (site == ZS_FAILED) return none;
  if (site == ZS_GO) {
    if (e->zone_source_new (x, &src) != HG_OK) {
      zsource_end (e, 1, fn, NULL);
      return none;
    }
    g_zsources = realloc (g_zsources, (size_t) (g_n_zsources + 1) * sizeof *g_zsources);
    if (!g_zsources) abort ();
    g_zsources[g_n_zsources] = src;
  }
  return (hegel_zone_source){ ++g_n_zsources };   /* ZS_REPLAY: the same number, no source */
}

hegel_zone_source hegel_zone_source_bundled (void)
{
  return (hegel_zone_source){ -1 };
}

int hegel_zone_source_free (hegel_zone_source source)
{
  static const char fn[] = "hegel_zone_source_free";
  const hg_engine * e;
  hg_context * x;
  hg_zsource * src;
  int site = zsource_begin (fn, source, 0, &e, &x, &src);
  if (site != ZS_GO) return site == ZS_FAILED;
  if (source.id == g_default_zsource) {
    fprintf (stderr, "hegel-c: %s: source %lld is the process's default zone source; call "
             "hegel_set_default_zone_source ((hegel_zone_source) { 0 }) first\n", fn,
             (long long) source.id);
    return 1;
  }
  g_zsources[source.id - 1] = NULL;
  return zsource_end (e, e->zone_source_free (x, src), fn, NULL);
}

int hegel_zone_source_add_tzif (hegel_zone_source source, const char * name,
                                const uint8_t * bytes, size_t len)
{
  static const char fn[] = "hegel_zone_source_add_tzif";
  const hg_engine * e;
  hg_context * x;
  hg_zsource * src;
  int site = zsource_begin (fn, source, 1, &e, &x, &src);
  if (site != ZS_GO) return site == ZS_FAILED;
  return zsource_end (e, e->zone_source_add_tzif (x, src, zstr (name), bytes, len), fn, name);
}

static hg_zone_type zone_type (const hegel_zone_type * t)
{
  hg_zone_type v;
  memset (&v, 0, sizeof v);
  v.utoff = t->utoff;
  v.is_dst = t->is_dst;
  v.abbreviation = zstr (t->abbreviation);
  return v;
}

static hg_zone_rule_date zone_rule_date (const hegel_zone_rule_date * d)
{
  hg_zone_rule_date v;
  memset (&v, 0, sizeof v);
  v.kind = d->kind;
  v.day = d->day;
  v.month = d->month;
  v.week = d->week;
  v.weekday = d->weekday;
  v.time = d->time;
  return v;
}

int hegel_zone_source_add_zone (hegel_zone_source source, const char * name,
                                const hegel_zone_data * data)
{
  static const char fn[] = "hegel_zone_source_add_zone";
  const hg_engine * e;
  hg_context * x;
  hg_zsource * src;
  int site = zsource_begin (fn, source, 1, &e, &x, &src);
  if (site != ZS_GO) return site == ZS_FAILED;
  if (!data)    /* the engine says what is missing */
    return zsource_end (e, e->zone_source_add_zone (x, src, zstr (name), NULL), fn, name);

  hg_zone_data d;
  hg_zone_transition * tr = NULL;
  memset (&d, 0, sizeof d);
  if (data->transitions && data->n_transitions) {
    tr = calloc (data->n_transitions, sizeof *tr);
    if (!tr) abort ();
    for (size_t i = 0; i < data->n_transitions; i++) {
      tr[i].instant = data->transitions[i].instant;
      tr[i].local_type = zone_type (&data->transitions[i].type);
    }
  }
  d.initial = zone_type (&data->initial);
  d.transitions = tr;
  d.transition_count = data->n_transitions;   /* without transitions: the engine refuses */
  d.after = data->after;
  d.standard = zone_type (&data->standard);
  d.has_dst = data->has_dst;
  d.dst = zone_type (&data->dst);
  d.dst_start = zone_rule_date (&data->dst_start);
  d.dst_end = zone_rule_date (&data->dst_end);
  d.last_year = data->last_year;
  int rc = e->zone_source_add_zone (x, src, zstr (name), &d);
  free (tr);
  return zsource_end (e, rc, fn, name);
}

static int32_t zone_oracle_offset (void * user_data, hg_context * ctx, int64_t instant,
                                   hg_zone_type * out_type)
{
  const hegel_zone_oracle * o = user_data;
  hegel_zone_type t = { 0, false, NULL };
  zone_cb saved = zone_cb_enter (ctx, NULL, 0);
  int rc = o->offset_at (instant, &t, o->ctx);
  zone_cb_leave (saved);
  if (rc == 0) *out_type = zone_type (&t);
  return rc;
}

static int32_t zone_oracle_next (void * user_data, hg_context * ctx, int64_t after,
                                 bool * out_found, int64_t * out_instant)
{
  const hegel_zone_oracle * o = user_data;
  zone_cb saved = zone_cb_enter (ctx, NULL, 0);
  int rc = o->next_transition (after, out_found, out_instant, o->ctx);
  zone_cb_leave (saved);
  return rc;
}

int hegel_zone_source_add_oracle (hegel_zone_source source, const char * name,
                                  const hegel_zone_oracle * oracle)
{
  static const char fn[] = "hegel_zone_source_add_oracle";
  const hg_engine * e;
  hg_context * x;
  hg_zsource * src;
  int site = zsource_begin (fn, source, 1, &e, &x, &src);
  if (site != ZS_GO) return site == ZS_FAILED;
  if (!oracle)
    return zsource_end (e, e->zone_source_add_oracle (x, src, zstr (name), NULL), fn, name);
  hg_zone_oracle o;
  memset (&o, 0, sizeof o);
  o.offset_at = oracle->offset_at ? zone_oracle_offset : NULL;
  o.next_transition = oracle->next_transition ? zone_oracle_next : NULL;
  o.user_data = (void *) oracle;
  o.first_year = oracle->first_year;
  o.last_year = oracle->last_year;
  o.after = oracle->after;
  return zsource_end (e, e->zone_source_add_oracle (x, src, zstr (name), &o), fn, name);
}

int hegel_zone_source_add_link (hegel_zone_source source, const char * name,
                                const char * target)
{
  static const char fn[] = "hegel_zone_source_add_link";
  const hg_engine * e;
  hg_context * x;
  hg_zsource * src;
  int site = zsource_begin (fn, source, 1, &e, &x, &src);
  if (site != ZS_GO) return site == ZS_FAILED;
  return zsource_end (e, e->zone_source_add_link (x, src, zstr (name), zstr (target)), fn, name);
}

int hegel_zone_source_declare (hegel_zone_source source, const char * const * names,
                               size_t n_names)
{
  static const char fn[] = "hegel_zone_source_declare";
  const hg_engine * e;
  hg_context * x;
  hg_zsource * src;
  int site = zsource_begin (fn, source, 1, &e, &x, &src);
  if (site != ZS_GO) return site == ZS_FAILED;
  if (!names) n_names = 0;
  hg_str * v = calloc (n_names ? n_names : 1, sizeof *v);
  if (!v) abort ();
  for (size_t i = 0; i < n_names; i++)    /* a NULL name stays NULL: the engine refuses it */
    v[i] = (hg_str){ names[i], names[i] ? strlen (names[i]) : 0 };
  int rc = e->zone_source_declare (x, src, v, n_names);
  free (v);
  return zsource_end (e, rc, fn, n_names && names[0] ? names[0] : NULL);
}

static int32_t zone_loader_call (void * user_data, hg_context * ctx, hg_zsource * source,
                                 hg_str name)
{
  zone_loader * l = user_data;
  char * z = malloc (name.len + 1);
  if (!z) abort ();
  if (name.len) memcpy (z, name.data, name.len);
  z[name.len] = '\0';
  zone_cb saved = zone_cb_enter (ctx, source, l->id);
  int rc = l->fn ((hegel_zone_source){ l->id }, z, l->ctx);
  zone_cb_leave (saved);
  free (z);
  return rc;
}

static void zone_loader_release (void * user_data)
{
  zone_loader * l = user_data;
  if (l->release) l->release (l->ctx);
  free (l);
}

int hegel_zone_source_set_loader (hegel_zone_source source, hegel_zone_loader_fn loader,
                                  void * ctx, void (*release) (void * ctx))
{
  static const char fn[] = "hegel_zone_source_set_loader";
  const hg_engine * e;
  hg_context * x;
  hg_zsource * src;
  int site = zsource_begin (fn, source, 0, &e, &x, &src);
  if (site != ZS_GO) return site == ZS_FAILED;
  if (!loader)
    return zsource_end (e, e->zone_source_set_loader (x, src, NULL, NULL, NULL), fn, NULL);
  zone_loader * l = malloc (sizeof *l);
  if (!l) abort ();
  *l = (zone_loader){ source.id, loader, ctx, release };
  /* The engine owns `l` from here, also when the call fails: it calls
  ** zone_loader_release exactly once. */
  return zsource_end (e, e->zone_source_set_loader (x, src, zone_loader_call, l,
                                                    zone_loader_release), fn, NULL);
}

int hegel_zone_source_set_version (hegel_zone_source source, const char * version)
{
  static const char fn[] = "hegel_zone_source_set_version";
  const hg_engine * e;
  hg_context * x;
  hg_zsource * src;
  int site = zsource_begin (fn, source, 0, &e, &x, &src);
  if (site != ZS_GO) return site == ZS_FAILED;
  return zsource_end (e, e->zone_source_set_version (x, src, zstr (version)), fn, version);
}

int hegel_set_default_zone_source (hegel_zone_source source)
{
  static const char fn[] = "hegel_set_default_zone_source";
  const hg_engine * e;
  hg_context * x;
  hg_zsource * src;
  int bundled = source.id == 0 || source.id == -1;   /* NULL restores the bundled database */
  int site = bundled ? zsource_site (fn, source, 0, &e, &x, &src)
                     : zsource_begin (fn, source, 0, &e, &x, &src);
  if (site != ZS_GO) return site == ZS_FAILED;
  if (e->set_default_zone_source (x, src) != HG_OK) return zsource_end (e, 1, fn, NULL);
  g_default_zsource = bundled ? 0 : source.id;
  return 0;
}

/* The engine's handle for the source a request names.  0 with *out NULL
** for the default source (the engine takes NULL for it) unless `concrete`,
** for the calls that need a handle: then the default is looked up here.
** TEMPORAL_USAGE with `err` filled when the id names no source. */
static int zsource_get (const hg_engine * e, int64_t id, int concrete, hg_zsource ** out,
                        char * err, size_t errcap)
{
  *out = NULL;
  if (id == 0 && !concrete) return HG_OK;
  if (id == 0) id = g_default_zsource ? g_default_zsource : -1;
  if (id == -1) {
    if (!g_bundled_zsource && e->zone_source_bundled (e->ctx, &g_bundled_zsource) != HG_OK) {
      g_bundled_zsource = NULL;
      snprintf (err, errcap, "hegel-c: no handle to the bundled zone source: %s",
                hg_last_error (e));
      return TEMPORAL_USAGE;
    }
    *out = g_bundled_zsource;
    return HG_OK;
  }
  if (id < 1 || id > g_n_zsources || !g_zsources[id - 1]) {
    snprintf (err, errcap, "hegel-c: zone source handle %lld names no source: it is not one "
              "hegel_zone_source_new returned before the run, or it was freed", (long long) id);
    return TEMPORAL_USAGE;
  }
  *out = g_zsources[id - 1];
  return HG_OK;
}

/* ---- Time zones: draws, validators, the zoned formatter, queries ----
**
** zone_call is to HEGEL_OP_DRAW_TIMEZONE..DRAW_ZONED_FOR_ZONE what
** temporal_call is to the temporal draws: the one reader of their
** arguments, drawing or (HEGEL_OP_VALIDATE) only checking.  The engine's
** two specs are built from the request and freed before it is answered,
** so a spec always reads the default source and the names of its source
** as they are now. */

static hg_str rd_lstr (rd * r);

static hg_zoned rd_zoned (rd * r)
{
  hg_zoned v;
  memset (&v, 0, sizeof v);
  v.civil.date = rd_date (r);
  v.civil.time = rd_time (r);
  v.offset_seconds = RD (r, int32_t);
  v.offset_known = RD (r, uint8_t) != 0;
  v.fold = RD (r, uint8_t) != 0;
  v.kind = RD (r, uint32_t);
  v.offset_before = RD (r, int32_t);
  v.offset_after = RD (r, int32_t);
  v.timestamp = rd_timestamp (r);
  return v;
}

static void put_zoned (hegel_buf * b, const hg_zoned * v)
{
  uint8_t known = v->offset_known, fold = v->fold;
  put_date (b, v->civil.date);
  put_time (b, v->civil.time);
  HEGEL_BUF_PUT (b, v->offset_seconds);
  HEGEL_BUF_PUT (b, known);
  HEGEL_BUF_PUT (b, fold);
  HEGEL_BUF_PUT (b, v->kind);
  HEGEL_BUF_PUT (b, v->offset_before);
  HEGEL_BUF_PUT (b, v->offset_after);
  HEGEL_BUF_PUT (b, v->timestamp.second);
  HEGEL_BUF_PUT (b, v->timestamp.nanosecond);
}

/* Build the engine's time zone spec from a "tzspec".  Returns the engine's
** code (or TEMPORAL_USAGE), the reason in `err`; *out is to free either
** way.  A truncated request returns OK with r->bad set. */
static int tzspec_read (const hg_engine * e, rd * r, hg_tzspec ** out, char * err,
                        size_t errcap)
{
  hg_context * x = e->ctx;
  *out = NULL;
  int64_t source = RD (r, int64_t);
  uint8_t flags = RD (r, uint8_t);
  uint32_t n = RD (r, uint32_t);
  if (r->bad || n > r->left / sizeof (uint32_t)) {
    r->bad = 1;
    return HG_OK;
  }
  hg_str * names = calloc (n ? n : 1, sizeof *names);
  if (!names) abort ();
  for (uint32_t i = 0; i < n; i++) names[i] = rd_lstr (r);
  hg_zsource * src = NULL;
  int rc = r->bad ? HG_OK : zsource_get (e, source, 0, &src, err, errcap);
  if (r->bad || rc != HG_OK) {
    free (names);
    return rc;
  }
  rc = e->timezone_spec_new (x, out);
  if (rc == HG_OK && src) rc = e->timezone_spec_set_source (x, *out, src);
  if (rc == HG_OK && (flags & HEGEL_TZSPEC_NAMES))
    rc = e->timezone_spec_set_names (x, *out, names, n);
  if (rc == HG_OK && (flags & HEGEL_TZSPEC_NO_LINKS))
    rc = e->timezone_spec_set_links (x, *out, false);
  if (rc == HG_OK && (flags & HEGEL_TZSPEC_LEGACY))
    rc = e->timezone_spec_set_legacy (x, *out, true);
  if (rc == HG_OK && (flags & HEGEL_TZSPEC_UNKNOWN))
    rc = e->timezone_spec_set_unknown (x, *out, true);
  if (rc == HG_OK && (flags & HEGEL_TZSPEC_OPAQUE))
    rc = e->timezone_spec_set_opaque (x, *out, true);
  if (rc != HG_OK) snprintf (err, errcap, "%s", hg_last_error (e));
  free (names);
  return rc;
}

/* The same for a "zspec" and the engine's zoned spec. */
static int zspec_read (const hg_engine * e, rd * r, hg_zonedspec ** out, char * err,
                       size_t errcap)
{
  hg_context * x = e->ctx;
  hg_datetime cmin, cmax;
  *out = NULL;
  uint8_t bounds = RD (r, uint8_t);
  cmin.date = rd_date (r);
  cmin.time = rd_time (r);
  cmax.date = rd_date (r);
  cmax.time = rd_time (r);
  hg_timestamp imin = rd_timestamp (r), imax = rd_timestamp (r);
  uint32_t precision = RD (r, uint32_t), imaginary = RD (r, uint32_t);
  uint32_t ambiguous = RD (r, uint32_t);
  if (r->bad) return HG_OK;
  int rc = e->zoned_spec_new (x, out);
  if (rc == HG_OK && (bounds & 1)) rc = e->zoned_spec_set_civil_bounds (x, *out, cmin, cmax);
  if (rc == HG_OK && (bounds & 2)) rc = e->zoned_spec_set_instant_bounds (x, *out, imin, imax);
  if (rc == HG_OK && precision) rc = e->zoned_spec_set_precision (x, *out, precision);
  if (rc == HG_OK && imaginary) rc = e->zoned_spec_set_imaginary (x, *out, imaginary);
  if (rc == HG_OK && ambiguous) rc = e->zoned_spec_set_ambiguous (x, *out, ambiguous);
  if (rc != HG_OK) snprintf (err, errcap, "%s", hg_last_error (e));
  return rc;
}

/* Run zone draw `op` on the arguments in `r`, or only check them when
** `validate` (DRAW_TIMEZONE and DRAW_ZONED): temporal_call's contract. */
static int zone_call (const hg_engine * e, hg_tc * t, uint8_t op, rd * r, int validate,
                      hegel_buf * val, char * err, size_t errcap)
{
  hg_context * x = e->ctx;
  hg_tzspec * zones = NULL;
  hg_zonedspec * spec = NULL;
  hg_zsource * src = NULL;
  hg_str zone = { NULL, 0 }, name = { NULL, 0 };
  hg_zoned v;
  int rc = HG_OK;
  memset (&v, 0, sizeof v);
  err[0] = '\0';

  if (op == HEGEL_OP_DRAW_ZONED_FOR_ZONE) {
    int64_t source = RD (r, int64_t);
    zone = rd_lstr (r);
    if (!r->bad) rc = zsource_get (e, source, 0, &src, err, errcap);
  } else {
    rc = tzspec_read (e, r, &zones, err, errcap);
  }
  if (rc == HG_OK && !r->bad && op != HEGEL_OP_DRAW_TIMEZONE)
    rc = zspec_read (e, r, &spec, err, errcap);

  if (rc == HG_OK && !r->bad) {
    if (validate) {
      rc = e->timezone_spec_validate (x, zones);
      if (rc == HG_OK && spec) rc = e->zoned_spec_validate (x, spec);
    } else if (op == HEGEL_OP_DRAW_TIMEZONE) {
      rc = e->generate_timezone (x, t, zones, &name);
    } else if (op == HEGEL_OP_DRAW_ZONED) {
      rc = e->generate_zoned_datetime (x, t, zones, spec, &v, &name);
    } else {
      rc = e->generate_zoned_datetime_for_zone (x, t, src, zone, spec, &v);
    }
    /* Copied before the frees below, which are calls on the same context. */
    if (rc != HG_OK) snprintf (err, errcap, "%s", hg_last_error (e));
  }
  if (rc == HG_OK && !r->bad && !validate) {
    if (op != HEGEL_OP_DRAW_TIMEZONE) put_zoned (val, &v);
    if (op != HEGEL_OP_DRAW_ZONED_FOR_ZONE) {
      hegel__buf_put (val, name.data, name.len);
      e->owned_string_free (x, &name);
    }
  }
  e->timezone_spec_free (x, zones);
  e->zoned_spec_free (x, spec);
  return rc;
}

static const char * zone_what (uint8_t op)
{
  return op == HEGEL_OP_DRAW_TIMEZONE ? "time zone draw" : "zoned datetime draw";
}

/* HEGEL_OP_FORMAT for a zoned datetime: the value as DRAW_ZONED answers
** it, the zone name last. */
static int zoned_format (const hg_engine * e, rd * r, hg_str * out)
{
  hg_zoned v = rd_zoned (r);
  if (r->bad) return HG_OK;
  return e->format_zoned_datetime (e->ctx, &v, (hg_str){ (const char *) r->p, r->left }, out);
}

/* Serve one query op (the HEGEL_OP_TZ_INFO..ZSRC_NAME range). */
static uint8_t serve_zone_query (hegel_case_srv * c, uint8_t op, rd * r, hegel_buf * resp)
{
  const hg_engine * e = c->e;
  hg_context * x = e->ctx;
  hg_zsource * src = NULL;
  hg_str s = { NULL, 0 };
  char err[512];
  uint8_t st;
  int rc;

  if (op == HEGEL_OP_TZDB_VERSION) {
    rc = e->tzdb_version (x, &s);
    if ((st = eng_status (c, rc, "tzdb_version", resp)) == HEGEL_RESP_OK)
      hegel__buf_put (resp, s.data, s.len);
    return st;
  }

  /* The readers of a source itself need a handle, also for the default. */
  int concrete = op == HEGEL_OP_ZSRC_VERSION || op == HEGEL_OP_ZSRC_NAME_COUNT
                 || op == HEGEL_OP_ZSRC_NAME;
  int64_t source = RD (r, int64_t);
  if (r->bad) return HEGEL_RESP_OK;   /* reported as truncated by the caller */
  if (zsource_get (e, source, concrete, &src, err, sizeof err) != HG_OK)
    return usage_error (resp, err);

  switch (op) {
    case HEGEL_OP_TZ_INFO: {
      hg_str name = { (const char *) r->p, r->left };
      hg_tz_info v;
      memset (&v, 0, sizeof v);
      rc = src ? e->timezone_info_in (x, src, name, &v) : e->timezone_info (x, name, &v);
      if ((st = eng_status (c, rc, "time zone info", resp)) == HEGEL_RESP_OK) {
        uint8_t known = v.known, is_link = v.is_link;
        HEGEL_BUF_PUT (resp, known);
        HEGEL_BUF_PUT (resp, is_link);
        HEGEL_BUF_PUT (resp, v.rank);
        HEGEL_BUF_PUT (resp, v.tags);
        hegel__buf_put (resp, v.primary_name.data, v.primary_name.len);
      }
      return st;
    }
    case HEGEL_OP_TZ_RESOLVE: {
      hg_datetime civil;
      civil.date = rd_date (r);
      civil.time = rd_time (r);
      if (r->bad) return HEGEL_RESP_OK;
      hg_str name = { (const char *) r->p, r->left };
      hg_tz_resolution v;
      memset (&v, 0, sizeof v);
      rc = src ? e->timezone_resolve_in (x, src, name, civil, &v)
               : e->timezone_resolve (x, name, civil, &v);
      if ((st = eng_status (c, rc, "time zone resolve", resp)) == HEGEL_RESP_OK) {
        uint8_t known = v.offset_known;
        HEGEL_BUF_PUT (resp, v.kind);
        HEGEL_BUF_PUT (resp, v.offset_before);
        HEGEL_BUF_PUT (resp, v.offset_after);
        HEGEL_BUF_PUT (resp, v.offset_seconds);
        HEGEL_BUF_PUT (resp, known);
        HEGEL_BUF_PUT (resp, v.timestamp.second);
        HEGEL_BUF_PUT (resp, v.timestamp.nanosecond);
      }
      return st;
    }
    case HEGEL_OP_TZ_OFFSET_AT: {
      hg_timestamp at = rd_timestamp (r);
      if (r->bad) return HEGEL_RESP_OK;
      hg_str name = { (const char *) r->p, r->left };
      hg_tz_offset v;
      memset (&v, 0, sizeof v);
      rc = src ? e->timezone_offset_at_in (x, src, name, at, &v)
               : e->timezone_offset_at (x, name, at, &v);
      if ((st = eng_status (c, rc, "time zone offset_at", resp)) == HEGEL_RESP_OK) {
        uint8_t known = v.offset_known, is_dst = v.is_dst;
        HEGEL_BUF_PUT (resp, v.offset_seconds);
        HEGEL_BUF_PUT (resp, known);
        HEGEL_BUF_PUT (resp, is_dst);
        hegel__buf_put (resp, v.abbreviation.data, v.abbreviation.len);
      }
      return st;
    }
    case HEGEL_OP_ZSRC_VERSION:
      rc = e->zone_source_version (x, src, &s);
      if ((st = eng_status (c, rc, "zone source version", resp)) == HEGEL_RESP_OK)
        hegel__buf_put (resp, s.data, s.len);
      return st;
    case HEGEL_OP_ZSRC_NAME_COUNT: {
      size_t n = 0;
      rc = e->zone_source_name_count (x, src, &n);
      uint64_t count = n;
      if ((st = eng_status (c, rc, "zone source name count", resp)) == HEGEL_RESP_OK)
        HEGEL_BUF_PUT (resp, count);
      return st;
    }
    case HEGEL_OP_ZSRC_NAME: {
      uint64_t index = RD (r, uint64_t);
      if (r->bad) return HEGEL_RESP_OK;
      rc = e->zone_source_name (x, src, (size_t) index, &s);
      if ((st = eng_status (c, rc, "zone source name", resp)) == HEGEL_RESP_OK)
        hegel__buf_put (resp, s.data, s.len);
      return st;
    }
  }
  return usage_error (resp, "hegel-c: unknown zone query op");
}

/* ---- Grammars (Lark) ----
**
** A grammar is compiled once per run, here in the server, and cached by
** the exact bytes of its spec (hegel_internal.h): the text, start rule,
** caps, import dir and explicit terminal names.  Compiled grammars are
** immutable, so every later test case (each a fresh fork child in fork
** mode) reuses one.  %import files are read here, from the spec's import
** dir: the server is the side that owns the engine, and in fork mode it
** shares the child's filesystem and working directory.  Every grammar
** gets the NUL-free alphabet, so pattern-drawn characters are never
** NUL (drawn strings are C strings; a literal "\0" is never drawn).
**
** A draw with explicit terminals is a per-case handle (H_GDRAW): the
** body asks NEXT, gets a terminal index, draws its value with ordinary
** requests, sends PROVIDE, and asks NEXT again until it gets the result. */

typedef struct {
  uint8_t    * key;        /* the spec's bytes */
  uint32_t     klen;
  hg_grammar * g;
} grammar_entry;

static grammar_entry * g_grammars = NULL;
static int             g_n_grammars = 0;

static void grammar_cache_free (const hg_engine * e)
{
  for (int i = 0; i < g_n_grammars; i++) {
    if (e) e->grammar_free (e->ctx, g_grammars[i].g);
    free (g_grammars[i].key);
  }
  free (g_grammars);
  g_grammars = NULL;
  g_n_grammars = 0;
}

/* One (u32 len, bytes) field of a spec. */
static hg_str rd_lstr (rd * r)
{
  uint32_t l = RD (r, uint32_t);
  if (r->bad || r->left < l) { r->bad = 1; return (hg_str){ NULL, 0 }; }
  hg_str s = { (const char *) r->p, l };
  r->p += l;
  r->left -= l;
  return s;
}

/* The text of %import file `path` under `dir`: 0 with *text = malloc'd
** contents, 0 with *text = NULL when there is no such file (the engine
** then falls back on its bundled grammars), -1 with `err` filled on a
** read error. */
static int read_grammar_file (hg_str dir, hg_str path, char ** text, size_t * tlen,
                              char * err, size_t errcap)
{
  *text = NULL;
  *tlen = 0;
  if (!dir.len) return 0;
  char * full = malloc (dir.len + path.len + 2);
  if (!full) abort ();
  memcpy (full, dir.data, dir.len);
  full[dir.len] = '/';
  memcpy (full + dir.len + 1, path.data, path.len);
  full[dir.len + 1 + path.len] = '\0';
  FILE * f = fopen (full, "rb");
  if (!f) {
    int missing = errno == ENOENT || errno == ENOTDIR;
    if (!missing)
      snprintf (err, errcap, "hegel-c: could not read grammar file %s: %s", full,
                strerror (errno));
    free (full);
    return missing ? 0 : -1;
  }
  hegel_buf b;
  hegel__buf_init (&b);
  char chunk[4096];
  size_t n;
  while ((n = fread (chunk, 1, sizeof chunk, f)) > 0) hegel__buf_put (&b, chunk, n);
  int bad = ferror (f);
  fclose (f);
  if (bad) {
    snprintf (err, errcap, "hegel-c: could not read grammar file %s", full);
    hegel__buf_free (&b);
    free (full);
    return -1;
  }
  free (full);
  *text = malloc (b.len + 1);
  if (!*text) abort ();
  memcpy (*text, b.data, b.len);
  *tlen = b.len;
  hegel__buf_free (&b);
  return 0;
}

/* Copy the engine's diagnostic for a failed grammar call into `err`
** (before anything else on the context overwrites it). */
static void grammar_error (const hg_engine * e, int rc, const char * what, char * err,
                           size_t errcap)
{
  snprintf (err, errcap, "hegel-c: %s rejected by the engine (rc=%d): %s", what, rc,
            hg_last_error (e));
}

/* The compiled grammar for a spec, from the run cache or built now.
** NULL with `err` filled when the spec, a file or the grammar is bad. */
static hg_grammar * grammar_get (const hg_engine * e, const uint8_t * spec, uint32_t slen,
                                 char * err, size_t errcap)
{
  for (int i = 0; i < g_n_grammars; i++)
    if (g_grammars[i].klen == slen && memcmp (g_grammars[i].key, spec, slen) == 0)
      return g_grammars[i].g;

  rd r = { spec, slen, 0 };
  uint64_t max_size = RD (&r, uint64_t);
  uint32_t max_depth = RD (&r, uint32_t), nexp = RD (&r, uint32_t);
  hg_str text = rd_lstr (&r), start = rd_lstr (&r), dir = rd_lstr (&r);
  if (r.bad || nexp > r.left / sizeof (uint32_t)) {
    snprintf (err, errcap, "hegel-c: malformed grammar request");
    return NULL;
  }
  hg_str * names = calloc (nexp ? nexp : 1, sizeof *names);
  if (!names) abort ();
  for (uint32_t i = 0; i < nexp; i++) names[i] = rd_lstr (&r);
  if (r.bad) {
    snprintf (err, errcap, "hegel-c: malformed grammar request");
    free (names);
    return NULL;
  }

  hg_grammar * g = NULL;
  hg_gbuilder * b = NULL;
  int rc = e->grammar_builder_new (e->ctx, text, &b);
  if (rc != HG_OK) {
    grammar_error (e, rc, "grammar", err, errcap);
    free (names);
    return NULL;
  }
  int failed = 0;
  for (size_t i = 0; !failed; i++) {
    hg_str path = { NULL, 0 };
    rc = e->grammar_builder_file (e->ctx, b, i, &path);
    if (rc == HG_E_NOT_FOUND) break;
    if (rc != HG_OK) { grammar_error (e, rc, "grammar import", err, errcap); failed = 1; break; }
    char * ftext;
    size_t flen;
    if (read_grammar_file (dir, path, &ftext, &flen, err, errcap) != 0) { failed = 1; break; }
    hg_str fs = { ftext, flen };
    rc = e->grammar_builder_provide (e->ctx, b, i, ftext ? &fs : NULL);
    free (ftext);
    if (rc != HG_OK) {
      char what[600];
      snprintf (what, sizeof what, "grammar import %.*s", (int) path.len, path.data);
      grammar_error (e, rc, what, err, errcap);
      failed = 1;
    }
  }
  if (!failed) {
    if (!g_no_nul_alphabet && (rc = make_text_gen (e, 0, 1, &g_no_nul_alphabet)) != HG_OK) {
      grammar_error (e, rc, "grammar alphabet", err, errcap);
      failed = 1;
    }
  }
  if (!failed) {
    rc = e->grammar_new (e->ctx, b, start.len ? &start : NULL, max_size, max_depth,
                         g_no_nul_alphabet, names, nexp, &g);
    if (rc != HG_OK) { grammar_error (e, rc, "grammar", err, errcap); failed = 1; g = NULL; }
  }
  e->grammar_builder_free (e->ctx, b);
  free (names);
  if (failed) return NULL;

  g_grammars = realloc (g_grammars, (size_t) (g_n_grammars + 1) * sizeof *g_grammars);
  if (!g_grammars) abort ();
  g_grammars[g_n_grammars].key = malloc (slen ? slen : 1);
  if (!g_grammars[g_n_grammars].key) abort ();
  memcpy (g_grammars[g_n_grammars].key, spec, slen);
  g_grammars[g_n_grammars].klen = slen;
  g_grammars[g_n_grammars].g = g;
  g_n_grammars++;
  return g;
}

int hegel__serve_op (hegel_case_srv * c, uint8_t op, const uint8_t * payload, uint32_t len,
                     uint8_t * resp_status, hegel_buf * resp, hegel_outcome * out)
{
  const hg_engine * e = c->e;
  hg_context * x = e->ctx;
  hg_tc * t = c->htc;
  rd r = { payload, len, 0 };
  uint8_t st = HEGEL_RESP_OK;
  int rc;

  switch (op) {

    /* ---- Draws ---- */
    case HEGEL_OP_DRAW_INT: {
      int64_t min = RD (&r, int64_t), max = RD (&r, int64_t), v = 0;
      if (min > max) { st = usage_error (resp, "hegel-c: integer draw with min > max"); break; }
      rc = e->generate_integer (x, t, min, max, &v);
      if ((st = eng_status (c, rc, "integer draw", resp)) == HEGEL_RESP_OK) HEGEL_BUF_PUT (resp, v);
      break;
    }
    case HEGEL_OP_DRAW_U64: {
      uint64_t min = RD (&r, uint64_t), max = RD (&r, uint64_t), v = 0;
      if (min > max) { st = usage_error (resp, "hegel-c: u64 draw with min > max"); break; }
      rc = draw_u64 (e, t, min, max, &v);
      if ((st = eng_status (c, rc, "u64 draw", resp)) == HEGEL_RESP_OK) HEGEL_BUF_PUT (resp, v);
      break;
    }
    case HEGEL_OP_DRAW_FLOAT: {
      double min = RD (&r, double), max = RD (&r, double), v = 0;
      uint32_t width = RD (&r, uint32_t);
      rc = draw_float (e, t, min, max, width, false, 0, false, false, &v);
      if ((st = eng_status (c, rc, "float draw", resp)) == HEGEL_RESP_OK) HEGEL_BUF_PUT (resp, v);
      break;
    }
    case HEGEL_OP_DRAW_FLOAT_WITH: {
      double min = RD (&r, double), max = RD (&r, double), v = 0;
      uint32_t width = RD (&r, uint32_t);
      uint8_t nan = RD (&r, uint8_t);
      int8_t inf = RD (&r, int8_t);
      uint8_t exmin = RD (&r, uint8_t), exmax = RD (&r, uint8_t);
      /* The engine steps an exclusive bound to the next value, and there
      ** is none past +inf (or before -inf): it would draw the infinity
      ** that was excluded.  hegel-rust's floats () refuses these too. */
      if ((exmin && min == INFINITY) || (exmax && max == -INFINITY)) {
        st = usage_error (resp, exmin && min == INFINITY
                          ? "hegel-c: float draw with exclude_min on min = +inf leaves no value"
                          : "hegel-c: float draw with exclude_max on max = -inf leaves no value");
        break;
      }
      rc = draw_float (e, t, min, max, width, nan != 0, inf, exmin != 0, exmax != 0, &v);
      if ((st = eng_status (c, rc, "float draw", resp)) == HEGEL_RESP_OK) HEGEL_BUF_PUT (resp, v);
      break;
    }
    case HEGEL_OP_DRAW_BOOL: {
      double p = RD (&r, double);
      bool b = false;
      rc = e->generate_boolean (x, t, p, false, false, &b);
      uint8_t v = b;
      if ((st = eng_status (c, rc, "boolean draw", resp)) == HEGEL_RESP_OK) HEGEL_BUF_PUT (resp, v);
      break;
    }
    case HEGEL_OP_DRAW_TEXT:
    case HEGEL_OP_DRAW_REGEX: {
      hg_strgen * g = NULL;
      if (op == HEGEL_OP_DRAW_TEXT) {
        uint64_t min = RD (&r, uint64_t), max = RD (&r, uint64_t);
        rc = text_gen (e, min, max, &g);
      } else {
        rc = regex_gen (e, r.p, r.left, &g);
      }
      if ((st = eng_status (c, rc, op == HEGEL_OP_DRAW_TEXT ? "text generator"
                                                           : "regex pattern", resp)))
        break;
      hg_str s = { NULL, 0 };
      rc = e->generate_string (x, t, g, &s);
      if ((st = eng_status (c, rc, "string draw", resp)) == HEGEL_RESP_OK) {
        hegel__buf_put (resp, s.data, s.len);
        e->owned_string_free (x, &s);
      }
      break;
    }
    case HEGEL_OP_DRAW_BYTES: {
      uint64_t min = RD (&r, uint64_t), max = RD (&r, uint64_t);
      hg_bytes b = { NULL, 0 };
      rc = e->generate_bytes (x, t, min, max, &b);
      if ((st = eng_status (c, rc, "bytes draw", resp)) == HEGEL_RESP_OK) {
        hegel__buf_put (resp, b.data, b.len);
        e->generate_bytes_result_free (x, &b);
      }
      break;
    }

    /* ---- Structure ---- */
    case HEGEL_OP_SPAN_START: {
      uint64_t label = RD (&r, uint64_t);
      st = eng_status (c, e->start_span (x, t, label), "start_span", resp);
      break;
    }
    case HEGEL_OP_SPAN_STOP: {
      uint8_t discard = RD (&r, uint8_t);
      st = eng_status (c, e->stop_span (x, t, discard != 0), "stop_span", resp);
      break;
    }
    case HEGEL_OP_COLL_NEW: {
      uint64_t min = RD (&r, uint64_t), max = RD (&r, uint64_t);
      hg_collection * h = NULL;
      if (min > max) { st = usage_error (resp, "hegel-c: collection with min > max"); break; }
      rc = e->new_collection (x, t, min, max, &h);
      if ((st = eng_status (c, rc, "new_collection", resp)) == HEGEL_RESP_OK) {
        int64_t id = add_handle (c, H_COLL, h);
        HEGEL_BUF_PUT (resp, id);
      }
      break;
    }
    case HEGEL_OP_COLL_MORE:
    case HEGEL_OP_COLL_REJECT:
    case HEGEL_OP_COLL_FREE: {
      int64_t id = RD (&r, int64_t);
      hg_collection * h = get_handle (c, id, H_COLL);
      if (!h) { st = usage_error (resp, "hegel-c: stale or invalid collection handle"); break; }
      if (op == HEGEL_OP_COLL_FREE) { free_handle (c, &c->handles[id]); break; }
      if (op == HEGEL_OP_COLL_REJECT) {
        st = eng_status (c, e->collection_reject (x, t, h, NULL), "collection_reject", resp);
        break;
      }
      bool more = false;
      rc = e->collection_more (x, t, h, &more);
      uint8_t v = more;
      if ((st = eng_status (c, rc, "collection_more", resp)) == HEGEL_RESP_OK)
        HEGEL_BUF_PUT (resp, v);
      break;
    }
    case HEGEL_OP_REC_NEW: {
      uint64_t depth = RD (&r, uint64_t), leaves = RD (&r, uint64_t);
      hg_recursion * h = NULL;
      rc = e->new_recursion (x, t, depth, leaves, &h);
      if ((st = eng_status (c, rc, "new_recursion", resp)) == HEGEL_RESP_OK) {
        int64_t id = add_handle (c, H_REC, h);
        HEGEL_BUF_PUT (resp, id);
      }
      break;
    }
    case HEGEL_OP_REC_BRANCH:
    case HEGEL_OP_REC_LEAF:
    case HEGEL_OP_REC_RETRY:
    case HEGEL_OP_REC_FINISH:
    case HEGEL_OP_REC_FREE: {
      int64_t id = RD (&r, int64_t);
      hg_recursion * h = get_handle (c, id, H_REC);
      if (!h) { st = usage_error (resp, "hegel-c: stale or invalid recursion handle"); break; }
      if (op == HEGEL_OP_REC_FREE) { free_handle (c, &c->handles[id]); break; }
      if (op == HEGEL_OP_REC_BRANCH) {
        uint64_t depth = RD (&r, uint64_t);
        bool b = false;
        rc = e->recursion_branch (x, t, h, depth, &b);
        uint8_t v = b;
        if ((st = eng_status (c, rc, "recursion_branch", resp)) == HEGEL_RESP_OK)
          HEGEL_BUF_PUT (resp, v);
        break;
      }
      rc = op == HEGEL_OP_REC_LEAF  ? e->recursion_leaf (x, t, h)
         : op == HEGEL_OP_REC_RETRY ? e->recursion_retry (x, t, h)
         :                            e->recursion_finish (x, t, h);
      st = eng_status (c, rc, "recursion step", resp);
      break;
    }

    /* ---- Stateful ---- */
    case HEGEL_OP_POOL_NEW: {
      hg_pool * h = NULL;
      rc = e->new_pool (x, t, &h);
      if ((st = eng_status (c, rc, "new_pool", resp)) == HEGEL_RESP_OK) {
        int64_t id = add_handle (c, H_POOL, h);
        HEGEL_BUF_PUT (resp, id);
      }
      break;
    }
    case HEGEL_OP_POOL_ADD:
    case HEGEL_OP_POOL_DRAW:
    case HEGEL_OP_POOL_RESTORE:
    case HEGEL_OP_POOL_FREE: {
      int64_t id = RD (&r, int64_t);
      hg_pool * h = get_handle (c, id, H_POOL);
      if (!h) { st = usage_error (resp, "hegel-c: stale or invalid pool handle"); break; }
      if (op == HEGEL_OP_POOL_FREE) { free_handle (c, &c->handles[id]); break; }
      if (op == HEGEL_OP_POOL_RESTORE) {
        int64_t var = RD (&r, int64_t);
        st = eng_status (c, e->pool_restore (x, t, h, var), "pool_restore", resp);
        break;
      }
      int64_t var = 0;
      if (op == HEGEL_OP_POOL_ADD) {
        rc = e->pool_add (x, t, h, &var);
      } else {
        uint8_t consume = RD (&r, uint8_t);
        rc = e->pool_generate (x, t, h, consume != 0, &var);
      }
      if ((st = eng_status (c, rc, "pool draw", resp)) == HEGEL_RESP_OK) HEGEL_BUF_PUT (resp, var);
      break;
    }
    case HEGEL_OP_SM_NEW: {
      uint32_t nrules = RD (&r, uint32_t), ninvs = RD (&r, uint32_t);
      int64_t steps = RD (&r, int64_t);
      uint32_t n = nrules + ninvs;
      hg_str * names = calloc (n ? n : 1, sizeof *names);
      double * weights = calloc (nrules ? nrules : 1, sizeof *weights);
      if (!names || !weights) abort ();
      for (uint32_t i = 0; i < nrules && !r.bad; i++) weights[i] = RD (&r, double);
      for (uint32_t i = 0; i < n && !r.bad; i++) {
        uint32_t l = RD (&r, uint32_t);
        if (r.left < l) { r.bad = 1; break; }
        names[i] = (hg_str){ (const char *) r.p, l };
        r.p += l;
        r.left -= l;
      }
      hg_sm * h = NULL;
      int64_t conc = 0;
      if (r.bad) {
        st = usage_error (resp, "hegel-c: malformed state machine request");
      } else {
        /* Sequential (concurrency 1), every rule in one group 0 with the
        ** weight it was declared with (1.0 = unweighted; the engine
        ** refuses one that is not finite and positive), and invariants
        ** after every rule — the hegel-c contract. */
        static const int64_t group0 = 0;
        rc = e->new_state_machine (x, t, 1, 1, steps, &h);
        for (uint32_t i = 0; rc == 0 && i < nrules; i++)
          rc = e->sm_add_rule (x, t, h, names[i], weights[i], &group0, 1);
        for (uint32_t i = 0; rc == 0 && i < ninvs; i++)
          rc = e->sm_add_invariant (x, t, h, names[nrules + i], true);
        if (rc == 0)
          rc = e->sm_start (x, t, h, &conc);
        if ((st = eng_status (c, rc, "new_state_machine", resp)) == HEGEL_RESP_OK) {
          int64_t id = add_handle (c, H_SM, h);
          HEGEL_BUF_PUT (resp, id);
        } else if (h) {
          e->sm_free (x, h);          /* created, but declaring or starting it failed */
        }
      }
      free (names);
      free (weights);
      break;
    }
    case HEGEL_OP_SM_GROUP:
    case HEGEL_OP_SM_RULE:
    case HEGEL_OP_SM_REJECTED:
    case HEGEL_OP_SM_CHECK_INV:
    case HEGEL_OP_SM_FREE: {
      int64_t id = RD (&r, int64_t);
      hg_sm * h = get_handle (c, id, H_SM);
      if (!h) { st = usage_error (resp, "hegel-c: stale or invalid state machine handle"); break; }
      if (op == HEGEL_OP_SM_FREE) { free_handle (c, &c->handles[id]); break; }
      if (op == HEGEL_OP_SM_REJECTED) {
        st = eng_status (c, e->sm_rule_rejected (x, t, h, 0), "rule_rejected", resp);
        break;
      }
      if (op == HEGEL_OP_SM_CHECK_INV) {
        int64_t inv = RD (&r, int64_t);
        bool b = false;
        rc = e->sm_should_check_invariant (x, t, h, inv, &b);
        uint8_t v = b;
        if ((st = eng_status (c, rc, "should_check_invariant", resp)) == HEGEL_RESP_OK)
          HEGEL_BUF_PUT (resp, v);
        break;
      }
      int64_t v = 0;
      int64_t conc = 0;               /* the round's level: always 1, we asked for 1..1 */
      rc = op == HEGEL_OP_SM_GROUP ? e->sm_next_group (x, t, h, &v, &conc)
                                   : e->sm_next_rule (x, t, h, 0, &v);
      if ((st = eng_status (c, rc, "state machine step", resp)) == HEGEL_RESP_OK)
        HEGEL_BUF_PUT (resp, v);
      break;
    }

    /* ---- Repeat loops ---- */
    case HEGEL_OP_REPEAT_NEW: {
      hg_repeat * h = NULL;
      rc = e->new_repeat (x, t, &h);
      if ((st = eng_status (c, rc, "new_repeat", resp)) == HEGEL_RESP_OK) {
        int64_t id = add_handle (c, H_REPEAT, h);
        HEGEL_BUF_PUT (resp, id);
      } else if (h) {
        e->repeat_free (x, h);
      }
      break;
    }
    case HEGEL_OP_REPEAT_MORE:
    case HEGEL_OP_REPEAT_FAILED:
    case HEGEL_OP_REPEAT_FREE: {
      int64_t id = RD (&r, int64_t);
      hg_repeat * h = get_handle (c, id, H_REPEAT);
      if (!h) { st = usage_error (resp, "hegel-c: stale or invalid repeat handle"); break; }
      if (op == HEGEL_OP_REPEAT_FREE) { free_handle (c, &c->handles[id]); break; }
      if (op == HEGEL_OP_REPEAT_FAILED) {
        c->handles[id].in_iter = 0;
        st = eng_status (c, e->repeat_failed (x, t, h), "repeat_failed", resp);
        break;
      }
      bool more = false;
      rc = e->repeat_more (x, t, h, &more);
      uint8_t v = more;
      c->handles[id].in_iter = rc == HG_OK && more;
      if ((st = eng_status (c, rc, "repeat_more", resp)) == HEGEL_RESP_OK)
        HEGEL_BUF_PUT (resp, v);
      break;
    }

    /* ---- Reporting ---- */
    case HEGEL_OP_TARGET: {
      double v = RD (&r, double);
      hg_str label = { (const char *) r.p, r.left };
      st = eng_status (c, e->target (x, t, v, label), "target", resp);
      break;
    }
    case HEGEL_OP_NOTE:
      hegel__srv_add_line (c, (const char *) payload, len);
      return 1;
    case HEGEL_OP_ISO_SITE: {
      size_t n = len < sizeof c->iso_site - 1 ? len : sizeof c->iso_site - 1;
      memcpy (c->iso_site, payload, n);
      c->iso_site[n] = '\0';
      return 1;
    }

    /* ---- Events (statistics observations) ---- */
    case HEGEL_OP_EVENT: {
      hg_str label = { payload ? (const char *) payload : "", len };
      st = eng_status (c, e->event (x, t, label), "event", resp);
      break;
    }
    case HEGEL_OP_EVENT_VALUE: {
      double v = RD (&r, double);
      if (r.bad) break;
      hg_str label = { (const char *) r.p, r.left };
      st = eng_status (c, e->event_value (x, t, v, label), "event_value", resp);
      break;
    }

    /* ---- Terminal messages ---- */
    case HEGEL_OP_DONE:
      out->status = c->stop_seen ? HG_STATUS_OVERRUN : HG_STATUS_VALID;
      return 2;
    case HEGEL_OP_STOPPED:
      out->status = HG_STATUS_OVERRUN;
      return 2;
    case HEGEL_OP_ASSUME:
      out->status = HG_STATUS_INVALID;
      return 2;
    case HEGEL_OP_FAIL: {
      uint32_t olen = RD (&r, uint32_t);
      if (olen > r.left) olen = r.left;
      size_t oc = olen < sizeof out->origin - 1 ? olen : sizeof out->origin - 1;
      memcpy (out->origin, r.p, oc);
      out->origin[oc] = '\0';
      size_t ml = r.left - olen;
      size_t mc = ml < sizeof out->msg - 1 ? ml : sizeof out->msg - 1;
      memcpy (out->msg, r.p + olen, mc);
      out->msg[mc] = '\0';
      out->status = HG_STATUS_INTERESTING;
      return 2;
    }
    case HEGEL_OP_HEALTH: {
      size_t mc = len < sizeof out->msg - 1 ? len : sizeof out->msg - 1;
      memcpy (out->msg, payload, mc);
      out->msg[mc] = '\0';
      out->health = 1;
      out->status = HG_STATUS_INVALID;
      return 2;
    }

    /* ---- Value draws (serve_value_op above) ---- */
    case HEGEL_OP_DRAW_DATE:
    case HEGEL_OP_DRAW_TIME:
    case HEGEL_OP_DRAW_DATETIME:
    case HEGEL_OP_DRAW_UUID:
    case HEGEL_OP_DRAW_IPV4:
    case HEGEL_OP_DRAW_IPV6:
    case HEGEL_OP_DRAW_EMAIL:
    case HEGEL_OP_DRAW_URL:
    case HEGEL_OP_DRAW_DOMAIN:
      st = serve_value_op (c, op, &r, resp);
      break;
    /* ---- Temporal draws, validators, formatters (temporal_call above) ---- */
    case HEGEL_OP_DRAW_DATE_WITH:
    case HEGEL_OP_DRAW_TIME_WITH:
    case HEGEL_OP_DRAW_DATETIME_WITH:
    case HEGEL_OP_DRAW_TIMESTAMP:
    case HEGEL_OP_DRAW_OFFSET:
    case HEGEL_OP_DRAW_DURATION:
    case HEGEL_OP_DRAW_SPAN: {
      char err[2100];
      rc = temporal_call (e, t, op, &r, 0, resp, err, sizeof err);
      if (!r.bad) st = temporal_status (c, rc, temporal_what (op), err, resp);
      break;
    }
    case HEGEL_OP_VALIDATE:
    case HEGEL_OP_FORMAT: {
      uint8_t which = RD (&r, uint8_t);
      if (r.bad) break;
      /* The zone draws that have a validator / a formatter (zone_call). */
      int zone = which == HEGEL_OP_DRAW_ZONED
                 || (which == HEGEL_OP_DRAW_TIMEZONE && op == HEGEL_OP_VALIDATE);
      if (!zone && (which < HEGEL_OP_DRAW_DATE_WITH || which > HEGEL_OP_DRAW_SPAN)) {
        st = usage_error (resp, "hegel-c: validate / format request for an op that is not "
                                "a temporal draw");
        break;
      }
      if (op == HEGEL_OP_FORMAT) {
        hg_str s = { NULL, 0 };
        rc = zone ? zoned_format (e, &r, &s) : temporal_format (e, which, &r, &s);
        if (r.bad) break;
        if ((st = eng_status (c, rc, "format", resp)) == HEGEL_RESP_OK) {
          hegel__buf_put (resp, s.data, s.len);
          e->owned_string_free (x, &s);
        }
        break;
      }
      /* No test case: a validator draws nothing and can neither stop nor
      ** reject the case, so any code but OK means the draw refuses these. */
      char err[2100];
      rc = zone ? zone_call (e, NULL, which, &r, 1, NULL, err, sizeof err)
                : temporal_call (e, NULL, which, &r, 1, NULL, err, sizeof err);
      if (r.bad) break;
      uint8_t ok = rc == HG_OK;
      HEGEL_BUF_PUT (resp, ok);
      if (!ok) hegel__buf_put (resp, err, strlen (err));
      break;
    }
    /* ---- Antithesis fault pause ---- */
    case HEGEL_OP_PAUSE_FAULTS:
      if (c->faults_paused == 0
          && (st = eng_status (c, e->pause_faults (x, t), "pause_faults", resp)))
        break;
      c->faults_paused++;
      break;
    case HEGEL_OP_UNPAUSE_FAULTS:
      if (c->faults_paused == 0) {
        st = usage_error (resp, "hegel-c: hegel_unpause_faults without a hegel_pause_faults "
                                "before it in this test case");
        break;
      }
      if (--c->faults_paused == 0)
        st = eng_status (c, e->unpause_faults (x, t), "unpause_faults", resp);
      break;
    /* ---- Time zones: draws (zone_call above) and queries ---- */
    case HEGEL_OP_DRAW_TIMEZONE:
    case HEGEL_OP_DRAW_ZONED:
    case HEGEL_OP_DRAW_ZONED_FOR_ZONE: {
      char err[2100];
      rc = zone_call (e, t, op, &r, 0, resp, err, sizeof err);
      if (!r.bad) st = temporal_status (c, rc, zone_what (op), err, resp);
      break;
    }
    case HEGEL_OP_TZ_INFO:
    case HEGEL_OP_TZ_RESOLVE:
    case HEGEL_OP_TZ_OFFSET_AT:
    case HEGEL_OP_TZDB_VERSION:
    case HEGEL_OP_ZSRC_VERSION:
    case HEGEL_OP_ZSRC_NAME_COUNT:
    case HEGEL_OP_ZSRC_NAME:
      st = serve_zone_query (c, op, &r, resp);
      break;
    /* ---- Grammars ---- */
    case HEGEL_OP_GRAMMAR_DRAW:
    case HEGEL_OP_GRAMMAR_NEW: {
      char err[2300];
      hg_grammar * g = grammar_get (e, payload, len, err, sizeof err);
      if (!g) { st = usage_error (resp, err); break; }
      if (op == HEGEL_OP_GRAMMAR_NEW) {
        hg_gdraw * d = NULL;
        rc = e->grammar_draw_new (x, g, 0, &d);
        if ((st = eng_status (c, rc, "grammar_draw_new", resp)) == HEGEL_RESP_OK) {
          int64_t id = add_handle (c, H_GDRAW, d);
          HEGEL_BUF_PUT (resp, id);
        }
        break;
      }
      hg_str s = { NULL, 0 };
      rc = e->generate_grammar (x, t, g, 0, &s);
      if ((st = eng_status (c, rc, "grammar draw", resp)) == HEGEL_RESP_OK) {
        hegel__buf_put (resp, s.data, s.len);
        e->owned_string_free (x, &s);
      }
      break;
    }
    case HEGEL_OP_GRAMMAR_NEXT:
    case HEGEL_OP_GRAMMAR_PROVIDE: {
      int64_t id = RD (&r, int64_t);
      hg_gdraw * d = get_handle (c, id, H_GDRAW);
      if (!d) { st = usage_error (resp, "hegel-c: stale or invalid grammar draw handle"); break; }
      if (op == HEGEL_OP_GRAMMAR_PROVIDE) {
        hg_str v = { (const char *) r.p, r.left };
        st = eng_status (c, e->grammar_draw_provide (x, d, v), "grammar_draw_provide", resp);
        break;
      }
      size_t terminal = 0;
      rc = e->grammar_draw_next (x, t, d, &terminal);
      if (rc == HG_OK) {
        uint8_t done = 0;
        uint64_t term = terminal;
        HEGEL_BUF_PUT (resp, done);
        HEGEL_BUF_PUT (resp, term);
        break;
      }
      if (rc == HG_E_NOT_FOUND) {
        hg_str s = { NULL, 0 };
        rc = e->grammar_draw_result (x, d, &s);
        if ((st = eng_status (c, rc, "grammar_draw_result", resp)) == HEGEL_RESP_OK) {
          uint8_t done = 1;
          HEGEL_BUF_PUT (resp, done);
          hegel__buf_put (resp, s.data, s.len);
          e->owned_string_free (x, &s);
        }
        free_handle (c, &c->handles[id]);
        break;
      }
      st = eng_status (c, rc, "grammar_draw_next", resp);
      break;
    }

    default: {
      char msg[96];
      snprintf (msg, sizeof msg, "hegel-c: unknown request op %u", op);
      st = usage_error (resp, msg);
      break;
    }
  }

  if (r.bad && st == HEGEL_RESP_OK) st = usage_error (resp, "hegel-c: truncated request");
  *resp_status = st;
  return 0;
}
