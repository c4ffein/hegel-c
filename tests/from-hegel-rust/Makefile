# SPDX-License-Identifier: MIT
# Copyright (c) 2026 c4ffein — see hegel/LICENSE for terms.
#
# C equivalents of hegel-rust tests.
# Each test here corresponds 1-1 to a test in inspiration/hegel/hegel-rust/tests/.
# See manifest.md for the full correspondence map.

REPO_ROOT    = $(abspath ../..)
HEGEL_C_LIB  = $(REPO_ROOT)/build
CC           = gcc
CFLAGS       = -Wall -Wextra -O2 -I$(REPO_ROOT) -funwind-tables -fexceptions
LDFLAGS      = -L$(HEGEL_C_LIB) -lhegel_c -lpthread -lm -ldl

# Core-dump size limit (1K blocks) for test invocations.  Default 0
# suppresses cores from shrink-path child crashes.  Override with
# `make HEGEL_TEST_ULIMIT=unlimited test` when debugging.
HEGEL_TEST_ULIMIT ?= 0

# Tests that verify all examples satisfy a predicate (should PASS, exit 0)
# NOTE: several entries were removed from this list when their .c
# files were deleted ("deleted poorly adapted rust tests",
# 2026-04-26) — the Makefile had kept referencing them, leaving the
# suite unbuildable.  The list below matches the sources on disk.
TESTS_PASS = test_integers_bounds \
             test_floats_f32_bounds \
             test_floats_f64_bounds \
             test_floats_exclusive_bounds \
             test_floats_nan_inf \
             test_combinators_filter \
             test_combinators_optional

# Tests that verify shrink quality (should FAIL, exit non-zero, check shrunk value)
TESTS_SHRINK = test_shrink_int_above_13 \
               test_shrink_int_to_zero \
               test_shrink_boundary_101 \
               test_shrink_bounded_zero \
               test_shrink_bounded_positive \
               test_shrink_large_range

ALL_TESTS = $(TESTS_PASS) $(TESTS_SHRINK)

.PHONY: FORCE help all clean test report verify hegel-c-lib check-license

help:
	@echo "tests/from-hegel-rust Makefile"
	@echo ""
	@echo "Targets:"
	@echo "  help              Show this help (default)"
	@echo "  all               Build Rust lib + all test binaries"
	@echo "  test              Build, run tests, check SPDX headers"
	@echo "  hegel-c-lib       Build libhegel_c.a only"
	@echo "  check-license     Verify SPDX headers on all source files"
	@echo "  report            Generate correspondence report (report.md)"
	@echo "  verify            Semantic verify C↔Rust equivalence (requires claude)"
	@echo "  clean             Remove test binaries and reports"
	@echo ""
	@echo "Variables:"
	@echo "  HEGEL_TEST_ULIMIT=N  Core-dump size limit (1K blocks) for test runs"
	@echo "                       Default 0 (suppress); set to 'unlimited' to keep cores"

all: hegel-c-lib $(ALL_TESTS)

# libhegel_c.a is delegated to the root Makefile, which tracks every
# core/ source and header.  FORCE asks it on every run (a near-instant
# no-op when current); make then re-checks the file, so test binaries
# relink only when the library really changed.  `libhegel` keeps
# build/libhegel.so pointing at the pinned engine build.
hegel-c-lib: $(HEGEL_C_LIB)/libhegel_c.a

$(HEGEL_C_LIB)/libhegel_c.a: FORCE
	@$(MAKE) --no-print-directory -C $(REPO_ROOT) lib libhegel

FORCE:

test_%: test_%.c $(HEGEL_C_LIB)/libhegel_c.a
	$(CC) $(CFLAGS) -o $@ $< $(LDFLAGS)

test: all check-license
	@passed=0; failed=0; total=0; \
	echo ""; \
	echo "==== PASS tests (all examples satisfy predicate) ===="; \
	for t in $(TESTS_PASS); do \
		total=$$((total + 1)); \
		printf "  %-35s" "$$t"; \
		output=$$(cd $(REPO_ROOT) && ulimit -c $(HEGEL_TEST_ULIMIT) && $(CURDIR)/$$t 2>&1); \
		rc=$$?; \
		if [ $$rc -eq 0 ]; then \
			echo "OK"; \
			passed=$$((passed + 1)); \
		else \
			echo "FAIL (exit $$rc)"; \
			failed=$$((failed + 1)); \
		fi; \
	done; \
	echo ""; \
	echo "==== SHRINK tests (verify minimal counterexample) ===="; \
	for t in $(TESTS_SHRINK); do \
		total=$$((total + 1)); \
		printf "  %-35s" "$$t"; \
		output=$$(cd $(REPO_ROOT) && ulimit -c $(HEGEL_TEST_ULIMIT) && $(CURDIR)/$$t 2>&1); \
		rc=$$?; \
		if [ $$rc -ne 0 ]; then \
			draw=$$(echo "$$output" | grep -oP 'Draw 1: \K[^ ]+' | sort -u | paste -sd ' '); \
			expected=$$(grep 'EXPECTED_SHRINK:' $(CURDIR)/$$t.c | head -1 | sed 's/.*EXPECTED_SHRINK: *//'); \
			if [ "$$draw" = "$$expected" ]; then \
				echo "OK (shrunk to $$draw)"; \
				passed=$$((passed + 1)); \
			else \
				echo "WRONG SHRINK (got $$draw, expected $$expected)"; \
				failed=$$((failed + 1)); \
			fi; \
		else \
			echo "FAIL — expected non-zero exit but got 0"; \
			failed=$$((failed + 1)); \
		fi; \
	done; \
	echo ""; \
	echo "==== Results: $$passed/$$total passed, $$failed errors ===="; \
	if [ $$failed -ne 0 ]; then exit 1; fi

check-license:
	@missing=0; \
	for f in *.c *.md Makefile; do \
		if ! head -3 "$$f" | grep -q "SPDX-License-Identifier[:] MIT"; then \
			echo "  MISSING: $$f"; \
			missing=$$((missing + 1)); \
		fi; \
	done; \
	if [ $$missing -ne 0 ]; then \
		echo "$$missing file(s) missing SPDX header"; \
		exit 1; \
	fi; \
	echo "All files have SPDX headers."

report:
	@echo "<!-- SPDX-License-Identifier"": MIT" > $(CURDIR)/report.md; \
	echo "     Copyright (c) 2026 c4ffein" >> $(CURDIR)/report.md; \
	echo "     Part of hegel-c — see hegel/LICENSE for terms. -->" >> $(CURDIR)/report.md; \
	echo "" >> $(CURDIR)/report.md; \
	echo "# hegel-rust → hegel-c Test Correspondence Report" >> $(CURDIR)/report.md; \
	echo "" >> $(CURDIR)/report.md; \
	echo "Generated: $$(date -u +%Y-%m-%dT%H:%M:%SZ)" >> $(CURDIR)/report.md; \
	echo "" >> $(CURDIR)/report.md; \
	echo "## Results" >> $(CURDIR)/report.md; \
	echo "" >> $(CURDIR)/report.md; \
	echo "| C test | Rust source | Status |" >> $(CURDIR)/report.md; \
	echo "|--------|-------------|--------|" >> $(CURDIR)/report.md; \
	for t in $(TESTS_PASS); do \
		rust_src=$$(grep 'RUST_SOURCE:' $(CURDIR)/$$t.c | head -1 | sed 's/.*RUST_SOURCE: *//'); \
		output=$$(cd $(REPO_ROOT) && ulimit -c $(HEGEL_TEST_ULIMIT) && $(CURDIR)/$$t 2>&1); \
		rc=$$?; \
		if [ $$rc -eq 0 ]; then \
			echo "| $$t | $$rust_src | PASS |" >> $(CURDIR)/report.md; \
		else \
			echo "| $$t | $$rust_src | **FAIL** (exit $$rc) |" >> $(CURDIR)/report.md; \
		fi; \
	done; \
	for t in $(TESTS_SHRINK); do \
		rust_src=$$(grep 'RUST_SOURCE:' $(CURDIR)/$$t.c | head -1 | sed 's/.*RUST_SOURCE: *//'); \
		output=$$(cd $(REPO_ROOT) && ulimit -c $(HEGEL_TEST_ULIMIT) && $(CURDIR)/$$t 2>&1); \
		rc=$$?; \
		draw=$$(echo "$$output" | grep -oP 'Draw 1: \K[^ ]+' | sort -u | paste -sd ' '); \
		expected=$$(grep 'EXPECTED_SHRINK:' $(CURDIR)/$$t.c | head -1 | sed 's/.*EXPECTED_SHRINK: *//'); \
		if [ $$rc -ne 0 ] && [ "$$draw" = "$$expected" ]; then \
			echo "| $$t | $$rust_src | PASS (shrunk→$$draw) |" >> $(CURDIR)/report.md; \
		else \
			echo "| $$t | $$rust_src | **FAIL** (got $$draw, want $$expected) |" >> $(CURDIR)/report.md; \
		fi; \
	done; \
	echo "" >> $(CURDIR)/report.md; \
	echo "## Not yet ported" >> $(CURDIR)/report.md; \
	echo "" >> $(CURDIR)/report.md; \
	cat $(CURDIR)/manifest.md | grep '^\- \[ \]' >> $(CURDIR)/report.md 2>/dev/null || true; \
	echo ""; \
	echo "Report written to $(CURDIR)/report.md"; \
	cat $(CURDIR)/report.md

verify:
	@if ! command -v claude >/dev/null 2>&1; then \
		echo "ERROR: 'claude' CLI not found."; \
		echo "  This target uses Claude Code to semantically verify C tests against their Rust originals."; \
		echo "  Install: https://docs.anthropic.com/en/docs/claude-code"; \
		exit 1; \
	fi; \
	if [ ! -d "$(REPO_ROOT)/inspiration/hegel/hegel-rust" ]; then \
		echo "ERROR: Run 'make inspiration' from repo root first."; \
		exit 1; \
	fi; \
	prompt=$$(cat $(CURDIR)/VERIFY_PROMPT.md); \
	passed=0; failed=0; total=0; \
	echo "<!-- SPDX-License-Identifier"": MIT" > $(CURDIR)/verify-report.md; \
	echo "     Copyright (c) 2026 c4ffein" >> $(CURDIR)/verify-report.md; \
	echo "     Part of hegel-c — see hegel/LICENSE for terms. -->" >> $(CURDIR)/verify-report.md; \
	echo "" >> $(CURDIR)/verify-report.md; \
	echo "# Equivalence Verification Report" >> $(CURDIR)/verify-report.md; \
	echo "" >> $(CURDIR)/verify-report.md; \
	echo "Generated: $$(date -u +%Y-%m-%dT%H:%M:%SZ)" >> $(CURDIR)/verify-report.md; \
	echo "" >> $(CURDIR)/verify-report.md; \
	echo "| C test | Verdict |" >> $(CURDIR)/verify-report.md; \
	echo "|--------|---------|" >> $(CURDIR)/verify-report.md; \
	for f in test_*.c; do \
		total=$$((total + 1)); \
		name=$$(basename $$f .c); \
		printf "  %-35s" "$$name"; \
		rust_src=$$(grep 'RUST_SOURCE:' $$f | head -1 | sed 's/.*RUST_SOURCE: *//'); \
		rust_file=$$(echo "$$rust_src" | sed 's/::.*//' ); \
		rust_fn=$$(echo "$$rust_src" | sed 's/.*:://'); \
		verdict=$$(cd $(REPO_ROOT) && claude -p --model opus \
			--system-prompt "$$prompt" \
			--allowedTools "Read,Glob,Grep" \
			--dangerously-skip-permissions \
			"Verify this C test. C file: tests/from-hegel-rust/$$f — Rust source: inspiration/hegel/hegel-rust/$$rust_src" \
			2>/dev/null | grep '^VERDICT:' | head -1); \
		if [ -z "$$verdict" ]; then \
			verdict="VERDICT: ERROR — no verdict returned"; \
		fi; \
		echo "$$verdict"; \
		echo "| $$name | $$verdict |" >> $(CURDIR)/verify-report.md; \
		case "$$verdict" in \
			*MISMATCH*|*ERROR*) failed=$$((failed + 1)) ;; \
			*MATCH*) passed=$$((passed + 1)) ;; \
			*) failed=$$((failed + 1)) ;; \
		esac; \
	done; \
	echo ""; \
	echo "==== Verification: $$passed/$$total OK, $$failed issues ===="; \
	echo "" >> $(CURDIR)/verify-report.md; \
	echo "**$$passed/$$total OK, $$failed issues**" >> $(CURDIR)/verify-report.md; \
	echo ""; \
	echo "Report written to $(CURDIR)/verify-report.md"; \
	if [ $$failed -ne 0 ]; then exit 1; fi

clean:
	rm -f $(ALL_TESTS) report.md verify-report.md
