/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */

#include "hegel_engine.h"

#include <dlfcn.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

static hg_engine g_engine;
static void *    g_handle  = NULL;
static int       g_failed  = 0;

static void * try_dlopen (const char * path, char * tried, size_t tried_cap)
{
  size_t used = strlen (tried);
  snprintf (tried + used, tried_cap - used, "  %s\n", path);
  return dlopen (path, RTLD_NOW | RTLD_LOCAL);
}

static void * open_libhegel (char * tried, size_t tried_cap)
{
  const char * env = getenv ("HEGEL_LIBHEGEL_PATH");
  if (env && env[0]) {
    struct stat st;
    if (stat (env, &st) == 0 && S_ISDIR (st.st_mode)) {
      char p[2048];
      snprintf (p, sizeof p, "%.2000s/libhegel.so", env);
      void * h = try_dlopen (p, tried, tried_cap);
      if (h) return h;
    } else {
      void * h = try_dlopen (env, tried, tried_cap);
      if (h) return h;
    }
  }
  void * h = try_dlopen ("./build/libhegel.so", tried, tried_cap);
  if (h) return h;
  h = try_dlopen ("./.hegel/libhegel/libhegel.so", tried, tried_cap);
  if (h) return h;
  return try_dlopen ("libhegel.so", tried, tried_cap);
}

/* Resolve one symbol or record failure. */
static void * need (void * handle, const char * name, int * ok)
{
  void * p = dlsym (handle, name);
  if (!p) {
    fprintf (stderr, "hegel-c: libhegel is missing symbol %s (%s) — is it older than "
             "libhegel 0.53.10, the oldest this hegel-c runs on?\n", name, dlerror ());
    *ok = 0;
  }
  return p;
}

#define BIND(field, sym) (*(void **) &e->field = need (h, sym, &ok))

const hg_engine * hg_engine_get (void)
{
  if (g_handle) return &g_engine;
  if (g_failed) return NULL;

  char tried[4096] = "";
  void * h = open_libhegel (tried, sizeof tried);
  if (!h) {
    fprintf (stderr,
             "hegel-c: could not load libhegel.so — the Hegel engine cdylib.\n"
             "Paths tried:\n%s"
             "Set HEGEL_LIBHEGEL_PATH to the .so (or its directory), or run\n"
             "`make libhegel` at the repo root to place it under ./build/.\n"
             "Prebuilt artifacts: https://github.com/hegeldev/hegel/releases\n",
             tried);
    g_failed = 1;
    return NULL;
  }

  int ok = 1;
  hg_engine * e = &g_engine;
  BIND (context_new,                "hegel_context_new");
  BIND (context_last_error,         "hegel_context_last_error");
  BIND (version,                    "hegel_version");
  BIND (settings_new,               "hegel_settings_new");
  BIND (settings_free,              "hegel_settings_free");
  BIND (settings_set_test_cases,    "hegel_settings_set_test_cases");
  BIND (settings_set_verbosity,     "hegel_settings_set_verbosity");
  BIND (settings_set_seed,          "hegel_settings_set_seed");
  BIND (settings_set_report_multiple_failures, "hegel_settings_set_report_multiple_failures");
  BIND (settings_set_database,      "hegel_settings_set_database");
  BIND (settings_set_database_key,  "hegel_settings_set_database_key");
  BIND (settings_set_phases,        "hegel_settings_set_phases");
  BIND (settings_set_suppress_health_check, "hegel_settings_set_suppress_health_check");
  BIND (run_start,                  "hegel_run_start");
  BIND (run_start_blob,             "hegel_run_start_blob");
  BIND (next_test_case,             "hegel_next_test_case");
  BIND (run_result,                 "hegel_run_result");
  BIND (run_result_free,            "hegel_run_result_free");
  BIND (run_free,                   "hegel_run_free");
  BIND (test_case_free,             "hegel_test_case_free");
  BIND (test_case_wants_output,     "hegel_test_case_wants_output");
  BIND (mark_complete,              "hegel_mark_complete");
  BIND (start_span,                 "hegel_start_span");
  BIND (stop_span,                  "hegel_stop_span");
  BIND (target,                     "hegel_target");
  BIND (event,                      "hegel_event");
  BIND (event_value,                "hegel_event_value");
  BIND (generate_boolean,           "hegel_generate_boolean");
  BIND (generate_integer,           "hegel_generate_integer");
  BIND (generate_integer_big,       "hegel_generate_integer_big");
  BIND (generate_float,             "hegel_generate_float");
  BIND (generate_bytes,             "hegel_generate_bytes");
  BIND (generate_bytes_result_free, "hegel_generate_bytes_result_free");
  BIND (string_generator_text,      "hegel_string_generator_text");
  BIND (string_generator_regex,     "hegel_string_generator_regex");
  BIND (string_generator_free,      "hegel_string_generator_free");
  BIND (generate_string,            "hegel_generate_string");
  BIND (owned_string_free,          "hegel_owned_string_free");
  BIND (new_collection,             "hegel_new_collection");
  BIND (collection_more,            "hegel_collection_more");
  BIND (collection_reject,          "hegel_collection_reject");
  BIND (collection_free,            "hegel_collection_free");
  BIND (new_recursion,              "hegel_new_recursion");
  BIND (recursion_branch,           "hegel_recursion_branch");
  BIND (recursion_leaf,             "hegel_recursion_leaf");
  BIND (recursion_retry,            "hegel_recursion_retry");
  BIND (recursion_finish,           "hegel_recursion_finish");
  BIND (recursion_free,             "hegel_recursion_free");
  BIND (new_pool,                   "hegel_new_pool");
  BIND (pool_add,                   "hegel_pool_add");
  BIND (pool_generate,              "hegel_pool_generate");
  BIND (pool_restore,               "hegel_pool_restore");
  BIND (pool_free,                  "hegel_pool_free");
  BIND (new_state_machine,          "hegel_new_state_machine");
  BIND (sm_add_rule,                "hegel_state_machine_add_rule");
  BIND (sm_add_invariant,           "hegel_state_machine_add_invariant");
  BIND (sm_start,                   "hegel_state_machine_start");
  BIND (sm_next_group,              "hegel_state_machine_next_group");
  BIND (sm_next_rule,               "hegel_state_machine_next_rule");
  BIND (sm_rule_rejected,           "hegel_state_machine_rule_rejected");
  BIND (sm_should_check_invariant,  "hegel_state_machine_should_check_invariant");
  BIND (sm_free,                    "hegel_state_machine_free");
  BIND (generate_date,              "hegel_generate_date");
  BIND (generate_time,              "hegel_generate_time");
  BIND (generate_datetime,          "hegel_generate_datetime");
  BIND (generate_uuid,              "hegel_generate_uuid");
  BIND (generate_ipv4,              "hegel_generate_ipv4");
  BIND (generate_ipv6,              "hegel_generate_ipv6");
  BIND (string_generator_email,     "hegel_string_generator_email");
  BIND (string_generator_url,       "hegel_string_generator_url");
  BIND (string_generator_domain,    "hegel_string_generator_domain");
  BIND (date_options_new,           "hegel_date_options_new");
  BIND (date_options_free,          "hegel_date_options_free");
  BIND (date_options_set_weekdays,  "hegel_date_options_set_weekdays");
  BIND (date_options_set_months,    "hegel_date_options_set_months");
  BIND (generate_timestamp,         "hegel_generate_timestamp");
  BIND (generate_offset,            "hegel_generate_offset");
  BIND (generate_duration,          "hegel_generate_duration");
  BIND (span_spec_new,              "hegel_span_spec_new");
  BIND (span_spec_free,             "hegel_span_spec_free");
  BIND (span_spec_set_unit_bounds,  "hegel_span_spec_set_unit_bounds");
  BIND (span_spec_set_sign,         "hegel_span_spec_set_sign");
  BIND (span_spec_validate,         "hegel_span_spec_validate");
  BIND (generate_span,              "hegel_generate_span");
  BIND (validate_date,              "hegel_validate_date");
  BIND (validate_time,              "hegel_validate_time");
  BIND (validate_datetime,          "hegel_validate_datetime");
  BIND (validate_timestamp,         "hegel_validate_timestamp");
  BIND (validate_offset,            "hegel_validate_offset");
  BIND (validate_duration,          "hegel_validate_duration");
  BIND (format_date,                "hegel_format_date");
  BIND (format_time,                "hegel_format_time");
  BIND (format_datetime,            "hegel_format_datetime");
  BIND (format_timestamp,           "hegel_format_timestamp");
  BIND (format_offset,              "hegel_format_offset");
  BIND (format_duration,            "hegel_format_duration");
  BIND (format_span,                "hegel_format_span");
  BIND (pause_faults,               "hegel_pause_faults");
  BIND (unpause_faults,             "hegel_unpause_faults");
  BIND (antithesis_setup_complete,  "hegel_antithesis_setup_complete");
  BIND (tzdb_version,               "hegel_tzdb_version");
  BIND (timezone_resolve,           "hegel_timezone_resolve");
  BIND (timezone_resolve_in,        "hegel_timezone_resolve_in");
  BIND (timezone_offset_at,         "hegel_timezone_offset_at");
  BIND (timezone_offset_at_in,      "hegel_timezone_offset_at_in");
  BIND (timezone_info,              "hegel_timezone_info");
  BIND (timezone_info_in,           "hegel_timezone_info_in");
  BIND (zone_source_new,            "hegel_zone_source_new");
  BIND (zone_source_bundled,        "hegel_zone_source_bundled");
  BIND (zone_source_free,           "hegel_zone_source_free");
  BIND (zone_source_add_tzif,       "hegel_zone_source_add_tzif");
  BIND (zone_source_add_zone,       "hegel_zone_source_add_zone");
  BIND (zone_source_add_oracle,     "hegel_zone_source_add_oracle");
  BIND (zone_source_add_link,       "hegel_zone_source_add_link");
  BIND (zone_source_declare,        "hegel_zone_source_declare");
  BIND (zone_source_set_loader,     "hegel_zone_source_set_loader");
  BIND (zone_source_set_version,    "hegel_zone_source_set_version");
  BIND (zone_source_version,        "hegel_zone_source_version");
  BIND (zone_source_name_count,     "hegel_zone_source_name_count");
  BIND (zone_source_name,           "hegel_zone_source_name");
  BIND (set_default_zone_source,    "hegel_set_default_zone_source");
  BIND (context_set_error,          "hegel_context_set_error");
  BIND (timezone_spec_new,          "hegel_timezone_spec_new");
  BIND (timezone_spec_free,         "hegel_timezone_spec_free");
  BIND (timezone_spec_set_names,    "hegel_timezone_spec_set_names");
  BIND (timezone_spec_set_links,    "hegel_timezone_spec_set_links");
  BIND (timezone_spec_set_legacy,   "hegel_timezone_spec_set_legacy");
  BIND (timezone_spec_set_unknown,  "hegel_timezone_spec_set_unknown");
  BIND (timezone_spec_set_opaque,   "hegel_timezone_spec_set_opaque");
  BIND (timezone_spec_set_source,   "hegel_timezone_spec_set_source");
  BIND (timezone_spec_validate,     "hegel_timezone_spec_validate");
  BIND (generate_timezone,          "hegel_generate_timezone");
  BIND (zoned_spec_new,             "hegel_zoned_spec_new");
  BIND (zoned_spec_free,            "hegel_zoned_spec_free");
  BIND (zoned_spec_set_civil_bounds, "hegel_zoned_spec_set_civil_bounds");
  BIND (zoned_spec_set_instant_bounds, "hegel_zoned_spec_set_instant_bounds");
  BIND (zoned_spec_set_precision,   "hegel_zoned_spec_set_precision");
  BIND (zoned_spec_set_imaginary,   "hegel_zoned_spec_set_imaginary");
  BIND (zoned_spec_set_ambiguous,   "hegel_zoned_spec_set_ambiguous");
  BIND (zoned_spec_validate,        "hegel_zoned_spec_validate");
  BIND (generate_zoned_datetime,    "hegel_generate_zoned_datetime");
  BIND (generate_zoned_datetime_for_zone, "hegel_generate_zoned_datetime_for_zone");
  BIND (format_zoned_datetime,      "hegel_format_zoned_datetime");
  BIND (new_repeat,                 "hegel_new_repeat");
  BIND (repeat_more,                "hegel_repeat_more");
  BIND (repeat_failed,              "hegel_repeat_failed");
  BIND (repeat_free,                "hegel_repeat_free");
  BIND (result_status,              "hegel_run_result_status");
  BIND (result_error,               "hegel_run_result_error");
  BIND (result_error_kind,          "hegel_run_result_error_kind");
  BIND (result_failure_count,       "hegel_run_result_failure_count");
  BIND (result_failure,             "hegel_run_result_failure");
  BIND (failure_free,               "hegel_failure_free");
  BIND (failure_origin,             "hegel_failure_origin");
  BIND (failure_blob,               "hegel_failure_reproduction_blob");
  BIND (failure_caveat,             "hegel_failure_caveat");
  BIND (failure_output,             "hegel_failure_output");
  BIND (failure_diagnostic,         "hegel_failure_diagnostic");
  BIND (note,                       "hegel_note");
  /* settings: profiles, from_string and the remaining setters */
  BIND (settings_new_for_profile,   "hegel_settings_new_for_profile");
  BIND (settings_register_profile,  "hegel_settings_register_profile");
  BIND (set_default_profile,        "hegel_set_default_profile");
  BIND (settings_set_from_string,   "hegel_settings_set_from_string");
  BIND (settings_set_backend,       "hegel_settings_set_backend");
  BIND (settings_set_derandomize,   "hegel_settings_set_derandomize");
  BIND (settings_set_nondeterminism_strictness, "hegel_settings_set_nondeterminism_strictness");
  BIND (settings_set_print_blob,    "hegel_settings_set_print_blob");
  BIND (settings_set_show_statistics, "hegel_settings_set_show_statistics");
  BIND (settings_set_stop_on_first_failure, "hegel_settings_set_stop_on_first_failure");
  BIND (settings_set_unbounded_choices, "hegel_settings_set_unbounded_choices");
  BIND (settings_set_test_location, "hegel_settings_set_test_location");
  BIND (settings_get_show_statistics, "hegel_settings_get_show_statistics");
  BIND (settings_get_print_blob,    "hegel_settings_get_print_blob");
  BIND (settings_get_nondeterminism_strictness, "hegel_settings_get_nondeterminism_strictness");
  BIND (settings_get_test_cases,    "hegel_settings_get_test_cases");
  BIND (settings_get_seed,          "hegel_settings_get_seed");
  BIND (settings_get_suppress_health_check, "hegel_settings_get_suppress_health_check");
  BIND (settings_get_phases,        "hegel_settings_get_phases");
  BIND (settings_get_report_multiple_failures, "hegel_settings_get_report_multiple_failures");
  BIND (settings_get_derandomize,   "hegel_settings_get_derandomize");
  BIND (settings_get_stop_on_first_failure, "hegel_settings_get_stop_on_first_failure");
  BIND (settings_get_unbounded_choices, "hegel_settings_get_unbounded_choices");
  BIND (settings_get_backend,       "hegel_settings_get_backend");
  BIND (set_unicode_version,        "hegel_set_unicode_version");
  /* Grammars */
  BIND (grammar_builder_new,        "hegel_grammar_builder_new");
  BIND (grammar_builder_file,       "hegel_grammar_builder_file");
  BIND (grammar_builder_provide,    "hegel_grammar_builder_provide");
  BIND (grammar_builder_free,       "hegel_grammar_builder_free");
  BIND (grammar_new,                "hegel_grammar_new");
  BIND (grammar_free,               "hegel_grammar_free");
  BIND (generate_grammar,           "hegel_generate_grammar");
  BIND (grammar_draw_new,           "hegel_grammar_draw_new");
  BIND (grammar_draw_next,          "hegel_grammar_draw_next");
  BIND (grammar_draw_provide,       "hegel_grammar_draw_provide");
  BIND (grammar_draw_result,        "hegel_grammar_draw_result");
  BIND (grammar_draw_free,          "hegel_grammar_draw_free");

  if (!ok) {
    dlclose (h);
    g_failed = 1;
    return NULL;
  }
  e->ctx = e->context_new ();
  g_handle = h;
  return &g_engine;
}

const char * hg_last_error (const hg_engine * e)
{
  static char buf[2048];
  hg_str s = e->context_last_error (e->ctx);
  size_t n = s.len < sizeof buf - 1 ? s.len : sizeof buf - 1;
  if (n) memcpy (buf, s.data, n);
  buf[n] = '\0';
  return buf;
}
