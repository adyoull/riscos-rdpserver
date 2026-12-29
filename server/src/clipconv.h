/* RDPServer: clipboard text between the client's form and RISC OS's.

   The client's: UTF-16LE (CF_UNICODETEXT) or Windows-1252 (CF_TEXT),
   lines ending CR LF, a NUL at the end. RISC OS's: the alphabet's
   (Latin1, with RISC OS's own characters at &80-&9F; or UTF-8 when the
   alphabet is UTF8), lines ending LF, no NUL.

   Each function writes at most size bytes to out (out may be NULL to
   measure) and returns the length the whole result needs.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#ifndef RDPS_CLIPCONV_H
#define RDPS_CLIPCONV_H

/* UTF-16LE (bytes long, up to a NUL) to RISC OS text. */
int clip_from_utf16 (const unsigned char *in, int bytes, int utf8, char *out, int size);
/* Windows-1252 (up to a NUL) to RISC OS text. */
int clip_from_cp1252 (const unsigned char *in, int bytes, int utf8, char *out, int size);
/* RISC OS text to UTF-16LE, CR LF line ends, with the NUL (2 bytes). */
int clip_to_utf16 (const char *in, int len, int utf8, unsigned char *out, int size);
/* RISC OS text to Windows-1252, CR LF line ends, with the NUL. */
int clip_to_cp1252 (const char *in, int len, int utf8, unsigned char *out, int size);

/* One character: RISC OS Latin1 to Unicode, and back (0 if none). */
unsigned clip_latin1_to_ucs (unsigned char c);
int clip_ucs_to_latin1 (unsigned u);

#endif
