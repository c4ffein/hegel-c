# SPDX-License-Identifier: MIT
# Copyright (c) 2026 c4ffein
# Part of hegel-c — see hegel/LICENSE for terms.
#
# The adfs target again (same harness, same config: adfs.mk says what the
# bug is), on the fix's own commits: `fixed` is dd9d3e16c2d5, `buggy` its
# parent, which is v7.0-rc1.  One fetch of depth 2.
#
# v7.0-rc1 does not compile User-Mode Linux's block driver, so both trees
# also get the upstream commit that repaired it a day later (96a7b71c4438),
# as a patch.  Not in TARGETS: `make T=adfs7 fetch kernels test`.

HARNESS       = adfs
FIX_SHA       = dd9d3e16c2d5fa166e13dce07413be51f42c8f5d
FETCH_SHA     = $(FIX_SHA)
FETCH_DEPTH   = 2
BUGGY_REF     = $(FIX_SHA)^
BUGGY_PATCHES = $(EXP)/uml-build-fix-96a7b71c4438.patch
FIXED_REF     = $(FIX_SHA)
FIXED_PATCHES = $(EXP)/uml-build-fix-96a7b71c4438.patch
TREE_BUGGY    = $(UML)/linux-adfs7-buggy
TREE_FIXED    = $(UML)/linux-adfs7-fixed
VARIANT       =
MEM           = 32M
CASES         = 2000
SYMPTOM       = RIP: 0033:adfs_read_map+
TRACE         = Kernel mode fault at addr 0x10,
