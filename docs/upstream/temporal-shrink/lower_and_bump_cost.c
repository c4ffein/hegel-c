/*
 * lower_and_bump_cost.c — what one more decrement candidate in the
 * shrinker's lower_and_bump pass costs on properties over signed integers
 * that gain nothing from it.
 *
 * Runs one always-failing property per seed and prints, per property, how
 * many seeds end on the expected minimum and the mean number of test cases
 * run after the first failure. Uses nothing but libhegel/include/hegel.h.
 *
 *   lower_and_bump_cost [SEEDS [TEST_CASES]]      (defaults: 20 seeds, 1000)
 *
 * Properties, each over N draws of hegel_generate_integer in
 * [-1000000, 1000000]:
 *   one-of-8    N = 8, fails when any |x| >= 1000
 *   all-of-8    N = 8, fails when every |x| >= 10
 *   all-of-32   N = 32, fails when every |x| >= 10
 *   sum-of-2    N = 2, fails when x0 + x1 >= 1000
 *
 * Build (from libhegel/examples, after `cargo build -p hegeltest-c --release`):
 *
 *   cc -O1 -o lower_and_bump_cost lower_and_bump_cost.c -I../include \
 *      ../../target/release/libhegel_c.a -lpthread -ldl -lm -lrt
 */

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "hegel.h"

#define STR(value) ((hegel_string_t){(value), sizeof(value) - 1})

#define CHECK(call)                                                                  \
    do {                                                                             \
        hegel_result_t check_rc_ = (call);                                           \
        if (check_rc_ != HEGEL_OK) {                                                 \
            hegel_string_t check_msg_ = hegel_context_last_error(ctx);               \
            fprintf(stderr, "%s:%d: %s: rc=%d %.*s\n", __FILE__, __LINE__, #call,    \
                    (int)check_rc_, (int)check_msg_.len, check_msg_.data);           \
            exit(2);                                                                 \
        }                                                                            \
    } while (0)

enum { ONE_OF_8, ALL_OF_8, ALL_OF_32, SUM_OF_2, PROPERTIES };

static const char *names[PROPERTIES] = {"one-of-8", "all-of-8", "all-of-32", "sum-of-2"};
static const int counts[PROPERTIES] = {8, 8, 32, 2};

static bool fails(int property, const int64_t *x, int n) {
    bool any = false, all = true;
    for (int i = 0; i < n; i++) {
        int64_t magnitude = x[i] < 0 ? -x[i] : x[i];
        any = any || magnitude >= 1000;
        all = all && magnitude >= 10;
    }
    switch (property) {
    case ONE_OF_8:
        return any;
    case ALL_OF_8:
    case ALL_OF_32:
        return all;
    default:
        return x[0] + x[1] >= 1000;
    }
}

static bool is_minimal(int property, const int64_t *x, int n) {
    int64_t sum = 0;
    for (int i = 0; i < n; i++) {
        sum += x[i] < 0 ? -x[i] : x[i];
    }
    switch (property) {
    case ONE_OF_8:
        return sum == 1000;
    case ALL_OF_8:
    case ALL_OF_32:
        for (int i = 0; i < n; i++) {
            if (x[i] != 10) {
                return false;
            }
        }
        return true;
    default:
        return x[0] == 0 && x[1] == 1000;
    }
}

int main(int argc, char **argv) {
    uint64_t seeds = argc > 1 ? strtoull(argv[1], NULL, 10) : 20;
    uint64_t test_cases = argc > 2 ? strtoull(argv[2], NULL, 10) : 1000;
    hegel_context_t *ctx = hegel_context_new();

    for (int property = 0; property < PROPERTIES; property++) {
        int n = counts[property];
        uint64_t failing = 0, minimal = 0, shrink_cases = 0;
        for (uint64_t seed = 0; seed < seeds; seed++) {
            hegel_settings_t *settings;
            CHECK(hegel_settings_new(ctx, &settings));
            CHECK(hegel_settings_set_test_cases(ctx, settings, test_cases));
            CHECK(hegel_settings_set_database(ctx, settings, &STR("")));
            CHECK(hegel_settings_set_verbosity(ctx, settings, HEGEL_VERBOSITY_QUIET));
            CHECK(hegel_settings_set_seed(ctx, settings, seed, true));
            hegel_run_t *run;
            CHECK(hegel_run_start(ctx, settings, hegel_output_stderr, NULL, &run));

            int64_t last[32] = {0};
            uint64_t executions = 0, first = 0;
            for (;;) {
                hegel_test_case_t *tc;
                CHECK(hegel_next_test_case(ctx, run, &tc));
                if (tc == NULL) {
                    break;
                }
                executions++;
                int64_t x[32];
                hegel_result_t rc = HEGEL_OK;
                for (int i = 0; i < n && rc == HEGEL_OK; i++) {
                    rc = hegel_generate_integer(ctx, tc, -1000000, 1000000, &x[i]);
                }
                if (rc == HEGEL_E_STOP_TEST) {
                    CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_OVERRUN, NULL, NULL, NULL));
                } else if (rc != HEGEL_OK) {
                    hegel_string_t err = hegel_context_last_error(ctx);
                    fprintf(stderr, "draw failed: rc=%d %.*s\n", (int)rc, (int)err.len, err.data);
                    return 2;
                } else if (fails(property, x, n)) {
                    if (first == 0) {
                        first = executions;
                    }
                    memcpy(last, x, sizeof last);
                    CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_INTERESTING, &STR("property"), &STR("property"),
                                              &STR("property")));
                } else {
                    CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_VALID, NULL, NULL, NULL));
                }
                CHECK(hegel_test_case_free(ctx, tc));
            }
            CHECK(hegel_run_free(ctx, run));
            CHECK(hegel_settings_free(ctx, settings));
            if (first != 0) {
                failing++;
                minimal += is_minimal(property, last, n);
                shrink_cases += executions - first;
            }
        }
        printf("%-10s %2" PRIu64 " of %2" PRIu64 " failing seeds minimal, mean %" PRIu64
               " test cases after the first failure\n",
               names[property], minimal, failing, failing ? shrink_cases / failing : 0);
    }
    CHECK(hegel_context_free(ctx));
    return 0;
}
