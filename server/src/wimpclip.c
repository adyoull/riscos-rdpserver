/* RDPServer: the desktop's side of the clipboard shared with the client
   (clip.h; the server's side is server_clip_*).

   The Wimp's clipboard (PRM, "The clipboard" and "Data transfer"):
   - A task that copies broadcasts Message_ClaimEntity (flags bit 2).
   - A task that pastes broadcasts Message_DataRequest (flags bit 2, the
     file types it takes); the task with the clipboard answers with
     Message_DataSave, and the data goes as it does for a drag: by RAM
     (Message_RAMFetch / RAMTransmit) or by a file (Message_DataSaveAck
     naming it, then Message_DataLoad, Message_DataLoadAck).

   When the client copies text, this task claims the clipboard and gives
   that text to whoever pastes, by RAM if they ask, else by the file they
   name. When another task claims it, the server is told (it offers text
   to the client); when the client pastes, this task asks for text (type
   &FFF) and takes it in <Wimp$Scrap>.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include <stdlib.h>
#include <string.h>
#include <kernel.h>
#include <swis.h>
#include "platform.h"
#include "server.h"
#include "wimpclip.h"

#define Message_DataSave 1
#define Message_DataSaveAck 2
#define Message_DataLoad 3
#define Message_DataLoadAck 4
#define Message_RAMFetch 6
#define Message_RAMTransmit 7
#define Message_ClaimEntity 15
#define Message_DataRequest 16
#define CLAIM_CLIPBOARD 4
#define FILETYPE_TEXT 0xFFF
#define SCRAP "<Wimp$Scrap>"
#define FETCH_CS 200            /* for the task with the clipboard to answer */

static int task, bar_icon;
static char *text;              /* the client's, while we have the clipboard */
static int text_len, own;
static int elsewhere;           /* another task has claimed it since we started */
/* giving our text: the DataSave (or last RAMTransmit) we sent, and how
   much has gone by RAM */
static int give_ref, given;
/* the DataLoad we sent, and whether its file is the unsafe scrap file */
static int load_ref, load_unsafe;
/* taking another task's text for the client */
static int fetching, fetch_ref, ack_ref;
static unsigned fetch_at;

void
wclip_init (int t, int icon)
{
  task = t;
  bar_icon = icon;
  free (text);
  text = NULL;
  text_len = own = elsewhere = give_ref = given = fetching = load_ref = 0;
}

void
wclip_close (void)
{
  free (text);
  text = NULL;
  own = 0;
  /* the server may carry on without us (the desktop shutting down): no
     more RISC OS text to offer the client */
  server_clip_offer (0);
}

void
wclip_bounce (const int *b)
{
  /* our DataRequest came back: no task has the clipboard */
  if (fetching && b[4] == Message_DataRequest && b[2] == fetch_ref)
    {
      fetching = 0;
      server_clip_put (NULL, 0);
    }
  /* our DataLoad came back (the task didn't load it): the scrap file it
     named is deleted (PRM); a file the user chose is left */
  if (load_ref && b[4] == Message_DataLoad && b[2] == load_ref)
    {
      load_ref = 0;
      if (load_unsafe)
        _swix (OS_File, _INR (0, 1), 6, (const char *) &b[11]);
    }
}

static int
send (int reason, int *blk, int to, int icon)
{
  return _swix (Wimp_SendMessage, _INR (0, 3), reason, blk, to, icon) ? -1 : 0;
}

/* The client copied text: it's ours to give now. */
static void
take_client_text (void)
{
  int n = server_clip_get (NULL, 0), blk[6];
  char *t;
  if (n <= 0 || !(t = malloc ((size_t) n + 1)))
    return;
  n = server_clip_get (t, n);   /* (what it copied: it may have changed) */
  if (n <= 0)
    {
      free (t);
      return;
    }
  t[n] = 0;
  free (text);
  text = t;
  text_len = n;
  own = 1;
  elsewhere = 0;
  give_ref = 0;
  memset (blk, 0, sizeof blk);
  blk[0] = 24;
  blk[4] = Message_ClaimEntity;
  blk[5] = CLAIM_CLIPBOARD;
  send (17, blk, 0, 0);
}

/* The client pastes: our own text, or ask the task that has it. */
static void
fetch_for_client (void)
{
  int blk[12];
  if (own && text)
    {
      server_clip_put (text, text_len);
      return;
    }
  /* (asked even if no task has claimed it since we started: one may
     have had it from before; if none has, the message comes back) */
  memset (blk, 0, sizeof blk);
  blk[0] = 48;
  blk[4] = Message_DataRequest;
  blk[5] = -2;                  /* to: our icon on the icon bar */
  blk[6] = bar_icon;
  blk[9] = CLAIM_CLIPBOARD;
  blk[10] = FILETYPE_TEXT;
  blk[11] = -1;
  /* recorded: if no task answers (none has the clipboard any more), it
     comes back at once (reason 19) rather than after FETCH_CS */
  if (send (18, blk, 0, 0) != 0)
    {
      server_clip_put (NULL, 0);
      return;
    }
  fetching = 1;
  fetch_ref = blk[2];
  ack_ref = 0;
  fetch_at = plat_time_cs ();
}

void
wclip_tick (void)
{
  int e = server_clip_poll ();
  if (e & SERVER_CLIP_CLIENT_TEXT)
    take_client_text ();
  if (e & SERVER_CLIP_WANT_TEXT)
    {
      /* (one still being fetched: the server has failed it already) */
      fetching = 0;
      fetch_for_client ();
    }
  if (fetching && (int) (plat_time_cs () - fetch_at) >= FETCH_CS)
    {
      fetching = 0;
      server_clip_put (NULL, 0);
    }
}

/* Message_DataSave to a task asking for our text. */
static void
offer_text (const int *b)
{
  int blk[16];
  memset (blk, 0, sizeof blk);
  blk[0] = 44 + 12;
  blk[3] = b[2];
  blk[4] = Message_DataSave;
  blk[5] = b[5];                /* where it asked for it */
  blk[6] = b[6];
  blk[7] = b[7];
  blk[8] = b[8];
  blk[9] = text_len;
  blk[10] = FILETYPE_TEXT;
  strcpy ((char *) &blk[11], "Clipboard");
  if (send (18, blk, b[1], 0) == 0)
    {
      give_ref = blk[2];
      given = 0;
    }
}

/* Our text to the file it named, then Message_DataLoad. */
static void
save_text (const int *b)
{
  int blk[64], size = b[0] < (int) sizeof blk ? b[0] : (int) sizeof blk;
  const char *name = (const char *) &b[11];
  give_ref = 0;
  if (_swix (OS_File, _INR (0, 2) | _INR (4, 5), 10, name, FILETYPE_TEXT, text,
             text + text_len))
    return;
  memcpy (blk, b, (size_t) size);
  blk[3] = b[2];
  blk[4] = Message_DataLoad;
  blk[9] = text_len;
  load_ref = 0;
  if (send (18, blk, b[1], 0) == 0)
    {
      load_ref = blk[2];
      load_unsafe = b[9] == -1;   /* (DataSaveAck's size -1: <Wimp$Scrap>) */
    }
}

/* The next piece of our text into its buffer. */
static void
transmit_text (const int *b)
{
  int blk[7], n = text_len - given;
  if (b[6] <= 0)
    n = 0;                      /* (a buffer of nothing: that's the end) */
  if (n > b[6])
    n = b[6];
  if (n < 0)
    n = 0;
  if (n && _swix (Wimp_TransferBlock, _INR (0, 4), task, text + given, b[1], b[5], n))
    {
      give_ref = 0;
      return;
    }
  given += n;
  memset (blk, 0, sizeof blk);
  blk[0] = 28;
  blk[3] = b[2];
  blk[4] = Message_RAMTransmit;
  blk[5] = b[5];
  blk[6] = n;
  /* a full buffer: there may be more (it fetches again) */
  if (n > 0 && n == b[6] && send (18, blk, b[1], 0) == 0)
    give_ref = blk[2];
  else
    {
      send (17, blk, b[1], 0);
      give_ref = 0;
    }
}

/* The task with the clipboard offers its text: to <Wimp$Scrap>. */
static void
accept_save (const int *b)
{
  int blk[64], size = b[0] < 44 ? 44 : b[0] > (int) sizeof blk ? (int) sizeof blk : b[0];
  if (b[10] != FILETYPE_TEXT)
    {
      fetching = 0;             /* not text: nothing for the client */
      server_clip_put (NULL, 0);
      return;
    }
  memcpy (blk, b, (size_t) size);
  blk[3] = b[2];
  blk[4] = Message_DataSaveAck;
  blk[9] = -1;                  /* "unsafe": it's a scrap file */
  strcpy ((char *) &blk[11], SCRAP);
  blk[0] = (44 + (int) sizeof SCRAP + 3) & ~3;
  if (send (17, blk, b[1], 0) == 0)
    ack_ref = blk[2];
  else
    {
      fetching = 0;
      server_clip_put (NULL, 0);
    }
}

/* It's saved it: read it, delete it, acknowledge, give it to the client. */
static void
load_scrap (const int *b)
{
  int blk[64], size = b[0] < (int) sizeof blk ? b[0] : (int) sizeof blk;
  int type = 0, len = 0;
  const char *name = (const char *) &b[11];
  char *t = NULL;
  int wanted = fetching;
  fetching = 0;
  ack_ref = 0;
  if (!wanted)
    ;                           /* (too late: the client has had "failed") */
  else if (_swix (OS_File, _INR (0, 1) | _OUT (0) | _OUT (4), 17, name, &type, &len) == NULL
      && type == 1 && len >= 0 && len <= 1024 * 1024 && (t = malloc ((size_t) len + 1))
      && _swix (OS_File, _INR (0, 3), 16, name, t, 0) == NULL)
    server_clip_put (t, len);
  else
    server_clip_put (NULL, 0);
  free (t);
  _swix (OS_File, _INR (0, 1), 6, name);
  memcpy (blk, b, (size_t) size);
  blk[3] = b[2];
  blk[4] = Message_DataLoadAck;
  send (17, blk, b[1], 0);
}

int
wclip_message (int reason, const int *b)
{
  (void) reason;
  switch (b[4])
    {
    case Message_ClaimEntity:
      if (b[1] != task && (b[5] & CLAIM_CLIPBOARD))
        {
          /* another task copied: it's theirs now, and the client is told */
          own = 0;
          free (text);
          text = NULL;
          give_ref = 0;
          elsewhere = 1;
          server_clip_offer (1);
        }
      return 1;
    case Message_DataRequest:
      if (own && text && (b[9] & CLAIM_CLIPBOARD) && b[1] != task)
        offer_text (b);
      return 1;
    case Message_DataSaveAck:
      if (give_ref && b[3] == give_ref && own && text)
        save_text (b);
      return 1;
    case Message_RAMFetch:
      if (give_ref && b[3] == give_ref && own && text)
        transmit_text (b);
      return 1;
    case Message_DataSave:
      if (fetching && b[3] == fetch_ref)
        {
          accept_save (b);
          return 1;
        }
      return 0;
    case Message_DataLoad:
      if (ack_ref && b[3] == ack_ref)
        {
          load_scrap (b);         /* (late too: the scrap file still goes) */
          return 1;
        }
      return 0;
    }
  return 0;
}

int
wclip_messages (int *list, int n)
{
  static const int ours[] = { Message_DataSave, Message_DataSaveAck, Message_DataLoad,
                              Message_DataLoadAck, Message_RAMFetch, Message_RAMTransmit,
                              Message_ClaimEntity, Message_DataRequest };
  int i;
  for (i = 0; i < (int) (sizeof ours / sizeof ours[0]) && i < n; i++)
    list[i] = ours[i];
  return i;
}
