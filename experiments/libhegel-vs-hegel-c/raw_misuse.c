/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** Pair 6, libhegel only: a bug in the TEST, not the code: len in
** [0, 10], then idx in [0, len - 1], so len = 0 asks for the inverted
** range [0, -1] (HEGEL_E_INVALID_ARG).  The property itself (idx < len)
** holds.  Draw errors are handled as in every raw_*.c here, the
** spans_collections.c way: any non-OK code ends the case as OVERRUN.
** Lines between B{ and }B markers are boilerplate.
*/
#include "raw_check.h"
#include "common.h"
#include "sut.h"

static uint32_t prop (hegel_context_t * ctx, hegel_test_case_t * tc, bool show,
                      const char ** origin)
{
  count_exec ();
  int64_t len, idx;
  /* B{ */
  if (hegel_generate_integer (ctx, tc, 0, 10, &len) != HEGEL_OK
      || hegel_generate_integer (ctx, tc, 0, len - 1, &idx) != HEGEL_OK)
    return HEGEL_STATUS_OVERRUN;
  /* }B */
  if (show) printf ("len = %lld, idx = %lld\n", (long long) len, (long long) idx);
  if (idx >= len) {
    *origin = "idx < len";
    return HEGEL_STATUS_INTERESTING;
  }
  return HEGEL_STATUS_VALID;
}

/* B{ */
int main (void)
{
  hegel_context_t * ctx = hegel_context_new ();
  hegel_settings_t * s;
  CHECK (hegel_settings_new, ctx, &s);
  CHECK (hegel_settings_set_test_cases, ctx, s, 100);
  CHECK (hegel_settings_set_database, ctx, s, &STR (""));

  hegel_run_t * run;
  CHECK (hegel_run_start, ctx, s, hegel_output_stderr, NULL, &run);
  for (;;) {
    hegel_test_case_t * tc;
    CHECK (hegel_next_test_case, ctx, run, &tc);
    if (!tc) break;
    const char * origin = NULL;
    uint32_t st = prop (ctx, tc, false, &origin);
    const hegel_string_t * why = origin ? &STR (origin) : NULL;
    CHECK (hegel_mark_complete, ctx, tc, st, why, why, why);
    CHECK (hegel_test_case_free, ctx, tc);
  }

  hegel_run_result_t * r;
  hegel_run_status_t status;
  size_t nf;
  CHECK (hegel_run_result, ctx, run, &r);
  CHECK (hegel_run_result_status, ctx, r, &status);
  if (status == HEGEL_RUN_STATUS_ERROR) {
    const hegel_string_t * err;
    CHECK (hegel_run_result_error, ctx, r, &err);
    fprintf (stderr, "run error: %.*s\n", (int) err->len, err->data);
  }
  CHECK (hegel_run_result_failure_count, ctx, r, &nf);
  for (size_t i = 0; i < nf; i++) {
    hegel_failure_t * f;
    hegel_string_t origin;
    const hegel_string_t * blob;
    CHECK (hegel_run_result_failure, ctx, r, i, &f);
    CHECK (hegel_failure_origin, ctx, f, &origin);
    CHECK (hegel_failure_reproduction_blob, ctx, f, &blob);
    printf ("FAILED: %.*s\n", (int) origin.len, origin.data);
    if (blob) {
      hegel_test_case_t * tc;
      const char * o = NULL;
      CHECK (hegel_test_case_from_blob, ctx, s, *blob, NULL, NULL, &tc);
      uint32_t st = prop (ctx, tc, true, &o);
      const hegel_string_t * why = o ? &STR (o) : NULL;
      CHECK (hegel_mark_complete, ctx, tc, st, why, why, why);
      CHECK (hegel_test_case_free, ctx, tc);
      printf ("blob: %.*s\n", (int) blob->len, blob->data);
    }
    CHECK (hegel_failure_free, ctx, f);
  }
  CHECK (hegel_run_result_free, ctx, r);
  CHECK (hegel_run_free, ctx, run);
  CHECK (hegel_settings_free, ctx, s);
  CHECK (hegel_context_free, ctx);
  return status == HEGEL_RUN_STATUS_PASSED ? 0 : 1;
}
/* }B */
