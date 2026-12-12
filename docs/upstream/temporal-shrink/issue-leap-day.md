<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft issue for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-10 against libhegel 0.53.5 (`main` at fad16118d).
The reproducer is also `temporal_shrink.c` next to this file.
Everything below the line is the text to post.

---

# A date failing on every 29 February is reported as the first leap day found, not the one nearest 2000-01-01

**Engine:** libhegel 0.53.5, `main` at `fad16118d` (2026-12-10). Linux x86-64, rustc 1.99.0.

## What happens

A test draws one date with `hegel_generate_date` over 0001-01-01..9999-12-31 and fails when it is a 29 February. Over 100 seeds the run ends on:

| reported day | seeds |
|---|---|
| 2400-02-29 | 25 |
| 2000-02-29 | 23 |
| 9996-02-29 | 22 |
| 2024-02-29 | 16 |
| 0004-02-29 | 9 |
| 2860, 2516, 2004, 1996, 1980 (-02-29) | 1 each |

In all 100 seeds the reported day is the first failing day generation found. The shrinker runs 44 to 67 more test cases and finds no other failing day.

## Expected

`2000-02-29` on every seed: it is the failing day nearest 2000-01-01 (59 days). `hegel.h` on `hegel_generate_date`:

> Shrinks toward 2000-01-01 or the nearest bound when that is out of range, or the nearest allowed day to either.

This is a shrink-quality report, not a wrong result: every reported day does fail the test.

## Reproducer

`temporal_shrink.c`, mode `leap`. It uses only `libhegel/include/hegel.h`. Put it in `libhegel/examples/` and:

```
cargo build --release -p hegeltest-c
cd libhegel/examples
cc -O1 -o temporal_shrink temporal_shrink.c -I../include ../../target/release/libhegel_c.a -lpthread -ldl -lm -lrt
./temporal_shrink leap 20
./temporal_shrink leap 100
```

Output of `./temporal_shrink leap 20` (each seed: the value the run ends on, the test case that first failed, the test cases run after it):

```
seed  0: 2000-02-29                      minimal     (found at test case 144, 44 more to shrink)
seed  1: 0004-02-29                      NOT MINIMAL (found at test case 57, 49 more to shrink)
seed  2: 0004-02-29                      NOT MINIMAL (found at test case 253, 49 more to shrink)
seed  3: 2000-02-29                      minimal     (found at test case 179, 44 more to shrink)
seed  4: 9996-02-29                      NOT MINIMAL (found at test case 25, 62 more to shrink)
seed  5: 2024-02-29                      NOT MINIMAL (found at test case 38, 58 more to shrink)
seed  6: 2400-02-29                      NOT MINIMAL (found at test case 110, 66 more to shrink)
seed  7: 2000-02-29                      minimal     (found at test case 281, 44 more to shrink)
seed  8: 2000-02-29                      minimal     (found at test case 447, 44 more to shrink)
seed  9: 2400-02-29                      NOT MINIMAL (found at test case 137, 66 more to shrink)
seed 10: 2000-02-29                      minimal     (found at test case 4, 44 more to shrink)
seed 11: 2400-02-29                      NOT MINIMAL (found at test case 75, 66 more to shrink)
seed 12: 9996-02-29                      NOT MINIMAL (found at test case 49, 62 more to shrink)
seed 13: 2400-02-29                      NOT MINIMAL (found at test case 270, 66 more to shrink)
seed 14: 2400-02-29                      NOT MINIMAL (found at test case 108, 66 more to shrink)
seed 15: 2000-02-29                      minimal     (found at test case 13, 44 more to shrink)
seed 16: 2400-02-29                      NOT MINIMAL (found at test case 219, 66 more to shrink)
seed 17: 2024-02-29                      NOT MINIMAL (found at test case 65, 58 more to shrink)
seed 18: 2000-02-29                      minimal     (found at test case 92, 44 more to shrink)
seed 19: 9996-02-29                      NOT MINIMAL (found at test case 28, 62 more to shrink)
leap: 7 of 20 failing seeds end on 2000-02-29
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

- A date is one integer choice: the day offset from 2000-01-01 (`draw_date_in`, `libhegel/src/native/draws/special.rs:566`).
- The shrinker's moves on one integer are functions of its distance from the shrink target (`binary_search_integer_towards_zero`, `libhegel/src/native/shrinker/integers.rs:187`: distance 0, 1, d-1, d-2, masks, shifts, divisions by small primes and by the distance's own factors, digit drops, subtractions). One day in 1461 is a leap day, so from 2400-02-29 (distance 146,156) no move lands on another one.
- Generation reaches far leap days directly. One draw in twenty takes a target (`draw_targeted`, `special.rs:390`), and the targets of this draw (`date_targets`, `special.rs:487`) include the leap day nearest each bound (0004-02-29, 9996-02-29) and, from `INTERESTING_DATES` (`special.rs:424`), 2000-02-29, 2024-02-29 and 2400-02-29. These five account for 95 of the 100 seeds above. An untargeted draw hits a leap day once in 1461.
- The targets exist only in the sampler. The choice's kind is a plain integer range, so the shrinker cannot try the other targets.

So the first failure is usually a target far from the origin, and the shrinker has no move from one leap day to another.

## Comparison with Hypothesis

The same property under Hypothesis 6.170.40 `dates()` ends on `2000-02-29` on 20 of 20 seeds (script below). It first finds a leap day such as 1644-02-29 or 5652-02-29 and gets to 2000 because year, month and day are separate integers there, the year shrinking toward 2000. Hypothesis changed to that in 5.8.1 (2020-04-12): "This patch improves `dates()` shrinking, to simplify year, month, and day like `datetimes()` rather than minimizing the number of days since 2000-01-01."

The comment on `draw_date_in` (`special.rs:563`, "Mirrors Hypothesis's `DateStrategy`: one integer draw of a day offset") describes Hypothesis before 5.8.1; `libhegel/docs/datetime.md` (appendix A.1) notes the change. The day-offset encoding on Hypothesis's own shrinker behaves as libhegel does: started from 0004, 1996, 2004, 2024, 2096, 2104, 2400 or 9996-02-29, it stays on that day (second script).

```
uv run --no-project --with hypothesis==6.170.40 python hypothesis_same_properties.py leap
uv run --no-project --with hypothesis==6.170.40 python hypothesis_shrink_from.py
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

<details>
<summary>hypothesis_shrink_from.py</summary>

```python
"""Where Hypothesis's shrinker ends when the first failing date is a given
leap day, for a test failing on every 29 February, when a date is one
integer: the day offset, shrinking toward 2000-01-01 (libhegel's encoding,
and that of dates() before Hypothesis 5.8.1). Uses Hypothesis's engine,
which is internal API: written against Hypothesis 6.170.40.

    uv run --no-project --with hypothesis==6.170.40 python hypothesis_shrink_from.py
"""

import datetime as dt
from random import Random

import hypothesis
from hypothesis import HealthCheck, settings
from hypothesis.internal.conjecture.engine import ConjectureRunner
from hypothesis.internal.escalation import InterestingOrigin

MIN = dt.date(1, 1, 1)
MAX = dt.date(9999, 12, 31)
APART = (MAX - MIN).days
CENTER = (dt.date(2000, 1, 1) - MIN).days
ORIGIN = InterestingOrigin(AssertionError, "leap day", 1, (), ())


def shrink_from(start):
    def test(data):
        day = MIN + dt.timedelta(days=data.draw_integer(0, APART, shrink_towards=CENTER))
        if day.month == 2 and day.day == 29:
            data.mark_interesting(ORIGIN)

    runner = ConjectureRunner(
        test,
        settings=settings(database=None, max_examples=1, suppress_health_check=list(HealthCheck)),
        random=Random(0),
    )
    runner.cached_test_function([(start - MIN).days])
    runner.shrink_interesting_test_cases()
    (final,) = runner.interesting_test_cases.values()
    return MIN + dt.timedelta(days=final.choices[0])


print("hypothesis", hypothesis.__version__)
for year in [4, 1996, 2004, 2024, 2096, 2104, 2400, 9996]:
    start = dt.date(year, 2, 29)
    print(f"  from {start.isoformat()}: shrinks to {shrink_from(start).isoformat()}")
```

</details>

## Possible directions

No patch is attached, because each of these is a design decision:

1. **Year, month and day as separate choices**, as Hypothesis does. It fixes this case and any property periodic in the calendar (a weekday, the last day of a month, a month). It changes the order: 2000-12-31 would be simpler than 2001-01-01 and than 1999-12-31. It has to be reconciled with the weekday and month masks of `hegel_date_options_t`, and it changes the choices of every date, datetime and zoned datetime draw.
2. **Let the integer choice carry its targets**, with a shrink pass that tries each target nearer the shrink target than the current value. It keeps the encoding and fixes this case (2000-02-29 is a target), but only failures that sit on targets.
3. **Document it**: the header sentence holds for failures that are monotone in the distance from 2000-01-01, and a periodic failure is reported as found.
