<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft pull request for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-10 against libhegel 0.53.5 (`main` at fad16118d).
The change is `fix.patch` next to this file (`git apply` it on that commit).
Everything below the line is the text to post.

---

# Keep all ten digits of an out-of-range nanosecond in the canonical text

Fixes #NNN (the issue in `issue.md`, once filed).

## What changes

**Behaviour (one function).** `fraction` in `libhegel/src/native/draws/format.rs` no longer drops the trailing zeros of a nanosecond above 999999999. It prints all ten digits:

| Value | Before | After |
|---|---|---|
| `hegel_time_t {0, 0, 0, 1000000000}` | `00:00:00.1` | `00:00:00.1000000000` |
| `hegel_time_t {0, 0, 0, 1500000000}` | `00:00:00.15` | `00:00:00.1500000000` |
| `hegel_time_t {0, 0, 0, 4294967290}` | `00:00:00.429496729` | `00:00:00.4294967290` |
| `hegel_timestamp_t {0, 1000000000}` | `1970-01-01T00:00:00.1Z` | `1970-01-01T00:00:00.1000000000Z` |

This reaches `hegel_format_time`, `hegel_format_datetime`, `hegel_format_timestamp` and `hegel_format_zoned_datetime`. No valid value prints differently, and `hegel_format_duration` is unaffected (it only ever passes `fraction` a value below one second).

**Documentation.** The doc comments in `src/lib.rs` (and so `include/hegel.h`, regenerated with `just libhegel::header`), the module doc of `format.rs` and `docs/datetime.md` §6.5 now say:

- a nanosecond above 999999999 keeps its ten digits;
- `hegel_format_duration` prints `seconds` plus `nanoseconds`, so `{1, -500000000}` and `{0, 500000000}` are both `PT0.5S`;
- `hegel_format_offset` prints `-00:00` for an unknown offset whatever its `seconds`;
- the general sentence ("a field outside its documented range is printed as it stands") gains "unless the function says what it prints instead".

The duration and offset behaviour is not changed.

## Why this direction

For the nanosecond, the header already promises the field "as it stands", and the code already does that for most out-of-range values: `u32::MAX` prints as `.4294967295`, which `format_tests.rs` asserts. Only values ending in a zero lost digits, and they came out as the text of a valid nanosecond, which is the one outcome a failure report should not have. Ten digits is also what the engine's own argument error prints for the same value (`max_value is not a valid time: 00:00:00.1000000000`). With the fix a valid nanosecond has one to nine fraction digits and an invalid one exactly ten, so the two cannot share a text.

For durations and unknown offsets I changed the documentation and not the behaviour. Both are asserted by existing unit tests (`(1, -500_000_000, "PT0.5S")`, `(60, -1, "PT59.999999999S")`, and `{3600, unknown}` as `-00:00`), so they are intended. ISO 8601 and RFC 3339 have no spelling for a duration with two signs or an unknown offset with seconds, so printing such fields "as they stand" would need an invented syntax. The engine's argument errors already print an invalid duration by its raw fields (`validate_duration`) and do not rely on the formatter for it. If you would prefer the formatter to show these distinctly, that is a separate change and I am happy to drop the documentation part from this one.

## Tests

New, all failing without the fix and passing with it:

- `format_tests.rs`: `nanoseconds_above_the_range_keep_their_ten_digits` (time, datetime, timestamp, zoned datetime) and `time_text_tells_every_nanosecond_apart` (no two nanoseconds of a list of valid and out-of-range ones share a text).
- `c_abi_scalar.rs`, `values_format_as_their_canonical_text`: the same through `hegel_format_time` and `hegel_format_timestamp`.

Added to pin what the documentation now states (they pass before and after): `{3600, false}` and `{1, -500000000}` in the C ABI test, two more out-of-range durations in the unit test.

`frontends/rust/tests/test_temporal.rs`, `test_values_that_are_not_real_print_their_fields`: `Time` and `Instant` with a nanosecond of 1000000000 (test only, so no Rust release file).

Run locally on linux/amd64, rustc 1.99.0:

| Command | Result |
|---|---|
| `cargo fmt --all --check` | clean |
| `cargo clippy --workspace --all-features --all-targets -- -D warnings` | clean |
| `scripts/check-nocov-style.py`, `check-test-modules.py`, `check-internal-asserts.py`, `check-settings-env.py`, `check-workflow-timeouts.py` | all pass |
| `HEGEL_C_HEADER_WRITE=1 cargo test -p hegeltest-c --test header_drift` (`just libhegel::header`) | header regenerated |
| `cargo build -p hegeltest-c && cargo test -p hegeltest-c` (`just libhegel::test`) | all pass: 2835 unit tests, every integration target including `header_drift` and `smoke` |
| `libhegel/scripts/c-examples-run.sh` (`just libhegel::c-test-examples`) | exit 0 |
| `cargo test -p hegeltest --test test_temporal` | 106 passed |

Not run locally: the rest of `just check` (the other frontends' suites need their toolchains), `just check-coverage` (no `cargo-llvm-cov` here; the one new line is executed by the new unit tests), Miri. I found no test in any frontend that expects the old text: I searched the Rust, Python, TypeScript, C++, Java, C#, OCaml and Go test trees for nanosecond literals of 1000000000 or more next to a formatted value, and did not run those suites.

## Release notes

`libhegel/RELEASE/format-nanosecond-digits.md`, `RELEASE_TYPE: patch`. No frontend release file: the frontends that print these types (Rust, TypeScript, C++, Go, OCaml) call `hegel_format_*`, so the change reaches them with the engine bump. A `Time::new(0, 0, 0, 1_000_000_000)` in the Rust frontend does print differently after this, so say if you would like a `frontends/rust/RELEASE/` entry as well.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
