/* SPDX-License-Identifier: MIT
** Copyright (c) 2026 c4ffein
** Part of hegel-c — see hegel/LICENSE for terms. */
/*
** The part of a User-Mode Linux test that does not depend on the
** filesystem: see uml_harness.h.  Nothing of hegel-c runs inside the
** kernel; this file runs it as a process and reads what it printed.
*/

#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "uml_harness.h"

#define SLOW_BOOT 0.5           /* seconds; an ordinary boot takes 0.04 */
#define UMID "hgl"              /* the kernel's instance name, one per scratch directory */

/* ---- configuration (uml_main fills it in before the run) ---- */

static const uml_target *target;
static const char *cfg_kernel;
static const char *cfg_dir = "inspiration/targets/uml/work";
static const char *cfg_mem;
static const char *cfg_ops;     /* the operations init may be told to perform */
static int cfg_uml_ms = 5000;
static int cfg_all;             /* fail on the target's other_bugs too */
static enum { DEMO_NONE, DEMO_PANIC, DEMO_HANG, DEMO_HANG_HEGEL } cfg_demo = DEMO_NONE;

/* Counters shared between the runner and its fork-mode children. */
typedef struct {
  long   execs;                 /* UML boots */
  long   fails;                 /* boots judged a failure */
  long   first_fail_exec;       /* execs when the first failure was seen */
  double first_fail_time;       /* seconds since the run started */
  double uml_seconds;           /* wall time spent inside UML boots */
  double slowest;               /* the longest boot, seconds */
  long   slow;                  /* boots longer than SLOW_BOOT seconds */
  long   mount_ok, mount_rejected, no_verdict;
  long   other_bug;             /* boots ending in a report of target->other_bugs */
  long   deadline_retries;      /* boots repeated because the first ran into the deadline */
} run_stats;

static run_stats *stats;
static double t_start;

static double now (void)
{
  struct timespec ts;
  clock_gettime (CLOCK_MONOTONIC, &ts);
  return ts.tv_sec + ts.tv_nsec / 1e9;
}

/* ---- the image: a valid one, its fields, the drawn overwrites ---- */

void uml_put_le (uint8_t *p, int width, uint64_t v)
{
  for (int i = 0; i < width; i++)
    p[i] = (uint8_t) (v >> (8 * i));
}

uint64_t uml_get_le (const uint8_t *p, int width)
{
  uint64_t v = 0;
  for (int i = 0; i < width; i++)
    v |= (uint64_t) p[i] << (8 * i);
  return v;
}

void uml_image_alloc (hegel_testcase *tc, uml_image *im, size_t size)
{
  im->size = size;
  im->ref = tc != NULL ? hegel_alloc (tc, size) : calloc (1, size);
  im->img = tc != NULL ? hegel_alloc (tc, size) : calloc (1, size);
  if (im->ref == NULL || im->img == NULL) {
    fprintf (stderr, "out of memory\n");
    exit (2);
  }
}

void uml_add_field (uml_image *im, const char *name, size_t off, int width)
{
  if (im->nfields == UML_MAX_FIELDS)
    hegel_health_fail ("uml_add_field: more than UML_MAX_FIELDS fields");
  im->fields[im->nfields++] = (uml_field) { name, off, width };
}

/* The value for an overwritten field of `width` bytes: first how many bits
** it may have (0 .. 8 * width), then a value of at most that many bits.
** Small values are then common whatever the width (0 is one draw in five
** for a byte, one in seventeen for 32 bits) and the whole range stays
** reachable.  A plain hegel_draw_u64 over the field's range gives 0 in one
** draw of seventy (measured): it finds "any large value" bugs at once and
** "0 is not allowed" bugs after thousands of boots. */
static uint64_t draw_field_value (hegel_testcase *tc, int width)
{
  int bits = hegel_draw_int (tc, 0, 8 * width);
  return hegel_draw_u64 (tc, 0, (UINT64_C (1) << bits) - 1);
}

void uml_draw_overwrites (hegel_testcase *tc, uml_image *im)
{
  memcpy (im->img, im->ref, im->size);
  im->ncorrupt = hegel_draw_int (tc, 0, UML_MAX_CORRUPT);
  for (int i = 0; i < im->ncorrupt; i++) {
    int f = hegel_draw_int (tc, 0, im->nfields - 1);
    int width = im->fields[f].width;
    uint64_t value = draw_field_value (tc, width);
    im->corrupt[i].field = f;
    im->corrupt[i].value = value;
    uml_put_le (im->img + im->fields[f].off, width, value);
  }
}

/* The report's description of the input: the image's shape, what init
** will do, each overwritten field by name, and the bytes that differ from
** the valid image (more than the fields when the generator recomputed a
** checksum). */
static void note_image (hegel_testcase *tc, const uml_image *im, const char *ops, int rw)
{
  char line[400];
  snprintf (line, sizeof line, "%s; ops \"%s\", %s", im->desc, ops,
            rw ? "read-write" : "read-only");
  hegel_note (tc, line);
  for (int i = 0; i < im->ncorrupt; i++) {
    const uml_field *f = &im->fields[im->corrupt[i].field];
    snprintf (line, sizeof line, "overwrite %s (offset 0x%zx, %d bytes): %llu -> %llu", f->name,
              f->off, f->width, (unsigned long long) uml_get_le (im->ref + f->off, f->width),
              (unsigned long long) im->corrupt[i].value);
    hegel_note (tc, line);
  }
  int ndiff = 0;
  char diff[200] = "";
  size_t used = 0;
  for (size_t i = 0; i < im->size; i++)
    if (im->ref[i] != im->img[i]) {
      ndiff++;
      if (used + 24 < sizeof diff)
        used += (size_t) snprintf (diff + used, sizeof diff - used, " 0x%zx: %02x->%02x", i,
                                   im->ref[i], im->img[i]);
    }
  snprintf (line, sizeof line, "bytes differing from the valid image: %d%s%s", ndiff,
            ndiff ? ":" : "", diff);
  hegel_note (tc, line);
}

/* --valid-image: the target's valid image alone, for booting the kernel by
** hand and for `make bench`. */
static int write_valid_image (const char *path)
{
  uml_image im = { 0 };
  target->valid_image (&im);
  FILE *f = fopen (path, "wb");
  if (f == NULL || fwrite (im.ref, 1, im.size, f) != im.size || fclose (f) != 0) {
    fprintf (stderr, "cannot write %s\n", path);
    return 2;
  }
  return 0;
}

/* ---- running the kernel ---- */

/* How one boot ended, in the order the verdict looks at it. */
typedef enum {
  UML_CLEAN,                    /* powered off after "HGL done", exit status 0 */
  UML_DEADLINE,                 /* still running at the deadline: killed */
  UML_REPORT,                   /* a sanitizer report, WARN, BUG or panic on the console */
  UML_EXIT_STATUS,              /* died of a signal or exited non-zero, no report */
  UML_NOT_DONE,                 /* exited 0 but init never said "HGL done" */
} uml_end;

typedef struct {
  uml_end end;
  int timed_out;
  int wstatus;
  char *log;                    /* console output, NUL-terminated */
  int mounted;                  /* 1 ok, 0 rejected, -1 no "HGL mount" line */
  int done;                     /* "HGL done" seen */
  char report[200];             /* first kernel report line, "" if none */
  const char *report_at;        /* where it starts in log */
} uml_result;

static void write_file (const char *path, const uint8_t *data, size_t size)
{
  int fd = open (path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0 || write (fd, data, size) != (ssize_t) size || close (fd) != 0)
    hegel_health_fail ("cannot write the image file");
}

static char *read_log (hegel_testcase *tc, const char *path)
{
  enum { CAP = 256 * 1024 };
  char *buf = hegel_alloc (tc, CAP + 1);
  int fd = open (path, O_RDONLY);
  if (fd < 0)
    return buf;
  size_t n = 0;
  ssize_t r;
  while (n < CAP && (r = read (fd, buf + n, CAP - n)) > 0)
    n += (size_t) r;
  close (fd);
  for (size_t i = 0; i < n; i++)        /* the console may emit NULs */
    if (buf[i] == '\0')
      buf[i] = '?';
  return buf;
}

/* Boot the kernel on `img_path`; kill its whole process group at the
** deadline (deadline_ms < 0: wait forever) and after it exits. */
static void boot_uml (const char *img_path, const char *log_path, const char *ops, int rw,
                      int deadline_ms, uml_result *res)
{
  char a_ubd[600], a_fs[64], a_ops[64], a_rw[16], a_dir[600], a_mem[32];
  snprintf (a_mem, sizeof a_mem, "mem=%s", cfg_mem);
  snprintf (a_ubd, sizeof a_ubd, "ubd0=%s", img_path);
  snprintf (a_fs, sizeof a_fs, "hgl_fs=%s", target->fstype);
  snprintf (a_ops, sizeof a_ops, "hgl_ops=%s", ops);
  snprintf (a_rw, sizeof a_rw, "hgl_rw=%d", rw);
  snprintf (a_dir, sizeof a_dir, "uml_dir=%s/", cfg_dir);

  pid_t pid = fork ();
  if (pid < 0)
    hegel_health_fail ("fork failed");
  if (pid == 0) {
    struct rlimit nocore = { 0, 0 };
    setpgid (0, 0);
    prctl (PR_SET_PDEATHSIG, SIGKILL);
    setrlimit (RLIMIT_CORE, &nocore);
    int in = open ("/dev/null", O_RDONLY);
    int out = open (log_path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    if (in < 0 || out < 0)
      _exit (126);
    dup2 (in, 0);
    dup2 (out, 1);
    dup2 (out, 2);
    close_range (3, ~0u, 0);    /* the fork-mode pipes are not the kernel's business */
    setenv ("TMPDIR", cfg_dir, 1);
    /* lpj= skips the delay-loop calibration, about two thirds of a boot;
    ** nothing here depends on udelay being accurate. */
    execl (cfg_kernel, "linux", a_mem, "lpj=10000000", a_ubd, a_fs, a_ops, a_rw,
           "panic_on_warn=1", a_dir, "umid=" UMID, (char *) NULL);
    _exit (127);
  }
  setpgid (pid, pid);
  int pfd = (int) syscall (SYS_pidfd_open, pid, 0);
  if (pfd < 0)
    hegel_health_fail ("pidfd_open failed");
  struct pollfd p = { .fd = pfd, .events = POLLIN };
  int r;
  do
    r = poll (&p, 1, deadline_ms);
  while (r < 0 && errno == EINTR);
  res->timed_out = (r == 0);
  if (res->timed_out)
    kill (-pid, SIGKILL);
  while (waitpid (pid, &res->wstatus, 0) < 0 && errno == EINTR) {
  }
  kill (-pid, SIGKILL);
  close (pfd);
  /* A kernel that panicked or was killed leaves <uml_dir>/<umid>/pid. */
  snprintf (a_dir, sizeof a_dir, "%s/" UMID "/pid", cfg_dir);
  unlink (a_dir);
  snprintf (a_dir, sizeof a_dir, "%s/" UMID, cfg_dir);
  rmdir (a_dir);
}

/* What the console says.  A report line names a kernel source location or
** a fixed message, never a drawn value, so it can serve as the failure's
** origin: two different reports shrink as two different bugs.  A fault in
** kernel mode prints its registers before it panics; the "RIP:" line (the
** faulting function) is the origin then, not the panic line, which carries
** the faulting address. */
static void read_console (uml_result *res)
{
  static const char *const reports[] = { "UBSAN:", "KASAN:", "BUG:", "WARNING:", "Kernel panic",
                                         "Oops", "Call Trace", "Segfault", "\nRIP: " };
  const char *log = res->log;
  res->mounted = strstr (log, "HGL mount ok") ? 1 : strstr (log, "HGL mount errno=") ? 0 : -1;
  res->done = strstr (log, "HGL done") != NULL;
  res->report[0] = '\0';
  const char *first = NULL;
  for (size_t i = 0; i < sizeof reports / sizeof *reports; i++) {
    const char *hit = strstr (log, reports[i]);
    if (hit != NULL && (first == NULL || hit < first))
      first = hit;
  }
  if (first != NULL) {
    if (*first == '\n')
      first++;
    while (first > log && first[-1] != '\n')
      first--;
    size_t n = strcspn (first, "\r\n");
    if (n > sizeof res->report - 1)
      n = sizeof res->report - 1;
    memcpy (res->report, first, n);
    res->report[n] = '\0';
    res->report_at = first;
  }
}

static void classify (uml_result *res)
{
  if (res->timed_out)
    res->end = UML_DEADLINE;
  else if (res->report[0] != '\0')
    res->end = UML_REPORT;
  else if (!WIFEXITED (res->wstatus) || WEXITSTATUS (res->wstatus) != 0)
    res->end = UML_EXIT_STATUS;
  else if (!res->done || res->mounted < 0)
    res->end = UML_NOT_DONE;
  else
    res->end = UML_CLEAN;
}

/* Note `lines` console lines for the report: from `from` on, or the last
** ones when `from` is NULL. */
static void note_console (hegel_testcase *tc, const char *log, const char *from, int lines)
{
  const char *p = from;
  if (p == NULL) {
    p = log + strlen (log);
    for (int n = 0; p > log; p--)
      if (p[-1] == '\n' && ++n > lines)
        break;
  }
  hegel_note (tc, from != NULL ? "console, from the first report:" : "console, last lines:");
  for (int k = 0; *p != '\0' && k < lines; k++) {
    char line[300];
    size_t n = strcspn (p, "\r\n");
    snprintf (line, sizeof line, "  | %.*s", (int) (n > 280 ? 280 : n), p);
    hegel_note (tc, line);
    p += n;
    p += strspn (p, "\r\n");
  }
}

static void fail_case (const char *origin, const char *msg)
{
  if (stats->fails++ == 0) {
    stats->first_fail_exec = stats->execs;
    stats->first_fail_time = now () - t_start;
  }
  hegel_fail_with_origin (origin, msg);
}

/* ---- the property ---- */

static void uml_case (hegel_testcase *tc)
{
  uml_image im;
  char ops[8];
  char img_path[512], log_path[512], msg[400];
  int n_letters = (int) strlen (cfg_ops);

  memset (&im, 0, sizeof im);
  target->generate (tc, &im);
  int nops = hegel_draw_int (tc, 1, 4);
  for (int i = 0; i < nops; i++)
    ops[i] = cfg_ops[hegel_draw_int (tc, 0, n_letters - 1)];
  ops[nops] = '\0';
  int rw = hegel_draw_bool (tc);

  /* Demonstrations of a panic and of a hang as failures: init gets a
  ** fatal operation once the image is "big". */
  if (cfg_demo != DEMO_NONE && im.big)
    strcat (ops, cfg_demo == DEMO_PANIC ? "P" : "H");

  note_image (tc, &im, ops, rw);
  snprintf (img_path, sizeof img_path, "%s/case.img", cfg_dir);
  snprintf (log_path, sizeof log_path, "%s/case.log", cfg_dir);
  write_file (img_path, im.img, im.size);

  /* A boot that runs into the deadline is repeated once: on a busy host a
  ** boot of 40 ms was seen to stall past 5 s, and a failure that comes and
  ** goes stops the shrink early.  A kernel that really hangs hangs twice. */
  uml_result res = { 0 };
  double t0 = now ();
  boot_uml (img_path, log_path, ops, rw, cfg_demo == DEMO_HANG_HEGEL ? -1 : cfg_uml_ms, &res);
  if (res.timed_out) {
    stats->deadline_retries++;
    boot_uml (img_path, log_path, ops, rw, cfg_uml_ms, &res);
  }
  double took = now () - t0;
  stats->uml_seconds += took;
  stats->execs++;
  if (took > stats->slowest)
    stats->slowest = took;
  if (took > SLOW_BOOT) {
    stats->slow++;
    if (getenv ("HGL_UML_TRACE_SLOW") != NULL)
      fprintf (stderr, "HGL-SLOW boot %ld at %.1fs took %.0f ms\n", stats->execs,
               t0 - t_start, 1e3 * took);
  }
  res.log = read_log (tc, log_path);
  read_console (&res);
  classify (&res);

  if (res.mounted == 1) {
    stats->mount_ok++;
    hegel_event (tc, "mount: accepted");
    if (strchr (ops, 's') != NULL)
      hegel_event (tc, "mount accepted and statfs called");
  }
  else if (res.mounted == 0) {
    stats->mount_rejected++;
    hegel_event (tc, "mount: rejected");
  }
  else {
    stats->no_verdict++;
    hegel_event (tc, "mount: no verdict on the console");
  }
  hegel_event_value (tc, "fields overwritten", im.ncorrupt);
  hegel_event_value (tc, "image KiB", (double) im.size / 1024);

  switch (res.end) {
  case UML_CLEAN:
    break;
  case UML_DEADLINE:
    note_console (tc, res.log, NULL, 12);
    snprintf (msg, sizeof msg, "the kernel was still running after %d ms", cfg_uml_ms);
    fail_case ("uml: deadline", msg);
    break;
  case UML_REPORT:
    for (const uml_other_bug *o = cfg_all ? NULL : target->other_bugs;
         o != NULL && o->what != NULL; o++)
      if (strstr (res.report, o->what) != NULL && strstr (res.report, o->where) != NULL) {
        char label[160];
        snprintf (label, sizeof label, "other bug, not failed: %s in %s", o->what, o->where);
        hegel_event (tc, label);
        stats->other_bug++;
        return;
      }
    note_console (tc, res.log, res.report_at, 16);
    fail_case (res.report, res.report);
    break;
  case UML_EXIT_STATUS:
    note_console (tc, res.log, NULL, 12);
    if (WIFSIGNALED (res.wstatus))
      snprintf (msg, sizeof msg, "the kernel process died of signal %d", WTERMSIG (res.wstatus));
    else
      snprintf (msg, sizeof msg, "the kernel process exited with status %d",
                WEXITSTATUS (res.wstatus));
    fail_case ("uml: exit status", msg);
    break;
  case UML_NOT_DONE:
    note_console (tc, res.log, NULL, 12);
    fail_case ("uml: init did not finish", "the kernel exited 0 but init never said \"HGL done\"");
    break;
  }
}

int uml_main (int argc, char **argv, const uml_target *t)
{
  int nofork = 0;
  target = t;
  cfg_kernel = t->kernel;
  cfg_mem = t->mem;
  cfg_ops = t->ops;
  for (int i = 1; i < argc; i++) {
    if (strcmp (argv[i], "--nofork") == 0)
      nofork = 1;
    else if (strcmp (argv[i], "--valid-image") == 0 && i + 1 < argc)
      return write_valid_image (argv[i + 1]);
    else if (strcmp (argv[i], "--demo") == 0 && i + 1 < argc) {
      const char *d = argv[++i];
      cfg_demo = strcmp (d, "panic") == 0 ? DEMO_PANIC : strcmp (d, "hang") == 0 ? DEMO_HANG
        : strcmp (d, "hang-hegel") == 0 ? DEMO_HANG_HEGEL : DEMO_NONE;
      if (cfg_demo == DEMO_NONE) {
        fprintf (stderr, "unknown demo %s\n", d);
        return 2;
      }
    }
    else {
      fprintf (stderr, "usage: %s [--nofork] [--demo panic|hang|hang-hegel] | "
               "--valid-image FILE\n", argv[0]);
      return 2;
    }
  }
  if (getenv ("HGL_UML_KERNEL") != NULL)
    cfg_kernel = getenv ("HGL_UML_KERNEL");
  if (getenv ("HGL_UML_DIR") != NULL)
    cfg_dir = getenv ("HGL_UML_DIR");
  if (getenv ("HGL_UML_MEM") != NULL)
    cfg_mem = getenv ("HGL_UML_MEM");
  if (getenv ("HGL_UML_OPS") != NULL && getenv ("HGL_UML_OPS")[0] != '\0')
    cfg_ops = getenv ("HGL_UML_OPS");
  if (getenv ("HGL_UML_MS") != NULL)
    cfg_uml_ms = atoi (getenv ("HGL_UML_MS"));
  cfg_all = getenv ("HGL_UML_ALL") != NULL && getenv ("HGL_UML_ALL")[0] == '1';
  if (access (cfg_kernel, X_OK) != 0) {
    fprintf (stderr, "no UML kernel at %s (make -C experiments/uml kernels)\n", cfg_kernel);
    return 2;
  }
  cfg_kernel = realpath (cfg_kernel, NULL);
  mkdir (cfg_dir, 0755);
  cfg_dir = realpath (cfg_dir, NULL);
  if (cfg_kernel == NULL || cfg_dir == NULL) {
    fprintf (stderr, "cannot resolve the kernel or the scratch directory\n");
    return 2;
  }

  stats = mmap (NULL, sizeof *stats, PROT_READ | PROT_WRITE, MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  if (stats == MAP_FAILED)
    return 2;

  /* The library's own deadline is the backstop behind ours: it only fires
  ** if this harness is stuck.  In the hang-hegel demo it is the only one. */
  hegel_run_options opts = {
    .test_file = __FILE__,
    .test_line = __LINE__,
    .test_function = t->name,
    .suppress_health = HEGEL_SUPPRESS_TOO_SLOW,
    .show_statistics = HEGEL_ON,
    .timeout_ms = cfg_demo == DEMO_HANG_HEGEL ? cfg_uml_ms : 2 * cfg_uml_ms + 3000,
  };
  t_start = now ();
  int rc = nofork ? hegel_run_test_nofork_with (uml_case, &opts)
                  : hegel_run_test_with (uml_case, &opts);
  double total = now () - t_start;

  fprintf (stderr, "HGL-STATS target=%s kernel=%s mode=%s result=%s\n", t->name, cfg_kernel,
           nofork ? "nofork" : "fork", rc ? "FAILED" : "passed");
  fprintf (stderr, "HGL-STATS boots=%ld wall=%.2fs in-uml=%.2fs mean-boot=%.1fms "
           "slowest=%.0fms over-%.0fms=%ld mount-accepted=%ld mount-rejected=%ld "
           "no-verdict=%ld other-bug=%ld deadline-retries=%ld\n", stats->execs, total,
           stats->uml_seconds, stats->execs ? 1e3 * stats->uml_seconds / stats->execs : 0.0,
           1e3 * stats->slowest, 1e3 * SLOW_BOOT, stats->slow, stats->mount_ok,
           stats->mount_rejected, stats->no_verdict, stats->other_bug, stats->deadline_retries);
  if (stats->fails > 0)
    fprintf (stderr, "HGL-STATS first-failure: boot %ld after %.2fs; then %ld boots in %.2fs "
             "to shrink and replay (%ld of them failing)\n", stats->first_fail_exec,
             stats->first_fail_time, stats->execs - stats->first_fail_exec,
             total - stats->first_fail_time, stats->fails - 1);
  return rc;
}
