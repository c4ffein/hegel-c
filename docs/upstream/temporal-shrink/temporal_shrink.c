/*
 * temporal_shrink.c — where temporal draws stop shrinking.
 *
 * Runs one always-failing property per seed and prints the counterexample
 * the run ends on (the last failing test case libhegel runs, which is the
 * one it reports), the test case that first failed and how many more the
 * run took after it. Uses nothing but libhegel/include/hegel.h.
 *
 *   temporal_shrink MODE [SEEDS [TEST_CASES]]     (defaults: 20 seeds, 1000)
 *
 * MODE:
 *   leap       hegel_generate_date over 0001-01-01..9999-12-31,
 *              fails on every 29 February
 *   gap        hegel_generate_zoned_datetime_for_zone in America/New_York,
 *              civil bounds = the year 2000, fails on every skipped wall
 *              time (kind == GAP)
 *   pair       hegel_generate_datetime over 0001-01-01..9999-12-31,
 *              fails from 2038-01-19T03:14:08 on
 *   pair-after the same with the lower bound at 2000-01-01T00:00:00
 *              (a control: this one reaches the boundary)
 *   pair-zoned hegel_generate_zoned_datetime, any zone, no bounds, fails
 *              when the instant is past INT32_MAX seconds
 *   gap-wide   as gap, without bounds
 *
 * Build (from libhegel/examples, after `cargo build -p hegeltest-c --release`):
 *
 *   cc -O1 -o temporal_shrink temporal_shrink.c -I../include \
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

enum mode { LEAP, GAP, PAIR, PAIR_AFTER, PAIR_ZONED, GAP_WIDE };

static const hegel_datetime_t FIRST = {{1, 1, 1}, {0, 0, 0, 0}};
static const hegel_datetime_t LAST = {{9999, 12, 31}, {23, 59, 59, 999999999}};

static int compare_datetime(const hegel_datetime_t *a, const hegel_datetime_t *b) {
    int64_t x[] = {a->date.year, a->date.month, a->date.day, a->time.hour,
                   a->time.minute, a->time.second, a->time.nanosecond};
    int64_t y[] = {b->date.year, b->date.month, b->date.day, b->time.hour,
                   b->time.minute, b->time.second, b->time.nanosecond};
    for (int i = 0; i < 7; i++) {
        if (x[i] != y[i]) {
            return x[i] < y[i] ? -1 : 1;
        }
    }
    return 0;
}

/* Draw the mode's value, write it as text, and say whether the property
   fails on it. */
static hegel_result_t draw(hegel_context_t *ctx, hegel_test_case_t *tc, enum mode mode,
                           const hegel_timezone_spec_t *zones, const hegel_zoned_spec_t *year_2000,
                           const hegel_zoned_spec_t *unbounded, bool *fails, char *text, size_t capacity) {
    hegel_owned_string_t formatted;
    hegel_result_t rc;
    if (mode == LEAP) {
        hegel_date_t date;
        rc = hegel_generate_date(ctx, tc, FIRST.date, LAST.date, NULL, &date);
        if (rc != HEGEL_OK) {
            return rc;
        }
        *fails = date.month == 2 && date.day == 29;
        CHECK(hegel_format_date(ctx, date, &formatted));
    } else if (mode == GAP || mode == GAP_WIDE) {
        hegel_zoned_datetime_t zoned;
        rc = hegel_generate_zoned_datetime_for_zone(ctx, tc, NULL, STR("America/New_York"),
                                                    mode == GAP ? year_2000 : unbounded, &zoned);
        if (rc != HEGEL_OK) {
            return rc;
        }
        *fails = zoned.kind == HEGEL_TIMEZONE_KIND_GAP;
        CHECK(hegel_format_datetime(ctx, zoned.civil, &formatted));
    } else if (mode == PAIR_ZONED) {
        hegel_zoned_datetime_t zoned;
        hegel_owned_string_t zone;
        rc = hegel_generate_zoned_datetime(ctx, tc, zones, unbounded, &zoned, &zone);
        if (rc != HEGEL_OK) {
            return rc;
        }
        *fails = zoned.timestamp.second > INT32_MAX;
        CHECK(hegel_format_zoned_datetime(ctx, &zoned, (hegel_string_t){zone.data, zone.len}, &formatted));
        CHECK(hegel_owned_string_free(ctx, &zone));
    } else {
        hegel_datetime_t min = mode == PAIR_AFTER ? (hegel_datetime_t){{2000, 1, 1}, {0, 0, 0, 0}} : FIRST;
        hegel_datetime_t value;
        rc = hegel_generate_datetime(ctx, tc, min, LAST, HEGEL_PRECISION_NANOSECONDS, &value);
        if (rc != HEGEL_OK) {
            return rc;
        }
        hegel_datetime_t overflow = {{2038, 1, 19}, {3, 14, 8, 0}};
        *fails = compare_datetime(&value, &overflow) >= 0;
        CHECK(hegel_format_datetime(ctx, value, &formatted));
    }
    snprintf(text, capacity, "%.*s", (int)formatted.len, formatted.data);
    CHECK(hegel_owned_string_free(ctx, &formatted));
    return HEGEL_OK;
}

int main(int argc, char **argv) {
    static const char *names[] = {"leap", "gap", "pair", "pair-after", "pair-zoned", "gap-wide"};
    static const char *expected[] = {"2000-02-29",          "2000-04-02T02:00:00",
                                     "2038-01-19T03:14:08", "2038-01-19T03:14:08",
                                     "2038-01-19T03:14:08+00:00[UTC]", "2000-04-02T02:00:00"};
    int mode = -1;
    for (int i = 0; argc > 1 && i < 6; i++) {
        if (strcmp(argv[1], names[i]) == 0) {
            mode = i;
        }
    }
    if (mode < 0) {
        fprintf(stderr, "usage: %s leap|gap|pair|pair-after|pair-zoned|gap-wide [SEEDS [TEST_CASES]]\n", argv[0]);
        return 2;
    }
    uint64_t seeds = argc > 2 ? strtoull(argv[2], NULL, 10) : 20;
    uint64_t test_cases = argc > 3 ? strtoull(argv[3], NULL, 10) : 1000;

    hegel_context_t *ctx = hegel_context_new();
    hegel_timezone_spec_t *zones;
    CHECK(hegel_timezone_spec_new(ctx, &zones));
    hegel_zoned_spec_t *year_2000, *unbounded;
    CHECK(hegel_zoned_spec_new(ctx, &unbounded));
    CHECK(hegel_zoned_spec_new(ctx, &year_2000));
    CHECK(hegel_zoned_spec_set_civil_bounds(ctx, year_2000, (hegel_datetime_t){{2000, 1, 1}, {0, 0, 0, 0}},
                                            (hegel_datetime_t){{2000, 12, 31}, {23, 59, 59, 999999999}}));

    uint64_t minimal = 0, failing = 0;
    for (uint64_t seed = 0; seed < seeds; seed++) {
        hegel_settings_t *settings;
        CHECK(hegel_settings_new(ctx, &settings));
        CHECK(hegel_settings_set_test_cases(ctx, settings, test_cases));
        CHECK(hegel_settings_set_database(ctx, settings, &STR("")));
        CHECK(hegel_settings_set_verbosity(ctx, settings, HEGEL_VERBOSITY_QUIET));
        CHECK(hegel_settings_set_seed(ctx, settings, seed, true));
        hegel_run_t *run;
        CHECK(hegel_run_start(ctx, settings, hegel_output_stderr, NULL, &run));

        char last[128] = "";
        uint64_t executions = 0, first = 0;
        for (;;) {
            hegel_test_case_t *tc;
            CHECK(hegel_next_test_case(ctx, run, &tc));
            if (tc == NULL) {
                break;
            }
            executions++;
            bool fails = false;
            char text[128];
            hegel_result_t rc = draw(ctx, tc, (enum mode)mode, zones, year_2000, unbounded, &fails, text, sizeof text);
            if (rc == HEGEL_E_STOP_TEST) {
                CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_OVERRUN, NULL, NULL, NULL));
            } else if (rc == HEGEL_E_ASSUME) {
                CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_INVALID, NULL, NULL, NULL));
            } else if (rc != HEGEL_OK) {
                hegel_string_t err = hegel_context_last_error(ctx);
                fprintf(stderr, "draw failed: rc=%d %.*s\n", (int)rc, (int)err.len, err.data);
                return 2;
            } else if (fails) {
                if (first == 0) {
                    first = executions;
                }
                memcpy(last, text, sizeof last);
                CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_INTERESTING, &STR("property"), &STR("property"),
                                          &STR("property")));
            } else {
                CHECK(hegel_mark_complete(ctx, tc, HEGEL_STATUS_VALID, NULL, NULL, NULL));
            }
            CHECK(hegel_test_case_free(ctx, tc));
        }
        CHECK(hegel_run_free(ctx, run));
        CHECK(hegel_settings_free(ctx, settings));

        if (last[0] == '\0') {
            printf("seed %2" PRIu64 ": no failure found in %" PRIu64 " executions\n", seed, executions);
            continue;
        }
        failing++;
        bool is_minimal = strcmp(last, expected[mode]) == 0;
        minimal += is_minimal;
        printf("seed %2" PRIu64 ": %-31s %-11s (found at test case %" PRIu64 ", %" PRIu64 " more to shrink)\n", seed, last,
               is_minimal ? "minimal" : "NOT MINIMAL", first, executions - first);
    }
    printf("%s: %" PRIu64 " of %" PRIu64 " failing seeds end on %s\n", names[mode], minimal, failing, expected[mode]);

    CHECK(hegel_zoned_spec_free(ctx, year_2000));
    CHECK(hegel_zoned_spec_free(ctx, unbounded));
    CHECK(hegel_timezone_spec_free(ctx, zones));
    CHECK(hegel_context_free(ctx));
    return 0;
}
