/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** What every "boot a User-Mode Linux kernel on a generated image" test
** shares: the image with its table of named fields and the drawn
** overwrites, the boot with a deadline, the console, the verdict, the
** statistics and main().  A target (test_uml_<target>.c) brings a
** `uml_target`: the filesystem's name for mount(2), the operations init
** may perform, and a generator that builds a valid image and lists its
** fields.
**
**   test_uml_<target> [--nofork] [--demo panic|hang|hang-hegel]
**   test_uml_<target> --valid-image FILE      (no test: write a valid image)
**
** Environment:
**   HGL_UML_KERNEL  the UML binary (default: the target's buggy build under
**                   inspiration/targets/uml/build/)
**   HGL_UML_DIR     scratch directory for the image, the console log and
**                   UML's memory file (default inspiration/targets/uml/work)
**   HGL_UML_MS      deadline of one boot in ms (default 5000)
**   HGL_UML_MEM     the kernel's memory (default: the target's; a KASAN
**                   kernel needs 64M)
**   HGL_UML_OPS     the letters init may draw its operations from (default:
**                   the target's; see init.c for the letters)
**   HGL_UML_ALL     1: also fail on the reports the target lists as other,
**                   known bugs (uml_target.other_bugs)
**   HEGEL_TEST_CASES, HEGEL_SEED, HEGEL_C_REPRODUCE as in any hegel-c test.
**
** The property, for every target: for every generated image and every
** operation list, the kernel mounts or refuses the image, performs the
** operations and powers off, with no sanitizer report, no WARN / BUG /
** panic on the console, a zero exit status and before the deadline.
*/

#ifndef UML_HARNESS_H
#define UML_HARNESS_H

#include <stddef.h>
#include <stdint.h>

#include "hegel_c.h"

#define UML_MAX_FIELDS 96
#define UML_MAX_CORRUPT 3

typedef struct {
  const char *name;
  size_t off;
  int width;                    /* bytes, little endian: 1, 2, 3 or 4 */
} uml_field;

typedef struct {
  size_t size;                  /* bytes */
  uint8_t *ref;                 /* the valid image */
  uint8_t *img;                 /* the image the kernel gets */
  uml_field fields[UML_MAX_FIELDS];
  int nfields;
  int ncorrupt;
  struct { int field; uint64_t value; } corrupt[UML_MAX_CORRUPT];
  char desc[200];               /* one line for the report: the image's shape */
  int big;                      /* the demos' threshold: init fails on a "big" image */
} uml_image;

/* A report is this bug when its first line contains both strings. */
typedef struct {
  const char *what;             /* "UBSAN: shift-out-of-bounds" */
  const char *where;            /* "fs/adfs/adfs.h" */
} uml_other_bug;

typedef struct {
  const char *name;             /* "minix": the test's name */
  const char *fstype;           /* what init passes to mount(2) */
  const char *ops;              /* default letters init draws its operations from */
  const char *mem;              /* default memory of the kernel */
  const char *kernel;           /* default kernel, relative to the repository root */
  /* Draw one image: geometry, then uml_image_alloc, the valid image in
  ** im->ref with its fields (uml_add_field), then uml_draw_overwrites.
  ** Fills im->desc and im->big. */
  void (*generate) (hegel_testcase *tc, uml_image *im);
  /* A fixed valid image in im->ref, for --valid-image (tc is NULL there:
  ** uml_image_alloc then takes the memory from calloc). */
  void (*valid_image) (uml_image *im);
  /* Reports of bugs other than the one the target is after, which the
  ** kernel with the fix still has; the list ends with a NULL `what` (NULL
  ** list: none).  A boot that ends in one is counted (`other-bug` in
  ** HGL-STATS, an event in the statistics) and passes, so that red and
  ** green speak about the target alone.  HGL_UML_ALL=1 turns the list off:
  ** every report fails. */
  const uml_other_bug *other_bugs;
} uml_target;

void uml_put_le (uint8_t *p, int width, uint64_t v);
uint64_t uml_get_le (const uint8_t *p, int width);

/* Zeroed im->ref and im->img of `size` bytes, owned by the test case. */
void uml_image_alloc (hegel_testcase *tc, uml_image *im, size_t size);
void uml_add_field (uml_image *im, const char *name, size_t off, int width);

/* Copy the valid image and overwrite up to UML_MAX_CORRUPT drawn fields
** with drawn values.  Every field is treated alike; a failure shrinks to
** the fewest overwritten fields, each with its smallest failing value. */
void uml_draw_overwrites (hegel_testcase *tc, uml_image *im);

int uml_main (int argc, char **argv, const uml_target *target);

#endif
