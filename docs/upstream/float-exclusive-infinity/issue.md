<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft issue for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-10 against libhegel 0.53.5 (`main` at fad16118d).
The reproducer is also `repro.c` next to this file.
Everything below the line is the text to post.

---

# libhegel: `hegel_generate_float` returns an infinite bound the caller excluded

**Version:** libhegel 0.53.5 (tag `libhegel/0.53.5`) and `main` at fad16118d. Linux x86_64, rustc 1.99.0.

## What happens

With `allow_infinity = true`, `min_value = INFINITY` and `exclude_min = true`, `hegel_generate_float` returns `HEGEL_OK` and writes `INFINITY`, the bound that was excluded. The mirror case, `max_value = -INFINITY` with `exclude_max = true`, returns `-INFINITY`. Both widths (32 and 64) behave the same, and it happens on every draw: 2000 of 2000 in the reproducer below. With `allow_nan = true` as well, the draw returns the excluded infinity or NaN (1924 and 76 of 2000 in a separate run).

`libhegel/include/hegel.h:3410` documents the two flags as:

> `exclude_min` / `exclude_max`: Make the corresponding bound exclusive by stepping it to the next representable value at the requested width.

No value lies above `INFINITY` or below `-INFINITY`, so these arguments describe an empty range.

## Reproducer

`repro.c`, using only `libhegel/include/hegel.h`:

<!-- /ignore upstream draft: libhegel code, not hegel-c; the files are next to this one -->
```c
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
```

From the repository root, with `repro.c` saved there:

```sh
cargo build --release -p hegeltest-c
cc -Wall -Wextra -o repro repro.c -Ilibhegel/include \
   -Ltarget/release -lhegel_c -Wl,-rpath,$PWD/target/release
./repro
```

Output on fad16118d (exit status 1):

```
libhegel 0.53.5, allow_infinity=true, allow_nan=false
width 64  min=+inf max=+inf exclude_min: 2000 draws, 2000 returned the excluded +inf, 0 rejected
width 32  min=+inf max=+inf exclude_min: 2000 draws, 2000 returned the excluded +inf, 0 rejected
width 64  min=-inf max=-inf exclude_max: 2000 draws, 2000 returned the excluded -inf, 0 rejected
width 32  min=-inf max=-inf exclude_max: 2000 draws, 2000 returned the excluded -inf, 0 rejected
width 64  min=-inf max=+inf exclude_max: 2000 draws, 0 returned the excluded +inf, 0 rejected
width 32  min=-inf max=+inf exclude_max: 2000 draws, 0 returned the excluded +inf, 0 rejected
width 64  min=-inf max=+inf exclude_min: 2000 draws, 0 returned the excluded -inf, 0 rejected
width 32  min=-inf max=+inf exclude_min: 2000 draws, 0 returned the excluded -inf, 0 rejected
BUG: an excluded bound was returned
```

The last four lines are controls: an excluded infinity at its own end of an unbounded range (`max_value = INFINITY` with `exclude_max`, `min_value = -INFINITY` with `exclude_min`) is never drawn, which is correct.

## Expected

`HEGEL_E_INVALID_ARG`, as for the other argument combinations that leave no value (`min_value > max_value`, `[1.0, 1.0]` with `exclude_min`, `[INFINITY, INFINITY]` with `allow_infinity = false`).

## Cause

`generate_float` applies an exclusive bound by stepping it (`libhegel/src/native/draws/mod.rs:125-138`):

```rust
if spec.exclude_min {
    min_value = if spec.width == 32 {
        f64::from((min_value as f32).next_up())
    } else {
        min_value.next_up()
    };
}
```

`f64::INFINITY.next_up()` is `INFINITY` and `f64::NEG_INFINITY.next_down()` is `NEG_INFINITY` (the same holds for `f32`), so the bound does not move. The checks that follow do not catch it: the one at line 139 only applies when `allow_infinity` is false, and the ordering check at line 148 sees `[inf, inf]`, which is a valid range. The draw then runs over `[inf, inf]` with infinities allowed.

`min_value = INFINITY` only passes the ordering check with `max_value = INFINITY` (and `max_value = -INFINITY` only with `min_value = -INFINITY`), and excluding both bounds of such a range is already rejected, so the two argument sets above, at either width and with either value of `allow_nan`, are the whole of it.

## Who can reach it

Any caller of the C ABI. Among the frontends in this repository, on fad16118d (by reading the code; I only ran the Rust frontend's tests):

| Frontend | Excluded `+inf` minimum / `-inf` maximum | Reaches the engine |
|---|---|---|
| Rust | rejected, `frontends/rust/src/generators/numeric.rs:319-330` | no |
| Python | rejected, `frontends/python/python/hegel/generators/numeric.py:192-195` | no |
| Java | rejected, `frontends/java/shared/src/main/java/dev/hegel/generators/Floats.java:64-69` | no |
| C# | rejected, `frontends/csharp/src/Hegel/Generators/Primitives.cs:142-149` | no |
| Go | no check, `frontends/go/primitives.go:132-163` (`Floats[float64]().Min(math.Inf(1)).ExcludeMin()`) | yes |
| C++ | no check, `frontends/cpp/include/hegel/generators/numeric.h:160-207` (`floats<double>({.min_value_exclusive = inf})`) | yes |
| TypeScript | no check, `frontends/typescript/src/generators/numeric.ts:150-212` (`gs.floats({ minValueExclusive: Infinity })`) | yes |
| OCaml | no check, `frontends/ocaml/lib/generators_primitives.ml.in:47-84` (`floats ~min_value:infinity ~exclude_min:true ()`) | yes |

In the four frontends without a check, giving only the excluded bound leaves the other end at its default infinity and `allow_infinity` at its default of true, which are exactly the arguments above.

Hypothesis rejects the same request (`floats(min_value=math.inf, exclude_min=True)` raises `InvalidArgument("Cannot exclude min_value=inf")`).

## Proposed fix

Reject both combinations in `generate_float` with `EngineError::InvalidArgument`, before the bounds are stepped. I have a patch with unit and C ABI tests and a release note, and can open a pull request.
