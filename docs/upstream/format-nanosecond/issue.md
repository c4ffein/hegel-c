<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft issue for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-10 against libhegel 0.53.5 (`main` at fad16118d).
The reproducer is also `repro.c` next to this file.
Everything below the line is the text to post.

---

# `hegel_format_time` / `hegel_format_timestamp`: a `nanosecond` of 1000000000 prints as `.1`

**Version:** libhegel 0.53.5 (`main` at fad16118d), linux/amd64, built from source.

## Summary

`hegel.h` says of the `hegel_format_*` functions:

> They never fail on a value: a field outside its documented range is printed as it stands.

and of `hegel_format_time`:

> `HH:MM:SS`, followed when the nanosecond is not zero by `.` and its nine digits without trailing zeros.

A `nanosecond` above 999999999 has ten digits, and the trailing zeros of those ten are dropped too. So an out-of-range nanosecond that ends in a zero is not printed as it stands: it is printed as a different, valid nanosecond.

| Input | Actual | Same text as the valid value |
|---|---|---|
| `hegel_time_t {0, 0, 0, 1000000000}` | `00:00:00.1` | `{0, 0, 0, 100000000}` |
| `hegel_time_t {0, 0, 0, 1500000000}` | `00:00:00.15` | `{0, 0, 0, 150000000}` |
| `hegel_time_t {0, 0, 0, 1000000010}` | `00:00:00.100000001` | `{0, 0, 0, 100000001}` |
| `hegel_time_t {0, 0, 0, 4294967290}` | `00:00:00.429496729` | `{0, 0, 0, 429496729}` |
| `hegel_timestamp_t {0, 1000000000}` | `1970-01-01T00:00:00.1Z` | `{0, 100000000}` |

An out-of-range nanosecond that does not end in a zero keeps its ten digits: `{0, 0, 0, 4294967295}` is `00:00:00.4294967295`, which `tests/embedded/native/draws/format_tests.rs` asserts. The same value is also printed with ten digits by the engine's own argument error (`max_value is not a valid time: 00:00:00.1000000000`, `validate_time` in `src/native/draws/special.rs`).

`hegel_format_datetime` and `hegel_format_zoned_datetime` print the time the same way and are affected too.

## Cause

`fraction` in `libhegel/src/native/draws/format.rs` (lines 58 to 64):

```rust
fn fraction(nanosecond: u32) -> String {
    if nanosecond == 0 {
        return String::new();
    }
    let digits = format!("{nanosecond:09}");
    format!(".{}", digits.trim_end_matches('0'))
}
```

`{nanosecond:09}` is ten characters for a value of 1000000000 or more, and `trim_end_matches('0')` then removes significant digits.

## Expected

All ten digits for a nanosecond above 999999999, so that it cannot be read as a valid fraction: `{0, 0, 0, 1000000000}` as `00:00:00.1000000000`. A valid nanosecond prints at most nine digits, so no out-of-range one would share its text.

## Two more places where the text is not the fields as they stand

These two look deliberate (the unit tests in `format_tests.rs` assert them), so the question is only whether the header should say so. The sentence quoted at the top reads as if it covered them.

- `hegel_format_duration` prints the sum of the two fields. `{1, -500000000}` (opposite signs) and `{0, 1500000000}` (nanoseconds of more than a second) are not valid `hegel_duration_t` values ("`seconds` plus `nanoseconds` of the same sign, the latter within ±999999999"), and they print as `PT0.5S` and `PT1.5S`, the texts of the valid `{0, 500000000}` and `{1, 500000000}`. The header's description of the duration text does not mention this.
- `hegel_format_offset` prints `-00:00` for `{3600, false}`. Its own description says "`-00:00` [...] when `known` is false", so this one is documented; `seconds` there is a field outside its documented range ("0 when not `known`") that is not printed.

## Reproducer

Only `libhegel/include/hegel.h` and the static library are needed.

<!-- /ignore upstream draft: libhegel code, not hegel-c; the files are next to this one -->
```c
/*
 * repro.c: what the hegel_format_* functions print for values whose fields
 * are outside their documented ranges.
 *
 * hegel.h says of these functions: "They never fail on a value: a field
 * outside its documented range is printed as it stands." Each line below is
 * a value that is not valid next to a valid one, and the two print the same.
 *
 * Build (from the repository root, after
 * `cargo build --release -p hegeltest-c`):
 *
 *   cc -Wall -Wextra -o repro repro.c -Ilibhegel/include \
 *      target/release/libhegel_c.a -lpthread -ldl -lm -lrt
 *
 * Run:
 *   ./repro
 *
 * Exits 1 when a nanosecond outside [0, 999999999] prints the same as one
 * inside it (part 1), 0 otherwise.
 */

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "hegel.h"

static hegel_context_t *ctx;

/* Copy an owned string into `buf` and release it. */
static const char *take(hegel_result_t rc, hegel_owned_string_t *text, char *buf, size_t size) {
    if (rc != HEGEL_OK) {
        snprintf(buf, size, "<error %d>", (int)rc);
        return buf;
    }
    snprintf(buf, size, "%.*s", (int)text->len, text->data);
    hegel_owned_string_free(ctx, text);
    return buf;
}

static const char *time_text(uint32_t nanosecond, char *buf, size_t size) {
    hegel_owned_string_t text;
    hegel_time_t value = {0, 0, 0, nanosecond};
    return take(hegel_format_time(ctx, value, &text), &text, buf, size);
}

static const char *timestamp_text(uint32_t nanosecond, char *buf, size_t size) {
    hegel_owned_string_t text;
    hegel_timestamp_t value = {0, nanosecond};
    return take(hegel_format_timestamp(ctx, value, &text), &text, buf, size);
}

static const char *duration_text(int64_t seconds, int32_t nanoseconds, char *buf, size_t size) {
    hegel_owned_string_t text;
    hegel_duration_t value = {seconds, nanoseconds};
    return take(hegel_format_duration(ctx, value, &text), &text, buf, size);
}

static const char *offset_text(int32_t seconds, bool known, char *buf, size_t size) {
    hegel_owned_string_t text;
    hegel_offset_t value = {seconds, known};
    return take(hegel_format_offset(ctx, value, &text), &text, buf, size);
}

int main(void) {
    char a[128], b[128];
    int collisions = 0;
    hegel_string_t version;

    ctx = hegel_context_new();
    if (hegel_version(ctx, &version) == HEGEL_OK) {
        printf("libhegel %.*s\n\n", (int)version.len, version.data);
    }

    /* Each pair: a nanosecond outside the range, and the valid nanosecond
       whose text the engine gives it. */
    static const uint32_t pairs[][2] = {
        {1000000000u, 100000000u},
        {1500000000u, 150000000u},
        {1000000010u, 100000001u},
        {4294967290u, 429496729u},
    };
    puts("1. hegel_format_time / hegel_format_timestamp, nanosecond above 999999999");
    puts("   (hegel.h: \"`.` and its nine digits without trailing zeros\"; \"a field");
    puts("   outside its documented range is printed as it stands\")");
    for (size_t i = 0; i < sizeof pairs / sizeof *pairs; i++) {
        time_text(pairs[i][0], a, sizeof a);
        time_text(pairs[i][1], b, sizeof b);
        int same = strcmp(a, b) == 0;
        collisions += same;
        printf("   time {0, 0, 0, %10" PRIu32 "} -> %-20s time {0, 0, 0, %9" PRIu32 "} -> %-19s %s\n", pairs[i][0], a,
               pairs[i][1], b, same ? "SAME TEXT" : "distinct");
    }
    timestamp_text(1000000000u, a, sizeof a);
    timestamp_text(100000000u, b, sizeof b);
    collisions += strcmp(a, b) == 0;
    printf("   timestamp {0, 1000000000} -> %s\n   timestamp {0,  100000000} -> %s   %s\n", a, b,
           strcmp(a, b) == 0 ? "SAME TEXT" : "distinct");
    printf("   time {0, 0, 0, 4294967295} -> %s   (ten digits, as it stands)\n", time_text(4294967295u, a, sizeof a));

    puts("\n2. hegel_format_duration, fields that are not a valid hegel_duration_t");
    puts("   (hegel.h: \"`seconds` plus `nanoseconds` of the same sign, the latter");
    puts("   within +-999999999\"); the text is that of the sum");
    printf("   duration {1, -500000000} -> %-8s duration {0, 500000000} -> %s\n",
           duration_text(1, -500000000, a, sizeof a), duration_text(0, 500000000, b, sizeof b));
    printf("   duration {0, 1500000000} -> %-8s duration {1, 500000000} -> %s\n",
           duration_text(0, 1500000000, a, sizeof a), duration_text(1, 500000000, b, sizeof b));
    printf("   duration {1, -1000000000} -> %-7s duration {0, 0}         -> %s\n",
           duration_text(1, -1000000000, a, sizeof a), duration_text(0, 0, b, sizeof b));

    puts("\n3. hegel_format_offset, seconds that are not 0 in an unknown offset");
    puts("   (hegel.h: \"`seconds` east of UT, 0 when not `known`\")");
    printf("   offset {3600, false} -> %-8s offset {0, false} -> %s\n", offset_text(3600, false, a, sizeof a),
           offset_text(0, false, b, sizeof b));

    hegel_context_free(ctx);
    if (collisions) {
        printf("\n%d out-of-range nanosecond value(s) printed as a valid one\n", collisions);
    }
    return collisions ? 1 : 0;
}
```

Commands, from the repository root:

```sh
cargo build --release -p hegeltest-c
cc -Wall -Wextra -o repro repro.c -Ilibhegel/include \
   target/release/libhegel_c.a -lpthread -ldl -lm -lrt
./repro; echo "exit status: $?"
```

Output on fad16118d:

```
libhegel 0.53.5

1. hegel_format_time / hegel_format_timestamp, nanosecond above 999999999
   (hegel.h: "`.` and its nine digits without trailing zeros"; "a field
   outside its documented range is printed as it stands")
   time {0, 0, 0, 1000000000} -> 00:00:00.1           time {0, 0, 0, 100000000} -> 00:00:00.1          SAME TEXT
   time {0, 0, 0, 1500000000} -> 00:00:00.15          time {0, 0, 0, 150000000} -> 00:00:00.15         SAME TEXT
   time {0, 0, 0, 1000000010} -> 00:00:00.100000001   time {0, 0, 0, 100000001} -> 00:00:00.100000001  SAME TEXT
   time {0, 0, 0, 4294967290} -> 00:00:00.429496729   time {0, 0, 0, 429496729} -> 00:00:00.429496729  SAME TEXT
   timestamp {0, 1000000000} -> 1970-01-01T00:00:00.1Z
   timestamp {0,  100000000} -> 1970-01-01T00:00:00.1Z   SAME TEXT
   time {0, 0, 0, 4294967295} -> 00:00:00.4294967295   (ten digits, as it stands)

2. hegel_format_duration, fields that are not a valid hegel_duration_t
   (hegel.h: "`seconds` plus `nanoseconds` of the same sign, the latter
   within +-999999999"); the text is that of the sum
   duration {1, -500000000} -> PT0.5S   duration {0, 500000000} -> PT0.5S
   duration {0, 1500000000} -> PT1.5S   duration {1, 500000000} -> PT1.5S
   duration {1, -1000000000} -> PT0S    duration {0, 0}         -> PT0S

3. hegel_format_offset, seconds that are not 0 in an unknown offset
   (hegel.h: "`seconds` east of UT, 0 when not `known`")
   offset {3600, false} -> -00:00   offset {0, false} -> -00:00

5 out-of-range nanosecond value(s) printed as a valid one
exit status: 1
```

## Proposed change

A patch is ready (a pull request can follow):

- `fraction` keeps every digit of a nanosecond above 999999999, with unit and C ABI tests.
- The doc comments of `hegel_format_date` (the general sentence), `hegel_format_time`, `hegel_format_duration` and `hegel_format_offset` say what is printed for these values. The duration and offset behaviour is unchanged.
