/* RDPServer: the pointer shape sent to the client (see pointer.h).

   Clients draw the pointer themselves, from shapes the server sends.
   Some (Windows App, FreeRDP) show their own arrow until then; others
   (rdesktop, and so RISC OS's RDPClient) show none, so the server sends
   one as soon as the client is up.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include <string.h>
#include "pointer.h"
#include "platform.h"

/* X: black, '.': white, anything else: transparent. Top row first. */
static const char *const arrow[] = {
  "X",
  "XX",
  "X.X",
  "X..X",
  "X...X",
  "X....X",
  "X.....X",
  "X......X",
  "X.......X",
  "X........X",
  "X.........X",
  "X......XXXXX",
  "X...X..X",
  "X..XX..X",
  "X.X  X..X",
  "XX   X..X",
  "X     X..X",
  "      X..X",
  "       X..X",
  "       X..X",
  "        XX",
};

void
pointer_arrow (unsigned char xor_data[PTR_SIZE * PTR_SIZE * 3],
               unsigned char and_mask[PTR_SIZE * PTR_SIZE / 8],
               int *hot_x, int *hot_y)
{
  int y, x, rows = (int) (sizeof arrow / sizeof arrow[0]);

  memset (xor_data, 0, PTR_SIZE * PTR_SIZE * 3);
  memset (and_mask, 0xff, PTR_SIZE * PTR_SIZE / 8);
  for (y = 0; y < rows; y++)
    {
      /* bottom row first */
      int row = PTR_SIZE - 1 - y;
      for (x = 0; x < PTR_SIZE && arrow[y][x]; x++)
        {
          char c = arrow[y][x];
          if (c != 'X' && c != '.')
            continue;
          and_mask[row * (PTR_SIZE / 8) + x / 8] &= (unsigned char) ~(0x80 >> (x % 8));
          if (c == '.')
            memset (xor_data + (row * PTR_SIZE + x) * 3, 0xff, 3);
        }
    }
  *hot_x = 0;
  *hot_y = 0;
}

void
pointer_from_riscos (const void *plat_ptr,
                     unsigned char xor_data[PTR_SIZE * PTR_SIZE * 3],
                     unsigned char and_mask[PTR_SIZE * PTR_SIZE / 8],
                     int *hot_x, int *hot_y)
{
  const plat_pointer *p = plat_ptr;
  int scale = 1, x, y;
  while (p->w > PTR_SIZE * scale || p->h > PTR_SIZE * scale)
    scale *= 2;
  memset (xor_data, 0, PTR_SIZE * PTR_SIZE * 3);
  memset (and_mask, 0xff, PTR_SIZE * PTR_SIZE / 8);
  for (y = 0; y < PTR_SIZE && y * scale < p->h; y++)
    for (x = 0; x < PTR_SIZE && x * scale < p->w; x++)
      {
        /* (scaled down: a pixel that isn't transparent wins, so thin
           lines stay) */
        int v = 0, dx, dy, row = PTR_SIZE - 1 - y;
        for (dy = 0; dy < scale && !v; dy++)
          for (dx = 0; dx < scale && !v; dx++)
            if (y * scale + dy < p->h && x * scale + dx < p->w)
              v = p->pix[(y * scale + dy) * p->w + x * scale + dx];
        if (!v || v > 3)
          continue;
        and_mask[row * (PTR_SIZE / 8) + x / 8] &= (unsigned char) ~(0x80 >> (x % 8));
        /* 24 bpp: blue, green, red */
        xor_data[(row * PTR_SIZE + x) * 3] = (unsigned char) (p->rgb[v] >> 16);
        xor_data[(row * PTR_SIZE + x) * 3 + 1] = (unsigned char) (p->rgb[v] >> 8);
        xor_data[(row * PTR_SIZE + x) * 3 + 2] = (unsigned char) p->rgb[v];
      }
  *hot_x = p->hot_x / scale < PTR_SIZE ? p->hot_x / scale : PTR_SIZE - 1;
  *hot_y = p->hot_y / scale < PTR_SIZE ? p->hot_y / scale : PTR_SIZE - 1;
}

int
pointer_same (const void *pa, const void *pb)
{
  const plat_pointer *a = pa, *b = pb;
  if (a->shape == 0 || b->shape == 0)
    return a->shape == b->shape;
  return a->shape == b->shape && a->w == b->w && a->h == b->h && a->hot_x == b->hot_x
         && a->hot_y == b->hot_y && !memcmp (a->rgb, b->rgb, sizeof a->rgb)
         && a->w > 0 && a->h > 0 && a->w <= PLAT_PTR_MAX && a->h <= PLAT_PTR_MAX
         && !memcmp (a->pix, b->pix, (size_t) (a->w * a->h));
}
