<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

Draft pull request for hegeldev/hegel, component `libhegel`. Status: **draft, not posted.**
Written 2026-12-10 against libhegel 0.53.5 (`main` at fad16118d).
The change is `fix.patch` next to this file (`git apply` it on that commit).
Everything below the line is the text to post.

---

# Reject an excluded infinite float bound with no value beyond it

Fixes #NNN

## What changes

`hegel_generate_float` now returns `HEGEL_E_INVALID_ARG` for

- `exclude_min = true` with `min_value = INFINITY` ("exclude_min=true with min_value=inf leaves no value"), and
- `exclude_max = true` with `max_value = -INFINITY` ("exclude_max=true with max_value=-inf leaves no value").

Before, with `allow_infinity = true`, the first drew `INFINITY` and the second `-INFINITY` on every draw, at both widths: the excluded bound itself. `generate_float` makes a bound exclusive by stepping it with `next_up` / `next_down`, and an infinity steps to itself, so the range stayed `[inf, inf]` and passed the remaining checks.

The change is two checks in `generate_float` (`libhegel/src/native/draws/mod.rs`), placed before the bounds are stepped. The doc comment of `hegel_generate_float` says so, and `include/hegel.h` is regenerated from it.

## Why reject

The arguments describe an empty range, and every other empty float range is already an invalid argument (`min_value > max_value`, `[0.0, -0.0]`, `[1.0, 1.0]` with an excluded bound, `[inf, inf]` with `allow_infinity = false`). The Rust, Python, Java and C# frontends already reject this combination themselves, and so does Hypothesis (`Cannot exclude min_value=inf`), which `generate_float` follows. I did not find another reading of the arguments that yields a value: with `allow_nan` set NaN would remain, but the neighbouring `allow_infinity = false` check also rejects `[inf, inf]` whatever `allow_nan` is, and the frontends that check reject regardless of it.

Excluding an infinity at its own end of the range is unchanged and still means "not that infinity": `max_value = INFINITY` with `exclude_max` steps to the largest finite value of the width, and `-INFINITY` can still be drawn. A test pins that.

## Behaviour changes beyond the bug

- Three argument sets that were already rejected now report the new message instead of the old one, still as `HEGEL_E_INVALID_ARG`: `min_value = INFINITY` with `exclude_min` and a smaller `max_value`, or with `allow_infinity = false`, or with `exclude_max` too (and their mirrors).
- The Go, C++, TypeScript and OCaml frontends pass an excluded infinite bound through to the engine (read from the code, not run), so `gs.floats({ minValueExclusive: Infinity })` and its equivalents now fail with the engine's message instead of generating `Infinity`. I wrote only the libhegel release note; say if you want one for each of those frontends, or the check added to them.

## Tests

- `libhegel/tests/embedded/native/draws/mod_tests.rs`
  - `excluding_an_infinity_with_nothing_beyond_it_is_an_invalid_argument`: both combinations, widths 32 and 64, `allow_nan` on and off.
  - `an_excluded_infinity_at_its_own_end_excludes_only_that_infinity`: `[-inf, +inf]` with one end excluded never draws that end, stays within the width's finite range on that side, and still draws the other infinity. This passes before the change too; it pins the neighbouring case.
- `libhegel/tests/c_abi_generate.rs`, in `float_draws_respect_spec_and_validate_arguments`: the two combinations at both widths through the C ABI, with the messages, and the two neighbouring draws.

Without the change to `generate_float`, on fad16118d:

```
test native::draws::tests::excluding_an_infinity_with_nothing_beyond_it_is_an_invalid_argument ... FAILED
  expected InvalidArgument, got Ok(inf)

test float_draws_respect_spec_and_validate_arguments ... FAILED
  assertion `left == right` failed
    left: HEGEL_OK
   right: HEGEL_E_INVALID_ARG
```

With it, run on Linux x86_64 with rustc 1.99.0:

- `cargo build -p hegeltest-c && cargo test -p hegeltest-c` (what `just libhegel::test` runs): all pass (2835 unit tests, 3 ignored; every integration target including `header_drift` and `smoke`).
- `HEGEL_C_HEADER_WRITE=1 cargo test -p hegeltest-c --test header_drift` to regenerate the header.
- `libhegel/scripts/c-examples-run.sh`: the eight example programs pass, shared and static.
- `cargo fmt --all --check`, `cargo clippy -p hegeltest-c --all-features --all-targets -- -D warnings`: clean.
- `scripts/check-nocov-style.py`, `check-test-modules.py`, `check-internal-asserts.py`, `check-settings-env.py`, `check-workflow-timeouts.py`: pass.
- `cargo test -p hegeltest --test test_floats --test test_usage_errors`: 110 and 13 pass.
- `cargo test -p hegeltest -p hegeltest-macros` (the whole Rust frontend suite, against the patched engine): 2465 pass, 0 fail.

Not run: the Python, TypeScript, C++, Java, C#, OCaml and Go suites (no toolchains here), `just check-coverage` (no `cargo-llvm-cov`; both new branches are executed by the unit test and by the C ABI test), Miri, and the workspace-wide clippy.

🤖 Generated with [Claude Code](https://claude.com/claude-code)
