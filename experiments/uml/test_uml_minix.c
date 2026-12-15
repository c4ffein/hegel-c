/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** The minix target of the User-Mode Linux harness (uml_harness.h has the
** usage, the environment and the property; minix.mk the fix this target
** rediscovers).  This file is the image generator alone.
**
** It builds a small valid image (minix V1, V2 or V3, a root directory, up
** to three files), lists its fields (superblock, bitmaps, inodes,
** directory entries) and lets the harness overwrite up to UML_MAX_CORRUPT
** of them with drawn values.
**
** Operations (init.c): "s", statfs only, which isolates the target bug;
** HGL_UML_OPS=sltr also lists / stats / reads the root, which drives the
** real readdir into a multi-second loop on a corrupt directory i_size, on
** either kernel — see README.md.
*/

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "uml_harness.h"

#define BS 1024                 /* block size of every generated image */
#define MAX_BLOCKS 64
#define MAX_FILES 3
#define BIG_BLOCKS 40           /* the demos' threshold */

enum { V1_14, V1_30, V2_14, V2_30, V3_60, N_VERSIONS };

static const struct {
  const char *name;
  uint16_t magic;
  int inode_size, dirent_size, ino_width;
} versions[N_VERSIONS] = {
  [V1_14] = { "v1/14", 0x137f, 32, 16, 2 },
  [V1_30] = { "v1/30", 0x138f, 32, 32, 2 },
  [V2_14] = { "v2/14", 0x2468, 64, 16, 2 },
  [V2_30] = { "v2/30", 0x2478, 64, 32, 2 },
  [V3_60] = { "v3/60", 0x4d5a, 64, 64, 4 },
};

/* The geometry of one image; its bytes and fields are in the uml_image. */
typedef struct {
  int version, nfiles, ninodes, nblocks;
  int firstdata;                /* first data zone */
} geometry;

static void set_bits_from (uint8_t *map, int first)
{
  for (int b = first; b < BS * 8; b++)
    map[b / 8] |= (uint8_t) (1u << (b % 8));
}

/* Offsets inside an on-disk inode, by inode size (32: V1, 64: V2 / V3). */
static void put_inode (const geometry *g, uml_image *im, int ino, uint16_t mode, int nlinks,
                       uint32_t size, uint32_t zone0)
{
  int isz = versions[g->version].inode_size;
  uint8_t *p = im->ref + 4 * BS + (size_t) (ino - 1) * isz;
  uml_put_le (p, 2, mode);
  if (isz == 32) {
    uml_put_le (p + 4, 4, size);
    uml_put_le (p + 13, 1, nlinks);
    uml_put_le (p + 14, 2, zone0);
  }
  else {
    uml_put_le (p + 2, 2, nlinks);
    uml_put_le (p + 8, 4, size);
    uml_put_le (p + 24, 4, zone0);
  }
}

static void add_inode_fields (const geometry *g, uml_image *im, int ino, const char *names[5])
{
  int isz = versions[g->version].inode_size;
  size_t at = 4 * BS + (size_t) (ino - 1) * isz;
  uml_add_field (im, names[0], at, 2);
  if (isz == 32) {
    uml_add_field (im, names[1], at + 4, 4);
    uml_add_field (im, names[2], at + 13, 1);
    uml_add_field (im, names[3], at + 14, 2);
    uml_add_field (im, names[4], at + 14 + 7 * 2, 2);
  }
  else {
    uml_add_field (im, names[1], at + 8, 4);
    uml_add_field (im, names[2], at + 2, 2);
    uml_add_field (im, names[3], at + 24, 4);
    uml_add_field (im, names[4], at + 24 + 7 * 4, 4);
  }
}

/* Lay out the valid image for the geometry and list its fields. */
static void build_valid_image (const geometry *g, uml_image *im)
{
  const int v = g->version;
  const int dsz = versions[v].dirent_size, iw = versions[v].ino_width;
  uint8_t *ref = im->ref, *sb = ref + BS;

  if (v == V3_60) {
    uml_put_le (sb + 0, 4, g->ninodes);
    uml_put_le (sb + 6, 2, 1);                      /* s_imap_blocks */
    uml_put_le (sb + 8, 2, 1);                      /* s_zmap_blocks */
    uml_put_le (sb + 10, 2, g->firstdata);
    uml_put_le (sb + 12, 2, 0);                     /* s_log_zone_size */
    uml_put_le (sb + 16, 4, 0x7fffffff);            /* s_max_size */
    uml_put_le (sb + 20, 4, g->nblocks);            /* s_zones */
    uml_put_le (sb + 24, 2, versions[v].magic);
    uml_put_le (sb + 28, 2, BS);                    /* s_blocksize */
    uml_add_field (im, "s_ninodes", BS + 0, 4);
    uml_add_field (im, "s_imap_blocks", BS + 6, 2);
    uml_add_field (im, "s_zmap_blocks", BS + 8, 2);
    uml_add_field (im, "s_firstdatazone", BS + 10, 2);
    uml_add_field (im, "s_log_zone_size", BS + 12, 2);
    uml_add_field (im, "s_max_size", BS + 16, 4);
    uml_add_field (im, "s_zones", BS + 20, 4);
    uml_add_field (im, "s_blocksize", BS + 28, 2);
  }
  else {
    uml_put_le (sb + 0, 2, g->ninodes);
    uml_put_le (sb + 2, 2, g->nblocks);             /* s_nzones (V1) */
    uml_put_le (sb + 4, 2, 1);                      /* s_imap_blocks */
    uml_put_le (sb + 6, 2, 1);                      /* s_zmap_blocks */
    uml_put_le (sb + 8, 2, g->firstdata);
    uml_put_le (sb + 10, 2, 0);                     /* s_log_zone_size */
    uml_put_le (sb + 12, 4, v <= V1_30 ? (7 + 512 + 512 * 512) * 1024u : 0x7fffffffu);
    uml_put_le (sb + 16, 2, versions[v].magic);
    uml_put_le (sb + 18, 2, 1);                     /* s_state: MINIX_VALID_FS */
    uml_put_le (sb + 20, 4, g->nblocks);            /* s_zones (V2) */
    uml_add_field (im, "s_ninodes", BS + 0, 2);
    uml_add_field (im, "s_nzones", BS + 2, 2);
    uml_add_field (im, "s_imap_blocks", BS + 4, 2);
    uml_add_field (im, "s_zmap_blocks", BS + 6, 2);
    uml_add_field (im, "s_firstdatazone", BS + 8, 2);
    uml_add_field (im, "s_log_zone_size", BS + 10, 2);
    uml_add_field (im, "s_max_size", BS + 12, 4);
    uml_add_field (im, "s_state", BS + 18, 2);
    uml_add_field (im, "s_zones", BS + 20, 4);
  }

  /* Bitmaps: bit 0 is reserved, then the root and the files; the bits past
  ** the last inode / zone are set, as mkfs.minix leaves them. */
  uint8_t *imap = ref + 2 * BS, *zmap = ref + 3 * BS;
  for (int b = 0; b <= 1 + g->nfiles; b++) {
    imap[b / 8] |= (uint8_t) (1u << (b % 8));
    zmap[b / 8] |= (uint8_t) (1u << (b % 8));
  }
  set_bits_from (imap, g->ninodes + 1);
  set_bits_from (zmap, g->nblocks - g->firstdata + 1);
  uml_add_field (im, "imap[0]", 2 * BS, 1);
  uml_add_field (im, "zmap[0]", 3 * BS, 1);

  /* The root directory, and one block per file. */
  uint8_t *dir = ref + (size_t) g->firstdata * BS;
  put_inode (g, im, 1, S_IFDIR | 0755, 2, (uint32_t) ((2 + g->nfiles) * dsz), g->firstdata);
  uml_put_le (dir, iw, 1);
  dir[iw] = '.';
  uml_put_le (dir + dsz, iw, 1);
  memcpy (dir + dsz + iw, "..", 2);
  add_inode_fields (g, im, 1, (const char *[5]) { "root.i_mode", "root.i_size", "root.i_nlinks",
                                                  "root.i_zone[0]", "root.i_zone[7]" });
  uml_add_field (im, "root dirent[0].inode", (size_t) g->firstdata * BS, iw);
  uml_add_field (im, "root dirent[1].inode", (size_t) g->firstdata * BS + dsz, iw);
  for (int k = 0; k < g->nfiles; k++) {
    uint8_t *de = dir + (size_t) (2 + k) * dsz;
    put_inode (g, im, 2 + k, S_IFREG | 0644, 1, 100, g->firstdata + 1 + k);
    uml_put_le (de, iw, 2 + k);
    de[iw] = 'f';
    de[iw + 1] = (uint8_t) ('0' + k);
    memset (ref + (size_t) (g->firstdata + 1 + k) * BS, 'a' + k, 100);
  }
  if (g->nfiles > 0) {
    add_inode_fields (g, im, 2, (const char *[5]) { "f0.i_mode", "f0.i_size", "f0.i_nlinks",
                                                    "f0.i_zone[0]", "f0.i_zone[7]" });
    uml_add_field (im, "root dirent[2].inode", (size_t) g->firstdata * BS + 2 * dsz, iw);
  }
}

static void gen_image (hegel_testcase *tc, uml_image *im)
{
  geometry g;
  g.version = hegel_draw_int (tc, 0, N_VERSIONS - 1);
  g.nfiles = hegel_draw_int (tc, 0, MAX_FILES);
  g.ninodes = hegel_draw_int (tc, 1 + g.nfiles, 64);
  int per_block = BS / versions[g.version].inode_size;
  g.firstdata = 4 + (g.ninodes + per_block - 1) / per_block;
  g.nblocks = hegel_draw_int (tc, g.firstdata + 1 + g.nfiles, MAX_BLOCKS);
  uml_image_alloc (tc, im, (size_t) g.nblocks * BS);
  build_valid_image (&g, im);
  uml_draw_overwrites (tc, im);
  snprintf (im->desc, sizeof im->desc, "minix %s image: %d blocks, %d inodes, %d files",
            versions[g.version].name, g.nblocks, g.ninodes, g.nfiles);
  im->big = g.nblocks >= BIG_BLOCKS;
}

/* --valid-image: V1, 64 blocks, 32 inodes, 3 files. */
static void valid_image (uml_image *im)
{
  geometry g = { .version = V1_14, .nfiles = MAX_FILES, .ninodes = 32, .nblocks = MAX_BLOCKS,
                 .firstdata = 5 };
  uml_image_alloc (NULL, im, MAX_BLOCKS * BS);
  build_valid_image (&g, im);
}

int main (int argc, char **argv)
{
  static const uml_target minix = {
    .name = "minix",
    .fstype = "minix",
    .ops = "s",
    .mem = "32M",
    .kernel = "inspiration/targets/uml/build/minix-buggy/linux",
    .generate = gen_image,
    .valid_image = valid_image,
  };
  return uml_main (argc, argv, &minix);
}
