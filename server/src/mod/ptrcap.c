/* RDPServer module: RISC OS's pointer, for the client (platform.h's
   plat_pointer_read).

   RISC OS has no call to read the pointer's shape back, so the module
   watches it being set:
   - WordV (OS_Word 21, reason 0: define a pointer shape, PRM 1-847):
     shape 1-4, width in bytes (4 pixels each, the leftmost in the low two
     bits), height, active point, address of the rows (top first). Every
     shape goes this way: Wimp_SpriteOp 36 (SetPointerShape) and the
     Hourglass module call it too. The rows are copied at once (they're
     the caller's, and the call can come from an interrupt).
   - ByteV (OS_Byte 106: choose the shape, 0 = off; bit 7 = unlinked):
     header.s's veneer stores R1.
   Both bump ptr_seq: odd while a shape is being copied (so a reader in
   the server's thread, which an interrupt can stop part way, knows to
   look again), even otherwise.

   A shape never seen since the module started (the Wimp set its pointer
   before RDPServer was loaded): shape 1 is read from the Wimp's own
   ptr_default sprite (RAM pool, then ROM), as the Wimp sets it.

   Colours: OS_ReadPalette (colour 1-3, type 25: the pointer's), when the
   server reads it.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include <string.h>
#include "modrt.h"
#include "../platform.h"

#define MAX_WB (PLAT_PTR_MAX / 4)       /* bytes a row */

volatile unsigned mod_ptr_seq = 2;      /* (header.s's ByteV veneer adds 2) */
volatile int mod_ptr_select = 1;        /* the Wimp's shape until we see otherwise */

static struct
{
  int defined;
  int wb, h, hx, hy;
  unsigned char data[MAX_WB * PLAT_PTR_MAX];
} shapes[5];

static int sprite_tried;

/* (the shapes aren't volatile: the compiler mustn't move their loads and
   stores past the count's) */
#define BARRIER() __asm__ volatile ("" ::: "memory")

/* WordV, OS_Word 21 (any reason; R1 the block). SVC mode, maybe in an
   interrupt: copies only. */
void
mod_wordv_pointer (const unsigned char *b)
{
  int n, wb, h, keep, y;
  const unsigned char *rows;
  if (!b || b[0] != 0)
    return;
  n = b[1];
  if (n < 1 || n > 4)
    return;
  wb = b[2];
  h = b[3];
  rows = (const unsigned char *) (b[6] | b[7] << 8 | b[8] << 16 | (unsigned) b[9] << 24);
  if (!rows || wb == 0 || h == 0)
    return;
  keep = wb < MAX_WB ? wb : MAX_WB;
  if (h > PLAT_PTR_MAX)
    h = PLAT_PTR_MAX;
  mod_ptr_seq++;                        /* odd: being copied */
  BARRIER ();
  shapes[n].wb = keep;
  shapes[n].h = h;
  shapes[n].hx = b[4];
  shapes[n].hy = b[5];
  /* (this call's own height: an interrupt defining the same shape
     meanwhile mustn't make it read past its own rows) */
  for (y = 0; y < h; y++)
    memcpy (shapes[n].data + y * MAX_WB, rows + y * wb, (size_t) keep);
  shapes[n].defined = 1;
  BARRIER ();
  mod_ptr_seq++;                        /* even: done */
}

#define OS_ReadPalette 0x2F
#define OS_SpriteOp 0x2E
#define OS_ReadModeVariable 0x35
#define Wimp_BaseOfSprites 0x400EA

static unsigned
get32 (const unsigned char *p)
{
  return p[0] | p[1] << 8 | p[2] << 16 | (unsigned) p[3] << 24;
}

/* The Wimp's ptr_default sprite as shape 1 (its colours: the sprite's
   palette, if it has one, else left to the pointer's). */
static int
sprite_shape (unsigned rgb[4], int *have_rgb)
{
  int r[10], area, i;
  memset (r, 0, sizeof r);
  if (rdps_swi (Wimp_BaseOfSprites, r))
    return -1;
  for (i = 0; i < 2; i++)
    {
      int a[10];
      const unsigned char *spr;
      unsigned words, height, first, last, image, mask, mode, bpp, w, x, y;
      area = i == 0 ? r[1] : r[0];      /* RAM first, then ROM */
      if (!area)
        continue;
      memset (a, 0, sizeof a);
      a[0] = 24 + 256;                  /* select, in this area */
      a[1] = area;
      a[2] = (int) "ptr_default";
      if (rdps_swi (OS_SpriteOp, a))
        continue;
      spr = (const unsigned char *) a[2];
      words = get32 (spr + 16) + 1;
      height = get32 (spr + 20) + 1;
      first = get32 (spr + 24);
      last = get32 (spr + 28);
      image = get32 (spr + 32);
      mask = get32 (spr + 36);
      mode = get32 (spr + 40);
      memset (a, 0, sizeof a);
      a[0] = (int) mode;
      a[1] = 9;                         /* Log2BPP */
      a[2] = -1;                        /* (an unknown mode sets C, not V: R2 unchanged) */
      if (rdps_swi (OS_ReadModeVariable, a) || a[2] < 0 || a[2] > 3)
        continue;
      bpp = 1u << a[2];
      w = (words * 32 - first - (31 - last)) / bpp;
      if (w == 0 || w > PLAT_PTR_MAX || height > PLAT_PTR_MAX)
        continue;
      mod_ptr_seq++;
      BARRIER ();
      memset (shapes[1].data, 0, sizeof shapes[1].data);
      for (y = 0; y < height; y++)
        for (x = 0; x < w; x++)
          {
            unsigned bit = first + x * bpp, v;
            v = (get32 (spr + image + y * words * 4 + (bit / 32) * 4) >> (bit % 32)) & ((1u << bpp) - 1);
            if (v > 3)
              v = 3;
            if (mask != image && mode < 256)
              {
                /* an old sprite's mask: as many bits a pixel as the image */
                unsigned mv = (get32 (spr + mask + y * words * 4 + (bit / 32) * 4) >> (bit % 32))
                              & ((1u << bpp) - 1);
                if (!mv)
                  v = 0;
              }
            shapes[1].data[y * MAX_WB + x / 4] |= (unsigned char) (v << ((x % 4) * 2));
          }
      shapes[1].wb = (int) (w + 3) / 4;
      shapes[1].h = (int) height;
      shapes[1].hx = shapes[1].hy = 0;
      shapes[1].defined = 1;
      BARRIER ();
      mod_ptr_seq++;
      /* the sprite's palette: two words a colour, from offset 44 */
      *have_rgb = 0;
      if (image >= 44 + 8 * 4)
        {
          for (i = 1; i < 4; i++)
            rgb[i] = get32 (spr + 44 + i * 8) >> 8;
          *have_rgb = 1;
        }
      return 0;
    }
  return -1;
}

static unsigned sprite_rgb[4];
static int sprite_has_rgb;

/* The pointer's colours now. */
static void
colours (unsigned rgb[4])
{
  int i;
  rgb[0] = 0;
  for (i = 1; i < 4; i++)
    {
      int r[10];
      memset (r, 0, sizeof r);
      r[0] = i;
      r[1] = 25;                        /* the pointer's colours */
      rgb[i] = rdps_swi (OS_ReadPalette, r) == NULL ? (unsigned) r[2] >> 8
               : sprite_has_rgb ? sprite_rgb[i] : (i == 3 ? 0xFFFFFF : 0);
    }
}

int
plat_pointer_read (plat_pointer *out, unsigned *seq)
{
  static plat_pointer tmp;
  plat_pointer *p = &tmp;
  unsigned s1, s2;
  int n, x, y, tries;
  if (!sprite_tried && !shapes[1].defined)
    {
      sprite_tried = 1;
      sprite_shape (sprite_rgb, &sprite_has_rgb);
    }
  for (tries = 0; tries < 8; tries++)
    {
      s1 = mod_ptr_seq;
      BARRIER ();
      if (s1 & 1)
        continue;                       /* (an interrupt is copying one) */
      if (s1 == *seq)
        {
          /* the same shape: but its colours may have changed (the caller's
             copy is the last we gave) */
          unsigned rgb[4];
          colours (rgb);
          if (memcmp (rgb, out->rgb, sizeof rgb) == 0)
            return 0;
          memcpy (out->rgb, rgb, sizeof rgb);
          return 1;
        }
      n = mod_ptr_select & 0x7F;
      if (n > 4)
        n = 0;                          /* (5-127: no such shape: as off) */
      memset (p, 0, sizeof *p);
      p->shape = n;
      if (n && !shapes[n].defined)
        return -1;
      if (n)
        {
          p->w = shapes[n].wb * 4;
          p->h = shapes[n].h;
          p->hot_x = shapes[n].hx;
          p->hot_y = shapes[n].hy;
          for (y = 0; y < p->h; y++)
            for (x = 0; x < p->w; x++)
              p->pix[y * p->w + x] = (shapes[n].data[y * MAX_WB + x / 4] >> ((x % 4) * 2)) & 3;
        }
      BARRIER ();
      s2 = mod_ptr_seq;
      if (s1 != s2)
        continue;
      *seq = s1;
      colours (p->rgb);
      memcpy (out, p, sizeof *out);
      return 1;
    }
  return 0;
}
