# SPDX-License-Identifier: MIT
# Copyright (c) 2026 c4ffein
# Part of hegel-c — see hegel/LICENSE for terms.
#
# Target: fs/adfs, upstream fix dd9d3e16c2d5 ("fs/adfs: validate nzones in
# adfs_validate_bblk()", 2026-03-21).  A boot block whose disc record says
# nzones = 0 is accepted; adfs_read_map() then allocates a map of zero
# entries and adfs_map_layout() writes to it.
#
# No new fetch: the tree the minix target fetched (8c97a6ddc956, 2025-12)
# has the bug.  `buggy` is that tree as it is (the store's own checkout,
# shared with minix's `fixed`), `fixed` a worktree of it with the upstream
# fix applied, verbatim, as a patch.  fs/adfs at 8c97a6ddc956 differs from
# the fix's parent in three lines (allocation wrappers renamed, v7.0);
# adfs7.mk is the same target on the fix's own commits.
#
# The detector is the kernel itself: the first write lands on ZERO_SIZE_PTR
# (0x10), a fault in kernel mode, which User-Mode Linux turns into a panic.
# No sanitizer is needed; `make T=adfs kernels VARIANT=-kasan MEM=64M` builds
# the KASAN kernels, which report the same fault the same way.

FIX_SHA       = dd9d3e16c2d5fa166e13dce07413be51f42c8f5d
BASE_SHA      = 8c97a6ddc95690a938ded44b4e3202f03f15078c
FETCH_SHA     = $(BASE_SHA)
FETCH_DEPTH   = 1
BUGGY_REF     = $(BASE_SHA)
BUGGY_PATCHES =
FIXED_REF     = $(BASE_SHA)
FIXED_PATCHES = $(EXP)/adfs-fix-dd9d3e16c2d5.patch
TREE_BUGGY    = $(STORE)
TREE_FIXED    = $(UML)/linux-adfs-fixed
VARIANT       =
MEM           = 32M
# One boot in several hundred hits the bug (README.md, "Boots to the first
# failure"): 1000 cases miss it on some seeds.
CASES         = 2000
SYMPTOM       = RIP: 0033:adfs_read_map+
TRACE         = Kernel mode fault at addr 0x10,
