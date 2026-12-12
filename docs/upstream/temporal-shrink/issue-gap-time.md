<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft issue for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-10 against libhegel 0.53.5 (`main` at fad16118d).
The reproducer is also `temporal_shrink.c` next to this file.
Everything below the line is the text to post.

---

# A zoned datetime failing on every skipped wall time shrinks to the end of the gap, not its start

**Engine:** libhegel 0.53.5, `main` at `fad16118d` (2026-12-10). Linux x86-64, rustc 1.99.0.

## What happens

A test draws one zoned datetime with `hegel_generate_zoned_datetime_for_zone` in `America/New_York`, civil bounds 2000-01-01T00:00:00..2000-12-31T23:59:59.999999999, and fails when `kind == HEGEL_TIMEZONE_KIND_GAP`. The only gap in the bounds is 2000-04-02, 02:00:00 up to 03:00:00. On 20 of 20 seeds the run ends on `2000-04-02T02:59:58.999999999`.

With a spec that sets no bounds the run ends on the same value on 20 of 20 seeds.

## Expected

`2000-04-02T02:00:00` on every seed. `hegel.h` on `hegel_generate_zoned_datetime`:

> Shrinks down the zone ladder, then toward 2000-01-01T00:00 within the bounds, preferring a unique wall time to a repeated one.

`02:00:00` is the skipped wall time nearest 2000-01-01T00:00, and the first one of the gap, which is the value a reader looks for. The reported value is one second and one nanosecond before the gap's end. It is also not the smallest in the engine's own order: `02:00:00` has a shorter choice sequence (below).

This is a shrink-quality report: the reported value does fail the test.

## Reproducer

`temporal_shrink.c`, modes `gap` and `gap-wide`. It uses only `libhegel/include/hegel.h`. Put it in `libhegel/examples/` and:

```
cargo build --release -p hegeltest-c
cd libhegel/examples
cc -O1 -o temporal_shrink temporal_shrink.c -I../include ../../target/release/libhegel_c.a -lpthread -ldl -lm -lrt
./temporal_shrink gap
./temporal_shrink gap-wide
```

Output of `./temporal_shrink gap` (each seed: the value the run ends on, the test case that first failed, the test cases run after it):

```
seed  0: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 146, 899 more to shrink)
seed  1: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 57, 899 more to shrink)
seed  2: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 52, 899 more to shrink)
seed  3: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 6, 899 more to shrink)
seed  4: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 137, 902 more to shrink)
seed  5: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 66, 899 more to shrink)
seed  6: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 23, 902 more to shrink)
seed  7: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 143, 899 more to shrink)
seed  8: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 69, 902 more to shrink)
seed  9: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 98, 902 more to shrink)
seed 10: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 190, 902 more to shrink)
seed 11: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 286, 899 more to shrink)
seed 12: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 23, 899 more to shrink)
seed 13: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 275, 902 more to shrink)
seed 14: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 224, 899 more to shrink)
seed 15: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 377, 902 more to shrink)
seed 16: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 180, 899 more to shrink)
seed 17: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 224, 899 more to shrink)
seed 18: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 9, 899 more to shrink)
seed 19: 2000-04-02T02:59:58.999999999   NOT MINIMAL (found at test case 37, 899 more to shrink)
gap: 0 of 20 failing seeds end on 2000-04-02T02:00:00
```

Last line of `./temporal_shrink gap-wide`:

```
gap-wide: 0 of 20 failing seeds end on 2000-04-02T02:00:00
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

A skipped wall time is reached almost only by a targeted draw (the gap is one hour of the year's 8784). A targeted draw records `targeted = true · target index · half-width index · date · time` (`draw_wall`, `libhegel/src/native/draws/zoned.rs:1133`):

- the target's centre is the wall time just after the transition, 03:00:00 (`targets`, `zoned.rs:526`);
- the half-width is one of 1 s + 1 unit, 1 h + 1 unit, 1 day (`zoned.rs:1153`);
- the date and time choices are then drawn over the narrowed window `centre ± half-width` (`zoned.rs:1154` to `1162`), and `draw_datetime_in` (`zoned.rs:671`) counts the time from the window's first value on the window's first day.

Shrinking takes every choice to its minimum: target index 0, half-width index 0, date 0, time 0. Half-width index 0 is the narrowest window, 02:59:58.999999999..03:00:01.000000001, and time 0 is its first value. So the simplest targeted sequence decodes to a point one second before the centre, which here is inside the gap, at its far end.

The untargeted branch (`targeted = false · date · time`, two choices shorter) can express 02:00:00, but getting there means flipping the first choice, deleting two and setting the date and the time to particular values in one step. No pass does that.

The half-width choice is the problem: its simplest value is the one that keeps the time farthest from the day's start. With index 1 or 2 the window starts before the gap, but a larger index is a less simple sequence, so the shrinker never goes back.

## Comparison with Hypothesis

Hypothesis 6.170.40 `datetimes(timezones=just(ZoneInfo("America/New_York")))` with the same test (script below; it tests "imaginary" by a round trip through UTC): with bounds of the year 2000 it ends on `2000-04-02T02:00:00` on 20 of 20 seeds. Without bounds it ends on 02:00:00 of a transition day on every seed, the year depending on the seed (2 of 20 in 2000).

```
uv run --no-project --with hypothesis==6.170.40 --with tzdata python hypothesis_gap.py year
uv run --no-project --with hypothesis==6.170.40 --with tzdata python hypothesis_gap.py wide
```

<details>
<summary>hypothesis_gap.py</summary>

```python
"""The skipped-wall-time property of temporal_shrink.c (modes gap and
gap-wide) under Hypothesis's datetimes(), one run per seed.

    uv run --no-project --with hypothesis==6.170.40 --with tzdata python hypothesis_gap.py year
    uv run --no-project --with hypothesis==6.170.40 --with tzdata python hypothesis_gap.py wide
"""

import datetime as dt
import sys
from zoneinfo import ZoneInfo

import hypothesis
from hypothesis import HealthCheck, Phase, given, seed, settings
from hypothesis import strategies as st

NY = ZoneInfo("America/New_York")


def imaginary(d):
    there_and_back = d.astimezone(dt.timezone.utc).astimezone(NY)
    return there_and_back.replace(tzinfo=None) != d.replace(tzinfo=None)


print("hypothesis", hypothesis.__version__)
if sys.argv[1] == "year":
    strategy = st.datetimes(
        dt.datetime(2000, 1, 1),
        dt.datetime(2000, 12, 31, 23, 59, 59, 999999),
        timezones=st.just(NY),
    )
else:
    strategy = st.datetimes(timezones=st.just(NY))
for s in range(20):
    last = []

    @seed(s)
    @settings(
        max_examples=5000,
        database=None,
        deadline=None,
        suppress_health_check=list(HealthCheck),
        report_multiple_bugs=False,
        phases=[Phase.generate, Phase.shrink],
    )
    @given(strategy)
    def test(d):
        if imaginary(d):
            last.append(d)
            raise AssertionError("fails")

    try:
        test()
        print(f"  seed {s:2}: no failure found")
    except AssertionError:
        print(f"  seed {s:2}: {last[-1].replace(tzinfo=None).isoformat()}")
```

</details>

## Fix

A patch is proposed separately. A targeted draw no longer records a half-width: it records the target index, a day within one day of the target's, and the time of day counted as in an untargeted draw; the half-width only shapes the sampling. With it both modes end on `2000-04-02T02:00:00` on 20 of 20 seeds, in fewer than half the test cases (291 after the first failure instead of 900, and 393 instead of 984). It changes the choices a targeted zoned draw records.
