<!-- SPDX-License-Identifier: MIT
     Copyright (c) 2026 c4ffein
     Part of hegel-c — see hegel/LICENSE for terms. -->

# experiments/uml: a real kernel as the code under test

Every Linux bug hegel-c has found so far is in leaf library code, because
each harness under `tests/irl/linux/` copies a few kernel files into
userspace and fakes the rest with hand-written shims. This spike tests a
different idea: boot a **real** kernel as the code under test. `make ARCH=um`
builds Linux as an ordinary Linux executable (User-Mode Linux); it runs as a
process with the real VFS, buffer cache and filesystems, and a kernel panic
is a process exit a test can judge.

The harness follows the repository's "generate first, then isolate" rule.
Each test case:

1. draws a filesystem image (and a short list of operations) on the host;
2. boots the UML kernel on it — the image is the kernel's block device
   (`ubd0=`), a tiny static `/init` (`init.c`, in the kernel's built-in
   initramfs) mounts it, performs the operations, prints `HGL ...` lines and
   powers off;
3. judges how the process ended: clean power-off with `HGL done` = pass;
   a UBSAN/KASAN report, a kernel `BUG`/`WARN`/panic, a fault in kernel mode,
   a non-zero exit, or a run past the deadline = failure, and the engine
   shrinks the image.

No hegel-c code runs inside the kernel, and the library was not changed.

There are two targets, both upstream-fixed bugs of the rediscovery corpus:

| Target | Upstream fix | Bug | Detector |
|---|---|---|---|
| `minix` | `8c97a6ddc956` (2025-12) | `statfs` shifts by `s_log_zone_size`, read straight from the superblock | UBSAN |
| `adfs` | `dd9d3e16c2d5` (2026-03) | a boot block with `nzones = 0` is accepted; the map of zero entries is written to | the kernel faults (no sanitizer) |

The first was the spike; the second was added to see how much of the first
carried over (see "Reuse").

## What a target is

```
shared      Makefile  uml_harness.c  uml_harness.h  init.c  uml.config  uml-kasan.config
per target  <t>.mk  <t>.config  test_uml_<t>.c  (+ a patch file, if a tree needs one)
```

- `<t>.mk` — the fix SHA, what the buggy and the fixed kernel tree are (a
  commit plus patches), the kernel variant and memory, the budget, and what
  the red run's origin must match.
- `<t>.config` — the kernel config fragment (the filesystem).
- `test_uml_<t>.c` — the image generator: build a valid image, list its
  fields by name; the shared code overwrites up to three of them with drawn
  values. Plus two lines of data: the name for `mount(2)` and the letters of
  `init.c`'s operations (`s` statfs, `l` list, `t` lstat, `r` read).
- Shared (`uml_harness.c`): boot a kernel on an image with a deadline in its
  own process group, collect the console, classify the end (clean / deadline
  / report / exit status / init did not finish), fail with the report's
  first line as the origin, statistics, `main()`.

## Criterion: reached for both targets

RED on the kernel without the fix with the upstream symptom, GREEN on the
kernel with it (same seeds, same budget), found from generated images, the
failing image shrunk, and the red run's reproduce blob "did not reproduce"
on the fixed kernel. Three seeds each.

```
make -C experiments/uml fetch kernels   # trees + four UML kernels
make -C experiments/uml test            # per target: red on buggy, green on fixed
make -C experiments/uml replay          # each red blob on the fixed and the buggy kernel
```

(with `HEGEL_C_INC=… HEGEL_C_LIB=…` pointing at a library snapshot if
someone else is rebuilding `build/`; `make T=adfs test` for one target.)

The last full run (2026-12-14, loadavg 1–1.5; 600 s for `make test`, 1 s
for `make replay`; the run before it, at loadavg 1–6, gave the same lines in
673 s), one line per run:

```
RED   minix-buggy seed 1: overwrite s_log_zone_size (offset 0x40a, 2 bytes): 0 -> 32;
RED   minix-buggy seed 2: overwrite s_log_zone_size (offset 0x40a, 2 bytes): 0 -> 32;
RED   minix-buggy seed 3: overwrite s_log_zone_size (offset 0x40a, 2 bytes): 0 -> 32;
GREEN minix-fixed seed 1
GREEN minix-fixed seed 2
GREEN minix-fixed seed 3
RED   adfs-buggy seed 1: overwrite boot.nzones (offset 0xdc9, 1 bytes): 1 -> 0;
RED   adfs-buggy seed 2: overwrite boot.nzones (offset 0xdc9, 1 bytes): 1 -> 0;
RED   adfs-buggy seed 3: overwrite boot.nzones (offset 0xdc9, 1 bytes): 1 -> 0;
GREEN adfs-fixed seed 1
GREEN adfs-fixed seed 2
GREEN adfs-fixed seed 3
REPLAY seed 1 blob on minix-fixed: did not reproduce (passes)
REPLAY seed 1 blob on minix-buggy: reproduces
…                                   (the same two lines for seeds 2, 3)
REPLAY seed 1 blob on adfs-fixed: did not reproduce (passes)
REPLAY seed 1 blob on adfs-buggy: reproduces
…
```

`make red` fails unless the run exits 1 **and** its origin matches the
target's `SYMPTOM`; `make green` fails unless it exits 0; `make replay`
fails unless the fixed kernel prints `did not reproduce the failure
(passes)` and the buggy one fails with the symptom again.

**One run of this was not green, and it is a harness artifact.** The same
commands earlier that day, while another job took the machine to a load
average above 200 (`/proc/loadavg` read 230 at the end of `make test`): one
adfs red run was killed by the Makefile's 900 s limit before it finished,
and one green run of `adfs7` **failed on the fixed kernel**, origin
`uml: deadline`, with the engine's caveat `unconfirmed failure: failed 3 of
40 replays this run, below the confirmation bar — likely rare`. Its
console stops in UML's own start-up checks, before the kernel proper; the
same seed passed on the quiet machine with no boot over 113 ms. The verdict of
a boot depends on wall time; see "Host load".

### minix

The commands `make T=minix test` runs, for seed 1:

```
# RED (buggy kernel): fails, shrinks to one byte
HEGEL_SEED=1 HEGEL_TEST_CASES=1000 HGL_UML_MEM=32M \
HGL_UML_KERNEL=inspiration/targets/uml/build/minix-buggy/linux \
  inspiration/targets/uml/build/test_uml_minix
#   origin: UBSAN: shift-out-of-bounds in .../fs/minix/bitmap.c:103:3
#   overwrite s_log_zone_size (offset 0x40a, 2 bytes): 0 -> 32
#   returns 1

# GREEN (fixed kernel): passes
HEGEL_SEED=1 HEGEL_TEST_CASES=1000 HGL_UML_MEM=32M \
HGL_UML_KERNEL=inspiration/targets/uml/build/minix-fixed/linux \
  inspiration/targets/uml/build/test_uml_minix        # returns 0
```

The buggy and fixed kernels are two builds of **one** fetch: the tree is
checked out at the fix commit (`fixed`), and `minix-revert-8c97a6ddc956.patch`
(the fix reversed, `git apply -R`) gives a second worktree without it
(`buggy`). The fix touches one file, so the revert is exact.

Both kernels start from the same valid image the generator built (minix V1,
6 blocks, 1 inode, no files). The failure shrinks to that image with a
**single byte changed**: `s_log_zone_size` at offset `0x40a`, `0 -> 32`
(`00 -> 20`). 32 is the smallest value that overflows the 32-bit shift in
`minix_count_free_blocks` (`bitmap.c:103`); the sibling report at
`inode.c:415` is the same root cause (`minix_statfs` shifting by the same
field, a 64-bit shift). The fixed kernel rejects any non-zero
`s_log_zone_size` at mount, so `statfs` is never reached and the image is
one the mount refuses — a pass.

Numbers of the last run (loadavg 1–1.5): first failure at boot 31 / 24 / 28
(seeds 1 / 2 / 3), then 1340 / 2036 / 2099 boots (43–68 s) to shrink; green
runs 1000 boots in 30 s, the mount accepting 65.1 / 70.8 / 68.5% of the
images. Reproduce blob (the same on all three seeds):
`HEGEL_C_REPRODUCE='1:AXicXcmxDQAACAIwGHTQJ/z/SkmckKUBGkoRHx5pLWwc++QCGT4Arw=='`.
These differ from the first spike's (first failure at boot 19 / 49 / 24, 658–995
boots to shrink) because the shared value draw changed for the second
target (Reuse, item 7): the shrink got about twice as long.

### adfs

Upstream fix `dd9d3e16c2d5` ("fs/adfs: validate nzones in
adfs_validate_bblk()"). `adfs_validate_bblk()` checks the boot block's
checksum and a few fields of its disc record, not the zone count.
`adfs_read_map()` then calls `kmalloc_array(0, …)`, gets `ZERO_SIZE_PTR`
(`0x10`), and `adfs_map_layout()` writes through it.

**Trees.** The tree the minix target had already fetched (`8c97a6ddc956`,
2025-12) has the bug, so the adfs target fetches nothing: `buggy` is that
tree as it is (shared with minix's `fixed`), `fixed` is a worktree of it with
the upstream fix applied as a patch (`adfs-fix-dd9d3e16c2d5.patch`: the
commit as GitHub's `.patch` gives it, unmodified under a header; the same
diff as `git show` of the fetched commit; it applies without offset or
fuzz). What that leaves open — `fs/adfs` at `8c97a6ddc956` is not
byte-identical to the fix's parent: three lines differ, all allocation
wrappers renamed in v7.0 (`kmalloc_array` → `kmalloc_objs` and two more) —
is closed by the `adfs7` target below, which runs the same harness on the
fix's own commits.

**Detector: the kernel itself.** Neither KASAN nor UBSAN. The first
statement of `adfs_map_layout()` stores to `dm[0].dm_bh`, which is address
`0x10`; the host delivers SIGSEGV and UML reports a fault in kernel mode and
panics. The `dm[-1]` write the commit message names is never reached. The
KASAN build of the same kernel (`mem=64M`) says exactly the same thing, with
no `KASAN:` line: its check lets the access through and the store faults
(why was not investigated; presumably the shadow of the zero page is mapped
and clean on UML). So this target runs on the plain kernels.

The red run (seed 1; the same witness on every seed):

```
adfs image: 512-byte sectors, 512 bytes per map bit, idlen 12, 16 + 0 map bits (8 KiB), 0 files; checksums recomputed; ops "s", read-only
overwrite boot.nzones (offset 0xdc9, 1 bytes): 1 -> 0
bytes differing from the valid image: 2: 0xdc9: 01->00 0xdff: f5->f4
console, from the first report:
  | RIP: 0033:adfs_read_map+0xeb/0x4c0
  | RSP: 000000006b83fb90  EFLAGS: 00010293
  | …
  | Kernel panic - not syncing: Kernel mode fault at addr 0x10, ip 0x601db45b
  | CPU: 0 UID: 0 PID: 1 Comm: init Not tainted 6.19.0-rc1+ #1 NONE
  | Call Trace:
  |  [<601dc027>] ? adfs_probe+0x147/0x190
  |  [<601dbee0>] ? adfs_probe+0x0/0x190
=== hegel-c: property test FAILED ===
origin: RIP: 0033:adfs_read_map+0xeb/0x4c0
reproduce: HEGEL_C_REPRODUCE='1:AXicbYsxCgAACAJrLCL6/2sTahF08DjQNiQdFYe3IhsyVwdTE3ABLUoAzw=='
```

`make red` accepts a red run only if its origin is `RIP: 0033:adfs_read_map+`
**and** the console shows `Kernel mode fault at addr 0x10,` (`SYMPTOM` and
`TRACE` in `adfs.mk`). The origin of a kernel-mode fault is the `RIP:` line
(the faulting function), not the panic line, which carries an address.

**The shrunk witness, in words.** The smallest image the generator can
build (512-byte sectors, a map of 16 bits, 8 KiB, no files) with **one field
changed**: `nzones` in the boot block's disc record, offset `0xdc9`, `1 -> 0`.
The second differing byte, `0xdff`, is the boot block's checksum, which the
generator recomputed — with the old checksum the kernel refuses the boot
block and falls back to the disc record in the map, whose validator
(`adfs_validate_dr0`) does insist on `nzones == 1`. The fixed kernel now
refuses this boot block too and takes the same fallback: the map's copy of
the disc record is intact, so the image mounts and `statfs` answers
(checked by booting it by hand: `HGL mount ok`, `HGL done`).

Numbers of the last run (loadavg 1–1.5, budget 2000): first failure at boot
231 / 248 / 343 (seeds 1 / 2 / 3), then 1216 / 1188 / 1272 boots (39–42 s)
to shrink, all three to the same image and the same blob; green runs 2000
boots in 61–62 s.

#### Three more reports on the fixed kernel (a finding, not the target)

The first `make T=adfs test` was **red on seed 2 with another report**, and
the kernel with the fix has it too. Chased with
`HEGEL_REPORT_MULTIPLE_FAILURES=1` on the fixed kernel (two seeds, 3000
cases) there were two; a third appeared later, in the first green run on
the **KASAN** build of the fixed kernel after the value draw changed (Reuse,
item 7). Each shrinks to one field:

| # | Report (first line) | Shrunk to | Why |
|---|---|---|---|
| A | `UBSAN: shift-out-of-bounds in fs/adfs/adfs.h:194:7` — `shift exponent 32 is too large for 32-bit type 'unsigned int'` | `boot.log2bpmb` (offset `0xdc5`): `9 -> 41`, smallest image | `adfs_read_map()` computes `s_map2blk = log2bpmb - log2secsize` and `signed_asl()` shifts a `u32` by it; `adfs_checkdiscrecord()` never looks at `log2bpmb`. 41 − 9 = 32, the smallest overflow. Reached at mount. |
| B | `UBSAN: division-overflow in fs/adfs/super.c:187:55` — `division by zero` | `map.disc_size` (offset `0x14`): `8192 -> 0`, smallest image | `adfs_statfs()` divides by `f_blocks`, the disc size in blocks, taken from the map's copy of the disc record. Reached by `statfs` after a successful mount. |
| C | `BUG: KASAN: use-after-free in _find_next_bit+0xd8/0x110` — `Read of size 8 at addr 0000000082d95000 by task init/1`, under `adfs_iterate` → `adfs_dir_read_inode` → `adfs_f_read` → `adfs_dir_read_buffers` → `adfs_map_lookup` | `boot.log2bpmb` (offset `0xdc5`): `11 -> 0`, on a 96 KiB image with 1024-byte sectors, operation `l` (list the root) | `adfs_map_layout()` sets the last zone's end bit to `32 + (disc_size >> log2bpmb)` with no bound, and a lookup scans the map up to it: with `log2bpmb = 0` that is bit `0x18200` of a map block of `0x2000` bits (the kernel's own line: `adfs: oversized fragment 0x4 at 0x17f54-0x18200`). An out-of-bounds read of up to ~11 KiB past the map's buffer. |

About C, what was checked: the engine's shrink ended on two fields
(`boot.secspertrack 63 -> 0` as well; KASAN only speaks when the memory
behind the buffer happens to be a freed page, so the failure came and went
— `caveat: nondeterministic failure, confirmed: failed 17 of 20 replays`).
By hand, the image with `log2bpmb` alone changed reports in 5 of 5 boots of
the KASAN kernel (fixed and buggy alike); with `log2bpmb = 3, 4, 7` the
kernel prints `oversized fragment … at 0x230-0x3200` (past the block's
`0x2000` bits for 3) and KASAN stays silent in 5 of 5. The kernel without
KASAN reads the same memory and reports nothing: the run passes, with
`HGL l entries=0 ok=0 errno=5`. **So this is the one place where KASAN paid
for itself: not on the target bug, on a neighbour the plain kernel cannot
see.**

None of the three is what `dd9d3e16c2d5` fixes. The lines are still in
`torvalds/linux` master as read on 2026-12-14 (`fs/adfs/super.c`,
`fs/adfs/map.c`, `fs/adfs/adfs.h` fetched from raw.githubusercontent.com):
`adfs_checkdiscrecord()` there has no `log2bpmb` check, `adfs_statfs()`
divides unguarded, and `adfs_map_layout()` ends with
`dm[nzones - 1].dm_endbit = 32 + size;`. Nothing was filed (bugs belong in
c4ffein/bugs). A and C are both "`log2bpmb` is not validated", so one check
may close both; that was not tried.

Looked up on 2026-12-14 (a web search of the kernel list archives, four
queries; not a search of lore itself): **B and C are already known
upstream, A was not found.**

- B: "[PATCH] adfs: reject disc records smaller than one filesystem block"
  (June 2026, <https://lkml.iu.edu/2606.0/11626.html>), the same division in
  `adfs_statfs()`; the maintainer turned down v2 as too narrow a check
  (<https://lkml.iu.edu/2606.3/08502.html>, 2026-06-29). No merged fix was
  found, which agrees with master still dividing unguarded.
- C: "[BUG] adfs: use-after-free in _find_next_bit+0xe2/0x140 during
  getdents64()" (March 2026, <https://lkml.iu.edu/2603.1/00064.html>), the
  same KASAN title and the same cause (`dm_endbit` set from the disc size
  with no bound). No fix was found either.
- A: no report or patch naming `log2bpmb` or this shift turned up. That is
  an absence in two searches, not a proof that it is new.

So that red and green speak about the target alone, the adfs target lists
all three as `other_bugs` (`test_uml_adfs.c`): a boot that ends in one of
them is counted (`other-bug=` in `HGL-STATS`, an event in the statistics
block) and passes. That is a deliberate narrowing of the property, visible
in every run's output; `HGL_UML_ALL=1` turns it off:

```
HGL_UML_ALL=1 HEGEL_SEED=11 HEGEL_TEST_CASES=3000 \
HGL_UML_KERNEL=inspiration/targets/uml/build/adfs-fixed/linux \
  inspiration/targets/uml/build/test_uml_adfs       # red on the FIXED kernel
```

Re-run on 2026-12-14 against main's library, that command stops at report
A (first failure at boot 171, shrunk to `boot.log2bpmb 9 -> 41`), with or
without `HEGEL_REPORT_MULTIPLE_FAILURES=1`, and so does the same command on
the KASAN kernel with seed 1 (boot 108): the run ends at the first report
it meets, and A is the most frequent. To see B or C by itself, build a copy
of `test_uml_adfs.c` with that one line taken out of `other_bugs` and leave
`HGL_UML_ALL` unset. Done that way the same day: B on the plain fixed
kernel (seed 11, 3000 cases: first failure at boot 1397, shrunk to
`map.disc_size 8192 -> 0`), C on the KASAN fixed kernel (seed 1, 2000
cases, `HGL_UML_MEM=64M`: first failure at boot 712, origin `BUG: KASAN:
use-after-free in _find_next_bit+0xd8/0x110`, shrunk to three fields that
time, `boot.log2bpmb 11 -> 0` among them, `failed 18 of 20 replays`).

With them listed, the plain fixed kernel passed every run made: the green
seeds, and two seeds of 3000 cases (seeds 11 and 12, the final generator).
The KASAN build did too, on the criterion's own terms
(`make T=adfs test replay VARIANT=-kasan MEM=64M`, 872 s, loadavg 1.5–3.5):
red on seeds 1 / 2 / 3 at the same boots 231 / 248 / 343 with the same
field and the fault as origin (`RIP: 0033:adfs_read_map+0x3d3/0x1540`),
green on the fixed KASAN kernel (`other-bug=19 / 16 / 8`: two, three and one
boots more than without KASAN, which are report C), and the blobs "did not
reproduce" there. Before C was listed, the same green run was red on seed 1
at boot 712. (An earlier 2000-case run of the KASAN fixed kernel with the
plain value draw had found nothing: C needs a small `log2bpmb`, which that
draw rarely produced.)

#### adfs7: the same target on the fix's own commits

`make T=adfs7 fetch kernels test replay` runs the adfs harness with
`fixed` = `dd9d3e16c2d5` and `buggy` = its parent, as a pin with
`PIN_FIX_SHA` would. The parent is **v7.0-rc1, which does not compile
User-Mode Linux's block driver** (`arch/um/drivers/ubd_kern.c:1072: error:
assignment to 'struct io_thread_req * (*)[]' from incompatible pointer
type`, GCC 14; the treewide `kmalloc_objs` conversion). Upstream repaired it
a day later (`96a7b71c4438`); `uml-build-fix-96a7b71c4438.patch` is that
commit, unmodified, applied to both trees. With it:

```
RED   adfs7-buggy seed 1: overwrite boot.nzones (offset 0xdc9, 1 bytes): 1 -> 0;   (first failure at boot 231)
RED   adfs7-buggy seed 2: overwrite boot.nzones (offset 0xdc9, 1 bytes): 1 -> 0;   (boot 248)
RED   adfs7-buggy seed 3: overwrite boot.nzones (offset 0xdc9, 1 bytes): 1 -> 0;   (boot 343)
GREEN adfs7-fixed seed 1 / 2 / 3
REPLAY seed 1 / 2 / 3 blob on adfs7-fixed: did not reproduce (passes)
REPLAY seed 1 / 2 / 3 blob on adfs7-buggy: reproduces
```

Same origin (`RIP: 0033:adfs_read_map+0xeb/0x4c0`), same boot counts, same
blob and the same mount statistics as `adfs` on the older base, case for
case: the three renamed allocation calls make no difference to this
harness. Reports A and B are there as well (`other-bug=17 / 13 / 7` in the
green runs of both; there is no KASAN build of these two trees, so C was
not looked for on them). Not in `TARGETS`, so `make test` does not run it.

## Reuse: what carried over to the second target

Lines (`wc -l`, comments included):

| | Lines | Files |
|---|---|---|
| Shared | 1155 | `Makefile` 299, `uml_harness.c` 549, `uml_harness.h` 107, `init.c` 145, `uml.config` 45, `uml-kasan.config` 10 |
| minix only | 253 (+ 84 of patch) | `test_uml_minix.c` 220, `minix.mk` 25, `minix.config` 8, the revert patch |
| adfs only | 362 (+ 51 of patch) | `test_uml_adfs.c` 314, `adfs.mk` 38, `adfs.config` 10, the upstream fix as a patch |
| adfs7 only | 27 (+ 78 of patch) | `adfs7.mk`, the upstream build fix as a patch |

- The first spike was 1077 lines for one target (`Makefile` 211, `init.c`
  140, `test_uml_minix.c` 670, configs 47 + 9, without README and patch).
  `test_uml_minix.c` is 220 lines now (the generator); the other 857 lines
  became the shared part.
- The second target **wrote 362 lines of its own, 314 of them the image
  generator** (ADFS is a stranger format than minix: three checksums, a
  bit-stream map, a 2048-byte directory with a tail), and **grew the shared
  part from 857 to 1155 lines** — the 298 lines are the list below.
- For adfs, 76% of the lines it runs on are shared (1155 of 1517).

Carried over with no change at all: booting with a deadline in a process
group and killing the group, the console capture, the classification of the
end, the origin = first report line rule, the statistics and events, the
demos, `--valid-image` and `make bench` (one bug fixed in it), the `bc`
unpacking, the
Kconfig-survival check, the initramfs, every line of `uml.config`, the
"valid image + named fields + up to three drawn overwrites" recipe with its
report (`overwrite <field> (offset, bytes): old -> new`), and all four
operations of `init.c`.

**Everything that did not carry over**, in the order it was hit:

1. `init.c` mounted `"minix"` literally → the `hgl_fs=` kernel parameter (3
   lines).
2. `uml.config` named the filesystem → `<t>.config` fragments.
3. The Makefile knew one SHA, one revert patch and two fixed build
   directories → a target file per target; a tree is "a commit plus patches"
   and may be shared between targets; kernels are `build/<t>-<state>[-kasan]`.
4. **The fix's own tree does not build as UML** (v7.0-rc1, item above). Two
   ways out, both used: an older base tree plus the fix as a patch (`adfs`),
   or the fix's commits plus an upstream build fix (`adfs7`).
5. **The detector.** The first spike's report list had sanitizers and
   panics; this bug is a plain fault. It was caught anyway (the panic line),
   but the panic line carries the faulting address and ip, so the `RIP:`
   line became the origin of a kernel-mode fault.
6. **Checksums.** "Overwrite a field of a valid image" reaches nothing in a
   format that checksums its metadata. The adfs generator recomputes its
   three checksums after the overwrites (and keeps them stale in one case of
   four). minix has none.
7. **The value distribution — this one changed the shared code and minix's
   draws.** `hegel_draw_u64 (tc, 0, max)` returns 0 in about 1.4% of draws
   (measured, 300 000 draws: 1.37–1.39% for a byte, 1.5–1.7% for 16 and 32
   bits). minix's bug needs any value ≥ 32 and was found in 19–49 boots;
   adfs's needs exactly 0 in one particular byte among ~65 fields, and with
   the plain draw the first failure came at boot **55, 122, 2118, 2889 and
   not within 5000 boots on four more seeds** (seeds 1–8). The shared
   `uml_draw_overwrites` now draws a bit count first and then a value of at
   most that many bits, which makes 0 and other small values far more
   likely (the new rate was not measured by itself). With it, and
   stale checksums in one case of four instead of two: boot **231, 248, 343,
   41, 554, 34, 488, 221** (seeds 1–8, median 240). Before this change the
   refactored minix harness replayed the first spike's blob with identical
   draws and repeated its boot counts exactly (987 / 707 / 1019 red,
   65.7 / 63.3 / 65.3% mounts on green), which is the evidence that the
   split itself changed nothing; after it, minix's numbers are the ones in
   this README and the first spike's blob no longer replays.
8. **The budget.** 1000 cases are enough for minix and not for adfs:
   `CASES = 2000` in `adfs.mk` (red and green alike).
9. **Other bugs on the fixed kernel** (three, section above) → `other_bugs`
   in the target, `HGL_UML_ALL`. The first target had the same problem in another
   form (`sltr` drove minix's `readdir` into a slow path on both kernels)
   and solved it by narrowing the operations to `s`. Two targets, two
   "the fixed kernel is not green for a wide generator" — expect it every time.
10. **A stall under host load** → one retry of a boot that hits the
    deadline (below, "Host load").
11. Small things: 3-byte fields; image sizes in KiB instead of blocks in the
    statistics; the demos' "40 blocks" threshold became a flag the generator
    sets; the test's name comes from the target instead of
    `HEGEL_TEST_LOCATION (fn)`; `make replay` (the fourth criterion was
    checked by hand in the first spike).

## Measurements

Facts, with the command that produced them. Measured on a shared machine
on 2026-12-14 while other test runs were using it: loadavg was 6–12 for the
builds and the exploration, 1–6 for the last full runs and the benches (the
value is given per row); counts (boots, cases) do not depend on load.
"Opinion" is marked.

### Fetch and build

| What | Value | How |
|---|---|---|
| minix: shallow fetch at the fix commit | ~295 MB of pack; 1.7 GB per checked-out tree | first spike; `du -sh` |
| adfs: kernel fetch | **none** (a 1.4 KB patch); one more worktree, 1.7 GB, 20 s | `make T=adfs fetch` |
| adfs7: `git fetch --depth 2` of the fix into the same store | **28 s, +279 MB** of pack (the server sent a whole second tree, not a delta against the shallow commit already there) | `time`; `du -sh linux/.git` 295 → 574 MB |
| adfs7: two worktrees | 30 s, 3.4 GB | `git worktree add` ×2 |
| UML build, from scratch, `-j4` | minix 130 s / 135 s; adfs 140 s / 153 s; adfs7 (v7.0-rc1) 174 s / 154 s (buggy / fixed) | `build/<name>.buildtime`, loadavg 8–12 |
| the same with KASAN | adfs 185 s / 184 s | idem, loadavg 9–10 |
| UML binary | minix 6,039,720 B; adfs 6,022,160 B; adfs7 6,045,928 B; adfs + KASAN 12,319,336 B | `ls -l` |
| build directory | 94 MB plain, 137 MB KASAN | `du -sm` |
| `=y` options | 212 (minix, adfs), 216 (adfs7: v7.0-rc1 selects four more), 219 (KASAN) | `grep -c =y .config` |

Of the 1.7 GB of a tree, 1.1 GB is `drivers/`, of which a UML `allnoconfig`
kernel compiles almost nothing but whose `Kconfig` files it reads. A sparse
checkout was not tried.

### Boot, and cases per minute

One boot = start the UML process, mount, operate, power off, reap.

| What | Value | Load, how |
|---|---|---|
| adfs, no KASAN, valid image, ops `sltr` | **median 33 ms** (34 / 31 / 33 over three benches of 31 boots; min 20, max 55) | loadavg 2.1–2.5, `make T=adfs bench BENCH_OPS=sltr` |
| adfs, **KASAN** (`mem=64M`), same image | **median 82 ms** (82 / 79 / 86; min 65, max 110): **2.5×** | loadavg 2.1–2.4, `… BENCH_K=adfs-fixed-kasan` |
| minix, no KASAN, valid image, ops `s` | median 34 ms (min 17, max 60) | loadavg 2.1, `make T=minix bench` |
| adfs7 (v7.0-rc1 + fix), no KASAN | median 30 ms | loadavg 2.1, `make T=adfs7 bench BENCH_OPS=sltr` |
| the same four without `lpj=10000000` (the kernel calibrates its delay loop) | 113 / 157 / 111 / 112 ms | same benches, second line |
| in the harness, generated images, no KASAN | mean 28.3–29.3 ms per boot, both targets, all 12 runs | loadavg 1–1.5, `mean-boot=` of the last `make test` |
| the same under load | mean 30–42 ms at loadavg 3–6, 35–58 ms at 8–12 | earlier runs |
| in the harness, KASAN | mean 79.8–80.8 ms per boot (loadavg 1.3–3.5) | `make T=adfs test VARIANT=-kasan MEM=64M` |
| **cases per minute**, no KASAN | minix **1990–2020** (1000 green cases in 29.7–30.2 s); adfs **1940–1950** (2000 in 61.4–61.8 s) | loadavg 1–1.5, wall time of the last green runs, library and engine included |
| the same under load | adfs 1350–1810 (2000 in 66–89 s) | loadavg 3–6, the run before |
| cases per minute, KASAN | **730** (2000 green cases in 163.2–164.6 s) | loadavg 1.3–1.8, idem |
| harness overhead per case (wall − time inside UML) | 1.4–1.6 ms | `wall=` and `in-uml=` of the green runs |

`make bench` printed a wrong median and maximum for ten runs or more until
this round (`$10` read as `${1}0` in its shell line); fixed, and the numbers
above are from after the fix.

### Boots to the first failure, and the shrink

Boot counts do not depend on load; times do.

| | minix (budget 1000) | adfs (budget 2000) |
|---|---|---|
| boots to the first failure, seeds 1 / 2 / 3 | 31 / 24 / 28 | 231 / 248 / 343 |
| the same, seeds 1–8 | not run | 231, 248, 343, 41, 554, 34, 488, 221: median 240, max 554 |
| time to the first failure | 0.7–0.9 s | 7.2–10.5 s (loadavg 1–1.5) |
| boots to shrink and replay | 1340 / 2036 / 2099 | 1216 / 1188 / 1272 (seeds 1–8: 1180–1423, median 1270) |
| time to shrink | 43–68 s | 39–42 s (loadavg 1–1.5); 64–77 s at loadavg ~10 |
| of the shrink's boots, failing | 239 / 399 / 406 | 93 / 89 / 93 |
| the whole red run | 44–69 s | 46–52 s |
| shrunk result | the same one byte on every seed | the same one field on every seed (8 of 8) |

With the plain value draw the adfs numbers were: first failure at boot 55,
122, 2118, 2889 on seeds 1, 2, 3, 8 and **none within 5000 boots** (210–220 s
each) on seeds 4, 5, 6, 7; the shrink took 890–940 boots. So the magnitude
draw moved "found within 2000 boots" from 2 of 8 seeds to 8 of 8, and cost
about 350 more boots of shrinking per run (and about twice the shrink for
minix: 658–995 boots before).

### Generation quality (does the kernel accept the images?)

From the green runs' statistics (the engine's `hegel_event` block), seeds
1 / 2 / 3:

| | minix (1000 cases) | adfs (2000 cases) |
|---|---|---|
| mount accepted | 65.1 / 70.8 / 68.5% | 87.0 / 87.2 / 86.3% |
| mount rejected | 34.9 / 29.2 / 31.5% | 12.6 / 12.3 / 13.5% |
| accepted and `statfs` called | the same as accepted (ops is `s`) | 42.0 / 42.2 / 43.4% (ops are drawn from `sltr`) |
| ended in a listed other bug | — | 17 / 13 / 7 boots (0.9 / 0.7 / 0.4%); 9 / 9 / 4 of them at mount ("no verdict") |

adfs images are accepted more often than minix ones. Likely reasons, not
measured: many of the ~65 named fields are ones Linux does not check (the
disc name, the boot option, the disc id), and a boot block the kernel
refuses falls back to the map's copy of the disc record. With the earlier
generator (stale checksums in half of the cases instead of a quarter, and
the plain value draw) the acceptance was 73% (seeds 11 and 12, 3000 cases).

### Host load

The harness's deadline is wall time, and the host was busy. In one adfs red
run (seed 2), while loadavg went from 8 to 27, 5 of 556 boots took over
500 ms and the slowest 5287 ms — the 5 s deadline. The engine saw a failure
that came and went (`nondeterministic handling: measurement replays 381,
failing 210` in its statistics) and the shrink stopped at **two** overwritten
fields (`boot.secspertrack 63 -> 0; boot.nzones 1 -> 0`) instead of one. The
same seed rerun at loadavg 13–19: no slow boot, one field. Since
then a boot that hits the deadline is repeated once before it counts
(`deadline-retries=` in `HGL-STATS`; a kernel that really hangs hangs
twice, at twice the cost). In the last two rounds of full runs (minix,
adfs, adfs7 and adfs on KASAN; 36 runs at loadavg 1–10) it never fired:
`deadline-retries=0` in every one.

It is not enough when the host is truly starved. In the run described
under "Criterion" (the load average coming down from above 200; 39 when it
ended), boots of `adfs7`'s seed 3 hit the deadline (`deadline-retries=6` in
the red run, `5` in the green one), some of them twice in a row (slowest
boot 10.7 s): the red run still shrank to the one field (the engine's statistics
say `nondeterministic handling: measurement replays 33, failing 25`), and the
green run **failed on the fixed kernel** with origin `uml: deadline`. A
verdict that depends on wall time cannot be made safe by a retry; a pin of
this kind would want the deadline in the guest's CPU time, or to refuse to
judge a boot that ran while the host was starved. What stalled a 40 ms boot
for five seconds in the first place (at loadavg 27) was not found.

### Do a panic, a hang and a sanitizer report each become a shrinkable failure?

Yes, all six kinds seen (`make T=minix demo-panic`, `demo-hang`,
`demo-hang-hegel`; the red runs and report C are the other three):

| Kind | How it is seen | Origin | Shrinks |
|---|---|---|---|
| UBSAN report | `panic_on_warn=1` → panic + `UBSAN:` console line | the report line | to 1 byte (minix) |
| Fault in kernel mode | registers + `Kernel panic - not syncing: Kernel mode fault` | the `RIP:` line | to 1 field + its checksum (adfs) |
| KASAN report | `BUG: KASAN:` console line, then the `panic_on_warn` panic | the report line | to 1 field + 1 that is not needed (adfs, report C; the report comes and goes) |
| Kernel panic | `init` exits → "Attempted to kill init!" | the panic line | to the 40-block threshold |
| Hang (our deadline) | process still alive at `HGL_UML_MS` ms, twice; killed | `uml: deadline` | to the threshold |
| Hang (library deadline) | `--demo hang-hegel`: `hegel_run_options.timeout_ms` kills the body | `timeout` | to the threshold |

Re-run after the refactoring (`make T=minix demo-panic demo-hang
demo-hang-hegel`, loadavg 1–1.5): all three fail as intended and shrink to
`minix v1/14 image: 40 blocks, 1 inodes, 0 files` (the threshold), in 122
boots / 5 s (panic), 122 boots / 88 s (our deadline, 500 ms: every hanging
boot is now run twice, `deadline-retries=85`) and 37 boots / 45 s (the
library's timeout). The retry made the hang demo about twice as slow, which
is the price named under "Host load".

KASAN works on UML (`uml-kasan.config`, `mem=64M` — at `mem=32M` the KASAN
kernel stalls at boot), and neither *target* needed it: minix's bug is a
shift (UBSAN), adfs's a fault the plain kernel reports by itself. It did
find report C, which the plain kernel reads through silently. What KASAN
costs is in the boot table: 2.5× per boot, 30–45 s more per kernel build.

## What a pin of this kind would need

`tests/irl/linux/pins/*.conf` + `scripts/pin-worktree.sh` already express
most of the *states*; what is missing is the *build* and the *judgement*.
Read against `scripts/pin-worktree.sh`, `scripts/pin-run.sh`,
`tests/irl/linux/project.conf` and `tests/irl/linux/pin.mk` (none of them
changed):

Already there:

- **States.** `PIN_FIX_SHA` (buggy = parent, fixed = the commit) is `adfs7`
  and what minix would become (its revert patch is only there because the
  first spike fetched depth 1); `PIN_BUGGY_REF` + `PIN_FIX_PATCH` is `adfs`
  (a base that builds, the upstream fix as the patch); `PIN_PATCH`, applied
  in every state, is the slot the UML build fix needs.
- Patched worktrees get their own directory (`@<sha12>+<pin>-<state>`), and
  pins at one commit share a worktree — the sharing `adfs` and `minix` do
  by hand here.

To learn:

1. **A full-enough checkout.** `PROJECT_SPARSE` is one cone list for the
   whole project (`lib include tools/…`, ~75 MB); a UML build needs
   `arch/um`, `arch/x86`, `kernel`, `mm`, `fs`, `block`, `init`, `scripts`,
   … and every `Kconfig` in the tree. Worktrees are named by commit only, so
   a UML pin and a library pin at the same commit would fight over one
   worktree's sparse set (the script resets it and deletes the build
   stamps). It needs its own project (`tests/irl/linux-uml/project.conf`
   with its own `PROJECT_SPARSE` and `PROJECT_WORKTREES`, the same
   `PROJECT_STORE`) or a per-pin sparse list. A full tree is 1.7 GB per
   (commit, patch set); from the partial (`blob:none`) store the checkout
   would fetch those blobs on demand — not tried here (the store was not
   touched).
2. **A `uml` build step.** `project_build` gets a step name, `ASAN` and
   `JOBS`, with the worktree as cwd. A UML step also needs the pin's config
   fragment (a `PIN_UML_CONFIG`), the shared fragments, an out-of-tree
   build directory per variant, `bc`, and the check that every `=y` asked
   for survived Kconfig. Its stamp (`<sha> asan= patches=`) would have to
   include the fragments' hashes.
3. **`/init` is built into the kernel.** The kernel build depends on a file
   of the harness (`init.c`), while pins build the worktree first and the
   harness second. Either the step builds `init` (then its hash is part of
   the stamp), or the kernel takes the initramfs at boot (`initrd=`), which
   would cut the dependency — not tried.
4. **`--asan` is the wrong shape for KASAN.** It makes a second worktree
   (`…-asan`, another 1.7 GB); a second build directory is enough. Neither
   target here needs it; report C does, and a pin for it would also need a
   verdict that tolerates a report that shows in most boots, not all.
5. **Minutes, not seconds.** A pin costs "a few seconds and ~75 MB" today; a
   UML pin costs 2–3 minutes of `-j4` build and 1.8 GB per state, and the
   script holds one project-wide lock while it builds. `make fetch-pins` for
   N such pins is 2N kernel builds.
6. **The right red.** `pin-run.sh` judges red by the exit status and prints
   the origin. Here a run was red with the wrong bug on the first try, so a
   UML pin needs the origin checked (a `PIN_ORIGIN` pattern, as `SYMPTOM` /
   `TRACE` here) — and a place to say which other reports the fixed kernel
   is known to have (`other_bugs` here, in the harness).
7. **Seeds and budget.** `pin-run.sh` runs each binary once; this criterion
   is three seeds, with a budget per target (1000 / 2000). `PIN_ENV` can
   carry one `HEGEL_SEED`, not three; the harness could run its seeds
   itself (three `hegel_run_test_with` calls).
8. **The kernel's path.** `test-pin` hands the harness Makefile `LINUX=<dir>`
   when it builds; the runs get only the fixed words of `PIN_ENV`. So the
   harness has to bake the UML binary's path in at build time (it reads
   `HGL_UML_KERNEL` today). No script change, a convention.
9. **Host load.** `PIN_TIMEOUT` (600 s per binary) is ample on a quiet
   machine (a red adfs run is 50–100 s, a KASAN one 120–180 s), but the
   per-boot deadline is wall time: see "Host load".
10. **Nothing blind about it.** `<t>.mk`, the patch names and this README
    name the bugs; pin files are hidden from blind hunters, `experiments/`
    is not.

## What blocked or nearly blocked the work

From the first target:

- **`bc` is not installed** (the kernel build needs it). Fetched Debian's
  package without root, verified the signed `InRelease` with `sqv` against
  the system keyring, checked the `.deb`'s sha256 against it, and unpacked it
  under `tools/` on `PATH`. The Makefile does this only if no `bc` is found.
- **`allnoconfig` silently drops a symbol whose parent menu is off.**
  `CONFIG_MINIX_FS` needs `CONFIG_MISC_FILESYSTEMS=y`; `CONFIG_BLK_DEV_UBD`
  needs `CONFIG_BLK_DEV=y`. A first kernel built with neither — `mount`
  returned `ENODEV`. The Makefile checks that every `=y` line asked for
  survives into the resulting `.config`.
- **No tty, small `/dev/shm`.** `/dev/shm` is 64 MB here; UML puts its
  physical-memory file in `TMPDIR` instead, which the harness points at the
  scratch dir (UML warns it is not tmpfs, then works). The console is
  `con=null` with `CON_ZERO_CHAN="null,fd:1"`; stdin is `/dev/null`. It runs
  headless and leaves no tty in raw mode.
- **UML spawns a helper process** (`uml-userspace`) and would leak it when
  the main process is killed at a hang. The harness runs each kernel in its
  own process group (`setpgid`), kills the whole group at the deadline and
  after exit, and sets `PR_SET_PDEATHSIG`.
- **A UBSAN report is not fatal by default** — the kernel logs it and keeps
  going, then powers off cleanly, hiding the bug. `panic_on_warn=1` (and
  `UBSAN_TRAP` *off*, so the report text still reaches the console before the
  panic) makes the report end the process.
- **minix `sltr` (list/stat/read the root) is near-nondeterministic.** With a
  corrupt directory `i_size`, the real `minix_readdir` loops for 1–5 s,
  hovering around the deadline. It appears on **both** kernels and is not the
  target bug, so minix's operation set is statfs only (`HGL_UML_OPS=s`).

From the second:

- **v7.0-rc1 does not build as UML** (Reuse, item 4).
- **A panicking UML dumps core** (~40 MB) unless `RLIMIT_CORE` is 0. The
  harness sets it; a boot by hand from a shell does not (one such file
  landed under `inspiration/targets/uml/` and was removed).
- **The fixed kernel is not green** (three more reports), **the plain value
  draw is too slow for an "exactly 0" bug**, and **a boot stalled past the
  deadline under load** — Reuse, items 9, 7, 10.

## hegel-c API friction

The first spike's list, and whether the second target changes it:

- **The fork-mode request/response pipe FDs are not close-on-exec.** The
  harness `exec`s a kernel from inside a fork-mode test body; the child
  would inherit fds 4 and 5. `close_range (3, ~0)` before `exec`.
  *Unchanged*: the workaround is in the shared file, written once.
- **The per-case timeout kills the body, not what the body started.**
  `timeout_ms` reaps the forked test body but not the UML child it spawned,
  so the harness does its own process-group kill. *Unchanged.*
- **~80 lines of run-with-deadline boilerplate** (fork, `exec`,
  `pidfd`/`poll` to a deadline, kill the group, read the console, classify).
  *Changed in weight, not in kind*: the second target reused them without
  writing one, so it is a cost per pattern, not per target. A library
  helper would still save every *new* pattern those lines.

New with the second target:

- **No draw for "a field-sized integer where small values matter".**
  `hegel_draw_u64 (tc, 0, 255)` is 0 once in seventy draws; an "exactly 0"
  bug behind a 1-in-65 field choice then takes thousands of cases. The
  harness draws a bit count and then a value (Reuse, item 7). Opinion: a
  magnitude-biased integer draw is a natural primitive for format fuzzing
  and may be worth having in `hegel_c.h`; here it is five lines.
- **A run cannot be told which failure it is after.** When a second bug
  fails first, the engine shrinks that one and the run ends; with
  `report_multiple` it reports every origin it happened to meet but still
  stops generating at the first failure (the budget is not spent). "Keep going
  until origin X" or "these origins are known, do not stop for them" has to
  be built in the harness (`other_bugs`: the case passes and is counted by
  `hegel_event`).
- **A failure that comes and goes costs the shrink, and the report says
  so.** Twice the shrunk witness had a field too many (a deadline under
  load; the KASAN report C), and once a green run went red on a deadline.
  The engine noticed each time (`nondeterministic handling:` in the
  statistics; `caveat: nondeterministic failure, confirmed: failed 17 of 20
  replays` and `caveat: unconfirmed failure: failed 3 of 40 replays … likely
  rare` in the reports). Not a library problem: the caveat was what made
  the two cases quick to read. A deadline inside a property is a source of
  nondeterminism the harness owns.
- **What fit well, again:** `hegel_fail_with_origin` with the report line
  as the origin (A and C are both `boot.log2bpmb` and shrank as two bugs
  with no code); `hegel_event` for mount acceptance and for the other-bug counts;
  `hegel_alloc` for the images; `HEGEL_C_REPRODUCE` across two kernels;
  `HEGEL_REPORT_MULTIPLE_FAILURES=1` to list what the fixed kernel still has.

## Judgement (opinion, from the measurements)

**Pattern or one-off?** Opinion: a pattern, with a real per-target cost
that is almost entirely the image generator. The second target needed no
new idea in the machinery: same boot, same judgement, same recipe, 362 lines
of its own against 1155 shared, and it met the criterion on the first seed
the first time it ran. What it also showed is that the machinery was less
finished than one target made it look: of the eleven things that did not
carry over, four would have hit *any* second target (the hard-wired
filesystem, the single-SHA Makefile, the fixed kernel not being green, the
value distribution) and are now paid for; three are properties of this
target (checksums, a fault instead of a sanitizer report, the fix sitting on
a commit that does not build). A third target should cost a generator, a
ten-line config and a target file, and — judging by two out of two — a look
at what else the fixed kernel says.

**The strongest argument for it is the by-catch.** Three reports in
`fs/adfs` whose code upstream master still has turned up unasked on the
kernel *with* the fix: two within the first thousand boots, the third (an
out-of-bounds read only KASAN can see) the first time the KASAN build ran
with the final generator. The userspace harnesses under `tests/irl/linux/`
see one function behind shims; this saw mount, statfs and readdir as the
kernel runs them. That is the reason to have the pattern at all, and also
its cost: a pin of this kind is only green after somebody has triaged its
neighbours.

**The arguments against promoting it today.** A pin of this kind is two
kernel builds (5 minutes, 3.6 GB) where today's pins are seconds; the fix's
own commit may not build as UML at all (one of two here); the verdict
depends on wall time on a shared machine; and `pin-worktree.sh` /
`pin-run.sh` would need the items listed above. Opinion: keep it in
`experiments/` for one more target that is *not* a superblock validator
(squashfs `fdb24a820a58`, this round's fallback, is the candidate), then
decide; if promoted, as its own project
(`tests/irl/linux-uml/`) rather than as a new kind inside
`tests/irl/linux/`.

**Is boot-per-case fast enough?** Yes without KASAN (~30 ms a boot on a
quiet machine, ~40 ms under load: 1350–2000 cases a minute), and tolerable
with it (2.5× slower). The shrink is the time sink: 1200–2100 boots per
red run, more than finding the bug took on every seed of both targets.

## What was NOT measured / NOT done

- No timings on an idle machine: the quietest were taken at loadavg 1–1.5,
  the builds at 8–12; each number says which.
- squashfs (`fdb24a820a58`), the fallback target, was not started.
- The three extra adfs reports were not reported upstream and not entered in
  c4ffein/bugs; two of the three are already on the kernel list (see the
  adfs section), found by a web search, not by reading lore; "still in master"
  rests on reading three raw files on 2026-12-14, not on running master.
  Report C was reproduced only on the `8c97a6ddc956`-based KASAN kernels
  (there is no KASAN build of the `adfs7` trees), and no fix was tried for
  any of the three.
- Why the KASAN kernel lets the store to `0x10` through was not investigated.
- What stalled a boot for 5 s under load was not found.
- `adfs` uses a base tree older than the fix's parent; `adfs7` covers the
  fix's own commits but with an extra (upstream, unrelated) build patch.
  Neither is "the fix's parent, untouched".
- Only one-zone ADFS images are generated (a second zone puts the map in the
  middle of a ≥ 2 MB disc); no F+ ("big directory") images; `ADFS_FS_RW` is
  off, so `rw` mounts exercise nothing more than `ro` ones.
- No sparse checkout, no `initrd=`, no use of or change to
  `scripts/pin-*.sh`, `tests/irl/linux/` or `inspiration/targets/linux-pins.git`.
- No run was recorded in `docs/runs.toml`; `HEGEL_C_FORK=clean` was not
  tried (the harness's shared counters are a `MAP_SHARED` mapping made in
  `main()`, which fork-clean children would not share).
- The on-disc ADFS format in `test_uml_adfs.c` (offsets and the three
  checksum algorithms) was written from the format's description, with the
  kernel's `fs/adfs` open as the reference for what Linux accepts; the file
  is MIT like the minix generator. If that reading of "derived from kernel
  code" is too generous, it is the one file to relabel.

## Files

Ours, here (MIT SPDX header; the three patches are GPL-2.0-only, being
kernel source):

- `uml_harness.h`, `uml_harness.c` — shared: image + fields + overwrites,
  boot, console, verdict, statistics, `uml_main()`.
- `init.c` — the kernel's static `/init`: mount, operate, report, power off.
- `uml.config`, `uml-kasan.config` — kernel config common to every target;
  the KASAN addition.
- `Makefile` — `fetch`, `kernels`, `harness`, `test` (`red`, `green`),
  `replay`, `bench`, the demos; `T=<target>` for one target.
- `minix.mk`, `minix.config`, `test_uml_minix.c`,
  `minix-revert-8c97a6ddc956.patch` — the minix target.
- `adfs.mk`, `adfs.config`, `test_uml_adfs.c`,
  `adfs-fix-dd9d3e16c2d5.patch` (upstream, unmodified) — the adfs target.
- `adfs7.mk`, `uml-build-fix-96a7b71c4438.patch` (upstream, unmodified) —
  adfs on the fix's own commits.

Everything fetched or built lives under `inspiration/targets/uml/`
(gitignored): the store and minix's fixed tree (`linux/`), the worktrees
(`linux-buggy/`, `linux-adfs-fixed/`, `linux-adfs7-buggy/`,
`linux-adfs7-fixed/`), the builds (`build/<target>-<state>[-kasan]/`), the
scratch images and console logs (`work/`, `logs/`), and the unpacked `bc`
(`tools/`). No kernel source lives in `experiments/`.

## Running it

```sh
# main's library and engine first (someone else may be rebuilding them;
# point HEGEL_C_INC / HEGEL_C_LIB at a snapshot if so):
make lib libhegel PREBUILT=1

make -C experiments/uml fetch      # minix: one shallow fetch, ~2 GB + 1.7 GB; adfs: one worktree
make -C experiments/uml kernels    # four UML kernels (~2.5 min each, -j4)
make -C experiments/uml test       # per target: red on buggy, green on fixed
make -C experiments/uml replay     # the red blobs on both kernels
make -C experiments/uml T=adfs bench                       # boot-to-poweroff timing
make -C experiments/uml T=adfs bench BENCH_K=adfs-fixed-kasan
make -C experiments/uml T=minix demo-panic                 # a panic as a shrinkable failure
make -C experiments/uml T=adfs7 fetch kernels test replay  # adfs on the fix's own commits
```

Not part of `make test` at the repository root, and not a CI job.
