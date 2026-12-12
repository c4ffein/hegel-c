<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

# hegel-rust → hegel-c Test Correspondence

Each line maps a Rust test to its C equivalent. Run `make report` to verify.

## Ported

- [x] `test_integers.rs::test_i8` → `test_integers_bounds.c`
- [x] `test_integers.rs::test_i16` → `test_integers_bounds.c`
- [x] `test_integers.rs::test_i32` → `test_integers_bounds.c`
- [x] `test_integers.rs::test_i64` → `test_integers_bounds.c`
- [x] `test_integers.rs::test_u8` → `test_integers_bounds.c`
- [x] `test_integers.rs::test_u16` → `test_integers_bounds.c`
- [x] `test_integers.rs::test_u32` → `test_integers_bounds.c`
- [x] `test_integers.rs::test_u64` → `test_integers_bounds.c`
- [x] `test_combinators.rs::test_filter` → `test_combinators_filter.c`
- [x] `test_combinators.rs::test_one_of_returns_value_from_one_generator` → `test_combinators_one_of.c`
- [x] `test_combinators.rs::test_optional_respects_inner_generator_bounds` → `test_combinators_optional.c`
- [x] `test_combinators.rs::test_flat_map` → `test_combinators_flat_map.c` (adapted: int not text)
- [x] `test_combinators.rs::test_draw_silent_non_debug` → `test_combinators_map.c` (adapted: map correctness)
- [x] `test_shrink_quality/integers.rs::test_can_find_an_int_above_13` → `test_shrink_int_above_13.c`
- [x] `test_shrink_quality/integers.rs::test_can_find_an_int` → `test_shrink_int_to_zero.c`
- [x] `test_shrink_quality/integers.rs::test_integers_from_minimizes_leftwards` → `test_shrink_boundary_101.c`
- [x] `test_floats.rs::f64_tests::with_min_and_max` + `can_find_positive/negative` → `test_floats_f64_bounds.c`
- [x] `test_floats.rs::f32_tests::with_min_and_max` + `can_find_positive/negative` → `test_floats_f32_bounds.c`
- [x] `test_floats.rs::{f32,f64}_tests::exclusive_min`, `exclusive_max`, `exclusive_min_and_max`, `fuzz_floats_bounds` → `test_floats_exclusive_bounds.c` (`hegel_draw_float_with` / `hegel_draw_double_with`, `exclude_min` / `exclude_max`)
- [x] `test_floats.rs::{f32,f64}_tests::can_find_nan`, `can_find_inf`, `finite` → `test_floats_nan_inf.c` (`allow_nan`, `allow_infinity`)
- [x] `test_combinators.rs::test_one_of_many` → `test_combinators_one_of_many.c`
- [x] `test_shrink_quality/integers.rs::test_minimize_bounded_integers_to_zero` → `test_shrink_bounded_zero.c`
- [x] `test_shrink_quality/integers.rs::test_minimize_bounded_integers_to_positive` → `test_shrink_bounded_positive.c`
- [x] `test_shrink_quality/integers.rs::test_minimize_single_element_in_silly_large_int_range` → `test_shrink_large_range.c`
- [x] `test_collections.rs::test_vec_with_{max,min,min_and_max}_size` → `test_lists_bounds.c`
- [x] `test_collections.rs::test_vec_with_mapped_elements` → `test_lists_mapped.c`

- [x] `test_combinators.rs::test_sampled_from_returns_element_from_list` → `test_combinators_sampled_from.c`
- [x] `test_compose.rs::test_compose_dependent_generation` → `test_compose_dependent.c`
- [x] `test_compose.rs::test_compose_list_with_index` → `test_compose_dependent.c` (second test in same file)

## Not yet ported — portable

- [ ] `test_integers.rs::test_isize` — covered by i64
- [ ] `test_integers.rs::test_usize` — covered by hegel_draw_usize
- [ ] `test_combinators.rs::test_sampled_from_strings` — needs text draw + sampled_from
- [ ] `test_combinators.rs::test_boxed_generator_clone` — Rust-specific (boxed), test draw range instead
- [ ] `test_floats.rs::{f32,f64}_tests::with_min`, `with_max` — half-bounded draws (`hegel_draw_double (tc, min, INFINITY)`), portable since infinite bounds are accepted
- [ ] `test_floats.rs::pbtkit_floats::*` — float shrink quality and half-bounded ranges; most need only `minimal()`-style shrink verification, the NaN / infinity ones (`test_floats_shrinks_nan_only`, `_neg_inf`, `_large_or_nan`, ...) also `allow_nan`, which exists now
- [ ] `test_floats.rs::float_nastiness::*` — the exclusion and infinity ones (`test_can_exclude_endpoints`, `test_can_exclude_{neg,pos}_infinite_endpoint`, `test_exclude_only_{neg,pos}_infinite_endpoint`, `test_exclude_infinite_endpoint_is_invalid_{min,max}`, `test_exclude_entire_interval`, `test_cannot_exclude_endpoint_with_zero_interval`, `test_float32_can_exclude_infinity`, `test_finite_{min,max}_bound_does_not_overflow`) are portable with `hegel_float_options` (the invalid ones as health failures; `tests/selftest/test_float_options.c` and `test_float_misuse.c` cover the same ground); `test_inclusive_bound_overrides_exclusive_bound` and its twin are about the Rust builder; the `allow_subnormal` ones need an option hegel-c lacks (the engine's `smallest_nonzero_magnitude`, passed as "no restriction")
- [ ] `test_shrink_quality/collections.rs::*` — needs list draw + shrink verification
- [ ] `test_shrink_quality/strings.rs::*` — needs text draw + shrink verification
- [ ] `test_shrink_quality/floats.rs::*` — needs float draw + shrink verification
- [ ] `test_validation.rs` — error handling for invalid generator configs
- [ ] `test_arrays.rs` — fixed-size array generation

## Not portable

- `test_lifetimes.rs` — Rust lifetime/borrow semantics
- `test_derive.rs` — `#[derive(Generate)]` macro
- `test_derive_compile.rs` — compile-time checks
- `test_composite.rs` — `#[hegel::composite]` macro
- `test_stateful.rs` — `#[hegel::state_machine]` macro
- `test_hegel_test.rs` — `#[hegel::test]` macro attribute tests
- `test_output.rs` — Rust panic/backtrace formatting
- `test_flaky_global_state.rs` — Rust-specific determinism check
- `test_antithesis.rs` — Antithesis SDK integration
- `test_bad_server_command.rs` — server error handling (infrastructure)
- `test_install_errors.rs` — uv/installation errors
- `test_database_key.rs` — database persistence internals
