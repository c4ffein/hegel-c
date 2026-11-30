/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** Pair 7, lite libhegel: lite_minimal.c plus replay of a blob given in the
** environment (REPRO=<blob> runs hegel_run_start_blob instead of
** exploring), the counterpart of hegel-c's HEGEL_C_REPRODUCE.  The engine
** stamps a blob replay for capture, so the same "last stamped failing
** case" prints it.  Lite prints no blob after a failure, though, so there
** is nothing to paste back in: see replay.md.
*/
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "hegel.h"
#include "common.h"
#include "sut.h"

static uint32_t prop (hegel_context_t * ctx, hegel_test_case_t * tc, char * shown)
{
  count_exec ();
  int64_t n;
  if (hegel_generate_integer (ctx, tc, 0, 100, &n)) return HEGEL_STATUS_OVERRUN;
  snprintf (shown, 64, "n = %lld", (long long) n);
  return buffer_fits ((int) n) ? HEGEL_STATUS_VALID : HEGEL_STATUS_INTERESTING;
}

/* B{ */
int main (void)
{
  hegel_context_t * ctx = hegel_context_new ();
  hegel_settings_t * s;
  hegel_run_t * run;
  hegel_test_case_t * tc;
  char last[64] = "";
  const char * repro = getenv ("REPRO");
  hegel_settings_new (ctx, &s);
  hegel_settings_set_database (ctx, s, &(hegel_string_t) { "", 0 });
  if (repro) hegel_run_start_blob (ctx, s, (hegel_string_t) { repro, strlen (repro) }, NULL, NULL, &run);
  else hegel_run_start (ctx, s, NULL, NULL, &run);
  while (hegel_next_test_case (ctx, run, &tc) == HEGEL_OK && tc) {
    bool capture = false;
    char shown[64];
    hegel_test_case_wants_output (ctx, tc, &capture);
    uint32_t st = prop (ctx, tc, shown);
    if (capture && st == HEGEL_STATUS_INTERESTING) snprintf (last, sizeof last, "%s", shown);
    const hegel_string_t bug = { "property failed", 15 };
    const hegel_string_t * why = st == HEGEL_STATUS_INTERESTING ? &bug : NULL;
    hegel_mark_complete (ctx, tc, st, why, why, why);
    hegel_test_case_free (ctx, tc);
  }
  hegel_run_result_t * r;
  hegel_run_status_t status;
  hegel_run_result (ctx, run, &r);
  hegel_run_result_status (ctx, r, &status);
  if (status == HEGEL_RUN_STATUS_FAILED) printf ("FAILED: %s\n", last);
  if (repro && status == HEGEL_RUN_STATUS_PASSED) printf ("blob did not reproduce\n");
  if (status == HEGEL_RUN_STATUS_ERROR) {
    const hegel_string_t * err;
    hegel_run_result_error (ctx, r, &err);
    printf ("run error: %.*s\n", (int) err->len, err->data);
  }
  return status == HEGEL_RUN_STATUS_PASSED ? 0 : 1;
}
/* }B */
