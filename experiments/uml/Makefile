# SPDX-License-Identifier: MIT
# Copyright (c) 2026 c4ffein — see hegel/LICENSE for terms.
#
# experiments/uml: a real kernel as the code under test.  A hegel-c
# property test generates filesystem images and boots a User-Mode Linux
# kernel on each (see README.md).  Everything fetched or built lives under
# inspiration/targets/uml/ (gitignored); nothing here is part of `make test`
# or CI.
#
# A target is four things: <target>.mk (the fix SHA, what the buggy and the
# fixed tree are, the symptom), <target>.config (the kernel fragment),
# test_uml_<target>.c (the image generator) and the letters of init.c's
# operations it uses.  Everything else is shared: this Makefile,
# uml_harness.[ch], init.c, uml.config, uml-kasan.config.
#
#   make fetch      the kernel trees of every target
#   make kernels    the buggy and the fixed UML kernel of every target
#   make test       red on each buggy kernel, green on each fixed one
#   make replay     each red run's reproduce blob on both kernels
#   make bench      wall time of one boot, median of BENCH_N
#   make T=minix <goal>     one target only (TARGETS lists the default ones;
#                           T=adfs7 is adfs again on the fix's own commits)
#   make T=minix demo-panic / demo-hang / demo-hang-hegel
#
# The library is main's: `make lib libhegel` at the repository root first,
# or point HEGEL_C_INC / HEGEL_C_LIB at a copy of hegel_c.h / libhegel_c.a.

EXP        := $(abspath $(dir $(lastword $(MAKEFILE_LIST))))
REPO_ROOT  := $(abspath $(EXP)/../..)
UML        ?= $(REPO_ROOT)/inspiration/targets/uml
OUT         = $(UML)/build
STORE       = $(UML)/linux

HEGEL_C_INC ?= $(REPO_ROOT)
HEGEL_C_LIB ?= $(REPO_ROOT)/build
HEGEL_LIBHEGEL_PATH ?= $(REPO_ROOT)/build/libhegel.so
export HEGEL_LIBHEGEL_PATH

TARGETS    ?= minix adfs
KERNEL_URL  = https://github.com/torvalds/linux.git
JOBS       ?= 4
BUILD_TIMEOUT ?= 2400

# The kernel build needs bc; without one on PATH, Debian's package is
# unpacked under $(UML)/tools (no root), checked against this sha256.
BC_DEB    = bc_1.07.1-4_amd64.deb
BC_URL    = http://deb.debian.org/debian/pool/main/b/bc/$(BC_DEB)
BC_SHA256 = d055a11f0f9c5f8fe78b31d502c01dfe46ddf9c24f753aaddadaaff95fcc75ad
BC_LOCAL  = $(UML)/tools/usr/bin/bc
NEED_BC   = $(if $(shell command -v bc 2>/dev/null),,$(BC_LOCAL))
KPATH     = $(UML)/tools/usr/bin:$(PATH)

CC      = gcc
CFLAGS  = -Wall -Wextra -O2 -I$(HEGEL_C_INC)
LDFLAGS = -L$(HEGEL_C_LIB) -lhegel_c -lpthread -lm -ldl

SEEDS    ?= 1 2 3
CASES    ?= 1000
BENCH_N  ?= 31
RUN_TIMEOUT ?= 900

PER_TARGET = fetch kernels harness test red green replay bench demo-panic demo-hang demo-hang-hegel
.PHONY: all init check-license clean $(PER_TARGET)

ifeq ($(T),)
# ---- no target named: each goal runs for every target in turn ----

all: kernels harness

$(PER_TARGET):
	@for t in $(TARGETS); do \
	  $(MAKE) --no-print-directory -f $(EXP)/Makefile T=$$t $@ || exit 1; done

else
# ---- one target: T names <T>.mk, <T>.config and test_uml_<T>.c ----

# <T>.mk says what the target is:
#   HARNESS        whose test_uml_<x>.c and <x>.config it uses (default: T)
#   FETCH_SHA, FETCH_DEPTH   the commit the store must hold for it
#   BUGGY_REF, BUGGY_PATCHES and FIXED_REF, FIXED_PATCHES
#                  each kernel tree: a commit, then patches applied to it
#   TREE_BUGGY, TREE_FIXED   where each tree lives
#   VARIANT        empty, or -kasan for kernels with uml-kasan.config
#   MEM            the kernels' memory (a KASAN kernel needs 64M)
#   SYMPTOM        what the origin of a red run must match (a grep pattern)
#   TRACE          optional: what the red run's console must also show
HARNESS = $(T)
include $(EXP)/$(T).mk

FS_CONFIG = $(EXP)/$(HARNESS).config
TEST      = $(OUT)/test_uml_$(HARNESS)
K_BUGGY   = $(T)-buggy$(VARIANT)
K_FIXED   = $(T)-fixed$(VARIANT)

all: kernels harness

# ---- the kernel trees ----
#
# One store ($(STORE)) holds every commit; a tree is a worktree of it, or
# the store's own checkout (only for BASE_SHA without patches, which two
# targets then share).  A new repository, never a clone of, or a worktree
# in, inspiration/targets/linux-pins.git.

fetch: $(TREE_FIXED)/Makefile $(TREE_BUGGY)/Makefile

$(STORE)/.git:
	mkdir -p $(STORE)
	git -C $(STORE) init -q

# make_tree DIR REF PATCHES
define make_tree
	git -C $(STORE) cat-file -e $(FETCH_SHA)^{commit} 2>/dev/null \
	  || timeout 1800 git -C $(STORE) fetch --depth $(FETCH_DEPTH) $(KERNEL_URL) $(FETCH_SHA)
	$(if $(filter $(STORE),$(1)),git -C $(STORE) checkout -q $(2),\
	  git -C $(STORE) worktree add -q --detach $(1) $(2))
	@for p in $(3); do echo "git -C $(1) apply $$p"; git -C $(1) apply $$p || exit 1; done
endef

$(TREE_FIXED)/Makefile: | $(STORE)/.git $(FIXED_PATCHES)
	$(call make_tree,$(TREE_FIXED),$(FIXED_REF),$(FIXED_PATCHES))

ifneq ($(TREE_BUGGY),$(TREE_FIXED))
$(TREE_BUGGY)/Makefile: | $(STORE)/.git $(BUGGY_PATCHES)
	$(call make_tree,$(TREE_BUGGY),$(BUGGY_REF),$(BUGGY_PATCHES))
endif

# ---- the kernels ----

kernels: $(OUT)/$(K_BUGGY)/linux $(OUT)/$(K_FIXED)/linux

# build_kernel NAME TREE EXTRA_CONFIG: allnoconfig + uml.config + the
# target's fragment (+ EXTRA_CONFIG).  Kconfig drops a symbol whose menu is
# off without a word, so every =y line asked for is checked in the
# resulting .config.  The wall time of the build goes to NAME.buildtime.
define build_kernel
	@mkdir -p $(OUT)/$(1)
	cat $(EXP)/uml.config $(FS_CONFIG) $(3) > $(OUT)/$(1).allconfig
	echo 'CONFIG_INITRAMFS_SOURCE="$(OUT)/initramfs.list"' >> $(OUT)/$(1).allconfig
	@date +%s > $(OUT)/$(1).buildstart
	PATH="$(KPATH)" $(MAKE) -C $(2) ARCH=um O=$(OUT)/$(1) \
	  KCONFIG_ALLCONFIG=$(OUT)/$(1).allconfig allnoconfig > $(OUT)/$(1).buildlog 2>&1
	@grep '^CONFIG_.*=y$$' $(OUT)/$(1).allconfig | while read -r opt; do \
	  grep -qxF "$$opt" $(OUT)/$(1)/.config \
	    || { echo "$$opt did not survive Kconfig" >&2; exit 1; }; done
	PATH="$(KPATH)" timeout $(BUILD_TIMEOUT) $(MAKE) -C $(2) ARCH=um O=$(OUT)/$(1) \
	  -j$(JOBS) >> $(OUT)/$(1).buildlog 2>&1 || { tail -20 $(OUT)/$(1).buildlog; exit 1; }
	@echo "$$(( $$(date +%s) - $$(cat $(OUT)/$(1).buildstart) )) s, loadavg $$(cut -d' ' -f1-3 /proc/loadavg)" \
	  > $(OUT)/$(1).buildtime; rm -f $(OUT)/$(1).buildstart; touch $(OUT)/$(1)/linux
	@ls -l $(OUT)/$(1)/linux; cat $(OUT)/$(1).buildtime
endef

KERNEL_DEPS = $(EXP)/uml.config $(FS_CONFIG) $(OUT)/initramfs.list $(NEED_BC)

$(OUT)/$(T)-fixed/linux: $(TREE_FIXED)/Makefile $(KERNEL_DEPS)
	$(call build_kernel,$(T)-fixed,$(TREE_FIXED),)

$(OUT)/$(T)-buggy/linux: $(TREE_BUGGY)/Makefile $(KERNEL_DEPS)
	$(call build_kernel,$(T)-buggy,$(TREE_BUGGY),)

$(OUT)/$(T)-fixed-kasan/linux: $(TREE_FIXED)/Makefile $(KERNEL_DEPS) $(EXP)/uml-kasan.config
	$(call build_kernel,$(T)-fixed-kasan,$(TREE_FIXED),$(EXP)/uml-kasan.config)

$(OUT)/$(T)-buggy-kasan/linux: $(TREE_BUGGY)/Makefile $(KERNEL_DEPS) $(EXP)/uml-kasan.config
	$(call build_kernel,$(T)-buggy-kasan,$(TREE_BUGGY),$(EXP)/uml-kasan.config)

# ---- the harness ----

harness: $(TEST)

$(TEST): $(EXP)/test_uml_$(HARNESS).c $(EXP)/uml_harness.c $(EXP)/uml_harness.h \
         $(HEGEL_C_INC)/hegel_c.h $(HEGEL_C_LIB)/libhegel_c.a
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $@ $(EXP)/test_uml_$(HARNESS).c $(EXP)/uml_harness.c $(LDFLAGS)

# run KERNEL SEED ARGS: one run, its output in $(UML)/logs/KERNEL-seedSEED.log
define run
	@mkdir -p $(UML)/logs $(UML)/work
	@cd $(REPO_ROOT) && HEGEL_SEED=$(2) HEGEL_TEST_CASES=$(CASES) HGL_UML_MEM=$(MEM) \
	  HGL_UML_KERNEL=$(OUT)/$(1)/linux HGL_UML_DIR=$(UML)/work/$(1)-seed$(2) \
	  timeout $(RUN_TIMEOUT) $(TEST) $(3) > $(UML)/logs/$(1)-seed$(2).log 2>&1; \
	  echo "$$?" > $(UML)/logs/$(1)-seed$(2).rc
endef

test: red green

# RED: on the buggy kernel every seed must fail with the upstream symptom.
red: $(TEST) $(OUT)/$(K_BUGGY)/linux
	@for seed in $(SEEDS); do \
	  $(MAKE) --no-print-directory -f $(EXP)/Makefile T=$(T) run-one K=$(K_BUGGY) S=$$seed; \
	  log=$(UML)/logs/$(K_BUGGY)-seed$$seed.log; \
	  if [ "$$(cat $(UML)/logs/$(K_BUGGY)-seed$$seed.rc)" = 1 ] \
	     && grep -q '^origin: $(SYMPTOM)' $$log $(if $(TRACE),&& grep -q '$(TRACE)' $$log); then \
	    echo "RED   $(K_BUGGY) seed $$seed: $$(grep '^overwrite' $$log | tr '\n' ';')"; \
	  else echo "UNEXPECTED: $(K_BUGGY) seed $$seed did not fail as expected, see $$log"; exit 1; fi; \
	  grep 'HGL-STATS \(boots\|first\)' $$log | sed 's/^/        /'; \
	done

# GREEN: on the fixed kernel every seed must pass.
green: $(TEST) $(OUT)/$(K_FIXED)/linux
	@for seed in $(SEEDS); do \
	  $(MAKE) --no-print-directory -f $(EXP)/Makefile T=$(T) run-one K=$(K_FIXED) S=$$seed; \
	  log=$(UML)/logs/$(K_FIXED)-seed$$seed.log; \
	  if [ "$$(cat $(UML)/logs/$(K_FIXED)-seed$$seed.rc)" = 0 ]; then \
	    echo "GREEN $(K_FIXED) seed $$seed"; \
	  else echo "UNEXPECTED: $(K_FIXED) seed $$seed failed, see $$log"; exit 1; fi; \
	  grep 'HGL-STATS boots\|mount' $$log | sed 's/^/        /'; \
	done

# REPLAY: the reproduce blob of each red run, on the fixed kernel (must
# print "did not reproduce" and pass) and on the buggy one (must fail the
# same way).  Needs the logs of `make red`.
replay: $(TEST) $(OUT)/$(K_BUGGY)/linux $(OUT)/$(K_FIXED)/linux
	@mkdir -p $(UML)/work; for seed in $(SEEDS); do \
	  blob=$$(sed -n "s/^reproduce: HEGEL_C_REPRODUCE='\(.*\)'$$/\1/p" \
	            $(UML)/logs/$(K_BUGGY)-seed$$seed.log | head -1); \
	  [ -n "$$blob" ] || { echo "no reproduce line for seed $$seed (make red first)"; exit 1; }; \
	  for k in $(K_FIXED) $(K_BUGGY); do \
	    out=$$(cd $(REPO_ROOT) && HEGEL_C_REPRODUCE="$$blob" HGL_UML_MEM=$(MEM) \
	      HGL_UML_KERNEL=$(OUT)/$$k/linux HGL_UML_DIR=$(UML)/work/$(T)-replay \
	      timeout 120 $(TEST) 2>&1); rc=$$?; \
	    if [ $$k = $(K_FIXED) ] && [ $$rc = 0 ] \
	       && printf '%s\n' "$$out" | grep -q 'did not reproduce the failure (passes)'; then \
	      echo "REPLAY seed $$seed blob on $$k: did not reproduce (passes)"; \
	    elif [ $$k = $(K_BUGGY) ] && [ $$rc = 1 ] \
	       && printf '%s\n' "$$out" | grep -q '^origin: $(SYMPTOM)'; then \
	      echo "REPLAY seed $$seed blob on $$k: reproduces"; \
	    else echo "UNEXPECTED: replay of $$blob on $$k, exit $$rc"; exit 1; fi; \
	  done; \
	done

.PHONY: run-one
run-one:
	$(call run,$(K),$(S),$(ARGS))

# Failures of other kinds, on the fixed kernel: init exits (panic) or
# hangs once the generator says the image is "big"; both must shrink to the
# smallest big image.
demo-panic demo-hang demo-hang-hegel: demo-%: $(TEST) $(OUT)/$(K_FIXED)/linux
	@mkdir -p $(UML)/work
	-cd $(REPO_ROOT) && HEGEL_SEED=1 HGL_UML_MS=500 HGL_UML_MEM=$(MEM) \
	  HGL_UML_KERNEL=$(OUT)/$(K_FIXED)/linux \
	  HGL_UML_DIR=$(UML)/work/$(T)-demo timeout $(RUN_TIMEOUT) $(TEST) --demo $* 2>&1 \
	  | grep -v '^  | *\(\[<\|[0-9a-f]\{8\} \)'

# Wall time of one boot-to-poweroff on a valid image (mount, the target's
# operations, power off), with and without the delay-loop calibration.
# BENCH_K picks the kernel (default: the fixed one the tests use).
BENCH_K ?= $(K_FIXED)
BENCH_MEM ?= $(if $(findstring kasan,$(BENCH_K)),64M,32M)
BENCH_OPS ?= s
bench: $(TEST) $(OUT)/$(BENCH_K)/linux
	@mkdir -p $(UML)/work/$(T)-bench && cd $(UML)/work/$(T)-bench && $(TEST) --valid-image bench.img && \
	for extra in "lpj=10000000" ""; do \
	  ts=""; for i in $$(seq $(BENCH_N)); do \
	    s=$$(date +%s%N); \
	    TMPDIR=. $(OUT)/$(BENCH_K)/linux mem=$(BENCH_MEM) $$extra ubd0=bench.img hgl_fs=$(HARNESS) \
	      hgl_ops=$(BENCH_OPS) panic_on_warn=1 uml_dir=$(UML)/work/$(T)-bench/ umid=bench \
	      < /dev/null > bench.log 2>&1 || { echo "boot failed" >&2; exit 1; }; \
	    grep -q 'HGL done' bench.log || { echo "boot did not finish" >&2; exit 1; }; \
	    ts="$$ts $$(( ($$(date +%s%N) - s) / 1000000 ))"; \
	  done; \
	  set -- $$(printf '%s\n' $$ts | sort -n); n=$$#; eval "med=\$${$$(( (n + 1) / 2 ))}"; \
	  eval "max=\$${$$n}"; \
	  echo "$(BENCH_K) boot-to-poweroff, $$n runs, '$$extra': median $$med ms, min $$1 ms," \
	       "max $$max ms (loadavg $$(cut -d' ' -f1 /proc/loadavg))"; \
	done; grep '^HGL' bench.log

endif

# ---- shared by every target ----

$(BC_LOCAL):
	mkdir -p $(UML)/debs $(UML)/tools
	curl -fsSL -o $(UML)/debs/$(BC_DEB) $(BC_URL)
	echo "$(BC_SHA256)  $(UML)/debs/$(BC_DEB)" | sha256sum -c -
	dpkg -x $(UML)/debs/$(BC_DEB) $(UML)/tools

init: $(OUT)/initramfs.list

$(OUT)/init: $(EXP)/init.c
	@mkdir -p $(OUT)
	$(CC) -Wall -Wextra -O2 -static -o $@ $<

# The built-in initramfs: /init and the two device nodes it needs.
$(OUT)/initramfs.list: $(OUT)/init
	@printf '%s\n' 'dir /dev 0755 0 0' 'nod /dev/console 0600 0 0 c 5 1' \
	  'nod /dev/ubda 0600 0 0 b 98 0' 'file /init $(OUT)/init 0755 0 0' > $@

check-license:
	@missing=0; for f in $(EXP)/*.c $(EXP)/*.h $(EXP)/*.md $(EXP)/*.config $(EXP)/*.mk $(EXP)/Makefile; do \
	  head -3 "$$f" | grep -q 'SPDX-License-Identifier[:] MIT' || { echo "no MIT header: $$f"; missing=1; }; \
	done; \
	for f in $(EXP)/*.patch; do \
	  head -3 "$$f" | grep -q 'SPDX-License-Identifier[:] GPL-2.0-only' || { echo "no GPL header: $$f"; missing=1; }; \
	done; [ $$missing -eq 0 ]

# Removes what was built, not the kernel trees (rm -rf $(UML) for those).
clean:
	rm -rf $(OUT) $(UML)/work $(UML)/logs
