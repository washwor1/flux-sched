/*****************************************************************************\
 * Copyright 2026 Lawrence Livermore National Security, LLC
 * (c.f. AUTHORS, NOTICE.LLNS, LICENSE)
 *
 * This file is part of the Flux resource manager framework.
 * For details, see https://github.com/flux-framework.
 *
 * SPDX-License-Identifier: LGPL-3.0
\*****************************************************************************/

/*  errno_clobber.c - LD_PRELOAD shim that leaves errno set after calls that
 *  SUCCEED, to check that a program does not read errno on a success path.
 *
 *  POSIX and glibc allow a successful call to change errno; only a failing
 *  call is required to set it meaningfully. This shim makes that worst case
 *  happen on every call:
 *
 *    malloc, calloc, realloc     after a non-NULL return
 *    clock_gettime               after a 0 return (only with
 *                                ERRNO_CLOBBER_CLOCK=1)
 *
 *  Environment:
 *    ERRNO_CLOBBER_VALUE   errno value to leave behind (default 12, ENOMEM)
 *    ERRNO_CLOBBER_AFTER   skip this many successful allocations first
 *                          (default 0)
 *    ERRNO_CLOBBER_CLOCK   1 = also clobber after clock_gettime
 *    ERRNO_CLOBBER_OFF     1 = load but never clobber (control run)
 *    ERRNO_CLOBBER_REPORT  file to which "clobbers=<n>" is written at exit
 *
 *  Build:  cc -shared -fPIC -O2 -o errno_clobber.so errno_clobber.c -ldl
 *  Use:    LD_PRELOAD=$PWD/errno_clobber.so resource-query ...
 *
 *  The allocator wrappers call glibc's exported __libc_malloc/__libc_calloc/
 *  __libc_realloc, so memory still comes from (and is freed by) glibc, and
 *  no dlsym call is needed on the allocation path. The build skips this
 *  shim where __libc_malloc does not exist (e.g. musl), and t3045 skips.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <errno.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

extern void *__libc_malloc (size_t size);
extern void *__libc_calloc (size_t nmemb, size_t size);
extern void *__libc_realloc (void *ptr, size_t size);

static int clobber_value = ENOMEM;
static long clobber_after = 0;
static int clobber_clock = 0;
static int clobber_off = 1; /* until the constructor has read the env */
static unsigned long allocs_seen = 0;
static unsigned long clobbers = 0;

static long env_long (const char *name, long dflt)
{
    const char *s = getenv (name);
    char *end = NULL;
    long v;

    if (!s || !*s)
        return dflt;
    v = strtol (s, &end, 10);
    return (end && *end == '\0') ? v : dflt;
}

__attribute__ ((constructor)) static void errno_clobber_init (void)
{
    int saved = errno;

    clobber_value = (int)env_long ("ERRNO_CLOBBER_VALUE", ENOMEM);
    clobber_after = env_long ("ERRNO_CLOBBER_AFTER", 0);
    clobber_clock = env_long ("ERRNO_CLOBBER_CLOCK", 0) == 1;
    clobber_off = env_long ("ERRNO_CLOBBER_OFF", 0) == 1;
    errno = saved;
}

__attribute__ ((destructor)) static void errno_clobber_fini (void)
{
    const char *path = getenv ("ERRNO_CLOBBER_REPORT");
    FILE *fp;

    clobber_off = 1;
    if (path && *path && (fp = fopen (path, "w"))) {
        fprintf (fp, "clobbers=%lu allocs=%lu\n", clobbers, allocs_seen);
        fclose (fp);
    }
}

static inline void clobber_alloc (void)
{
    unsigned long n;

    if (clobber_off)
        return;
    n = __atomic_add_fetch (&allocs_seen, 1, __ATOMIC_RELAXED);
    if ((long)n <= clobber_after)
        return;
    __atomic_add_fetch (&clobbers, 1, __ATOMIC_RELAXED);
    errno = clobber_value;
}

static inline void clobber_other (void)
{
    if (clobber_off || !clobber_clock)
        return;
    __atomic_add_fetch (&clobbers, 1, __ATOMIC_RELAXED);
    errno = clobber_value;
}

void *malloc (size_t size)
{
    void *p = __libc_malloc (size);
    if (p)
        clobber_alloc ();
    return p;
}

void *calloc (size_t nmemb, size_t size)
{
    void *p = __libc_calloc (nmemb, size);
    if (p)
        clobber_alloc ();
    return p;
}

void *realloc (void *ptr, size_t size)
{
    void *p = __libc_realloc (ptr, size);
    if (p)
        clobber_alloc ();
    return p;
}

int clock_gettime (clockid_t clk, struct timespec *tp)
{
    static int (*real) (clockid_t, struct timespec *) = NULL;
    int rc;

    if (!real) {
        int saved = errno;
        real = (int (*) (clockid_t, struct timespec *))dlsym (RTLD_NEXT, "clock_gettime");
        errno = saved;
    }
    if (!real) {
        errno = ENOSYS;
        return -1;
    }
    if ((rc = real (clk, tp)) == 0)
        clobber_other ();
    return rc;
}
