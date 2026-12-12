/*
 * repro.c — a grammar string whose shrink stops at the 500-improvement cap.
 *
 * Grammar:  start: ("(" start ")")*        (balanced parentheses)
 * Property: no string nests three deep.    Smallest counterexample: ((()))
 *
 * Usage: ./repro <seed>
 * Prints the length of the first failing string, the length of the one the
 * run reports, how often the test ran after the first failure, and the
 * shrinker's own summary line (the one line kept of the debug output).
 *
 * Build, from the repository root, after `cargo build --release -p hegeltest-c`:
 *   cc -O2 -o repro repro.c -Ilibhegel/include -Ltarget/release -lhegel_c \
 *      -Wl,-rpath,$PWD/target/release
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hegel.h"

#define S(lit) ((hegel_string_t){(lit), sizeof(lit) - 1})
#define CHECK(call)                                                   \
    do {                                                              \
        if ((call) != HEGEL_OK) {                                     \
            hegel_string_t e = hegel_context_last_error(ctx);         \
            fprintf(stderr, "%s: %.*s\n", #call, (int)e.len, e.data); \
            exit(2);                                                  \
        }                                                             \
    } while (0)

static bool nests_three_deep(const char *s, size_t len) {
    int depth = 0;
    for (size_t i = 0; i < len; i++) {
        depth += s[i] == '(' ? 1 : -1;
        if (depth >= 3) return true;
    }
    return false;
}

static void shrink_summary_only(void *user_data, const char *line, size_t len) {
    (void)user_data;
    if (len > 14 && memcmp(line, "Shrinking made", 14) == 0) printf("  engine: %.*s\n", (int)len, line);
}

int main(int argc, char **argv) {
    uint64_t seed = argc > 1 ? strtoull(argv[1], NULL, 10) : 0;
    hegel_context_t *ctx = hegel_context_new();

    hegel_grammar_builder_t *builder;
    hegel_grammar_t *grammar;
    CHECK(hegel_grammar_builder_new(ctx, S("start: (\"(\" start \")\")*\n"), &builder));
    CHECK(hegel_grammar_new(ctx, builder, NULL, 0, 0, NULL, NULL, 0, &grammar));

    hegel_settings_t *settings;
    CHECK(hegel_settings_new(ctx, &settings));
    CHECK(hegel_settings_set_test_cases(ctx, settings, 500));
    CHECK(hegel_settings_set_database(ctx, settings, &S("")));
    CHECK(hegel_settings_set_seed(ctx, settings, seed, true));
    CHECK(hegel_settings_set_verbosity(ctx, settings, HEGEL_VERBOSITY_DEBUG));

    hegel_run_t *run;
    CHECK(hegel_run_start(ctx, settings, shrink_summary_only, NULL, &run));

    size_t first = 0, reported = 0, failures = 0, runs_after_first = 0;
    char tail[64] = "";
    for (;;) {
        hegel_test_case_t *tc;
        CHECK(hegel_next_test_case(ctx, run, &tc));
        if (tc == NULL) break;
        if (failures > 0) runs_after_first++;

        hegel_owned_string_t s;
        hegel_result_t rc = hegel_generate_grammar(ctx, tc, grammar, 0, &s);
        if (rc == HEGEL_E_STOP_TEST || rc == HEGEL_E_ASSUME) {
            uint32_t status = rc == HEGEL_E_ASSUME ? HEGEL_STATUS_INVALID : HEGEL_STATUS_OVERRUN;
            CHECK(hegel_mark_complete(ctx, tc, status, NULL, NULL, NULL));
            CHECK(hegel_test_case_free(ctx, tc));
            continue;
        }
        CHECK(rc);

        if (nests_three_deep(s.data, s.len)) {
            if (failures++ == 0) first = s.len;
            /* The last failing test case of a run is the one it reports. */
            reported = s.len;
            snprintf(tail, sizeof tail, "%s", s.data);
            CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_INTERESTING, &S("depth"), &S("depth"),
                                      &S("nests three deep")));
        } else {
            CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_VALID, NULL, NULL, NULL));
        }
        CHECK(hegel_owned_string_free(ctx, &s));
        CHECK(hegel_test_case_free(ctx, tc));
    }

    if (failures == 0) {
        printf("seed %llu: no failure found\n", (unsigned long long)seed);
    } else {
        printf("seed %llu: first failing string %zu chars, reported %zu chars (the minimum is 6), "
               "%zu test runs after the first failure\n",
               (unsigned long long)seed, first, reported, runs_after_first);
        if (reported < sizeof tail) printf("  reported: %s\n", tail);
    }

    CHECK(hegel_run_free(ctx, run));
    CHECK(hegel_settings_free(ctx, settings));
    CHECK(hegel_grammar_free(ctx, grammar));
    CHECK(hegel_grammar_builder_free(ctx, builder));
    hegel_context_free(ctx);
    return 0;
}
