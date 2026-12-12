/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** Memory a selftest shares with the children that run its test cases,
** in both fork flavours.
**
** In fork mode a test body runs in a child, so what it counts or
** records has to live in memory the runner sees.  MAP_SHARED |
** MAP_ANONYMOUS does that for a plain fork only: under HEGEL_C_FORK=clean
** the child executes the test binary again, runs main() from the top and
** would map a region of its own.  selftest_shared () hands out zeroed
** chunks of one arena that survives the exec: an unlinked temporary file,
** whose descriptor number goes in the environment.  The re-executed
** child inherits both, maps the same file, and — main() being replayed
** call for call — its N-th selftest_shared () returns the chunk the
** runner's N-th call returned.
**
** Two rules follow from main() being replayed in every fork-clean child:
**   - main() never writes to a chunk (a reset there would run again in
**     each child, over what earlier cases recorded).  Take a fresh chunk
**     per run instead of clearing one; it starts as zeros.
**   - main() must not branch on a chunk the runner may still change:
**     read a chunk only after its run, and never write it again.
**
** A test that executes itself as a new invocation (not a test case)
** calls unsetenv (SELFTEST_SHARED_ENV) in that child first, so that the
** invocation makes an arena of its own.
*/
#ifndef SELFTEST_SHARED_H
#define SELFTEST_SHARED_H

#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/mman.h>

#define SELFTEST_SHARED_ENV   "HEGEL_SELFTEST_SHARED_FD"
#define SELFTEST_SHARED_SIZE  ((size_t) 1 << 20)

/* `size` zeroed bytes, max-aligned, shared with this process's test-case
** children.  Never freed.  Exits with status 2 when the arena cannot be
** made or is used up. */
static
void *
selftest_shared (
size_t              size)
{
  static unsigned char *  base;
  static size_t           used;
  void *              p;

  if (base == NULL) {
    const char *        env = getenv (SELFTEST_SHARED_ENV);
    int                 fd;

    if (env != NULL) {                  /* a re-executed child: the runner's arena */
      fd = atoi (env);
    } else {
      char                path[] = "/tmp/hegel_selftest_shared_XXXXXX";
      char                num[16];

      fd = mkstemp (path);
      if (fd >= 0) {
        unlink (path);
        snprintf (num, sizeof (num), "%d", fd);
        if (ftruncate (fd, (off_t) SELFTEST_SHARED_SIZE) != 0 ||
            setenv (SELFTEST_SHARED_ENV, num, 1) != 0)
          fd = -1;
      }
    }
    base = fd < 0 ? MAP_FAILED
                  : mmap (NULL, SELFTEST_SHARED_SIZE, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (base == MAP_FAILED) {
      perror ("selftest_shared");
      exit (2);
    }
  }
  size = (size + 15) & ~(size_t) 15;
  if (size > SELFTEST_SHARED_SIZE - used) {
    fprintf (stderr, "selftest_shared: the arena (%zu bytes) is used up\n", SELFTEST_SHARED_SIZE);
    exit (2);
  }
  p = base + used;
  used += size;
  return (p);
}

#endif /* SELFTEST_SHARED_H */
