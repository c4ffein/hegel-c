/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** The adfs target of the User-Mode Linux harness (uml_harness.h has the
** usage, the environment and the property; adfs.mk the fix this target
** rediscovers).  This file is the image generator alone.
**
** It builds a small valid Acorn ADFS image in the "E" layout of a hard
** disc (a boot block with the disc record at 0xc00, a new map of one zone,
** a root directory in the new 2048-byte format, up to three files), lists
** its fields (both copies of the disc record, the map's header and
** fragments, the directory's header, entries and tail) and lets the harness
** overwrite up to UML_MAX_CORRUPT of them with drawn values.
**
** ADFS guards its metadata with three checksums (boot block, map zone,
** directory).  An overwritten field under a stale checksum is refused
** before the kernel looks at it, so after the overwrites the generator
** recomputes all three, except in one drawn case of four.
**
** The on-disc format is written from its description (RISC OS PRM, "FileCore";
** the kernel's fs/adfs reads the same layout); no kernel code is in here.
**
** Operations (init.c): "sltr": statfs, list, lstat and read the root.
*/

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "uml_harness.h"

#define BOOT_AT 0xc00           /* the boot block, 512 bytes */
#define BOOT_DR 0x1c0           /* the disc record inside it */
#define BOOT_SUM 0x1ff          /* its checksum byte */
#define DR_SIZE 60
#define MAP_DR 4                /* the disc record's copy in map zone 0 */
#define MAP_BITS_AT (8 * (MAP_DR + DR_SIZE))    /* first allocation bit of zone 0 */
#define ZONE_SPARE 32           /* bits of a zone that are not allocation bits */
#define ROOT_AT 0x1000          /* the root directory */
#define DIR_SIZE 2048
#define DIR_TAIL 2007
#define DIR_ENTRY 26
#define FILES_AT (ROOT_AT + DIR_SIZE)
#define ROOT_FRAG 2             /* the fragment id of the map and the root */
#define MAX_FILES 3
#define BIG_UNITS 40            /* the demos' threshold */

/* The geometry of one image; its bytes and fields are in the uml_image. */
typedef struct {
  int secshift;                 /* log2 of the sector size: 9 or 10 */
  int unitshift;                /* log2 of the bytes one map bit stands for */
  int idlen;                    /* bits of a fragment id in the map */
  int nfiles;
  int used_units;               /* length of the fragment holding everything */
  int free_units;               /* length of the free fragment, 0: none */
} geometry;

static const struct {
  const char *boot_name, *map_name;
  int off, width;
} dr_fields[] = {
#define DR(name, off, width) { "boot." name, "map." name, off, width }
  DR ("log2secsize", 0, 1), DR ("secspertrack", 1, 1), DR ("heads", 2, 1), DR ("density", 3, 1),
  DR ("idlen", 4, 1), DR ("log2bpmb", 5, 1), DR ("skew", 6, 1), DR ("bootoption", 7, 1),
  DR ("lowsector", 8, 1), DR ("nzones", 9, 1), DR ("zone_spare", 10, 2), DR ("root", 12, 4),
  DR ("disc_size", 16, 4), DR ("disc_id", 20, 2), DR ("disc_name[0]", 22, 1),
  DR ("disc_type", 32, 4), DR ("disc_size_high", 36, 4), DR ("log2sharesize", 40, 1),
  DR ("big_flag", 41, 1), DR ("nzones_high", 42, 1), DR ("reserved43", 43, 1),
  DR ("format_version", 44, 4), DR ("root_size", 48, 4), DR ("unused52", 52, 4),
#undef DR
};

#define N_DR_FIELDS ((int) (sizeof dr_fields / sizeof *dr_fields))

static uint32_t root_indaddr (const geometry *g)
{
  /* A shared object of fragment 2: the low byte is 1 + its sector offset. */
  return ROOT_FRAG << 8 | ((ROOT_AT >> g->secshift) + 1);
}

/* ---- the three checksums ---- */

/* Boot block: the bytes below the checksum, added from the top down with
** the carry of each addition fed back in. */
static uint8_t boot_sum (const uint8_t *b)
{
  unsigned sum = 0;
  for (int i = BOOT_SUM - 1; i >= 0; i--)
    sum = (sum & 0xff) + (sum >> 8) + b[i];
  return (uint8_t) sum;
}

/* Map zone: four byte-wide sums, one per byte column, over the words from
** the last down to the first; the carry of each column goes into the next,
** the carry of the fourth into the first of the next word.  Byte 0, where
** the result is stored, is left out. */
static uint8_t zone_sum (const uint8_t *z, size_t secsize)
{
  unsigned col[4] = { 0, 0, 0, 0 };
  for (size_t at = secsize - 4;; at -= 4) {
    for (int c = 0; c < 4; c++) {
      unsigned carry = col[(c + 3) % 4] >> 8;
      col[(c + 3) % 4] &= 0xff;
      col[c] += (at == 0 && c == 0 ? 0 : z[at + (size_t) c]) + carry;
    }
    if (at == 0)
      break;
  }
  return (uint8_t) (col[0] ^ col[1] ^ col[2] ^ col[3]);
}

static uint32_t rot_mix (uint32_t acc, uint32_t v)
{
  return v ^ (acc >> 13 | acc << 19);
}

/* Directory: the header and the entries up to the first empty one, as
** words then as the bytes left over, then nine words of the tail. */
static uint8_t dir_sum (const uint8_t *d)
{
  size_t end = 5, i = 0;
  uint32_t acc = 0;
  while (end < DIR_TAIL && d[end] != 0)
    end += DIR_ENTRY;
  for (; i + 4 <= end; i += 4)
    acc = rot_mix (acc, (uint32_t) uml_get_le (d + i, 4));
  for (; i < end; i++)
    acc = rot_mix (acc, d[i]);
  for (i = DIR_TAIL + 1; i < DIR_TAIL + 37; i += 4)
    acc = rot_mix (acc, (uint32_t) uml_get_le (d + i, 4));
  return (uint8_t) (acc ^ acc >> 8 ^ acc >> 16 ^ acc >> 24);
}

static void refresh_sums (const geometry *g, uint8_t *img)
{
  img[BOOT_AT + BOOT_SUM] = boot_sum (img + BOOT_AT);
  img[0] = zone_sum (img, (size_t) 1 << g->secshift);
  img[ROOT_AT + DIR_SIZE - 1] = dir_sum (img + ROOT_AT);
}

/* ---- the valid image ---- */

/* Bits of the map are numbered from the least significant bit of byte 0. */
static void put_bits (uint8_t *z, int bit, int nbits, uint32_t v)
{
  for (int i = 0; i < nbits; i++)
    if (v >> i & 1)
      z[(bit + i) / 8] |= (uint8_t) (1u << ((bit + i) % 8));
}

static size_t image_size (const geometry *g)
{
  return (size_t) (g->used_units + g->free_units) << g->unitshift;
}

/* Lay out the valid image for the geometry and list its fields. */
static void build_valid_image (const geometry *g, uml_image *im)
{
  uint8_t *ref = im->ref;
  const size_t secsize = (size_t) 1 << g->secshift;
  const uint32_t root = root_indaddr (g);

  /* The disc record, in the boot block and in the map. */
  uint8_t dr[DR_SIZE] = { 0 };
  dr[0] = (uint8_t) g->secshift;
  dr[1] = 63;                                   /* secspertrack */
  dr[2] = 16;                                   /* heads */
  dr[4] = (uint8_t) g->idlen;
  dr[5] = (uint8_t) g->unitshift;               /* log2bpmb */
  dr[8] = 1;                                    /* lowsector */
  dr[9] = 1;                                    /* nzones */
  uml_put_le (dr + 10, 2, ZONE_SPARE);
  uml_put_le (dr + 12, 4, root);
  uml_put_le (dr + 16, 4, image_size (g));      /* disc_size */
  uml_put_le (dr + 20, 2, 0x4c47);              /* disc_id */
  memcpy (dr + 22, "hegel     ", 10);           /* disc_name */
  memcpy (ref + BOOT_AT + BOOT_DR, dr, DR_SIZE);
  memcpy (ref + MAP_DR, dr, DR_SIZE);
  for (int i = 0; i < N_DR_FIELDS; i++)
    uml_add_field (im, dr_fields[i].boot_name, (size_t) (BOOT_AT + BOOT_DR + dr_fields[i].off),
                   dr_fields[i].width);
  for (int i = 0; i < N_DR_FIELDS; i++)
    uml_add_field (im, dr_fields[i].map_name, (size_t) (MAP_DR + dr_fields[i].off),
                   dr_fields[i].width);
  uml_add_field (im, "boot.checksum", BOOT_AT + BOOT_SUM, 1);

  /* The map: one zone at sector 0.  A fragment is its id (idlen bits),
  ** zeros, and a 1 in its last bit; one map bit per unit of the disc.  The
  ** first fragment (id 2) holds the map, the boot block, the root and the
  ** files; the free one, if any, is the whole free list. */
  const int used_at = MAP_BITS_AT, free_at = MAP_BITS_AT + g->used_units;
  put_bits (ref, used_at, g->idlen, ROOT_FRAG);
  put_bits (ref, free_at - 1, 1, 1);
  if (g->free_units > 0)
    put_bits (ref, free_at + g->free_units - 1, 1, 1);
  uml_put_le (ref + 1, 2, 0x8000u | (g->free_units > 0 ? (unsigned) (free_at - 8) : 0));
  ref[3] = 0xff;                                /* cross check, of one zone */
  uml_add_field (im, "map.zone_check", 0, 1);
  uml_add_field (im, "map.free_link", 1, 2);
  uml_add_field (im, "map.cross_check", 3, 1);
  uml_add_field (im, "map.fragment[0].id", (size_t) used_at / 8, 2);
  uml_add_field (im, "map.fragment[0].last_byte", (size_t) (free_at - 1) / 8, 1);
  if (g->free_units > 0) {
    uml_add_field (im, "map.free_fragment.next", (size_t) free_at / 8, 2);
    uml_add_field (im, "map.free_fragment.last_byte",
                   (size_t) (free_at + g->free_units - 1) / 8, 1);
  }

  /* The root directory: header, one 26-byte entry per file, tail. */
  uint8_t *dir = ref + ROOT_AT, *tail = dir + DIR_TAIL;
  memcpy (dir + 1, "Nick", 4);
  for (int k = 0; k < g->nfiles; k++) {
    uint8_t *de = dir + 5 + k * DIR_ENTRY;
    size_t data_at = FILES_AT + (size_t) k * secsize;
    memset (de, '\r', 10);
    de[0] = 'f';
    de[1] = (uint8_t) ('0' + k);
    uml_put_le (de + 10, 4, 0xfffffd00);        /* load address: stamped, type Data */
    uml_put_le (de + 18, 4, 100);               /* length */
    uml_put_le (de + 22, 3, ROOT_FRAG << 8 | ((data_at >> g->secshift) + 1));
    de[25] = 0x03;                              /* owner read + write */
    memset (ref + data_at, 'a' + k, 100);
  }
  uml_put_le (tail + 3, 3, root);               /* parent: the root itself */
  memset (tail + 6, '\r', 19 + 10);
  tail[6] = '$';                                /* title */
  tail[25] = '$';                               /* name */
  memcpy (tail + 36, "Nick", 4);
  uml_add_field (im, "root.start_seq", ROOT_AT, 1);
  uml_add_field (im, "root.start_name", ROOT_AT + 1, 4);
  uml_add_field (im, "root.entry[0].name[0]", ROOT_AT + 5, 1);
  if (g->nfiles > 0) {
    uml_add_field (im, "root.entry[0].load", ROOT_AT + 5 + 10, 4);
    uml_add_field (im, "root.entry[0].exec", ROOT_AT + 5 + 14, 4);
    uml_add_field (im, "root.entry[0].length", ROOT_AT + 5 + 18, 4);
    uml_add_field (im, "root.entry[0].indaddr", ROOT_AT + 5 + 22, 3);
    uml_add_field (im, "root.entry[0].attributes", ROOT_AT + 5 + 25, 1);
    uml_add_field (im, "root.entry[1].name[0]", ROOT_AT + 5 + DIR_ENTRY, 1);
  }
  uml_add_field (im, "root.tail.last_mark", ROOT_AT + DIR_TAIL, 1);
  uml_add_field (im, "root.tail.reserved", ROOT_AT + DIR_TAIL + 1, 2);
  uml_add_field (im, "root.tail.parent", ROOT_AT + DIR_TAIL + 3, 3);
  uml_add_field (im, "root.tail.end_seq", ROOT_AT + DIR_TAIL + 35, 1);
  uml_add_field (im, "root.tail.end_name", ROOT_AT + DIR_TAIL + 36, 4);
  uml_add_field (im, "root.tail.check_byte", ROOT_AT + DIR_SIZE - 1, 1);

  refresh_sums (g, ref);
}

static void gen_image (hegel_testcase *tc, uml_image *im)
{
  geometry g;
  g.secshift = hegel_draw_int (tc, 9, 10);
  g.unitshift = g.secshift + hegel_draw_int (tc, 0, 2);
  g.idlen = hegel_draw_int (tc, g.secshift + 3, 15);
  g.nfiles = hegel_draw_int (tc, 0, MAX_FILES);
  /* The first fragment reaches past the last file (at most 15 units from
  ** the start) and, as any fragment, is longer than an id. */
  g.used_units = hegel_draw_int (tc, 16, 24);
  int free_extra = hegel_draw_int (tc, 0, 16);
  g.free_units = free_extra > 0 ? g.idlen + free_extra : 0;
  uml_image_alloc (tc, im, image_size (&g));
  build_valid_image (&g, im);
  uml_draw_overwrites (tc, im);
  /* One image in four keeps its now stale checksums: enough to exercise
  ** the refusals, while most overwrites reach the code behind them. */
  int stale = hegel_draw_int (tc, 0, 3) == 3;
  if (!stale)
    refresh_sums (&g, im->img);
  snprintf (im->desc, sizeof im->desc, "adfs image: %d-byte sectors, %d bytes per map bit, "
            "idlen %d, %d + %d map bits (%zu KiB), %d files; checksums %s",
            1 << g.secshift, 1 << g.unitshift, g.idlen, g.used_units, g.free_units,
            im->size / 1024, g.nfiles, stale ? "left stale" : "recomputed");
  im->big = g.used_units + g.free_units >= BIG_UNITS;
}

/* --valid-image: 1024-byte sectors, one per map bit, 3 files, 24 + 24 bits. */
static void valid_image (uml_image *im)
{
  geometry g = { .secshift = 10, .unitshift = 10, .idlen = 13, .nfiles = MAX_FILES,
                 .used_units = 24, .free_units = 24 };
  uml_image_alloc (NULL, im, image_size (&g));
  build_valid_image (&g, im);
}

/* What the kernel with the target's fix still says about these images
** (README.md, "Three more reports on the fixed kernel"): all are in the
** kernel with and without the fix, and none is what dd9d3e16c2d5 fixes. */
static const uml_other_bug other_bugs[] = {
  /* adfs_statfs() divides by the disc size in blocks; disc_size = 0. */
  { "UBSAN: division-overflow", "fs/adfs/super.c" },
  /* signed_asl() shifts by log2bpmb - log2secsize; log2bpmb is not checked. */
  { "UBSAN: shift-out-of-bounds", "fs/adfs/adfs.h" },
  /* KASAN kernels only: the last zone's end bit is disc_size >> log2bpmb,
  ** unchecked against the map block, and a lookup scans the map up to it. */
  { "BUG: KASAN:", "_find_next_bit" },
  { NULL, NULL },
};

int main (int argc, char **argv)
{
  static const uml_target adfs = {
    .name = "adfs",
    .fstype = "adfs",
    .ops = "sltr",
    .mem = "32M",
    .kernel = "inspiration/targets/uml/build/adfs-buggy/linux",
    .generate = gen_image,
    .valid_image = valid_image,
    .other_bugs = other_bugs,
  };
  return uml_main (argc, argv, &adfs);
}
