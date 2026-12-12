<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft issue for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-10 against libhegel 0.53.5 (`main` at fad16118d).
The reproducer is also `temporal_shrink.c` next to this file.
Everything below the line is the text to post.

---

# A datetime failing from an instant on shrinks to the midnight after it, not to the instant

**Engine:** libhegel 0.53.5, `main` at `fad16118d` (2026-12-10). Linux x86-64, rustc 1.99.0.

## What happens

A test draws one datetime with `hegel_generate_datetime` over 0001-01-01..9999-12-31 and fails when it is at or after `2038-01-19T03:14:08`. On 20 of 20 seeds the run ends on `2038-01-20T00:00:00`.

Two variants:

- With the lower bound at `2000-01-01T00:00:00` instead, the same test ends on `2038-01-19T03:14:08` on 20 of 20 seeds.
- With `hegel_generate_zoned_datetime` (any zone, no bounds), failing when the instant is past `INT32_MAX` seconds, 19 of 20 seeds end on `2038-01-20T00:00:00+00:00[UTC]` and none on `2038-01-19T03:14:08+00:00[UTC]`. The other seed ends in another zone; see the end of this report.

## Expected

`2038-01-19T03:14:08` on every seed. `hegel.h` on `hegel_generate_datetime`:

> Shrinks toward 2000-01-01T00:00:00 or the nearest bound when that is out of range

`2038-01-19T03:14:08` is the failing datetime nearest 2000-01-01T00:00:00, and it is also the smaller one in the engine's own order: its day choice is one day nearer the origin than that of `2038-01-20T00:00:00`.

This is a shrink-quality report: the reported value does fail the test.

## Reproducer

`temporal_shrink.c`, modes `pair`, `pair-after` and `pair-zoned`. It uses only `libhegel/include/hegel.h`. Put it in `libhegel/examples/` and:

```
cargo build --release -p hegeltest-c
cd libhegel/examples
cc -O1 -o temporal_shrink temporal_shrink.c -I../include ../../target/release/libhegel_c.a -lpthread -ldl -lm -lrt
./temporal_shrink pair
./temporal_shrink pair-after
./temporal_shrink pair-zoned
```

Output of `./temporal_shrink pair` (each seed: the value the run ends on, the test case that first failed, the test cases run after it):

```
seed  0: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 3, 170 more to shrink)
seed  1: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 7, 177 more to shrink)
seed  2: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 11, 171 more to shrink)
seed  3: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 17, 164 more to shrink)
seed  4: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 5, 175 more to shrink)
seed  5: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 8, 180 more to shrink)
seed  6: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 11, 182 more to shrink)
seed  7: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 4, 176 more to shrink)
seed  8: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 2, 164 more to shrink)
seed  9: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 11, 183 more to shrink)
seed 10: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 14, 174 more to shrink)
seed 11: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 4, 173 more to shrink)
seed 12: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 3, 178 more to shrink)
seed 13: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 2, 166 more to shrink)
seed 14: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 5, 178 more to shrink)
seed 15: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 3, 174 more to shrink)
seed 16: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 14, 169 more to shrink)
seed 17: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 3, 176 more to shrink)
seed 18: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 3, 170 more to shrink)
seed 19: 2038-01-20T00:00:00             NOT MINIMAL (found at test case 3, 179 more to shrink)
pair: 0 of 20 failing seeds end on 2038-01-19T03:14:08
```

Last line of `./temporal_shrink pair-after`:

```
pair-after: 20 of 20 failing seeds end on 2038-01-19T03:14:08
```

Output of `./temporal_shrink pair-zoned`:

```
seed  0: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 3, 274 more to shrink)
seed  1: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 6, 285 more to shrink)
seed  2: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 38, 273 more to shrink)
seed  3: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 4, 272 more to shrink)
seed  4: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 3, 284 more to shrink)
seed  5: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 4, 275 more to shrink)
seed  6: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 4, 283 more to shrink)
seed  7: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 3, 268 more to shrink)
seed  8: 2038-01-18T21:14:08-06:00[America/Matamoros] NOT MINIMAL (found at test case 9, 1364 more to shrink)
seed  9: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 3, 269 more to shrink)
seed 10: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 6, 271 more to shrink)
seed 11: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 4, 275 more to shrink)
seed 12: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 5, 272 more to shrink)
seed 13: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 5, 264 more to shrink)
seed 14: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 2, 280 more to shrink)
seed 15: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 7, 280 more to shrink)
seed 16: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 9, 271 more to shrink)
seed 17: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 3, 282 more to shrink)
seed 18: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 5, 275 more to shrink)
seed 19: 2038-01-20T00:00:00+00:00[UTC]  NOT MINIMAL (found at test case 2, 285 more to shrink)
pair-zoned: 0 of 20 failing seeds end on 2038-01-19T03:14:08+00:00[UTC]
```

<details>
<summary>temporal_shrink.c</summary>

<!-- /ignore upstream draft: libhegel code, not hegel-c; the files are next to this one -->
```c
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
```

</details>

## Root cause

A datetime is two integer choices: the day offset from 2000-01-01, then the time of day (`draw_datetime_in`, `libhegel/src/native/draws/special.rs:769`). The shrinker lowers the day to the first one on which midnight fails, 2038-01-20, with the time at 0. From there the smaller failing value needs both choices changed at once: the day one lower and the time raised to 03:14:08.

`lower_and_bump` (`libhegel/src/native/shrinker/index_passes.rs:49`) is the pass for that. For the choice it lowers it tries two values (lines 69 to 79): the simplest one, and the one at `index - 1`. The index of an integer with room on both sides of its shrink target alternates between the sides: `target + d` has index `2d - 1` and `target - d` has index `2d`. So for the day 2038-01-20 (`target + 13899`), `index - 1` is `target - 13898`, a day in 1961, where no time fails. `target + 13898`, 2038-01-19, is never tried.

When the lower bound is 2000-01-01 the day choice has no room below its target, its indices are consecutive days, `index - 1` is the previous day, and the pass finds `2038-01-19T03:14:08`. That is the `pair-after` result.

The zoned draw has the same two choices after its zone, so it stops the same way.

## Comparison with Hypothesis

The same property under Hypothesis 6.170.40 `datetimes()` ends on `2038-02-01T00:00:00` on 20 of 20 seeds, the same kind of stop one field up (month and day). So this is not a difference from the reference implementation; libhegel's encoding leaves a single pair to coordinate, which makes it cheap to do better.

```
uv run --no-project --with hypothesis==6.170.40 python hypothesis_same_properties.py pair
```

<details>
<summary>hypothesis_same_properties.py</summary>

```python
"""The leap-day and datetime properties of temporal_shrink.c under
Hypothesis's own dates() and datetimes(), one run per seed.

    uv run --no-project --with hypothesis==6.170.40 python hypothesis_same_properties.py leap
    uv run --no-project --with hypothesis==6.170.40 python hypothesis_same_properties.py pair
"""

import datetime as dt
import sys

import hypothesis
from hypothesis import HealthCheck, Phase, given, seed, settings
from hypothesis import strategies as st


def run(name, strategy, fails, seeds=20, max_examples=20000):
    print(name)
    for s in range(seeds):
        last = []

        @seed(s)
        @settings(
            max_examples=max_examples,
            database=None,
            deadline=None,
            suppress_health_check=list(HealthCheck),
            report_multiple_bugs=False,
            phases=[Phase.generate, Phase.shrink],
        )
        @given(strategy)
        def test(value):
            if fails(value):
                last.append(value)
                raise AssertionError("fails")

        try:
            test()
            print(f"  seed {s:2}: no failure found")
        except AssertionError:
            print(f"  seed {s:2}: {last[-1].isoformat()}")


print("hypothesis", hypothesis.__version__)
if sys.argv[1] == "leap":
    run("dates(): fails on every 29 February", st.dates(), lambda d: d.month == 2 and d.day == 29)
else:
    run(
        "datetimes(): fails from 2038-01-19T03:14:08 on",
        st.datetimes(),
        lambda d: d >= dt.datetime(2038, 1, 19, 3, 14, 8),
    )
```

</details>

## Fix

A patch is proposed separately: `lower_and_bump` also tries, for an integer, the value one step nearer the shrink target on the same side. With it `pair` ends on `2038-01-19T03:14:08` on 20 of 20 seeds and `pair-zoned` on `2038-01-19T03:14:08+00:00[UTC]` on 19 of 20.

## The remaining zoned seed

Seed 8 of `pair-zoned` ends on `2038-01-18T21:14:08-06:00[America/Matamoros]`, with or without the patch: the right instant in a zone that is not the simplest. My reading, from the code and not from the recorded choices: that failure comes from a draw that targets an instant (the 32-bit boundary is one of the instants every zone targets). Such a draw records a target index, which names a different instant in another zone, so the zone cannot step down to UTC, and no pass turns a targeted draw into an untargeted one. It fits that the unpatched engine already ends on the exact instant for this seed, which the untargeted draws of the other 19 do not. A pass that re-targets the same instant in a simpler zone would be needed; nothing here attempts that.
