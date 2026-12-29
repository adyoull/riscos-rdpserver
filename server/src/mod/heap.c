/* RDPServer module: memory for the module's C library (libc.c): an
   OS_Heap in a dynamic area of our own (PRM OS_DynamicArea 0 p318,
   OS_Heap p393-397), grown as needed and given back when it's free again
   (plat_memory_trim); big blocks (the copy of the screen, the login page)
   each in an area of their own, exactly their size, removed when freed;
   malloc and the rest; and the block kept back for running out
   (platform.h, plat_memory_*).

   Compiled with -fno-builtin, as libc.c is, so that the compiler doesn't
   turn malloc and memset in calloc into a call to calloc.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <kernel.h>
#include <swis.h>

#include "modrt.h"
#include "../platform.h"

static int heap_area = -1;          /* dynamic area number */
static char *heap;                  /* its base: the OS_Heap */
static size_t heap_size;            /* the OS_Heap's size */
static size_t area_size;            /* the area's: heap_size, or a little more */
static size_t heap_max;             /* the area's most */
/* Out of memory: a block kept back during a session, given
   up when a claim fails so that the claim, and the small ones after it
   (libxrdp doesn't look for NULL from its stream claims), still succeed;
   the server then ends the session (plat_memory_short). */
static void *reserve;
#define RESERVE_FOR (256 * 1024)  /* claims under this size only */
static int mem_short;
static int grow_refused;        /* RISC OS wouldn't make the area bigger */

#define DA_FLAGS 0x80               /* user read/write, not draggable */
#define HEAP_START (64 * 1024)     /* never trimmed below this */
#define HEAP_STEP (64 * 1024)      /* grown by multiples of this */
#define PAGE 4096                  /* what dynamic areas change by */
#define TRIM_MIN (64 * 1024)       /* not worth trimming for less */
#define TRIM_KEEP (64 * 1024)      /* free at the top, kept */

/* Big blocks: an area each. In the heap they'd leave a hole it can't give
   back while anything claimed after them is still there. */
#define BIG_MIN (768 * 1024)       /* (the thread's 512 KB stack stays in the heap) */
#define BIG_N 16
static struct { int area; char *base; size_t size; int freed; } big[BIG_N];
static size_t big_total;            /* the big blocks' areas, in all */

int
rdps_heap_init (const char *name, size_t max)
{
  int r[10];
  if (heap)
    return 0;
  memset (r, 0, sizeof r);
  r[0] = 0;
  r[1] = -1;
  r[2] = HEAP_START;
  r[3] = -1;
  r[4] = DA_FLAGS;
  r[5] = (int) max;
  r[6] = 0;
  r[7] = 0;
  r[8] = (int) name;
  if (rdps_swi (OS_DynamicArea, r))
    return -1;
  heap_area = r[1];
  heap = (char *) r[3];
  heap_size = area_size = HEAP_START;
  heap_max = (size_t) r[5];
  memset (r, 0, sizeof r);
  r[0] = 0;                         /* OS_Heap 0: initialise */
  r[1] = (int) heap;
  r[3] = (int) heap_size;
  if (rdps_swi (OS_Heap, r))
    {
      rdps_heap_final ();
      return -1;
    }
  return 0;
}

void
rdps_heap_final (void)
{
  int r[10];
  int i;
  for (i = 0; i < BIG_N; i++)
    if (big[i].base)
      {
        memset (r, 0, sizeof r);
        r[0] = 1;
        r[1] = big[i].area;
        rdps_swi (OS_DynamicArea, r);
        big[i].base = NULL;
      }
  big_total = 0;
  if (heap_area < 0)
    return;
  memset (r, 0, sizeof r);
  r[0] = 1;                         /* OS_DynamicArea 1: remove */
  r[1] = heap_area;
  rdps_swi (OS_DynamicArea, r);
  heap_area = -1;
  heap = NULL;
  heap_size = area_size = 0;
}

size_t
rdps_heap_used (void)
{
  return area_size + big_total;
}

/* The heap's own description of itself (RISC OS's HeapMan, unchanged
   since Arthur): "Heap", then offsets from the heap's start of the first
   free block, of the space never used at the top (hpdbase: blocks freed
   next to it join it), and of its end (hpdend). 0 if it isn't a heap. */
static int
heap_top (size_t *base, size_t *end)
{
  const unsigned *d = (const unsigned *) heap;
  if (!heap || d[0] != 0x70616548u)            /* "Heap" */
    return 0;
  *base = d[2];
  *end = d[3];
  return 1;
}

/* Makes the heap at least `more' bytes bigger, the area too if it must. */
static int
heap_grow (size_t more)
{
  int r[10];
  size_t step = (more + HEAP_STEP - 1) / HEAP_STEP * HEAP_STEP;
  if (!heap)
    return -1;
  if (area_size - heap_size < step)
    {
      size_t need = (step - (area_size - heap_size) + PAGE - 1) / PAGE * PAGE;
      if (area_size + need > heap_max)
        return -1;
      memset (r, 0, sizeof r);
      r[0] = heap_area;
      r[1] = (int) need;
      if (rdps_swi (OS_ChangeDynamicArea, r))
        {
          grow_refused = 1;
          return -1;
        }
      area_size += (size_t) r[1];   /* what it actually grew by */
      grow_refused = 0;
    }
  memset (r, 0, sizeof r);
  r[0] = 5;                         /* OS_Heap 5: change the heap's size */
  r[1] = (int) heap;
  r[3] = (int) (area_size - heap_size);
  if (rdps_swi (OS_Heap, r))
    return -1;
  heap_size = area_size;
  {
    size_t base, end;
    if (heap_top (&base, &end) && end < heap_size)
      heap_size = end;              /* (as the heap itself says) */
  }
  return 0;
}

/* Gives back to RISC OS what's free at the top of the heap, keeping
   TRIM_KEEP of it (so a burst that comes and goes doesn't make the area
   shrink and grow every time): the heap is made smaller, by exactly what's
   free at its top, so OS_Heap 5 succeeds (asked for more, it shrinks
   what it can and gives an error, ExcessiveShrink), and the area with it. */
void
plat_memory_trim (void)
{
  int r[10];
  size_t base, end, cut, give;
  if (!heap_top (&base, &end) || end > heap_size)
    return;                         /* (never: the heap past what we know) */
  heap_size = end;
  cut = end - base > TRIM_KEEP ? (end - base - TRIM_KEEP) & ~(size_t) (PAGE - 1) : 0;
  if (cut > heap_size - HEAP_START)
    cut = (heap_size - HEAP_START) & ~(size_t) (PAGE - 1);
  if (cut < TRIM_MIN)
    return;
  memset (r, 0, sizeof r);
  r[0] = 5;                         /* OS_Heap 5: change the heap's size */
  r[1] = (int) heap;
  r[3] = -(int) cut;
  rdps_swi (OS_Heap, r);
  if (heap_top (&base, &end) && end <= heap_size)
    heap_size = end;                /* (from the heap itself, error or not) */
  give = (area_size - heap_size) & ~(size_t) (PAGE - 1);
  if (give == 0)
    return;
  memset (r, 0, sizeof r);
  r[0] = heap_area;
  r[1] = -(int) give;
  if (rdps_swi (OS_ChangeDynamicArea, r) == NULL)
    area_size -= (size_t) r[1];     /* what it actually shrank by */
}

/* Each block starts with 8 bytes of our own: the size asked for (so
   realloc knows it, without relying on what OS_Heap 6 counts), and
   padding to keep the pointer 8-byte aligned. */
#define BLOCK_HEAD 8

static void *heap_claim_once (size_t n);

static void
heap_release (void *p)
{
  int r[10];
  memset (r, 0, sizeof r);
  r[0] = 3;                         /* OS_Heap 3: release */
  r[1] = (int) heap;
  r[2] = (int) ((char *) p - BLOCK_HEAD);
  rdps_swi (OS_Heap, r);
}

static void *
heap_claim (size_t n)
{
  void *p = heap_claim_once (n);
  /* Only small claims may have the block kept back: libxrdp's streams,
     which aren't checked. The big ones (the copy of the screen, the
     login page) are the server's own, which are; letting them have it
     would leave nothing for the small ones after. */
  if (!p && reserve && n < RESERVE_FOR)
    {
      heap_release (reserve);
      reserve = NULL;
      mem_short = 1;
      p = heap_claim_once (n);
    }
  if (!p)
    mem_short = 1;
  return p;
}

int
plat_memory_reserve (unsigned bytes)
{
  if (!reserve)
    reserve = heap_claim_once (bytes);
  return reserve ? 0 : -1;
}

int
plat_memory_short (void)
{
  int was = mem_short;
  mem_short = 0;
  return was;
}

void
plat_memory_info (unsigned *heap_kb, unsigned *max_kb, unsigned *big_kb, int *refused)
{
  *heap_kb = (unsigned) (area_size / 1024);
  *big_kb = (unsigned) (big_total / 1024);
  *max_kb = (unsigned) (heap_max / 1024);
  *refused = grow_refused;
}

static void *
heap_claim_once (size_t n)
{
  int r[10], tries;
  if (!heap || n > 0x7fff0000u)
    return NULL;
  for (tries = 0; tries < 2; tries++)
    {
      memset (r, 0, sizeof r);
      r[0] = 2;                     /* OS_Heap 2: claim */
      r[1] = (int) heap;
      r[3] = (int) (n + BLOCK_HEAD);
      if (rdps_swi (OS_Heap, r) == NULL && r[2])
        {
          size_t *b = (size_t *) r[2];
          b[0] = n;
          return (char *) b + BLOCK_HEAD;
        }
      if (heap_grow (n + BLOCK_HEAD + 64) != 0)
        break;
    }
  errno = ENOMEM;
  return NULL;
}

static size_t
block_size (const void *p)
{
  return *(const size_t *) ((const char *) p - BLOCK_HEAD);
}

/* A big block: an area of its own, its maximum its size (so no more
   logical address space is taken than it holds). */
static void *
big_claim (size_t n)
{
  int r[10], i;
  size_t size = (n + BLOCK_HEAD + PAGE - 1) / PAGE * PAGE;
  for (i = 0; i < BIG_N && big[i].base; i++)
    ;
  if (i == BIG_N || n > 0x7fff0000u)
    return NULL;
  memset (r, 0, sizeof r);
  r[0] = 0;
  r[1] = -1;
  r[2] = (int) size;
  r[3] = -1;
  r[4] = DA_FLAGS;
  r[5] = (int) size;
  r[8] = (int) "RDPServer buffer";
  if (rdps_swi (OS_DynamicArea, r))
    {
      grow_refused = 1;
      return NULL;
    }
  big[i].area = r[1];
  big[i].freed = 0;
  big[i].base = (char *) r[3];
  big[i].size = size;
  big_total += size;
  *(size_t *) big[i].base = n;
  return big[i].base + BLOCK_HEAD;
}

/* Frees p if it's a big block (its area removed): 1 if it was. */
static int
big_free (void *p)
{
  int r[10], i;
  for (i = 0; i < BIG_N; i++)
    if (big[i].base && !big[i].freed && big[i].base + BLOCK_HEAD == (char *) p)
      {
        memset (r, 0, sizeof r);
        r[0] = 1;
        r[1] = big[i].area;
        if (rdps_swi (OS_DynamicArea, r))
          {
            big[i].freed = 1;       /* (kept: rdps_heap_final tries again) */
            return 1;
          }
        big_total -= big[i].size;
        big[i].base = NULL;
        return 1;
      }
  return 0;
}

void *
malloc (size_t n)
{
  if (n >= BIG_MIN && heap)
    {
      void *p = big_claim (n);
      if (p)
        return p;
      /* (no area: the heap, if it can grow; else out of memory as usual) */
      p = heap_claim (n);
      if (p)
        grow_refused = 0;
      return p;
    }
  return heap_claim (n);
}

void *
calloc (size_t a, size_t b)
{
  void *p;
  if (b && a > (size_t) -1 / b)
    return NULL;
  p = malloc (a * b);
  if (p)
    memset (p, 0, a * b);
  return p;
}

void
free (void *p)
{
  if (!p || !heap)
    return;
  if (!big_free (p))
    heap_release (p);
}

void *
realloc (void *p, size_t n)
{
  size_t have;
  void *q;
  if (!p)
    return malloc (n);
  if (n == 0)
    {
      free (p);
      return NULL;
    }
  have = block_size (p);
  if (have >= n)
    return p;
  q = malloc (n);
  if (!q)
    return NULL;
  memcpy (q, p, have);
  free (p);
  return q;
}

char *
strdup (const char *s)
{
  size_t n = strlen (s) + 1;
  char *d = malloc (n);
  if (d)
    memcpy (d, s, n);
  return d;
}
