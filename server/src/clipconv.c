/* RDPServer: clipboard text between the client's form and RISC OS's (see
   clipconv.h).

   RISC OS Latin1's &80-&9F: as Ed Avis's RISCOS-LATIN1 table (in the BSDs'
   i18n csmapper), but &80 the euro, as RISC OS 5's Latin1 has it (&83 and
   &87 aren't defined). Windows-1252's &80-&9F: Microsoft's table.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include <string.h>
#include "clipconv.h"

static const unsigned short riscos_80[32] = {
  0x20AC, 0x0174, 0x0175, 0,      0x2573, 0x0176, 0x0177, 0,
  0x21E6, 0x21E8, 0x21E9, 0x21E7, 0x2026, 0x2122, 0x2030, 0x2022,
  0x2018, 0x2019, 0x2039, 0x203A, 0x201C, 0x201D, 0x201E, 0x2013,
  0x2014, 0x2212, 0x0152, 0x0153, 0x2020, 0x2021, 0xFB01, 0xFB02,
};

static const unsigned short cp1252_80[32] = {
  0x20AC, 0,      0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
  0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0,      0x017D, 0,
  0,      0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
  0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0,      0x017E, 0x0178,
};

unsigned
clip_latin1_to_ucs (unsigned char c)
{
  if (c >= 0x80 && c < 0xA0)
    return riscos_80[c - 0x80];
  return c;
}

static int
from_table (const unsigned short *t, unsigned u)
{
  int i;
  if (u < 0x80 || (u >= 0xA0 && u < 0x100))
    return (int) u;
  for (i = 0; i < 32; i++)
    if (t[i] && t[i] == u)
      return 0x80 + i;
  return 0;
}

int
clip_ucs_to_latin1 (unsigned u)
{
  return from_table (riscos_80, u);
}

/* --- writing ------------------------------------------------------------ */

typedef struct
{
  unsigned char *out;
  int size, n;
} sink;

static void
put (sink *k, unsigned char b)
{
  if (k->out && k->n < k->size)
    k->out[k->n] = b;
  k->n++;
}

/* A character in RISC OS's text: UTF-8, or Latin1 ('?' if it has none). */
static void
put_riscos (sink *k, unsigned u, int utf8)
{
  if (!utf8)
    {
      int c = clip_ucs_to_latin1 (u);
      put (k, (unsigned char) (c ? c : '?'));
    }
  else if (u < 0x80)
    put (k, (unsigned char) u);
  else if (u < 0x800)
    {
      put (k, (unsigned char) (0xC0 | (u >> 6)));
      put (k, (unsigned char) (0x80 | (u & 0x3F)));
    }
  else if (u < 0x10000)
    {
      put (k, (unsigned char) (0xE0 | (u >> 12)));
      put (k, (unsigned char) (0x80 | ((u >> 6) & 0x3F)));
      put (k, (unsigned char) (0x80 | (u & 0x3F)));
    }
  else
    {
      put (k, (unsigned char) (0xF0 | (u >> 18)));
      put (k, (unsigned char) (0x80 | ((u >> 12) & 0x3F)));
      put (k, (unsigned char) (0x80 | ((u >> 6) & 0x3F)));
      put (k, (unsigned char) (0x80 | (u & 0x3F)));
    }
}

/* From the client's: CR LF (and a lone CR) become LF. */
static void
put_line_char (sink *k, unsigned u, unsigned *last, int utf8)
{
  if (u == '\n' && *last == '\r')
    {
      *last = u;
      return;                   /* (its CR was written as LF) */
    }
  *last = u;
  put_riscos (k, u == '\r' ? '\n' : u, utf8);
}

int
clip_from_utf16 (const unsigned char *in, int bytes, int utf8, char *out, int size)
{
  sink k = { (unsigned char *) out, size, 0 };
  unsigned last = 0;
  int i;
  for (i = 0; i + 1 < bytes; i += 2)
    {
      unsigned u = in[i] | (unsigned) in[i + 1] << 8;
      if (u == 0)
        break;
      if (u >= 0xD800 && u < 0xDC00 && i + 3 < bytes)
        {
          unsigned lo = in[i + 2] | (unsigned) in[i + 3] << 8;
          if (lo >= 0xDC00 && lo < 0xE000)
            {
              u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
              i += 2;
            }
          else
            u = 0xFFFD;
        }
      else if (u >= 0xD800 && u < 0xE000)
        u = 0xFFFD;             /* a half of a pair alone */
      put_line_char (&k, u, &last, utf8);
    }
  return k.n;
}

int
clip_from_cp1252 (const unsigned char *in, int bytes, int utf8, char *out, int size)
{
  sink k = { (unsigned char *) out, size, 0 };
  unsigned last = 0;
  int i;
  for (i = 0; i < bytes && in[i]; i++)
    {
      unsigned u = in[i] >= 0x80 && in[i] < 0xA0 ? cp1252_80[in[i] - 0x80] : in[i];
      put_line_char (&k, u ? u : '?', &last, utf8);
    }
  return k.n;
}

/* --- reading RISC OS's text --------------------------------------------- */

/* A Latin1 byte as Unicode ('?' for &83 and &87, which have none). */
static unsigned
latin (unsigned char c)
{
  unsigned u = clip_latin1_to_ucs (c);
  return u ? u : '?';
}

/* The next character of RISC OS text at *i (UTF-8: a malformed byte is
   taken as Latin1, as text from older programs may well be). */
static unsigned
next_riscos (const unsigned char *s, int len, int *i, int utf8)
{
  unsigned c = s[(*i)++];
  int need, j;
  unsigned u;
  if (!utf8 || c < 0x80)
    return utf8 ? c : latin ((unsigned char) c);
  if ((c & 0xE0) == 0xC0)
    need = 1, u = c & 0x1F;
  else if ((c & 0xF0) == 0xE0)
    need = 2, u = c & 0x0F;
  else if ((c & 0xF8) == 0xF0)
    need = 3, u = c & 0x07;
  else
    return latin ((unsigned char) c);
  if (*i + need > len)
    return latin ((unsigned char) c);
  for (j = 0; j < need; j++)
    if ((s[*i + j] & 0xC0) != 0x80)
      return latin ((unsigned char) c);
  for (j = 0; j < need; j++)
    u = (u << 6) | (s[*i + j] & 0x3F);
  if (u < (need == 1 ? 0x80u : need == 2 ? 0x800u : 0x10000u))
    return latin ((unsigned char) c);   /* overlong (C0 80 for a NUL): not taken */
  *i += need;
  if (u > 0x10FFFF || (u >= 0xD800 && u < 0xE000))
    u = 0xFFFD;
  return u;
}

static void
put16 (sink *k, unsigned v)
{
  put (k, (unsigned char) (v & 0xFF));
  put (k, (unsigned char) (v >> 8));
}

int
clip_to_utf16 (const char *in, int len, int utf8, unsigned char *out, int size)
{
  sink k = { out, size, 0 };
  const unsigned char *s = (const unsigned char *) in;
  int i = 0;
  while (i < len && s[i])
    {
      unsigned u = next_riscos (s, len, &i, utf8);
      if (u == '\n')
        put16 (&k, '\r');
      if (u >= 0x10000)
        {
          u -= 0x10000;
          put16 (&k, 0xD800 + (u >> 10));
          put16 (&k, 0xDC00 + (u & 0x3FF));
        }
      else
        put16 (&k, u);
    }
  put16 (&k, 0);
  return k.n;
}

int
clip_to_cp1252 (const char *in, int len, int utf8, unsigned char *out, int size)
{
  sink k = { out, size, 0 };
  const unsigned char *s = (const unsigned char *) in;
  int i = 0;
  while (i < len && s[i])
    {
      unsigned u = next_riscos (s, len, &i, utf8);
      int c = from_table (cp1252_80, u);
      if (u == '\n')
        put (&k, '\r');
      put (&k, (unsigned char) (c ? c : '?'));
    }
  put (&k, 0);
  return k.n;
}
