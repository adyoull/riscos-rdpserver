/* RDPServer: compressing the screen's tiles on more than one core (see
   tiles.h for how).

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include <stdlib.h>
#include <string.h>
#include "libxrdp.h"
#include "platform.h"
#include "tiles.h"

void say (const char *fmt, ...);   /* server.c */

rdps_tiles *rdps_tiles_cb;

#define LOAD(p) __atomic_load_n ((p), __ATOMIC_ACQUIRE)
#define STORE(p, v) __atomic_store_n ((p), (v), __ATOMIC_RELEASE)

/* --- on any core: no SWIs but the futex's, nothing static written ------- */

/* One tile, as libxrdp_send_bitmap would compress it for the first (and,
   for a whole tile, only) rectangle of its PDU. */
static void
compress (tile_job *j, unsigned char *temp, int bpp)
{
  struct stream out, tmp;
  int e = (4 - j->w) & 3;
  memset (&out, 0, sizeof out);
  memset (&tmp, 0, sizeof tmp);
  out.data = out.p = out.end = (char *) j->out;
  out.size = TILE_OUT;
  tmp.data = tmp.p = tmp.end = (char *) temp;
  tmp.size = TILE_TEMP;
  if (bpp > 24)
    j->lines = xrdp_bitmap32_compress ((char *) j->in, j->w, j->h, &out, 32,
                                       TILE_OUT - 100, j->h - 1, &tmp, e, 0x10);
  else
    j->lines = xrdp_bitmap_compress ((char *) j->in, j->w, j->h, &out, bpp,
                                     TILE_OUT - 100, j->h - 1, &tmp, e);
  j->bytes = (int) (out.p - out.data);
}

/* Takes slots still to do, one at a time, until there are none: how many
   it did. */
static int
work (tile_worker *w)
{
  rdps_tiles *t = w->t;
  int k, did = 0;
  for (k = 0; k < TILE_BATCH; k++)
    {
      tile_job *j = &t->job[k];
      int want = TILE_TODO;
      if (__atomic_load_n (&j->state, __ATOMIC_RELAXED) != TILE_TODO
          || !__atomic_compare_exchange_n (&j->state, &want, TILE_TAKEN, 0,
                                           __ATOMIC_ACQUIRE, __ATOMIC_RELAXED))
        continue;
      compress (j, w->temp, t->bpp);
      w->tiles++;
      STORE (&j->state, TILE_DONE);
      did++;
    }
  return did;
}

unsigned
tiles_thread (tile_worker *w)
{
  rdps_tiles *t = w->t;
  for (;;)
    {
      unsigned g = LOAD (&t->gen);
      if (LOAD (&t->stop))
        return 0;
      if (!work (w) && tiles_futex_wait (t, &t->gen, g) != 0)
        return 1;                   /* (can't wait: end, rather than spin a core) */
    }
}

/* --- core 0 ---------------------------------------------------------------- */

rdps_tiles *
tiles_create (void)
{
  rdps_tiles *t = calloc (1, sizeof *t);
  int i;
  if (!t)
    return NULL;
  for (i = 0; i <= TILE_WORKERS_MAX; i++)
    {
      t->w[i].t = t;
      t->w[i].id = i;
    }
  for (i = 0; i < TILE_BATCH; i++)
    t->job[i].state = TILE_IDLE;
  rdps_tiles_cb = t;
  return t;
}

void
tiles_started (rdps_tiles *t, int n)
{
  if (n > TILE_WORKERS_MAX)
    n = TILE_WORKERS_MAX;
  t->broken = 0;
  STORE (&t->stop, 0);
  t->workers = n > 0 ? n : 0;
  t->live = t->workers > 0;
}

void
tiles_stop (rdps_tiles *t)
{
  t->workers = 0;
  STORE (&t->stop, 1);
  __atomic_fetch_add (&t->gen, 1, __ATOMIC_RELEASE);
  tiles_futex_wake (t, &t->gen, 0x7FFFFFFF);
}

void
tiles_gone (rdps_tiles *t)
{
  free (t->dead_buf);
  t->dead_buf = NULL;
  t->broken = 0;
  t->live = 0;
  STORE (&t->stop, 0);
}

int
tiles_usable (void)
{
  rdps_tiles *t = rdps_tiles_cb;
  return t && t->buf && t->workers > 0 && !t->broken ? t->workers : 0;
}

int
tiles_session_start (void)
{
  rdps_tiles *t = rdps_tiles_cb;
  unsigned char *p;
  int i;
  if (!t || t->workers <= 0 || t->broken)
    return 0;
  if (t->buf)
    return 1;                   /* (a reactivation: the same session) */
  t->buf = malloc ((size_t) TILE_BATCH * (TILE_IN + TILE_OUT)
                   + (size_t) (TILE_WORKERS_MAX + 1) * TILE_TEMP);
  if (!t->buf)
    return 0;
  p = t->buf;
  for (i = 0; i < TILE_BATCH; i++)
    {
      t->job[i].state = TILE_IDLE;
      t->job[i].in = p;
      t->job[i].out = p + TILE_IN;
      p += TILE_IN + TILE_OUT;
    }
  for (i = 0; i <= TILE_WORKERS_MAX; i++)
    {
      t->w[i].temp = p;
      t->w[i].tiles = 0;
      p += TILE_TEMP;
    }
  say ("compressing on %d cores: this one and %d of MWC's", t->workers + 1, t->workers);
  return 1;
}

void
tiles_session_end (void)
{
  rdps_tiles *t = rdps_tiles_cb;
  unsigned c0, others = 0;
  int i;
  if (!t || !t->buf)
    return;
  c0 = t->w[0].tiles;
  for (i = 1; i <= TILE_WORKERS_MAX; i++)
    others += t->w[i].tiles;
  if (c0 + others)
    say ("tiles compressed: %u on this core, %u on MWC's (%u, %u, %u)", c0, others,
         t->w[1].tiles, t->w[2].tiles, t->w[3].tiles);
  /* (normally every slot is done; but the server may have been thrown
     away in a batch, by a Wimp error box's escape: then take back what's
     still to do, and if a thread has one, keep the memory) */
  for (i = 0; i < TILE_BATCH; i++)
    {
      int want = TILE_TODO;
      __atomic_compare_exchange_n (&t->job[i].state, &want, TILE_IDLE, 0,
                                   __ATOMIC_ACQUIRE, __ATOMIC_RELAXED);
      if (LOAD (&t->job[i].state) == TILE_TAKEN)
        t->broken = 1;
    }
  if (t->broken && !t->dead_buf)
    t->dead_buf = t->buf;       /* a thread may still be in it */
  else if (!t->broken)
    free (t->buf);
  t->buf = NULL;
}

void
tiles_run (int n, int bpp)
{
  rdps_tiles *t = rdps_tiles_cb;
  unsigned until;
  int k;
  t->bpp = bpp;
  for (k = 0; k < n; k++)
    {
      t->job[k].lines = t->job[k].bytes = 0;
      STORE (&t->job[k].state, TILE_TODO);
    }
  __atomic_fetch_add (&t->gen, 1, __ATOMIC_RELEASE);
  tiles_futex_wake (t, &t->gen, t->workers);
  work (&t->w[0]);
  /* every slot is now taken or done: wait for the threads' last ones */
  until = plat_time_cs () + TILE_WAIT_CS;
  for (k = 0; k < n; k++)
    while (LOAD (&t->job[k].state) == TILE_TAKEN)
      if ((int) (plat_time_cs () - until) >= 0)
        {
          if (!t->broken)
            say ("a worker core didn't finish a tile in %d cs: compressing on this "
                 "core only from now on", TILE_WAIT_CS);
          t->broken = 1;
          break;
        }
}

void
tiles_send (struct xrdp_session *session, int k)
{
  /* (as libxrdp_send_bitmap's PDU of one rectangle; kept from one call to
     the next, and a little bigger than its, for the same reason) */
  static struct stream *keep_s;
  rdps_tiles *t = rdps_tiles_cb;
  tile_job *j = &t->job[k];
  int bpp = t->bpp, Bpp = (bpp + 7) / 8, e = (4 - j->w) & 3, n;
  struct stream *s;
  char *p_num_updates;

  if (LOAD (&j->state) != TILE_DONE || j->lines != j->h || j->bytes <= 0)
    {
      /* given up on, or it didn't fit in one rectangle: as before */
      libxrdp_send_bitmap (session, j->w, j->h, bpp, (char *) j->in, j->x, j->y, j->w, j->h);
      return;
    }
  if (keep_s == NULL)
    {
      make_stream (keep_s);
    }
  s = keep_s;
  init_stream (s, TILE_OUT + 1024);
  xrdp_rdp_init_data ((struct xrdp_rdp *) session->rdp, s);
  out_uint16_le (s, RDP_UPDATE_BITMAP);
  p_num_updates = s->p;
  out_uint8s (s, 2);
  if (session->client_info->op1)
    s_push_layer (s, channel_hdr, 18);
  else
    s_push_layer (s, channel_hdr, 26);
  out_uint8a (s, j->out, j->bytes);
  s_mark_end (s);
  s_pop_layer (s, channel_hdr);
  out_uint16_le (s, j->x);                    /* left */
  out_uint16_le (s, j->y);                    /* top */
  out_uint16_le (s, j->x + j->w - 1);         /* right */
  out_uint16_le (s, j->y + j->h - 1);         /* bottom */
  out_uint16_le (s, j->w + e);                /* width */
  out_uint16_le (s, j->h);                    /* height */
  out_uint16_le (s, bpp);
  n = (j->w + e) * Bpp;
  if (session->client_info->op1)
    {
      out_uint16_le (s, 0x401);               /* compressed, no header */
      out_uint16_le (s, j->bytes);
    }
  else
    {
      out_uint16_le (s, 0x1);
      out_uint16_le (s, j->bytes + 8);
      out_uint8s (s, 2);
      out_uint16_le (s, j->bytes);
      out_uint16_le (s, n);                   /* line size */
      out_uint16_le (s, n * j->h);            /* final size */
    }
  s->p = s->end;
  p_num_updates[0] = 1;
  p_num_updates[1] = 0;
  xrdp_rdp_send_data ((struct xrdp_rdp *) session->rdp, s, RDP_DATA_PDU_UPDATE);
}
