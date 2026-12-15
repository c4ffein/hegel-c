/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** PID 1 of the User-Mode Linux kernel under test.  Linked statically and
** packed into the kernel's built-in initramfs as /init.
**
** It mounts /dev/ubda (the image the harness generated) as the filesystem
** named by the `hgl_fs` kernel parameter, performs the operations named by
** `hgl_ops` (the kernel hands unknown name=value parameters to init as
** environment), writes one "HGL ..." line per step on the console, and
** powers off.  The same binary serves every target: the operations are
** plain VFS calls.
**
** Operations, one letter each, in the order given:
**   s  statfs on the mount point
**   l  list the root directory
**   t  lstat every root entry
**   r  read up to 4 KiB of every regular file in the root
**   P  exit: the kernel panics ("Attempted to kill init")   [demo]
**   H  loop forever                                         [demo]
**
** "HGL done" is the last line of an orderly run; the harness treats a
** run without it as a failure.  Nothing of hegel-c runs in here.
*/

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <unistd.h>

#define MNT "/mnt"

static void say (const char *fmt, ...) __attribute__ ((format (printf, 1, 2)));

static void say (const char *fmt, ...)
{
  char buf[512];
  va_list ap;
  va_start (ap, fmt);
  int n = vsnprintf (buf, sizeof buf, fmt, ap);
  va_end (ap);
  if (n > (int) sizeof buf - 1)
    n = sizeof buf - 1;
  if (write (1, buf, n) < 0) {
  }
}

static void op_statfs (void)
{
  struct statfs st;
  if (statfs (MNT, &st) != 0) {
    say ("HGL statfs errno=%d\n", errno);
    return;
  }
  say ("HGL statfs bsize=%ld blocks=%llu bfree=%llu bavail=%llu files=%llu ffree=%llu\n",
       (long) st.f_bsize, (unsigned long long) st.f_blocks,
       (unsigned long long) st.f_bfree, (unsigned long long) st.f_bavail,
       (unsigned long long) st.f_files, (unsigned long long) st.f_ffree);
}

/* 'l', 't' and 'r' walk the root directory; at most 64 entries. */
static void op_walk (char what)
{
  DIR *d = opendir (MNT);
  if (d == NULL) {
    say ("HGL %c opendir errno=%d\n", what, errno);
    return;
  }
  int n = 0, ok = 0;
  struct dirent *e;
  errno = 0;
  while (n < 64 && (e = readdir (d)) != NULL) {
    char path[512];
    n++;
    snprintf (path, sizeof path, MNT "/%s", e->d_name);
    if (what == 't') {
      struct stat sb;
      if (lstat (path, &sb) == 0)
        ok++;
    }
    else if (what == 'r') {
      struct stat sb;
      if (lstat (path, &sb) != 0 || !S_ISREG (sb.st_mode))
        continue;
      int fd = open (path, O_RDONLY | O_NONBLOCK);
      if (fd < 0)
        continue;
      char buf[4096];
      if (read (fd, buf, sizeof buf) >= 0)
        ok++;
      close (fd);
    }
    else
      ok++;
  }
  say ("HGL %c entries=%d ok=%d errno=%d\n", what, n, ok, errno);
  closedir (d);
}

int main (void)
{
  const char *ops = getenv ("hgl_ops");
  const char *rw = getenv ("hgl_rw");
  const char *fs = getenv ("hgl_fs");
  if (ops == NULL)
    ops = "s";
  if (fs == NULL)
    fs = "minix";

  mkdir (MNT, 0755);
  unsigned long flags = (rw != NULL && rw[0] == '1') ? 0 : MS_RDONLY;
  if (mount ("/dev/ubda", MNT, fs, flags, NULL) != 0)
    say ("HGL mount errno=%d\n", errno);
  else {
    say ("HGL mount ok\n");
    for (const char *p = ops; *p != '\0'; p++) {
      switch (*p) {
      case 's': op_statfs (); break;
      case 'l':
      case 't':
      case 'r': op_walk (*p); break;
      case 'P': say ("HGL exiting init\n"); _exit (3);
      case 'H': say ("HGL hanging\n"); for (;;) pause ();
      default:  say ("HGL unknown op %c\n", *p); break;
      }
    }
    if (umount (MNT) != 0)
      say ("HGL umount errno=%d\n", errno);
  }
  say ("HGL done\n");
  sync ();
  reboot (RB_POWER_OFF);
  say ("HGL reboot errno=%d\n", errno);
  for (;;)
    pause ();
}
