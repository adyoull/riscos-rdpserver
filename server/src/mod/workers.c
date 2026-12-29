/* RDPServer module: the threads that compress tiles on MWC's worker cores
   (tiles.h): what the front end needs to start them, and MWC's futex.

   MWC is found by name (OS_SWINumberFromString "MWC_Info", then
   MWC_Info's r7, the SWI chunk), never by number. The threads are the
   front end's (every MWC thread belongs to a task); they run tiles_thread
   here, in USR mode, and call no SWI but MWC_FutexWait, which MWC
   answers on the worker itself.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include <string.h>
#include "modapi.h"
#include "modrt.h"
#include "../platform.h"
#include "../tiles.h"

int rdps_task_alive (int task);   /* module.c */
int rdps_attached_task (void);

#define OS_SWINumberFromString 0x39
#define MWC_INFO 0
#define MWC_FUTEX_WAIT 3
#define MWC_FUTEX_WAKE 4

/* 0: woken, the value differed, or a spurious wake; -1 for an error or
   "the address isn't readable" (3): the thread ends, core 0 does its work */
int
tiles_futex_wait (rdps_tiles *t, volatile unsigned *word, unsigned value)
{
  int r[10];
  memset (r, 0, sizeof r);
  r[0] = (int) word;
  r[1] = (int) value;           /* r2/r3 0: no deadline */
  if (rdps_swi ((int) (t->mwc_swi + MWC_FUTEX_WAIT), r) || r[0] == 3)
    return -1;
  return 0;
}

void
tiles_futex_wake (rdps_tiles *t, volatile unsigned *word, int n)
{
  int r[10];
  if (n <= 0 || !t->mwc_swi)
    return;
  memset (r, 0, sizeof r);
  r[0] = (int) word;
  r[1] = n;
  rdps_swi ((int) (t->mwc_swi + MWC_FUTEX_WAKE), r);
}

/* MWC's SWI chunk and worker cores, or 0. */
static unsigned
mwc_find (int *cores)
{
  int r[10];
  *cores = 0;
  memset (r, 0, sizeof r);
  r[1] = (int) "MWC_Info";
  if (rdps_swi (OS_SWINumberFromString, r))
    return 0;
  {
    int swi = r[0];
    memset (r, 0, sizeof r);
    if (rdps_swi (swi, r) || r[1] <= 0)
      return 0;
    *cores = r[1];
    return (unsigned) r[7];
  }
}

/* The front end's entry (modapi.h, RDPS_MOD_WORKERS). */
int
mod_workers (int op, int n, rdps_mod_workers *info)
{
  rdps_tiles *t = rdps_tiles_cb;
  switch (op)
    {
    case RDPS_WORKERS_QUERY:
      {
        int cores, want, i;
        unsigned swi;
        if (!info)
          return -1;
        memset (info, 0, sizeof *info);
        want = plat_var_int ("RDPServer$Workers", TILE_WORKERS_MAX);
        swi = mwc_find (&cores);
        if (t && t->live)
          {
            /* threads from before: still there while their task is (it
               didn't end them); gone with it (MWC ends a task's threads) */
            if (rdps_task_alive (t->owner))
              return 0;
            tiles_gone (t);
          }
        if (!swi || want <= 0)
          return 0;
        if (!t && !(t = tiles_create ()))
          return 0;
        if (want > cores)
          want = cores;
        if (want > TILE_WORKERS_MAX)
          want = TILE_WORKERS_MAX;
        t->mwc_swi = swi;
        info->count = want;
        info->entry = (unsigned) tiles_thread;
        for (i = 0; i < want; i++)
          info->arg[i] = (unsigned) &t->w[i + 1];
        info->swi_base = swi;
        return 0;
      }
    case RDPS_WORKERS_STARTED:
      if (!t)
        return -1;
      tiles_started (t, n);
      t->owner = rdps_attached_task ();
      if (t->workers)
        {
          char line[120];
          rdps_snprintf_buf (line, sizeof line, "MWC: %d threads started on its worker "
                             "cores, to compress the screen", t->workers);
          rdps_console_line ('s', line);
        }
      return 0;
    case RDPS_WORKERS_STOP:
      if (t)
        tiles_stop (t);
      return 0;
    case RDPS_WORKERS_GONE:
      if (t)
        tiles_gone (t);
      return 0;
    }
  return -1;
}
