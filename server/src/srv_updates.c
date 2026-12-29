/* RDPServer: sending what changed on the screen: bitmaps, and fills for
   solid areas.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include "srv.h"
#include "tiles.h"
#include "capture.h"

typedef char tile_side_check[TILE_SIDE == CAP_TILE ? 1 : -1];


/* Sends the changed tiles. A whole screen takes a while to compress (the
   first frame, or everything changing at once), so every 2 cs the
   thread lets other programs run (srvthread.h): on RISC OS the desktop
   never stops for more than about that. */
#define SEND_SLICE_CS 2
#define POINTER_CS 8

/* With threads on MWC's worker cores (tiles.h): the tiles go in batches,
   converted here, compressed on every core, then sent in order. A batch
   is finished before other programs get a turn. Returns 0 when it's sent
   them all (or the session went), 1 if the threads went meanwhile: then
   the rest go the usual way, from *pi on. */
static int
send_dirty_batches (server *s, int *pi, unsigned *slice)
{
  rdps_tiles *t = rdps_tiles_cb;
  int i = *pi, x, y, w, h, color, orders_open = 0, more = 1;
  while (more)
    {
      int n = 0, k;
      while (n < TILE_BATCH && (more = cap_next_dirty (&s->cap, &i, &x, &y, &w, &h)))
        {
          tile_job *j = &t->job[n];
          pix_convert_best (s->in_login ? PIX_32_TBGR : s->fmt, cap_pixel (&s->cap, x, y),
                            s->cap.row_bytes, w, h, s->client_bpp, j->in);
          if (s->fills_ok && pix_solid (j->in, w, h, s->client_bpp, &color))
            {
              if (!orders_open)
                {
                  orders_open = libxrdp_orders_init (s->session) == 0;
                  if (!orders_open)
                    {
                      libxrdp_orders_send (s->session);
                      s->fills_ok = 0;
                      say ("couldn't start a fill: sending bitmaps instead");
                    }
                }
              if (orders_open && libxrdp_orders_rect (s->session, x, y, w, h, color, NULL) == 0)
                {
                  s->fills_sent++;
                  s->tiles_sent++;
                  continue;
                }
            }
          j->x = x;
          j->y = y;
          j->w = w;
          j->h = h;
          n++;
        }
      if (n)
        tiles_run (n, s->client_bpp);
      for (k = 0; k < n; k++)
        {
          tiles_send (s->session, k);
          s->tiles_sent++;
        }
      if (more && t->broken)
        {
          /* a thread didn't finish (tiles_run said so): its slot isn't to
             be used again, so the rest go the usual way */
          if (orders_open)
            libxrdp_orders_send (s->session);
          *pi = i;
          return 1;
        }
      if (more && (int) (plat_time_cs () - *slice) >= SEND_SLICE_CS)
        {
          if (orders_open)
            {
              libxrdp_orders_send (s->session);
              orders_open = 0;
            }
          rdps_wait_cs (0);
          *slice = plat_time_cs ();
          if (!s->session || !s->trans || rdps_thread_ending ())
            return 0;
          if (!tiles_usable ())
            {
              *pi = i;
              return 1;
            }
        }
    }
  if (orders_open)
    libxrdp_orders_send (s->session);
  return 0;
}

void
send_dirty (server *s)
{
  int i = 0, x, y, w, h, orders_open = 0, color;
  unsigned slice = plat_time_cs ();
  const char *was = s->ph_name;
  phase (s, "sending the screen");
  if (s->palette_due)
    {
      int pal[256];
      pix_palette_332 (pal);
      libxrdp_send_palette (s->session, pal);
      s->palette_due = 0;
    }
  /* RISC OS's pointer, when it's defined or chosen (at most every
     POINTER_CS: the hourglass is redefined as it turns), else the arrow */
  {
    /* (not at the login page: that has the arrow, and says nothing of
       what the desktop is doing) */
    int r = s->in_login ? 0 : plat_pointer_read (&s->ptr, &s->ptr_seq);
    unsigned now = plat_time_cs ();
    if (r > 0)
      {
        s->ptr_changed = 1;
        s->ptr_known = 1;
      }
    else if (r < 0 && s->ptr_known)
      {
        s->ptr_known = 0;       /* a shape it hasn't seen chosen: the arrow */
        s->ptr_changed = 1;
      }
    if (s->pointer_due
        || (s->ptr_changed && (int) (now - s->ptr_sent_at) >= POINTER_CS))
      {
        static unsigned char data[PTR_SIZE * PTR_SIZE * 3], mask[PTR_SIZE * PTR_SIZE / 8];
        int hx, hy, e;
        int riscos = s->ptr_known && !s->in_login;
        /* Chosen again but the same (the Wimp does that, and so does a
           client on this computer setting the pointer it's given): the
           client has it already. */
        int same = !s->pointer_due && riscos == s->ptr_sent_riscos
                   && (!riscos || pointer_same (&s->ptr, &s->ptr_sent));
        s->pointer_due = s->ptr_changed = 0;
        if (!same)
          {
            s->ptr_sent_at = now;
            if (riscos && s->ptr.shape == 0)
              e = libxrdp_send_pointer_system (s->session, 0);   /* SYSPTR_NULL: hidden */
            else
              {
                if (riscos)
                  pointer_from_riscos (&s->ptr, data, mask, &hx, &hy);
                else
                  pointer_arrow (data, mask, &hx, &hy);
                e = libxrdp_send_pointer (s->session, 0, (char *) data, (char *) mask, hx, hy,
                                          24, PTR_SIZE, PTR_SIZE);
              }
            if (e != 0)
              say ("couldn't send the pointer's shape");
            else
              {
                s->ptr_sent_riscos = riscos;
                if (riscos)
                  s->ptr_sent = s->ptr;
                if (s->verbose && riscos)
                  say (s->ptr.shape ? "pointer: RISC OS's shape %d (%d x %d, hot spot %d,%d)"
                                    : "pointer: hidden", s->ptr.shape, s->ptr.w, s->ptr.h,
                       s->ptr.hot_x, s->ptr.hot_y);
              }
          }
      }
  }
  /* (threads only for compressed bitmaps: xrdp.ini can turn them off) */
  if (tiles_usable () && s->session->client_info->use_bitmap_comp
      && send_dirty_batches (s, &i, &slice) == 0)
    {
      phase (s, was);
      return;
    }
  while (cap_next_dirty (&s->cap, &i, &x, &y, &w, &h))
    {
      if ((int) (plat_time_cs () - slice) >= SEND_SLICE_CS)
        {
          /* the fills so far go before the client waits on us */
          if (orders_open)
            {
              libxrdp_orders_send (s->session);
              orders_open = 0;
            }
          rdps_wait_cs (0);
          slice = plat_time_cs ();
          if (!s->session || !s->trans || rdps_thread_ending ())
            return;
        }
      pix_convert_best (s->in_login ? PIX_32_TBGR : s->fmt, cap_pixel (&s->cap, x, y),
                        s->cap.row_bytes, w, h,
                        s->client_bpp, s->tilebuf);
      /* Tiles don't overlap, so the fills can wait in one orders PDU
         while bitmaps of other tiles go. */
      if (s->fills_ok && pix_solid (s->tilebuf, w, h, s->client_bpp, &color))
        {
          if (!orders_open)
            {
              orders_open = libxrdp_orders_init (s->session) == 0;
              if (!orders_open)
                {
                  /* (its count went up all the same) */
                  libxrdp_orders_send (s->session);
                  s->fills_ok = 0;
                  say ("couldn't start a fill: sending bitmaps instead");
                }
            }
          if (orders_open && libxrdp_orders_rect (s->session, x, y, w, h, color, NULL) == 0)
            {
              s->fills_sent++;
              s->tiles_sent++;
              continue;
            }
        }
      libxrdp_send_bitmap (s->session, w, h, s->client_bpp,
                           (char *) s->tilebuf, x, y, w, h);
      s->tiles_sent++;
    }
  if (orders_open)
    libxrdp_orders_send (s->session);
  phase (s, was);
}
