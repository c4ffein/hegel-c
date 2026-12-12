/*
 * repro.c — hegel_generate_float returns a bound the caller excluded.
 *
 * With allow_infinity set, min_value = +INFINITY and exclude_min set, the
 * draw returns +INFINITY; the mirror case (max_value = -INFINITY with
 * exclude_max) returns -INFINITY. The last four probes are controls: an
 * excluded infinity at its own end of an unbounded range is never drawn.
 * Uses only libhegel/include/hegel.h.
 *
 * Build and run (from the repository root):
 *
 *   cargo build --release -p hegeltest-c
 *   cc -Wall -Wextra -o repro repro.c -Ilibhegel/include \
 *      -Ltarget/release -lhegel_c -Wl,-rpath,$PWD/target/release
 *   ./repro
 */

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "hegel.h"

#define CHECK(call)                                                        \
    do {                                                                   \
        hegel_result_t check_rc_ = (call);                                 \
        if (check_rc_ != HEGEL_OK) {                                       \
            hegel_string_t check_msg_ = hegel_context_last_error(ctx);     \
            fprintf(stderr, "%s failed: rc=%d %.*s\n", #call,              \
                    (int)check_rc_, (int)check_msg_.len, check_msg_.data); \
            exit(2);                                                       \
        }                                                                  \
    } while (0)

struct probe {
    const char *what;
    uint32_t width;
    double min_value, max_value;
    bool exclude_min, exclude_max;
    double excluded;
    unsigned draws, hits, rejected;
    char message[200];
};

int main(void) {
    static struct probe probes[] = {
        {"min=+inf max=+inf exclude_min", 64, INFINITY, INFINITY, true, false, INFINITY, 0, 0, 0, ""},
        {"min=+inf max=+inf exclude_min", 32, INFINITY, INFINITY, true, false, INFINITY, 0, 0, 0, ""},
        {"min=-inf max=-inf exclude_max", 64, -INFINITY, -INFINITY, false, true, -INFINITY, 0, 0, 0, ""},
        {"min=-inf max=-inf exclude_max", 32, -INFINITY, -INFINITY, false, true, -INFINITY, 0, 0, 0, ""},
        {"min=-inf max=+inf exclude_max", 64, -INFINITY, INFINITY, false, true, INFINITY, 0, 0, 0, ""},
        {"min=-inf max=+inf exclude_max", 32, -INFINITY, INFINITY, false, true, INFINITY, 0, 0, 0, ""},
        {"min=-inf max=+inf exclude_min", 64, -INFINITY, INFINITY, true, false, -INFINITY, 0, 0, 0, ""},
        {"min=-inf max=+inf exclude_min", 32, -INFINITY, INFINITY, true, false, -INFINITY, 0, 0, 0, ""},
    };
    const size_t n_probes = sizeof probes / sizeof probes[0];

    hegel_context_t *ctx = hegel_context_new();
    hegel_string_t version;
    CHECK(hegel_version(ctx, &version));
    printf("libhegel %.*s, allow_infinity=true, allow_nan=false\n", (int)version.len, version.data);

    hegel_settings_t *s;
    hegel_string_t no_database = {NULL, 0};
    CHECK(hegel_settings_new(ctx, &s));
    CHECK(hegel_settings_set_test_cases(ctx, s, 100));
    CHECK(hegel_settings_set_database(ctx, s, &no_database));
    CHECK(hegel_settings_set_seed(ctx, s, 1, true));

    hegel_run_t *run;
    CHECK(hegel_run_start(ctx, s, hegel_output_stderr, NULL, &run));
    for (;;) {
        hegel_test_case_t *tc;
        CHECK(hegel_next_test_case(ctx, run, &tc));
        if (tc == NULL) break;
        uint32_t status = HEGEL_STATUS_VALID;
        for (size_t i = 0; i < n_probes && status == HEGEL_STATUS_VALID; i++) {
            struct probe *p = &probes[i];
            for (int k = 0; k < 20; k++) {
                double v;
                double snm = p->width == 32 ? 0x1p-149 : 0x1p-1074;
                hegel_result_t rc = hegel_generate_float(ctx, tc, p->width, p->min_value, p->max_value,
                                                         false, true, p->exclude_min, p->exclude_max,
                                                         snm, &v);
                if (rc == HEGEL_E_STOP_TEST) {
                    status = HEGEL_STATUS_OVERRUN;
                    break;
                }
                p->draws++;
                if (rc == HEGEL_E_INVALID_ARG) {
                    hegel_string_t msg = hegel_context_last_error(ctx);
                    snprintf(p->message, sizeof p->message, "%.*s", (int)msg.len, msg.data);
                    p->rejected++;
                } else if (rc != HEGEL_OK) {
                    fprintf(stderr, "unexpected rc=%d\n", (int)rc);
                    exit(2);
                } else if (v == p->excluded) {
                    p->hits++;
                }
            }
        }
        CHECK(hegel_mark_complete(ctx, tc, status, NULL, NULL, NULL));
        CHECK(hegel_test_case_free(ctx, tc));
    }
    CHECK(hegel_run_free(ctx, run));
    CHECK(hegel_settings_free(ctx, s));

    int wrong = 0;
    for (size_t i = 0; i < n_probes; i++) {
        struct probe *p = &probes[i];
        printf("width %u  %s: %u draws, %u returned the excluded %s, %u rejected%s%s\n",
               (unsigned)p->width, p->what, p->draws, p->hits, p->excluded > 0 ? "+inf" : "-inf",
               p->rejected, p->rejected ? ": " : "", p->message);
        wrong += p->hits != 0;
    }
    CHECK(hegel_context_free(ctx));
    printf("%s\n", wrong ? "BUG: an excluded bound was returned" : "ok");
    return wrong ? 1 : 0;
}
