/* RDPServer: the clipboard, shared with the client ([MS-RDPECLIP], text
   only) on the "cliprdr" channel.

   The RISC OS side is the desktop front end's (a Wimp task: the clipboard
   is Message_ClaimEntity and the data transfer messages); it and the
   server meet here, through server_clip_* (server.h):

   - The client copies text: it sends a Format List; the server asks for
     the text, keeps it (in RISC OS's form, clipconv.h) and raises
     SERVER_CLIP_CLIENT_TEXT; the front end takes it (server_clip_get) and
     claims the clipboard, then hands it to programs that paste.
   - A RISC OS program copies: the front end sees its claim and calls
     server_clip_offer (1); the server sends the client a Format List
     (text). When the client pastes it asks for the data; the server
     raises SERVER_CLIP_WANT_TEXT, the front end fetches the text from the
     program that has the clipboard and gives it (server_clip_put), and
     the server answers. No answer within CLIP_WAIT_CS: "failed".

   Only after the login (session_go), so nothing goes to a client that
   hasn't logged in.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#ifndef RDPS_CLIP_H
#define RDPS_CLIP_H

#define CLIP_MAX (1024 * 1024)        /* text either way, bytes */
#define CLIP_WAIT_CS 300              /* for the front end's text */
#define CLIP_ANSWER_CS 3000           /* for the client's answer to our request */

struct xrdp_session;

typedef struct
{
  struct xrdp_session *session;
  int chan;                         /* -1: the client didn't join cliprdr */
  int ready;                        /* our Capabilities and Monitor Ready sent */
  int long_names;                   /* both use long format names (the client said so) */
  int client_ready;                 /* its Capabilities or first Format List came */
  unsigned started;
  int reask;                        /* a Format List came while we waited for data */
  unsigned char *in;                /* a PDU from the client, being put together */
  int in_len, in_total, in_bad, in_started;
  int in_type;                      /* the PDU being received: its msgType (from its first chunk) */
  int asked;                        /* format asked of the client (0: none) */
  unsigned asked_at;                /* when */
  unsigned answered_at;             /* when it last gave us data (0: never) */
  int gap;                          /* how long after that a Format List waits, cs */
  int later;                        /* format to ask for once the gap is over (0: none) */
  int want;                         /* format the client asked of us (0: none) */
  unsigned want_since;
  int verbose;
  void (*say) (const char *fmt, ...);
} rdps_clip;

void clip_start (rdps_clip *c, struct xrdp_session *session, int verbose,
                 void (*say) (const char *fmt, ...));
void clip_stop (rdps_clip *c);
void clip_channel_data (rdps_clip *c, int chan, int flags, const void *data, int len,
                        int total);
/* In the server's turn: what the front end has given or asked for. */
void clip_step (rdps_clip *c);

/* For server_clip_* (any time; the front end's side). clip_get: with buf,
   the bytes copied; without, the text's length. */
int clip_poll (void);
int clip_get (char *buf, int size);
void clip_offer (int elsewhere);
void clip_put (const char *text, int len);

/* RISC OS's text is UTF-8 (the alphabet is UTF8), not Latin1 (platform). */
int plat_alphabet_utf8 (void);

#endif
