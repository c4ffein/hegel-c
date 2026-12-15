# SPDX-License-Identifier: MIT
# Copyright (c) 2026 c4ffein
# Part of hegel-c — see hegel/LICENSE for terms.
#
# Target: fs/minix, upstream fix 8c97a6ddc956 ("minix: Add required sanity
# checking to minix_check_superblock()", 2025-12-08).  statfs shifts by
# s_log_zone_size, a value read straight from the superblock.
#
# `fixed` is the fix commit (the store's own checkout: this was the first
# target), `buggy` a worktree of the same commit with the fix reverted by a
# patch (the fix touches one file), so one fetch of depth 1 serves both.
# The detector is UBSAN, which uml.config already has: no KASAN.

FIX_SHA       = 8c97a6ddc95690a938ded44b4e3202f03f15078c
FETCH_SHA     = $(FIX_SHA)
FETCH_DEPTH   = 1
FIXED_REF     = $(FIX_SHA)
FIXED_PATCHES =
BUGGY_REF     = $(FIX_SHA)
BUGGY_PATCHES = $(EXP)/minix-revert-8c97a6ddc956.patch
TREE_FIXED    = $(STORE)
TREE_BUGGY    = $(UML)/linux-buggy
VARIANT       =
MEM           = 32M
SYMPTOM       = UBSAN: shift-out-of-bounds in .*fs/minix/
