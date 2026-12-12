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
