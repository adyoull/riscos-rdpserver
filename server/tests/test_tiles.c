/* RDPServer: tiles.c on real threads (Linux pthreads, as the Linux build's
   RDPS_WORKERS): every tile of many batches is compressed exactly as one
   core would, each once; threads that are gone or never started just mean
   core 0 does more; the threads end when told.
   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include <pthread.h>
#include <unistd.h>
#include <time.h>
#include <linux/futex.h>
#include <sys/syscall.h>
#include "libxrdp.h"
#include "tiles.h"

static int checks, fails;
#define CHECK(c, what) do { checks++; if (!(c)) { fails++; printf ("FAIL %s:%d: %s\n", __FILE__, __LINE__, what); } } while (0)

/* what tiles.c needs */
unsigned plat_time_cs (void)
{
  struct timespec ts;
  clock_gettime (CLOCK_MONOTONIC, &ts);
  return (unsigned) (ts.tv_sec * 100 + ts.tv_nsec / 10000000);
}
static char last_said[200];
void say (const char *fmt, ...)
{
  va_list ap;
  va_start (ap, fmt);
  vsnprintf (last_said, sizeof last_said, fmt, ap);
  va_end (ap);
}
int tiles_futex_wait (rdps_tiles *t, volatile unsigned *word, unsigned value)
{
  (void) t;
  syscall (SYS_futex, word, FUTEX_WAIT_PRIVATE, value, NULL, NULL, 0);
  return 0;
}
void tiles_futex_wake (rdps_tiles *t, volatile unsigned *word, int n)
{
  (void) t;
  if (n > 0)
    syscall (SYS_futex, word, FUTEX_WAKE_PRIVATE, n, NULL, NULL, 0);
}
/* (tiles_send isn't tested here: the e2e tests send real tiles) */
int libxrdp_send_bitmap (struct xrdp_session *s, int w, int h, int bpp, char *d, int x, int y, int cx, int cy)
{ (void) s; (void) w; (void) h; (void) bpp; (void) d; (void) x; (void) y; (void) cx; (void) cy; return 0; }
int xrdp_rdp_init_data (struct xrdp_rdp *self, struct stream *s) { (void) self; (void) s; return 0; }
int xrdp_rdp_send_data (struct xrdp_rdp *self, struct stream *s, int t) { (void) self; (void) s; (void) t; return 0; }

/* takes every tile it sees and never finishes one */
static rdps_tiles *stealer_t;
static volatile int stealer_stop;
static void *
stealer (void *v)
{
  (void) v;
  while (!stealer_stop)
    {
      int k;
      for (k = 0; k < TILE_BATCH; k++)
        {
          int want = TILE_TODO;
          __atomic_compare_exchange_n (&stealer_t->job[k].state, &want, TILE_TAKEN, 0,
                                       __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
        }
    }
  return NULL;
}

static void *
worker (void *w)
{
  tiles_thread (w);
  return NULL;
}

/* a tile of the client's depth, made up: some flat runs, some noise */
static void
fill (unsigned char *p, int w, int h, int bpp, unsigned seed)
{
  int Bpp = bpp > 16 ? 4 : bpp > 8 ? 2 : 1, i;
  for (i = 0; i < w * h * Bpp; i++)
    {
      seed = seed * 1103515245u + 12345u;
      p[i] = (i / (Bpp * 7)) % 3 ? (unsigned char) (seed >> 24) : (unsigned char) (i / 64);
    }
}

/* the same tile on one core, as libxrdp_send_bitmap would */
static int
alone (unsigned char *in, int w, int h, int bpp, unsigned char *out, int *lines)
{
  static unsigned char temp[TILE_TEMP];
  struct stream o, t;
  int e = (4 - w) & 3;
  memset (&o, 0, sizeof o);
  memset (&t, 0, sizeof t);
  o.data = o.p = o.end = (char *) out;
  o.size = TILE_OUT;
  t.data = t.p = t.end = (char *) temp;
  t.size = TILE_TEMP;
  if (bpp > 24)
    *lines = xrdp_bitmap32_compress ((char *) in, w, h, &o, 32, TILE_OUT - 100, h - 1, &t, e, 0x10);
  else
    *lines = xrdp_bitmap_compress ((char *) in, w, h, &o, bpp, TILE_OUT - 100, h - 1, &t, e);
  return (int) (o.p - o.data);
}

static int
run_batches (rdps_tiles *t, int batches, int bpp, unsigned seed)
{
  static unsigned char want[TILE_OUT];
  int b, k, wrong = 0;
  for (b = 0; b < batches; b++)
    {
      int n = 1 + (b * 7) % TILE_BATCH;
      for (k = 0; k < n; k++)
        {
          tile_job *j = &t->job[k];
          j->x = 64 * k;
          j->y = 64 * b;
          j->w = k % 5 ? 64 : 13 + k;     /* some narrow ones, as at the edge */
          j->h = k % 7 ? 64 : 20;
          fill (j->in, j->w, j->h, bpp, seed + (unsigned) (b * 100 + k));
        }
      tiles_run (n, bpp);
      for (k = 0; k < n; k++)
        {
          tile_job *j = &t->job[k];
          int lines, bytes = alone (j->in, j->w, j->h, bpp, want, &lines);
          if (j->state != TILE_DONE || j->lines != lines || j->bytes != bytes
              || memcmp (j->out, want, (size_t) bytes) != 0)
            wrong++;
        }
    }
  return wrong;
}

static unsigned
total (rdps_tiles *t, int from)
{
  unsigned n = 0;
  int i;
  for (i = from; i <= TILE_WORKERS_MAX; i++)
    n += t->w[i].tiles;
  return n;
}

int
main (void)
{
  rdps_tiles *t = tiles_create ();
  pthread_t th[TILE_WORKERS_MAX];
  int i, bpps[] = { 8, 15, 16, 24, 32 };
  CHECK (t && rdps_tiles_cb == t, "a block made");

  /* no threads: nothing to use */
  CHECK (tiles_session_start () == 0 && !tiles_usable (), "no threads: not used");

  for (i = 0; i < TILE_WORKERS_MAX; i++)
    pthread_create (&th[i], NULL, worker, &t->w[i + 1]);
  tiles_started (t, TILE_WORKERS_MAX);
  CHECK (tiles_session_start () == 1 && tiles_usable () == TILE_WORKERS_MAX,
         "three threads: used, a session's slots made");
  for (i = 0; i < 5; i++)
    {
      char what[80];
      snprintf (what, sizeof what, "%d bpp: 200 batches, every tile as on one core", bpps[i]);
      CHECK (run_batches (t, 200, bpps[i], 1000u * (unsigned) i) == 0, what);
    }
  printf ("tiles: core 0 %u, threads %u (%u, %u, %u)\n", t->w[0].tiles, total (t, 1),
          t->w[1].tiles, t->w[2].tiles, t->w[3].tiles);
  CHECK (total (t, 1) > 0, "the threads did some");
  CHECK (t->w[0].tiles > 0, "and core 0 did some too");
  CHECK (!t->broken, "none given up on");
  tiles_session_end ();
  CHECK (strstr (last_said, "tiles compressed:") != NULL, "the session's counts said");
  CHECK (t->buf == NULL, "its slots freed");

  /* stop: the threads end */
  tiles_stop (t);
  for (i = 0; i < TILE_WORKERS_MAX; i++)
    pthread_join (th[i], NULL);
  CHECK (1, "the threads ended when told");
  tiles_gone (t);
  CHECK (tiles_session_start () == 0, "and none to use after");

  /* "started" but not there (the front end's gone): core 0 does them all */
  tiles_started (t, 2);
  CHECK (tiles_session_start () == 1, "threads said to be there");
  {
    unsigned c0 = t->w[0].tiles;
    CHECK (run_batches (t, 50, 16, 77) == 0, "with none really there: every tile right");
    CHECK (t->w[0].tiles > c0 && !t->broken, "all on core 0, none given up on");
  }
  /* a thread that takes tiles and never finishes them: given up on */
  {
    pthread_t st;
    unsigned t0;
    int tries = 0;
    stealer_t = t;
    pthread_create (&st, NULL, stealer, NULL);
    while (!t->broken && tries++ < 50)
      {
        int k;
        for (k = 0; k < TILE_BATCH; k++)
          {
            t->job[k].x = t->job[k].y = 0;
            t->job[k].w = t->job[k].h = 64;
            fill (t->job[k].in, 64, 64, 16, (unsigned) k);
          }
        t0 = plat_time_cs ();
        tiles_run (TILE_BATCH, 16);
      }
    CHECK (t->broken && strstr (last_said, "didn't finish a tile"),
           "a tile not finished: given up on, and said");
    CHECK ((int) (plat_time_cs () - t0) >= TILE_WAIT_CS - 1, "after waiting 20 cs for it");
    CHECK (tiles_usable () == 0, "no threads used after that");
    stealer_stop = 1;
    pthread_join (st, NULL);
    tiles_session_end ();
    CHECK (t->dead_buf != NULL && t->buf == NULL,
           "its slots kept (a thread may still be in them), not freed");
    CHECK (tiles_session_start () == 0, "no new session's slots while broken");
    tiles_gone (t);
    CHECK (t->dead_buf == NULL && !t->broken, "freed once the threads are gone");
  }
  /* the server thrown away in a batch (session end with slots left) */
  tiles_started (t, 1);
  CHECK (tiles_session_start () == 1, "a session again");
  t->job[3].state = TILE_TODO;
  tiles_session_end ();
  CHECK (t->job[3].state == TILE_IDLE && !t->broken && t->buf == NULL && t->dead_buf == NULL,
         "ended with a slot still to do: taken back, the memory freed");
  CHECK (tiles_session_start () == 1, "and again");
  t->job[4].state = TILE_TODO;
  t->job[5].state = TILE_TAKEN;
  tiles_session_end ();
  CHECK (t->job[4].state == TILE_IDLE && t->broken && t->dead_buf != NULL,
         "ended with a slot a thread has: given up on, the memory kept");
  tiles_gone (t);
  CHECK (!t->live && t->dead_buf == NULL, "freed once the threads are gone");
  printf ("RDPServer tiles on threads: %d checks, %d failed\n", checks, fails);
  return fails ? 1 : 0;
}
