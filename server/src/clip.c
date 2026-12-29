/* RDPServer: the clipboard on the "cliprdr" channel (see clip.h).

   PDUs: [MS-RDPECLIP] 2.2. Each starts with msgType, msgFlags (16 bits
   each) and dataLen (32 bits). The server starts: Clipboard Capabilities
   (general, version 2, long format names) and Monitor Ready; the client
   answers with its Capabilities and a Format List, and so on.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include <stdlib.h>
#include <string.h>
#include "libxrdp.h"
#include "platform.h"
#include "clip.h"
#include "clipconv.h"
#include "server.h"

#define CB_MONITOR_READY 1
#define CB_FORMAT_LIST 2
#define CB_FORMAT_LIST_RESPONSE 3
#define CB_FORMAT_DATA_REQUEST 4
#define CB_FORMAT_DATA_RESPONSE 5
#define CB_CLIP_CAPS 7
#define CB_RESPONSE_OK 1
#define CB_RESPONSE_FAIL 2
#define CB_USE_LONG_FORMAT_NAMES 2
#define CF_TEXT 1
#define CF_UNICODETEXT 13
#define CHUNK 1600

/* Shared with the front end's calls (one server, one client at a time). */
/* After the client's answer, how long a Format List waits before it's
   followed (doubling while the answers are the same), cs */
#define GAP_CS 100
#define GAP_MAX_CS 800

/* The last text the client gave (kept when the clipboard goes back to a
   RISC OS program): its length and FNV-1a hash */
static int last_len = -1;
static unsigned last_hash;

static unsigned
clip_hash (const char *t, int len)
{
  unsigned h = 2166136261u;
  int i;
  for (i = 0; i < len; i++)
    h = (h ^ (unsigned char) t[i]) * 16777619u;
  return h;
}

static char *client_text;             /* the client's, in RISC OS's form */
static int client_len;
static int events;                    /* SERVER_CLIP_* still to be seen */
static int offer_elsewhere;           /* a RISC OS program has the clipboard */
static int offer_due;                 /* so tell the client */
/* When the client was last told, and how long before it's told again:
   a RISC OS program that takes the clipboard back each time the client is
   told (a clipboard holder, or RDPClient on this same computer, which
   claims it for the client's side) mustn't make them go round as fast as
   they can. The gap doubles while offers follow each other closely, to
   most GAP_MAX_CS; a quiet spell puts it back. (Little is lost while the
   client waits: what it pastes is fetched from RISC OS's clipboard then,
   whoever has it.) */
static unsigned offer_at;
static int offer_gap;
static char *put_text;                /* the front end's answer */
static int put_len, put_due;

static void
put16 (unsigned char *p, unsigned v)
{
  p[0] = (unsigned char) v;
  p[1] = (unsigned char) (v >> 8);
}

static void
put32 (unsigned char *p, unsigned v)
{
  put16 (p, v & 0xFFFF);
  put16 (p + 2, v >> 16);
}

static unsigned
get16 (const unsigned char *p)
{
  return (unsigned) p[0] | (unsigned) p[1] << 8;
}

static unsigned
get32 (const unsigned char *p)
{
  return get16 (p) | get16 (p + 2) << 16;
}

static int
send_pdu (rdps_clip *c, const unsigned char *pdu, int len)
{
  int at = 0;
  while (at < len)
    {
      int n = len - at > CHUNK ? CHUNK : len - at;
      int flags = (at == 0 ? XR_CHANNEL_FLAG_FIRST : 0)
                  | (at + n == len ? XR_CHANNEL_FLAG_LAST : 0);
      if (libxrdp_send_to_channel (c->session, c->chan, (char *) pdu + at, n, len, flags) != 0)
        return -1;
      at += n;
    }
  return 0;
}

/* A PDU of just its header and up to SMALL bytes of body. */
#define SMALL 64
static void
send_small (rdps_clip *c, int type, int flags, const unsigned char *body, int n)
{
  unsigned char pdu[8 + SMALL];
  if (n < 0 || n > SMALL)
    return;
  put16 (pdu, (unsigned) type);
  put16 (pdu + 2, (unsigned) flags);
  put32 (pdu + 4, (unsigned) n);
  if (n)
    memcpy (pdu + 8, body, (size_t) n);
  send_pdu (c, pdu, 8 + n);
}

void
clip_start (rdps_clip *c, struct xrdp_session *session, int verbose,
            void (*say) (const char *fmt, ...))
{
  unsigned char caps[16];
  clip_stop (c);
  memset (c, 0, sizeof *c);
  c->session = session;
  c->say = say;
  c->verbose = verbose;
  last_len = -1;                /* (a new client: nothing of its seen yet) */
  offer_at = 0;
  offer_gap = 0;
  c->chan = libxrdp_get_channel_id (session, "cliprdr");
  if (c->chan < 0)
    return;                     /* the client didn't ask for the clipboard */
  /* Clipboard Capabilities: one set, general: version 2, long names */
  put16 (caps, 1);
  put16 (caps + 2, 0);
  put16 (caps + 4, 1);          /* CB_CAPSTYPE_GENERAL */
  put16 (caps + 6, 12);
  put32 (caps + 8, 2);          /* CB_CAPS_VERSION_2 */
  put32 (caps + 12, CB_USE_LONG_FORMAT_NAMES);
  send_small (c, CB_CLIP_CAPS, 0, caps, 16);
  send_small (c, CB_MONITOR_READY, 0, NULL, 0);
  c->ready = 1;
  c->long_names = 0;            /* (only if the client's Capabilities say so too) */
  c->started = plat_time_cs ();
  offer_due = offer_elsewhere;  /* RISC OS's clipboard, once the client has started */
  say ("clipboard: shared with the client (text)");
}

void
clip_stop (rdps_clip *c)
{
  /* (nothing sent: the session may have gone) */
  free (c->in);
  c->in = NULL;
  c->chan = -1;
  c->ready = c->want = c->asked = c->later = 0;
}

/* Our Format List: text (Unicode; Windows makes the rest from it). */
static void
send_format_list (rdps_clip *c)
{
  unsigned char body[36];
  memset (body, 0, sizeof body);
  put32 (body, CF_UNICODETEXT);
  /* long names: the ID and an empty name (one 16-bit NUL); short: the
     ID and 32 bytes of name */
  send_small (c, CB_FORMAT_LIST, 0, body, c->long_names ? 6 : 36);
  if (c->verbose)
    c->say ("clipboard: a RISC OS program copied: offered to the client");
}

/* An answer that gave nothing new: the next Format List waits longer. */
static void
grow_gap (rdps_clip *c)
{
  c->gap = c->gap < GAP_CS ? GAP_CS : c->gap * 2 > GAP_MAX_CS ? GAP_MAX_CS : c->gap * 2;
}

static void
ask (rdps_clip *c, int format)
{
  unsigned char req[4];
  c->asked = format;
  c->asked_at = plat_time_cs ();
  put32 (req, (unsigned) format);
  send_small (c, CB_FORMAT_DATA_REQUEST, 0, req, 4);
}

/* The client's Format List: is there text? Then ask for it. */
static void
format_list (rdps_clip *c, const unsigned char *b, int n)
{
  int at = 0, unicode = 0, text = 0;
  send_small (c, CB_FORMAT_LIST_RESPONSE, CB_RESPONSE_OK, NULL, 0);
  c->client_ready = 1;
  while (at + 4 <= n)
    {
      unsigned id = get32 (b + at);
      at += 4;
      if (c->long_names)
        {
          while (at + 1 < n && (b[at] || b[at + 1]))
            at += 2;
          at += 2;
        }
      else
        at += 32;
      if (id == CF_UNICODETEXT)
        unicode = 1;
      else if (id == CF_TEXT)
        text = 1;
    }
  /* Some clients announce their clipboard again each time they've been
     asked for it (rdesktop does), so a Format List soon after an answer
     isn't followed at once: it's asked for when the gap is over. The gap
     grows while the answers stay the same (to most GAP_MAX_CS), so a
     client like that is asked once every few seconds, not all the time. */
  if ((unicode || text) && c->asked)
    c->reask = unicode ? CF_UNICODETEXT : CF_TEXT;   /* (once the answer has come) */
  else if ((unicode || text) && c->answered_at
           && (int) (plat_time_cs () - c->answered_at) < c->gap)
    c->later = unicode ? CF_UNICODETEXT : CF_TEXT;
  else if (unicode || text)
    ask (c, unicode ? CF_UNICODETEXT : CF_TEXT);
  else if (c->verbose)
    c->say ("clipboard: the client copied something other than text: not shared");
}

/* The client's text, asked for after its Format List. */
static void
data_response (rdps_clip *c, int flags, const unsigned char *b, int n)
{
  int utf8 = plat_alphabet_utf8 (), len;
  char *t;
  int asked = c->asked;
  c->asked = 0;
  if (!asked && !c->reask)
    return;
  c->answered_at = plat_time_cs ();
  if (!c->answered_at)
    c->answered_at = 1;
  if (c->reask)
    {
      /* it copied again meanwhile: this answer is stale, so that's asked
         for instead, when the gap is over (a client that announces again
         before each answer isn't asked over and over either) */
      c->later = c->reask;
      c->reask = 0;
      grow_gap (c);
      return;
    }
  if (!(flags & CB_RESPONSE_OK))
    {
      c->gap = GAP_CS;
      return;
    }
  len = asked == CF_UNICODETEXT ? clip_from_utf16 (b, n, utf8, NULL, 0)
                                : clip_from_cp1252 (b, n, utf8, NULL, 0);
  if (len > CLIP_MAX)
    {
      grow_gap (c);
      c->say ("clipboard: the client copied %d KB of text: too much to share (most %d KB)",
              len / 1024, CLIP_MAX / 1024);
      return;
    }
  if (len == 0)
    {
      grow_gap (c);
      return;                   /* (nothing to put on RISC OS's clipboard) */
    }
  t = malloc ((size_t) len + 1);
  if (!t)
    {
      grow_gap (c);
      return;
    }
  if (asked == CF_UNICODETEXT)
    clip_from_utf16 (b, n, utf8, t, len);
  else
    clip_from_cp1252 (b, n, utf8, t, len);
  t[len] = 0;
  if (client_text && len == client_len && !memcmp (t, client_text, (size_t) len))
    {
      /* the same again: RISC OS's clipboard already has it */
      free (t);
      grow_gap (c);
      return;
    }
  /* The text the client last gave, back again after a RISC OS program
     took the clipboard (a clipboard holder claiming it after the front
     end did, say): it's put on RISC OS's clipboard, as it may be a real
     copy, but the next Format List still waits longer, so that a loop of
     the two goes round at most every few seconds. */
  if (len == last_len && clip_hash (t, len) == last_hash)
    grow_gap (c);
  else
    c->gap = GAP_CS;
  last_len = len;
  last_hash = clip_hash (t, len);
  free (client_text);
  client_text = t;
  client_len = len;
  events |= SERVER_CLIP_CLIENT_TEXT;
  /* The clipboard is the client's now (the front end claims RISC OS's
     for it), not the RISC OS program's it last had from us: a client that
     pastes that and announces it as its own (rdesktop does) isn't given
     it again and again. */
  offer_elsewhere = 0;
  offer_due = 0;
  if (c->verbose)
    c->say ("clipboard: the client copied text (%d bytes)", len);
}

static void
client_pdu (rdps_clip *c, const unsigned char *p, int n)
{
  unsigned type, flags, len;
  if (n < 8)
    return;
  type = get16 (p);
  flags = get16 (p + 2);
  len = get32 (p + 4);
  if (len > (unsigned) n - 8)
    return;
  p += 8;
  switch (type)
    {
    case CB_CLIP_CAPS:
      {
        c->client_ready = 1;
        /* sets: type, length, then (general) version, flags */
        unsigned sets = len >= 2 ? get16 (p) : 0, at = 4, i;
        for (i = 0; i < sets && at + 4 <= len; i++)
          {
            unsigned t = get16 (p + at), l = get16 (p + at + 2);
            if (t == 1 && l >= 12 && at + 12 <= len)
              c->long_names = (get32 (p + at + 8) & CB_USE_LONG_FORMAT_NAMES) != 0;
            if (l < 4)
              break;
            at += l;
          }
        break;
      }
    case CB_FORMAT_LIST:
      format_list (c, p, (int) len);
      break;
    case CB_FORMAT_DATA_RESPONSE:
      data_response (c, (int) flags, p, (int) len);
      break;
    case CB_FORMAT_DATA_REQUEST:
      {
        unsigned id = len >= 4 ? get32 (p) : 0;
        if (c->want)                /* (one at a time: the old one fails) */
          send_small (c, CB_FORMAT_DATA_RESPONSE, CB_RESPONSE_FAIL, NULL, 0);
        c->want = 0;
        if ((id != CF_UNICODETEXT && id != CF_TEXT) || !offer_elsewhere)
          {
            send_small (c, CB_FORMAT_DATA_RESPONSE, CB_RESPONSE_FAIL, NULL, 0);
            break;
          }
        c->want = (int) id;
        c->want_since = plat_time_cs ();
        free (put_text);
        put_text = NULL;
        put_due = 0;
        events |= SERVER_CLIP_WANT_TEXT;
        break;
      }
    default:
      break;                    /* responses, temporary directory, locks */
    }
}

void
clip_channel_data (rdps_clip *c, int chan, int flags, const void *data, int len, int total)
{
  if (!c->ready || c->chan < 0 || chan != c->chan || len < 0)
    return;
  if (flags & XR_CHANNEL_FLAG_FIRST)
    {
      free (c->in);
      c->in = NULL;
      c->in_len = 0;
      c->in_total = total;
      c->in_bad = total < 8 || total > 2 * CLIP_MAX + 64;
      if (!c->in_bad && !(c->in = malloc ((size_t) total)))
        c->in_bad = 1;
      c->in_started = 1;
      c->in_type = len >= 2 ? (int) get16 ((const unsigned char *) data) : -1;
    }
  if (!c->in_started)
    return;
  if (!c->in_bad && c->in_len + len <= c->in_total)
    {
      memcpy (c->in + c->in_len, data, (size_t) len);
      c->in_len += len;
    }
  else
    c->in_bad = 1;
  if (flags & XR_CHANNEL_FLAG_LAST)
    {
      if (!c->in_bad && c->in_len == c->in_total)
        client_pdu (c, c->in, c->in_len);
      else
        {
          if (c->in_total > 2 * CLIP_MAX + 64)
            c->say ("clipboard: the client sent %d KB at once: too much (most %d KB)",
                    c->in_total / 1024, CLIP_MAX / 1024);
          /* an answer to our request that couldn't be taken: as if it
             failed, so the next copy is asked for */
          if (c->in_type == CB_FORMAT_DATA_RESPONSE)
            data_response (c, 0, NULL, 0);
        }
      free (c->in);
      c->in = NULL;
      c->in_started = 0;
    }
}

/* The answer to the client's request, in the format it asked for. */
static void
answer (rdps_clip *c)
{
  int utf8 = plat_alphabet_utf8 (), n;
  unsigned char *pdu;
  n = c->want == CF_UNICODETEXT ? clip_to_utf16 (put_text, put_len, utf8, NULL, 0)
                                : clip_to_cp1252 (put_text, put_len, utf8, NULL, 0);
  /* (at most 4 bytes for each byte of text: an LF becomes CR LF in UTF-16) */
  pdu = n <= 4 * CLIP_MAX + 2 ? malloc ((size_t) n + 8) : NULL;
  if (!pdu)
    {
      send_small (c, CB_FORMAT_DATA_RESPONSE, CB_RESPONSE_FAIL, NULL, 0);
      return;
    }
  put16 (pdu, CB_FORMAT_DATA_RESPONSE);
  put16 (pdu + 2, CB_RESPONSE_OK);
  put32 (pdu + 4, (unsigned) n);
  if (c->want == CF_UNICODETEXT)
    clip_to_utf16 (put_text, put_len, utf8, pdu + 8, n);
  else
    clip_to_cp1252 (put_text, put_len, utf8, pdu + 8, n);
  send_pdu (c, pdu, n + 8);
  free (pdu);
  if (c->verbose)
    c->say ("clipboard: the client pasted RISC OS's text (%d bytes)", put_len);
}

void
clip_step (rdps_clip *c)
{
  if (c->chan < 0 || !c->ready)
    return;
  /* (a client that sends neither Capabilities nor a Format List: after a
     second anyway) */
  if (!c->client_ready && (int) (plat_time_cs () - c->started) >= 100)
    c->client_ready = 1;
  if (offer_due && c->client_ready && offer_at
      && (int) (plat_time_cs () - offer_at) < offer_gap)
    ;                           /* (told just now: wait for the gap) */
  else if (offer_due && c->client_ready)
    {
      unsigned now = plat_time_cs ();
      /* another offer soon after the last: the next waits longer */
      if (offer_at && (int) (now - offer_at) < 2 * GAP_MAX_CS)
        offer_gap = offer_gap < GAP_CS / 4 ? GAP_CS / 4
                    : offer_gap * 2 > GAP_MAX_CS ? GAP_MAX_CS : offer_gap * 2;
      else
        offer_gap = 0;
      offer_at = now ? now : 1;
      offer_due = 0;
      if (offer_elsewhere)
        {
          c->later = 0;         /* (RISC OS's is the newer) */
          send_format_list (c);
        }
    }
  /* (a client that never answers: given up on, so later copies are asked
     for) */
  if (c->asked && (int) (plat_time_cs () - c->asked_at) >= CLIP_ANSWER_CS)
    {
      c->asked = 0;
      if (c->reask)
        {
          c->later = c->reask;
          c->reask = 0;
        }
    }
  if (c->later && !c->asked && (int) (plat_time_cs () - c->answered_at) >= c->gap)
    {
      int f = c->later;
      c->later = 0;
      ask (c, f);
    }
  if (c->want && put_due)
    {
      if (put_text)
        answer (c);
      else
        send_small (c, CB_FORMAT_DATA_RESPONSE, CB_RESPONSE_FAIL, NULL, 0);
      c->want = 0;
      put_due = 0;
      free (put_text);
      put_text = NULL;
    }
  else if (c->want && (int) (plat_time_cs () - c->want_since) >= CLIP_WAIT_CS)
    {
      send_small (c, CB_FORMAT_DATA_RESPONSE, CB_RESPONSE_FAIL, NULL, 0);
      c->want = 0;
      c->say ("clipboard: no text from RISC OS's clipboard in %d cs: the client's paste "
              "failed", CLIP_WAIT_CS);
    }
}

/* --- the front end's side ------------------------------------------------ */

int
clip_poll (void)
{
  int e = events;
  events = 0;
  return e;
}

int
clip_get (char *buf, int size)
{
  int n = client_len < size ? client_len : size;
  if (!buf)
    return client_len;
  if (n <= 0)
    return 0;
  memcpy (buf, client_text, (size_t) n);
  return n;
}

void
clip_offer (int elsewhere)
{
  offer_elsewhere = elsewhere != 0;
  if (elsewhere)
    offer_due = 1;
  /* the client's text isn't the clipboard any more (0: the front end
     quit, and its copy went with it) */
  free (client_text);
  client_text = NULL;
  client_len = 0;
}

void
clip_put (const char *text, int len)
{
  free (put_text);
  put_text = NULL;
  if (text && len >= 0 && len <= CLIP_MAX && (put_text = malloc ((size_t) len + 1)))
    {
      memcpy (put_text, text, (size_t) len);
      put_text[len] = 0;
      put_len = len;
    }
  put_due = 1;
}
