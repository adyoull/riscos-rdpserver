/* RDPServer: compressing the screen's tiles on more than one core.

   With MWC (riscos-mwc) loaded, the desktop front end starts up to three
   threads on MWC's worker cores. Each runs tiles_thread (module code, in
   USR mode, in the front end's task), and waits on rdps_tiles.gen. To
   send a batch of tiles, the server (core 0, in the module's callback)
   converts each to the client's depth, puts it in a slot, wakes the
   threads, and compresses tiles itself too: each core takes the next slot
   that's still to do (compare-and-swap on its state), so a thread that
   isn't there just means core 0 does more. Then core 0 sends them in
   order. Nothing else is shared: the compressors are pure calculation
   (no SWIs, no allocation, nothing static), each slot has its own input
   and output, each core its own scratch space.

   Everything a thread touches is in the module's dynamic areas (user
   read/write): this block, in the heap, and a session's slots (a block of
   its own). A batch is never left part done while core 0 lets other
   programs run, so the front end can't go in the middle of one; if a
   thread hasn't finished a tile 20 cs after core 0 ran out of work, core 0
   sends that tile itself and uses no threads again until they're started
   afresh (and keeps their buffers until then).

   On Linux (tests) the threads are pthreads, started by plat_host.c when
   RDPS_WORKERS is set.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#ifndef RDPS_TILES_H
#define RDPS_TILES_H

#define TILE_BATCH 32                 /* slots */
#define TILE_WORKERS_MAX 3            /* threads (core 0 is a fourth) */
#define TILE_SIDE 64                  /* CAP_TILE */
#define TILE_IN (TILE_SIDE * TILE_SIDE * 4)   /* a converted tile */
#define TILE_OUT (16 * 1024)          /* libxrdp's MAX_BITMAP_BUF_SIZE */
#define TILE_TEMP (64 * 1024)         /* a compressor's scratch space */
#define TILE_WAIT_CS 20               /* for a thread's last tile */

/* a slot's state */
enum { TILE_IDLE, TILE_TODO, TILE_TAKEN, TILE_DONE };

typedef struct
{
  volatile int state;
  int x, y, w, h;
  int lines, bytes;                   /* what the compressor made */
  unsigned char *in, *out;
} tile_job;

struct rdps_tiles;

typedef struct
{
  struct rdps_tiles *t;
  int id;                             /* 0: core 0 */
  unsigned char *temp;                /* this batch's scratch space */
  volatile unsigned tiles;            /* compressed by this one (statistics) */
} tile_worker;

typedef struct rdps_tiles
{
  volatile unsigned gen;              /* the futex word: +1 a batch, and to stop */
  volatile int stop;                  /* the threads are to end */
  unsigned mwc_swi;                   /* MWC's SWI chunk (the module) */
  int bpp;                            /* the batch's (the client's depth) */
  int workers;                        /* threads to use (0: none) */
  int live;                           /* threads may exist: from STARTED to GONE */
  int owner;                          /* their task (the module: a Wimp task handle) */
  int broken;                         /* one didn't finish: none used now */
  void *buf, *dead_buf;               /* the slots' memory; and one kept */
  tile_job job[TILE_BATCH];
  tile_worker w[TILE_WORKERS_MAX + 1];
} rdps_tiles;

/* The block, while threads may use it (NULL: none). */
extern rdps_tiles *rdps_tiles_cb;

/* The threads' entry: loops until t->stop (arg: &t->w[id]). */
unsigned tiles_thread (tile_worker *w);

/* A new block (in the heap), or NULL. */
rdps_tiles *tiles_create (void);
/* Threads started (n) or stopped (0); after stopping, tiles_gone once
   none can be running (their buffers are freed then). */
void tiles_started (rdps_tiles *t, int n);
void tiles_stop (rdps_tiles *t);
void tiles_gone (rdps_tiles *t);

/* A session's slots: 1 if tiles can go to threads for it, 0 if not. */
int tiles_session_start (void);
void tiles_session_end (void);
/* Threads to use now (0: send as before). */
int tiles_usable (void);

/* Compresses slots 0..n-1 (filled in by the caller), at depth bpp, on
   every core; returns when all are done or given up on. */
void tiles_run (int n, int bpp);

/* Sends slot k (after tiles_run): its compressed data if the whole tile
   fitted, else the usual libxrdp_send_bitmap. */
struct xrdp_session;
void tiles_send (struct xrdp_session *session, int k);

/* The futex (plat: MWC's on RISC OS, Linux's on Linux). */
/* tiles_futex_wait: 0, or -1 if it can't wait (the thread then ends) */
int tiles_futex_wait (rdps_tiles *t, volatile unsigned *word, unsigned value);
void tiles_futex_wake (rdps_tiles *t, volatile unsigned *word, int n);

#endif
