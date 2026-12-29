/* RDPServer: the desktop front end (src/wimp.c) on Linux, against the Fake
   RISC OS. Each Wimp SWI it uses is faked here, recording what it asked
   for; the server and the logins are stand-ins, so the test can say
   what state the server is in and check what the front end does with it.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stdint.h>
#include "fake.h"
#include "swis.h"
#include "wimp.h"
#include "auth.h"
#include "platform.h"

/* --- stand-ins for the server, the logins and the platform ---------------- */

static server_status fake_status;
static int started, finished, disconnected, reloaded, steps, start_fails, shutdowns;
static const char *start_error;
static char started_port[8];
static unsigned step_wait = 25;
static void (*hook) (const char *);
static char saved_name[64], saved_pass[64];
static int have_login;

int server_start (const server_options *o)
{
  started++;
  snprintf (started_port, sizeof started_port, "%s", o->port);
  if (start_fails)
    return 1;
  fake_status.listening = 1;
  return 0;
}
int server_step (unsigned max_wait_cs) { (void) max_wait_cs; steps++; return (int) step_wait; }
void server_finish (void) { finished++; fake_status.listening = 0; }
void server_shutdown (void) { shutdowns++; fake_status.listening = 0; }
static int leaves;
void server_leave_running (void) { leaves++; }
const char *server_start_error (void) { return start_fails ? start_error : NULL; }
int start_hopeless;
int server_start_hopeless (void) { return start_hopeless; }
void server_disconnect (void) { disconnected++; fake_status.connected = 0; }
int server_reload_logins (void) { reloaded++; return 0; }
static int mute_calls, mute_set = -1;
void server_set_mute (int on) { mute_calls++; mute_set = on; }
static int tls_calls, tls_set = -1;
void server_set_require_tls (int on) { tls_calls++; tls_set = on; }
static int sound_calls, sound_set = -1;
void server_set_sound (int on) { sound_calls++; sound_set = on; }
static int verbose_calls, verbose_set = -1;
void server_set_verbose (int on) { verbose_calls++; verbose_set = on; }
/* The server's side of the clipboard, scripted (wimpclip.c's tests) */
static int clip_events;
static const char *clip_client = "";
static int clip_offers, clip_offer_last = -1, clip_puts;
static char clip_put_text[256];
static int clip_put_len = -2;
int server_clip_poll (void) { int e = clip_events; clip_events = 0; return e; }
int server_clip_get (char *buf, int size)
{
  int n = (int) strlen (clip_client);
  if (buf)
    memcpy (buf, clip_client, (size_t) (n < size ? n : size));
  return n;
}
void server_clip_offer (int on) { clip_offers++; clip_offer_last = on; }
void server_clip_put (const char *t, int len)
{
  clip_puts++;
  clip_put_len = t ? len : -1;
  if (t && len < (int) sizeof clip_put_text)
    {
      memcpy (clip_put_text, t, (size_t) len);
      clip_put_text[len] = 0;
    }
}

/* Messages sent, RAM transfers and one pretend file (the clipboard's
   SWIs: Wimp_SendMessage, Wimp_TransferBlock, OS_File 6/10/16/17) */
static int init_msgs[20];
static int sent[16][32], sent_reason[16], sent_to[16], nsent, next_ref = 100;
static char ram[64], file_name[64], file_data[256];
static int file_len = -1, file_type, file_deleted;
static const _kernel_oserror *
clipswi (int swi, int r[10])
{
  int *b = (int *) (intptr_t) r[1];
  switch (swi)
    {
    case Wimp_SendMessage:
      b[1] = 0x1234;
      b[2] = next_ref++;
      if (nsent < 16)
        {
          memcpy (sent[nsent], b, sizeof sent[0]);
          sent_reason[nsent] = r[0];
          sent_to[nsent] = r[2];
          nsent++;
        }
      return NULL;
    case Wimp_TransferBlock:
      memcpy ((char *) (intptr_t) r[3], (const char *) (intptr_t) r[1], (size_t) r[4]);
      return NULL;
    case OS_File:
      switch (r[0])
        {
        case 10:
          snprintf (file_name, sizeof file_name, "%s", (const char *) (intptr_t) r[1]);
          file_len = r[5] - r[4];
          memcpy (file_data, (const char *) (intptr_t) r[4], (size_t) file_len);
          file_type = r[2];
          return NULL;
        case 17:
          r[0] = file_len >= 0 ? 1 : 0;
          r[4] = file_len;
          return NULL;
        case 16:
          memcpy ((char *) (intptr_t) r[2], file_data, (size_t) file_len);
          return NULL;
        case 6:
          file_deleted++;
          file_len = -1;
          return NULL;
        }
      return NULL;
    }
  return NULL;
}

static char choices[64];
const char *plat_choices_dir (void) { return choices; }
void server_get_status (server_status *st) { *st = fake_status; st->login_set = have_login; }
void server_set_message_hook (void (*h) (const char *)) { hook = h; }

int auth_load (const char *file, auth_db *db)
{
  (void) file;
  memset (db, 0, sizeof *db);
  if (have_login)
    {
      db->count = 1;
      snprintf (db->login[0].name, sizeof db->login[0].name, "%s", saved_name);
    }
  return 0;
}
int auth_check (const auth_db *db, const char *n, const char *p) { (void) db; (void) n; (void) p; return 0; }
int auth_set (const char *file, const char *name, const char *password)
{
  (void) file;
  if (strchr (name, ' '))
    return -1;
  snprintf (saved_name, sizeof saved_name, "%s", name);
  snprintf (saved_pass, sizeof saved_pass, "%s", password);
  have_login = 1;
  return 0;
}

static unsigned now = 100000;
unsigned plat_time_cs (void) { return now; }

/* --- the fake Wimp ------------------------------------------------------- */

#define FIRST_WINDOW 0x2a000
static int windows, window_icons[8];
static int *window_blocks[8];
static int bar_block[9], bar_icon_calls;
static int opened_window, open_calls, closed_window;
static int redraws, last_redraw[4], bar_redraws, opt_state[4], tls_state[4];
static int sound_state[4], mute_shade[4];
static const char *menu_ptr;
static int menu_x, menu_y, menu_calls;
static char reported[256];
static int caret[6], processed_key = -1, pointer_buttons;
static int store[8][22 + 8 * 16];

static const _kernel_oserror *wimp (int swi, int r[10])
{
  int *b = (int *) r[1];
  switch (swi)
    {
    case Wimp_Initialise:
      CHECK (r[1] == 0x4B534154 && strcmp ((const char *) r[2], "RDPServer") == 0,
             "Wimp_Initialise: \"TASK\", RDPServer");
      r[0] = 380; r[1] = 0x1234;
      {
        const int *l = (const int *) (intptr_t) r[3];
        int i;
        for (i = 0; i < 19 && l[i]; i++)
          init_msgs[i] = l[i];
        init_msgs[i] = 0;
      }
      return NULL;
    case Wimp_CreateIcon:
      memcpy (bar_block, b, sizeof bar_block);
      bar_icon_calls++;
      r[0] = 3;
      return NULL;
    case Wimp_CreateWindow:
      memcpy (store[windows], b, sizeof (int) * (size_t) (22 + 8 * (b[21] < 16 ? b[21] : 16)));
      window_blocks[windows] = store[windows];
      window_icons[windows] = b[21];
      r[0] = FIRST_WINDOW + windows++;
      return NULL;
    case Wimp_GetWindowState:
      return NULL;
    case Wimp_OpenWindow:
      opened_window = b[0];
      open_calls++;
      return NULL;
    case Wimp_CloseWindow:
      closed_window = b[0];
      return NULL;
    case Wimp_SetIconState:
      memcpy (last_redraw, b, sizeof last_redraw);
      if (b[1] == 10 && b[3] == 0x200000)
        memcpy (opt_state, b, sizeof opt_state);
      if (b[1] == 10 && b[3] == 0x400000)
        memcpy (mute_shade, b, sizeof mute_shade);
      if (b[1] == 11)
        memcpy (tls_state, b, sizeof tls_state);
      if (b[1] == 12)
        memcpy (sound_state, b, sizeof sound_state);
      redraws++;
      if (b[0] == -2 && b[1] == 3)
        bar_redraws++;
      return NULL;
    case Wimp_CreateMenu:
      menu_ptr = (const char *) b;
      menu_x = r[2]; menu_y = r[3];
      menu_calls++;
      return NULL;
    case Wimp_SetCaretPosition:
      memcpy (caret, r, sizeof caret);
      return NULL;
    case Wimp_GetCaretPosition:
      b[0] = caret[0]; b[1] = caret[1]; b[5] = caret[5];
      return NULL;
    case Wimp_ProcessKey:
      processed_key = r[0];
      return NULL;
    case Wimp_GetPointerInfo:
      b[2] = pointer_buttons;
      return NULL;
    case Wimp_ReportError:
      snprintf (reported, sizeof reported, "%s", ((const _kernel_oserror *) r[0])->errmess);
      return NULL;
    case Wimp_CloseDown:
      return NULL;
    }
  return NULL;
}

static void fake_wimp (void)
{
  static const struct { int swi; const char *name; } list[] = {
    { Wimp_Initialise, "Wimp_Initialise" }, { Wimp_CreateIcon, "Wimp_CreateIcon" },
    { Wimp_CreateWindow, "Wimp_CreateWindow" }, { Wimp_GetWindowState, "Wimp_GetWindowState" },
    { Wimp_OpenWindow, "Wimp_OpenWindow" }, { Wimp_CloseWindow, "Wimp_CloseWindow" },
    { Wimp_SetIconState, "Wimp_SetIconState" }, { Wimp_CreateMenu, "Wimp_CreateMenu" },
    { Wimp_SetCaretPosition, "Wimp_SetCaretPosition" }, { Wimp_GetCaretPosition, "Wimp_GetCaretPosition" }, { Wimp_ProcessKey, "Wimp_ProcessKey" },
    { Wimp_GetPointerInfo, "Wimp_GetPointerInfo" },
    { Wimp_ReportError, "Wimp_ReportError" }, { Wimp_CloseDown, "Wimp_CloseDown" } };
  size_t i;
  fake_reset ();
  for (i = 0; i < sizeof list / sizeof list[0]; i++)
    fake_swi (list[i].swi, list[i].name, wimp);
  windows = 0;
}

enum { STATUS = FIRST_WINDOW, CHOICES, INFO };

static int click (int window, int icon, int buttons)
{
  int b[64] = { 0 };
  b[0] = 1000; b[1] = 20; b[2] = buttons; b[3] = window; b[4] = icon;
  return wimp_event (Mouse_Click, b);
}

static int key (int window, int k)
{
  int b[64] = { 0 };
  b[0] = window; b[1] = 1; b[6] = k;
  return wimp_event (Key_Pressed, b);
}

static int choose (int item)
{
  int b[64] = { 0 };
  b[0] = item; b[1] = -1;
  return wimp_event (Menu_Selection, b);
}

/* Types into a Choices icon, as the Wimp would (writes its buffer). */
static void type (int icon, const char *text)
{
  int *ic = &window_blocks[1][22 + 8 * icon];
  snprintf ((char *) ic[5], (size_t) ic[7], "%s", text);
}

static const char *menu_item (int i)
{
  return menu_ptr + 28 + 24 * i + 12;
}

static int menu_item_flags (int i)
{
  const int *it = (const int *) (menu_ptr + 28 + 24 * i);
  return it[2];
}

int main (void)
{
  char dir[] = "/tmp/rdps-wimp-XXXXXX", settings[64], log[64], line[256];
  server_options o;
  wimp_setup w;
  FILE *f;
  int b[64] = { 0 };

  if (!mkdtemp (dir))
    return 1;
  snprintf (settings, sizeof settings, "%s/Settings", dir);
  snprintf (log, sizeof log, "%s/Log", dir);
  snprintf (choices, sizeof choices, "%s", dir);
  memset (&o, 0, sizeof o);
  w.opt = &o; w.version = "0.1-test3"; w.settings_file = settings;
  w.logins_file = "unused"; w.log_file = log;

  CHECK (wimp_read_port (settings, 3389) == 3389, "no settings file: port 3389");
  CHECK (wimp_write_settings (settings, 3390, 1, 1, 1, 1) == 0 && wimp_read_port (settings, 3389) == 3390
         && wimp_read_tls (settings, 0) == 1,
         "the port is saved and read back");
  CHECK (wimp_read_mute (settings, 0) == 1, "and the mute choice");
  CHECK (wimp_read_sound (settings, 0) == 1, "and the sound choice");
  CHECK (wimp_read_log (settings, 0) == 1, "and the detailed log choice");
  CHECK (wimp_write_settings (settings, 3390, 0, 0, 0, 0) == 0 && wimp_read_mute (settings, 1) == 0
         && wimp_read_tls (settings, 1) == 0 && wimp_read_sound (settings, 1) == 0
         && wimp_read_log (settings, 1) == 0,
         "mute, sound and the detailed log off are saved too");
  f = fopen (settings, "w"); fputs ("port 99999\n", f); fclose (f);
  CHECK (wimp_read_port (settings, 3389) == 3389, "a port out of range is ignored");
  f = fopen (settings, "w"); fputs ("port 5000\n", f); fclose (f);

  fake_wimp ();
  CHECK (wimp_init (&w) == 0, "wimp_init succeeds");
  CHECK (started == 1 && strcmp (started_port, "5000") == 0, "the server starts on the saved port");
  CHECK (windows == 3, "three windows: Status, Choices, Info");
  CHECK (bar_block[0] == -1 && (bar_block[5] & 0x102) == 0x102, "an indirected sprite on the icon bar");
  CHECK (strcmp ((const char *) bar_block[6], "!rdpserver") == 0 && bar_block[7] == 1,
         "the !rdpserver sprite, from the Wimp's pool");
  CHECK (((bar_block[5] >> 12) & 15) == 3, "the icon reports clicks");
  CHECK (window_icons[1] == 14, "Choices has its fourteen icons");
  CHECK (((window_blocks[1][22 + 8 * 1 + 4] >> 12) & 15) == 15
         && ((window_blocks[1][22 + 8 * 5 + 4] >> 12) & 15) == 15, "port and password are writable");
  CHECK (strncmp ((const char *) window_blocks[1][22 + 8 * 5 + 6], "D*", 2) == 0,
         "the password shows as stars");
  CHECK (strcmp (wimp_icon_text (2, 7), "0.1-test3") == 0, "Info shows the version");
  CHECK (strstr (wimp_icon_text (0, 0), "Waiting for a client on port 5000") != NULL,
         "Status: waiting on port 5000");
  CHECK (hook != NULL, "the server's messages come to the front end");

  /* The server's messages: the log and the Status window. */
  hook ("listening on port 5000");
  wimp_tick ();
  CHECK (strcmp (wimp_icon_text (0, 27), "listening on port 5000") == 0, "the newest message is last");
  CHECK (strcmp (wimp_icon_text (0, 1), "Client") == 0 && strcmp (wimp_icon_text (0, 10), "Login") == 0,
         "Status: the details' labels");
  CHECK (strcmp (wimp_icon_text (0, 11), "-") == 0, "nothing connected: the details say -");
  f = fopen (log, "r");
  CHECK (f && fgets (line, sizeof line, f) && strstr (line, "RDPServer 0.1-test3"), "the log starts with the version");
  CHECK (f && fgets (line, sizeof line, f) && strcmp (line, "listening on port 5000\n") == 0,
         "and has the message");
  if (f) fclose (f);

  /* wimp_tick runs the server and says when to come back. */
  steps = 0; step_wait = 2;
  CHECK (wimp_tick () == now + 2 && steps == 1, "the next poll is when the server asks (2 cs)");
  step_wait = 25;
  CHECK (wimp_tick () == now + 25, "or 25 cs when it's idle");

  /* A client connects: the icon changes. */
  fake_status.connected = 1;
  snprintf (fake_status.client, sizeof fake_status.client, "192.168.0.58:58303");
  snprintf (fake_status.user, sizeof fake_status.user, "andrew");
  fake_status.width = 1920; fake_status.height = 1080; fake_status.bpp = 32;
  redraws = 0;
  wimp_tick ();
  CHECK (wimp_shows_connected (), "connected: the icon bar shows it");
  CHECK (strcmp ((const char *) bar_block[6], "rdpserver-on") == 0, "with the rdpserver-on sprite");
  CHECK (bar_redraws == 1, "the icon is redrawn");
  CHECK (strstr (wimp_icon_text (0, 0), "Connected: 192.168.0.58:58303 (andrew), 1920 x 1080, 32 bpp") != NULL,
         "Status says who's connected");
  snprintf (fake_status.hostname, sizeof fake_status.hostname, "Mac-Studio");
  snprintf (fake_status.protocol, sizeof fake_status.protocol, "RDP 10.12");
  snprintf (fake_status.security, sizeof fake_status.security, "TLSv1.2, TLS-ECDHE-RSA-WITH-CHACHA20-POLY1305-SHA256");
  snprintf (fake_status.screen, sizeof fake_status.screen, "1920 x 1080, 16 million colours");
  fake_status.connected_s = 125;
  fake_status.kbytes_sent = 20480;
  fake_status.tiles_sent = 900;
  now += 60;
  wimp_tick ();
  CHECK (strcmp (wimp_icon_text (0, 11), "192.168.0.58:58303 (Mac-Studio)") == 0, "Status: the client and its name");
  CHECK (strcmp (wimp_icon_text (0, 12), "andrew") == 0, "the user");
  CHECK (strcmp (wimp_icon_text (0, 13), "2 min 5 s") == 0, "connected for");
  CHECK (strcmp (wimp_icon_text (0, 14), "RDP 10.12") == 0, "the protocol");
  CHECK (strstr (wimp_icon_text (0, 15), "CHACHA20") != NULL, "the security");
  CHECK (strcmp (wimp_icon_text (0, 16), "1920 x 1080, 16 million colours; the client 32 bpp") == 0,
         "the screen and the client's depth");
  CHECK (strcmp (wimp_icon_text (0, 19), "20 MB, 900 screen pieces") == 0, "what's been sent");
  fake_status.connected = 0;
  fake_status.connecting = 1;
  fake_status.at_login = 1;
  now += 60;
  wimp_tick ();
  CHECK (strstr (wimp_icon_text (0, 0), "At the login screen: 192.168.0.58:58303") != NULL,
         "at the login screen: said so");
  fake_status.connected = 1;
  fake_status.connecting = 0;
  fake_status.at_login = 0;
  now += 60;
  wimp_tick ();

  /* The icon bar. */
  CHECK (click (-2, 3, Button_Select) == 0 && opened_window == STATUS, "Select opens Status");
  CHECK (click (-2, 3, Button_Menu) == 0 && menu_ptr && strcmp (menu_ptr, "RDPServer") == 0,
         "Menu opens the menu");
  CHECK (menu_x == 1000 - 64 && menu_y == 96 + 5 * 44, "above the icon");
  CHECK (strcmp (menu_item (0), "Info") == 0 && strcmp (menu_item (4), "Quit") == 0, "Info ... Quit");
  CHECK (((const int *) (menu_ptr + 28))[1] == INFO, "Info leads to the Info window");
  CHECK ((menu_item_flags (3) & 0x400000) == 0, "Disconnect can be chosen while connected");
  pointer_buttons = Button_Select;
  CHECK (choose (3) == 0 && disconnected == 1, "Disconnect disconnects");
  wimp_tick ();
  CHECK (!wimp_shows_connected (), "and the icon changes back");
  click (-2, 3, Button_Menu);
  CHECK (menu_item_flags (3) & 0x400000, "Disconnect is greyed out with no client");
  menu_calls = 0;
  pointer_buttons = Button_Adjust;
  CHECK (choose (1) == 0 && opened_window == STATUS && menu_calls == 1,
         "Status... with Adjust opens Status and keeps the menu open");
  pointer_buttons = Button_Select;

  /* Choices: the login. */
  CHECK (click (-2, 3, Button_Adjust) == 0 && opened_window == CHOICES, "Adjust opens Choices");
  CHECK (caret[0] == CHOICES && caret[1] == 1 && caret[5] == 4, "with the caret at the end of the port");
  CHECK (window_blocks[1][22 + 8 * 1 + 7] == 6, "the port field takes 5 digits");
  CHECK (strcmp (wimp_icon_text (1, 1), "5000") == 0, "showing the port");
  CHECK (strstr (wimp_icon_text (1, 6), "No login set"), "and that there's no login");
  type (3, "andrew"); type (5, "");
  reported[0] = 0;
  CHECK (click (CHOICES, 9, Button_Select) == 0 && strstr (reported, "Give a password"),
         "a user name with no password is refused");
  type (3, ""); type (5, "secret");
  reported[0] = 0;
  click (CHOICES, 9, Button_Select);
  CHECK (strstr (reported, "Give a user name"), "a password with no user name is refused");
  type (3, "andrew"); type (5, "secret");
  reported[0] = 0; closed_window = 0;
  CHECK (click (CHOICES, 9, Button_Select) == 0 && reported[0] == 0, "Save with both");
  CHECK (have_login && strcmp (saved_name, "andrew") == 0 && strcmp (saved_pass, "secret") == 0,
         "sets the login");
  CHECK (reloaded == 1, "and the server reads it again (no restart)");
  CHECK (closed_window == CHOICES, "the window closes");
  CHECK (wimp_icon_text (1, 5)[0] == 0, "and the password is forgotten");
  /* Adjust on Save: saved, the window stays, the stars go. */
  click (-2, 3, Button_Adjust);
  type (5, "secret2");
  caret[0] = CHOICES; caret[1] = 5; caret[5] = 7;
  redraws = 0; closed_window = 0;
  CHECK (click (CHOICES, 9, Button_Adjust) == 0 && closed_window == 0 && strcmp (saved_pass, "secret2") == 0,
         "Adjust on Save saves and keeps the window open");
  CHECK (wimp_icon_text (1, 5)[0] == 0 && last_redraw[0] == CHOICES && redraws > 0,
         "the password field is emptied and redrawn");
  CHECK (caret[1] == 5 && caret[5] == 0, "with the caret back at its start");
  CHECK (started == 1, "the port didn't change: the server wasn't restarted");

  click (-2, 3, Button_Adjust);
  CHECK (strcmp (wimp_icon_text (1, 3), "andrew") == 0, "Choices shows the user name");
  CHECK (strstr (wimp_icon_text (1, 6), "Clients log in as andrew"), "and that there's a login");
  type (5, "");
  closed_window = 0;
  CHECK (key (CHOICES, 13) == 0 && closed_window == CHOICES && reported[0] == 0,
         "Return saves: the same user with no new password keeps the login");
  CHECK (reloaded == 2, "(nothing new to reload)");

  click (-2, 3, Button_Adjust);
  CHECK (click (CHOICES, 7, Button_Select) == 0 && reloaded == 3, "Clear login");
  have_login = 0;   /* the stand-in for remove() */
  click (-2, 3, Button_Adjust);
  CHECK (strstr (wimp_icon_text (1, 6), "No login set"), "and it's gone");

  /* Choices: the port. */
  type (1, "12x");
  reported[0] = 0;
  click (CHOICES, 9, Button_Select);
  CHECK (strstr (reported, "from 1 to 65535"), "a port with letters in is refused");
  type (1, "0");
  reported[0] = 0;
  click (CHOICES, 9, Button_Select);
  CHECK (strstr (reported, "from 1 to 65535"), "port 0 is refused");
  type (1, "3391");
  finished = 0;
  CHECK (click (CHOICES, 9, Button_Select) == 0 && finished == 1 && started == 2
         && strcmp (started_port, "3391") == 0, "a new port restarts the server on it");
  CHECK (wimp_read_port (settings, 0) == 3391, "and is saved");
  wimp_tick ();
  CHECK (strstr (wimp_icon_text (0, 0), "port 3391") != NULL, "Status shows the new port");

  /* Choices: mute this computer while a client listens. */
  {
    const int *mi = &window_blocks[1][22 + 8 * 10];
    CHECK (window_icons[1] == 14 && (mi[4] & 0x3) == 0x3 && ((mi[4] >> 12) & 15) == 3
           && strcmp ((const char *) mi[6], "Soptoff,opton") == 0
           && strstr ((const char *) mi[5], "Mute this computer"),
           "Choices has the mute option (text and optoff/opton sprites, reports clicks)");
  }
  CHECK (o.mute_local == 0, "mute starts off (no line in the settings)");
  click (-2, 3, Button_Adjust);
  CHECK (opt_state[0] == CHOICES && opt_state[2] == 0 && opt_state[3] == 0x200000,
         "opening Choices shows it off");
  click (CHOICES, 10, Button_Select);
  CHECK (opt_state[2] == 0x200000, "a click ticks it");
  CHECK (mute_calls == 0 && o.mute_local == 0, "not used until Save");
  started = finished = 0;
  CHECK (click (CHOICES, 9, Button_Select) == 0 && mute_calls == 1 && mute_set == 1
         && o.mute_local == 1 && finished == 0 && started == 0,
         "Save: the running server mutes from now (no restart)");
  CHECK (wimp_read_mute (settings, 0) == 1 && wimp_read_port (settings, 0) == 3391,
         "and it's saved with the port");
  click (-2, 3, Button_Adjust);
  CHECK (opt_state[2] == 0x200000, "Choices shows it on");
  click (CHOICES, 10, Button_Select);
  click (CHOICES, 8, Button_Select);
  CHECK (mute_calls == 1 && o.mute_local == 1, "Cancel: unchanged");
  click (-2, 3, Button_Adjust);
  click (CHOICES, 10, Button_Select);
  CHECK (click (CHOICES, 9, Button_Select) == 0 && mute_calls == 2 && mute_set == 0
         && wimp_read_mute (settings, 1) == 0, "off again, saved");

  /* Choices: send this computer's sound to the client (off unless chosen,
     0.2-test22); muting this computer is shaded while it's off. */
  {
    const int *si = &window_blocks[1][22 + 8 * 12];
    CHECK (strstr ((const char *) si[5], "Send this computer's sound") && ((si[4] >> 12) & 15) == 3
           && strcmp ((const char *) si[6], "Soptoff,opton") == 0, "Choices has the sound option");
    CHECK (o.send_sound == 0, "sound not sent to start with");
    click (-2, 3, Button_Adjust);
    CHECK (sound_state[0] == CHOICES && sound_state[2] == 0, "shown off");
    CHECK (mute_shade[0] == CHOICES && mute_shade[2] == 0x400000, "and the mute option shaded");
    click (CHOICES, 12, Button_Select);
    CHECK (sound_state[2] == 0x200000 && mute_shade[2] == 0, "a click ticks it, and mute can be chosen");
    CHECK (sound_calls == 0 && o.send_sound == 0, "not used until Save");
    started = finished = 0;
    CHECK (click (CHOICES, 9, Button_Select) == 0 && sound_calls == 1 && sound_set == 1
           && o.send_sound == 1 && started == 0 && finished == 0,
           "Save: the running server is told (no restart)");
    CHECK (wimp_read_sound (settings, 0) == 1 && wimp_read_port (settings, 0) == 3391,
           "saved, with the port");
    click (-2, 3, Button_Adjust);
    CHECK (sound_state[2] == 0x200000 && mute_shade[2] == 0, "Choices shows it on");
    click (CHOICES, 12, Button_Select);
    CHECK (click (CHOICES, 9, Button_Select) == 0 && sound_calls == 2 && sound_set == 0
           && o.send_sound == 0 && wimp_read_sound (settings, 1) == 0, "off again, saved");
  }

  /* Choices: the detailed log (off unless chosen, 0.2-test26), told to
     the running server on Save, kept in Settings. */
  {
    const int *li = &window_blocks[1][22 + 8 * 13];
    CHECK (strstr ((const char *) li[5], "Detailed log") && ((li[4] >> 12) & 15) == 3
           && strcmp ((const char *) li[6], "Soptoff,opton") == 0, "Choices has the detailed log option");
    CHECK (o.verbose == 0, "no detailed log to start with");
    click (-2, 3, Button_Adjust);
    click (CHOICES, 13, Button_Select);
    CHECK (verbose_calls == 0 && o.verbose == 0, "a click ticks it, not used until Save");
    started = finished = 0;
    CHECK (click (CHOICES, 9, Button_Select) == 0 && verbose_calls == 1 && verbose_set == 1
           && o.verbose == 1 && started == 0 && finished == 0,
           "Save: the running server is told (no restart)");
    CHECK (wimp_read_log (settings, 0) == 1 && wimp_read_sound (settings, 1) == 0,
           "saved, with the other choices");
    click (-2, 3, Button_Adjust);
    click (CHOICES, 13, Button_Select);
    CHECK (click (CHOICES, 9, Button_Select) == 0 && verbose_calls == 2 && verbose_set == 0
           && o.verbose == 0 && wimp_read_log (settings, 1) == 0, "off again, saved");
  }

  /* Choices: only allow TLS connections. */
  {
    const int *ti = &window_blocks[1][22 + 8 * 11];
    char k[128], c[128];
    CHECK (strstr ((const char *) ti[5], "Only allow TLS") && ((ti[4] >> 12) & 15) == 3
           && strcmp ((const char *) ti[6], "Soptoff,opton") == 0, "Choices has the TLS option");
    CHECK (o.require_tls == 0, "TLS not required to start with");
    click (-2, 3, Button_Adjust);
    CHECK (tls_state[0] == CHOICES && tls_state[2] == 0, "shown off");
    click (CHOICES, 11, Button_Select);
    reported[0] = 0;
    CHECK (click (CHOICES, 9, Button_Select) == 0 && strstr (reported, "no TLS certificate")
           && tls_calls == 0 && o.require_tls == 0 && tls_state[2] == 0,
           "no certificate: TLS can't be required (it says why, the tick goes)");
    snprintf (k, sizeof k, "%s/key.pem", choices);
    snprintf (c, sizeof c, "%s/cert.pem", choices);
    f = fopen (k, "w"); fputs ("k", f); fclose (f);
    f = fopen (c, "w"); fputs ("c", f); fclose (f);
    click (CHOICES, 11, Button_Select);
    started = finished = 0;
    reported[0] = 0;
    CHECK (click (CHOICES, 9, Button_Select) == 0 && reported[0] == 0 && tls_calls == 1
           && tls_set == 1 && o.require_tls == 1 && started == 0 && finished == 0,
           "with one: Save requires TLS from the next client (no restart)");
    CHECK (wimp_read_tls (settings, 0) == 1 && wimp_read_mute (settings, 1) == 0
           && wimp_read_port (settings, 0) == 3391, "saved, with the port and mute");
    click (-2, 3, Button_Adjust);
    CHECK (tls_state[2] == 0x200000, "Choices shows it on");
    click (CHOICES, 11, Button_Select);
    CHECK (click (CHOICES, 9, Button_Select) == 0 && tls_calls == 2 && tls_set == 0
           && o.require_tls == 0 && wimp_read_tls (settings, 1) == 0, "off again, saved");
    remove (k);
    remove (c);
  }

  start_fails = 1;
  click (-2, 3, Button_Adjust);
  type (1, "80");
  reported[0] = 0;
  click (CHOICES, 9, Button_Select);
  CHECK (strstr (reported, "can't listen on port 80"), "a port that can't be used is reported");
  wimp_tick ();
  CHECK (strstr (wimp_icon_text (0, 0), "Not listening"), "and Status says so");
  start_error = "The RDPServer module isn't loaded (!RDPServer's !Run loads it).";
  reported[0] = 0;
  CHECK (click (CHOICES, 9, Button_Select) == 0 && strstr (reported, "module isn't loaded"),
         "the module's own reason is reported when it gives one");
  start_error = NULL;
  start_fails = 0;
  click (-2, 3, Button_Adjust);
  started = 0;
  CHECK (click (CHOICES, 9, Button_Select) == 0 && started == 1 && strcmp (started_port, "80") == 0,
         "Save with the same port tries it again once it's free");

  /* Keys and the rest. */
  click (-2, 3, Button_Adjust);
  closed_window = 0;
  CHECK (key (CHOICES, 0x1b) == 0 && closed_window == CHOICES, "Escape closes Choices");
  CHECK (key (STATUS, 0x181) == 0 && processed_key == 0x181, "other keys go back to the Wimp");
  b[0] = STATUS;
  CHECK (wimp_event (Close_Window_Request, b) == 0 && closed_window == STATUS, "Status closes");
  memset (b, 0, sizeof b); b[4] = 0;
  CHECK (wimp_event (User_Message, b) == 1, "Message_Quit ends the program");
  CHECK (choose (4) == 1, "and so does Quit");
  finished = 0;
  shutdowns = 0;
  wimp_close ();
  CHECK (fake_calls (Wimp_CloseDown) == 1, "Wimp_CloseDown at the end");
  CHECK (shutdowns == 1 && leaves == 0, "the server (and the module) let go of at the end");

  /* The desktop shutting down (PreQuit, flags bit 0 clear, then Quit):
     the server carries on in the module, so a client can click Restart
     (0.2-test23). TaskManager quitting just this task (bit 0 set): it
     stops as before. */
  start_fails = 0;
  windows = 0;                 /* (the fake's windows: made again) */
  CHECK (wimp_init (&w) == 0, "started again");
  memset (b, 0, sizeof b); b[0] = 24; b[4] = 8; b[5] = 1;
  CHECK (wimp_event (User_Message, b) == 0, "PreQuit for this task alone: not objected to");
  memset (b, 0, sizeof b); b[4] = 0;
  wimp_event (User_Message, b);
  shutdowns = leaves = 0;
  wimp_close ();
  CHECK (shutdowns == 1 && leaves == 0, "this task quitting alone: the server stops");
  windows = 0;
  CHECK (wimp_init (&w) == 0, "and again");
  memset (b, 0, sizeof b); b[0] = 24; b[4] = 8; b[5] = 0;
  CHECK (wimp_event (User_Message, b) == 0, "PreQuit for a shutdown: not objected to");
  memset (b, 0, sizeof b); b[4] = 0;
  CHECK (wimp_event (User_Message, b) == 1, "then Quit");
  shutdowns = leaves = 0;
  wimp_close ();
  CHECK (leaves == 1 && shutdowns == 0, "a shutdown: the server carries on without the front end");
  windows = 0;
  CHECK (wimp_init (&w) == 0, "and again");
  memset (b, 0, sizeof b); b[0] = 24; b[4] = 8; b[5] = 0;
  wimp_event (User_Message, b);
  CHECK (choose (4) == 1, "a shutdown someone objected to, then Quit from the menu");
  shutdowns = leaves = 0;
  wimp_close ();
  CHECK (shutdowns == 1 && leaves == 0, "the menu's Quit stops it, whatever came before");
  /* a short PreQuit (no flags word): a shutdown */
  windows = 0;
  CHECK (wimp_init (&w) == 0, "and again");
  memset (b, 0, sizeof b); b[0] = 20; b[4] = 8; b[5] = 1;
  wimp_event (User_Message, b);
  memset (b, 0, sizeof b); b[4] = 0;
  wimp_event (User_Message, b);
  shutdowns = leaves = 0;
  wimp_close ();
  CHECK (leaves == 1 && shutdowns == 0, "a PreQuit with no flags word is a shutdown");
  /* a shutdown cancelled (someone objected), then a bare Quit much later */
  windows = 0;
  CHECK (wimp_init (&w) == 0, "and again");
  memset (b, 0, sizeof b); b[0] = 24; b[4] = 8; b[5] = 0;
  wimp_event (User_Message, b);
  now += 3001;
  memset (b, 0, sizeof b); b[4] = 0;
  wimp_event (User_Message, b);
  shutdowns = leaves = 0;
  wimp_close ();
  CHECK (shutdowns == 1 && leaves == 0, "a Quit 30 s after a shutdown's PreQuit: not that shutdown, it stops");

  /* --- The clipboard (wimpclip.c, 0.3-test8) --- */
  windows = 0;
  CHECK (wimp_init (&w) == 0, "started for the clipboard's tests");
  fake_swi (Wimp_SendMessage, "Wimp_SendMessage", clipswi);
  fake_swi (Wimp_TransferBlock, "Wimp_TransferBlock", clipswi);
  fake_swi (OS_File, "OS_File", clipswi);
  clip_offers = 0;              /* (each quit above offered "nothing") */
  /* the client copies: we claim the clipboard */
  clip_client = "Hello, RISC OS";
  clip_events = SERVER_CLIP_CLIENT_TEXT;
  nsent = 0;
  wimp_tick ();
  CHECK (nsent == 1 && sent[0][4] == 15 && sent[0][5] == 4 && sent_to[0] == 0
         && sent_reason[0] == 17, "the client copied: Message_ClaimEntity (clipboard) broadcast");
  /* our own broadcast comes back: still ours */
  memcpy (b, sent[0], sizeof sent[0]);
  wimp_event (User_Message, b);
  CHECK (clip_offers == 0, "our own claim isn't taken as another task's");
  /* Edit pastes: Message_DataRequest; we offer it: DataSave, &FFF */
  memset (b, 0, sizeof b);
  b[0] = 52; b[1] = 0x5678; b[2] = 41; b[4] = 16; b[5] = 0x9000; b[6] = 7; b[7] = 100;
  b[8] = 200; b[9] = 4; b[10] = 0xFFF; b[11] = -1;
  nsent = 0;
  CHECK (wimp_event (User_Message, b) == 0 && nsent == 1, "a paste: answered");
  CHECK (sent[0][4] == 1 && sent[0][3] == 41 && sent[0][10] == 0xFFF && sent[0][9] == 14
         && sent[0][5] == 0x9000 && sent[0][6] == 7 && sent_to[0] == 0x5678
         && sent_reason[0] == 18 && strcmp ((const char *) &sent[0][11], "Clipboard") == 0,
         "with Message_DataSave: text, 14 bytes, to where it asked, recorded");
  /* it takes it by RAM, 8 bytes at a time */
  {
    int save_ref = sent[0][2];
    memset (b, 0, sizeof b);
    b[0] = 28; b[1] = 0x5678; b[2] = 42; b[3] = save_ref; b[4] = 6;
    b[5] = (int) (intptr_t) ram; b[6] = 8;
    memset (ram, 0, sizeof ram);
    nsent = 0;
    wimp_event (User_Message_Recorded, b);
    CHECK (nsent == 1 && sent[0][4] == 7 && sent[0][6] == 8 && sent[0][3] == 42
           && sent_reason[0] == 18 && memcmp (ram, "Hello, R", 8) == 0,
           "RAMFetch: the first 8 bytes, RAMTransmit recorded (it'll fetch again)");
    b[2] = 43; b[3] = sent[0][2];
    b[5] = (int) (intptr_t) (ram + 8);
    nsent = 0;
    wimp_event (User_Message_Recorded, b);
    CHECK (nsent == 1 && sent[0][6] == 6 && sent_reason[0] == 17
           && memcmp (ram, "Hello, RISC OS", 14) == 0,
           "then the last 6, RAMTransmit not recorded: all of it");
    b[2] = 44;
    nsent = 0;
    wimp_event (User_Message_Recorded, b);
    CHECK (nsent == 0, "a RAMFetch after the end: not ours any more");
  }
  /* a RAMFetch for no bytes ends it (not fetch, transmit 0, fetch ...) */
  memset (b, 0, sizeof b);
  b[0] = 52; b[1] = 0x5678; b[2] = 45; b[4] = 16; b[9] = 4; b[10] = 0xFFF; b[11] = -1;
  nsent = 0;
  wimp_event (User_Message, b);
  {
    int save_ref = sent[0][2];
    memset (b, 0, sizeof b);
    b[0] = 28; b[1] = 0x5678; b[2] = 46; b[3] = save_ref; b[4] = 6;
    b[5] = (int) (intptr_t) ram; b[6] = 0;
    nsent = 0;
    wimp_event (User_Message_Recorded, b);
    CHECK (nsent == 1 && sent[0][4] == 7 && sent[0][6] == 0 && sent_reason[0] == 17,
           "a RAMFetch of 0 bytes: RAMTransmit of 0, not recorded: the end");
    b[2] = 47; b[3] = sent[0][2];
    nsent = 0;
    wimp_event (User_Message_Recorded, b);
    CHECK (nsent == 0, "and no more after it");
  }
  /* or by a file it names */
  memset (b, 0, sizeof b);
  b[0] = 52; b[1] = 0x5679; b[2] = 51; b[4] = 16; b[9] = 4; b[10] = 0xFFF; b[11] = -1;
  nsent = 0;
  wimp_event (User_Message, b);
  {
    int save_ref = sent[0][2];
    memset (b, 0, sizeof b);
    b[0] = 64; b[1] = 0x5679; b[2] = 52; b[3] = save_ref; b[4] = 2; b[9] = -1; b[10] = 0xFFF;
    strcpy ((char *) &b[11], "<Wimp$Scrap>");
    nsent = 0;
    wimp_event (User_Message, b);
    CHECK (file_len == 14 && memcmp (file_data, "Hello, RISC OS", 14) == 0
           && file_type == 0xFFF && strcmp (file_name, "<Wimp$Scrap>") == 0,
           "DataSaveAck: saved to the file it named, as text");
    CHECK (nsent == 1 && sent[0][4] == 3 && sent[0][3] == 52 && sent[0][9] == 14
           && sent_to[0] == 0x5679 && strcmp ((const char *) &sent[0][11], "<Wimp$Scrap>") == 0,
           "then Message_DataLoad to it");
    /* it doesn't load it: the DataLoad comes back, the scrap file goes */
    memcpy (b, sent[0], sizeof sent[0]);
    file_deleted = 0;
    wimp_event (User_Message_Acknowledge, b);
    CHECK (file_deleted == 1, "the DataLoad came back: the scrap file deleted");
  }
  /* the client pastes while the clipboard is the client's own */
  clip_events = SERVER_CLIP_WANT_TEXT;
  clip_puts = 0;
  nsent = 0;
  wimp_tick ();
  CHECK (clip_puts == 1 && clip_put_len == 14 && nsent == 0,
         "the client pastes its own text: given straight back, nothing asked of others");
  /* another task copies: the server is told */
  memset (b, 0, sizeof b);
  b[0] = 24; b[1] = 0x7777; b[2] = 60; b[4] = 15; b[5] = 4;
  wimp_event (User_Message, b);
  CHECK (clip_offers == 1 && clip_offer_last == 1, "another task claimed the clipboard: offered");
  memset (b, 0, sizeof b);
  b[0] = 52; b[1] = 0x5678; b[2] = 61; b[4] = 16; b[9] = 4; b[10] = 0xFFF; b[11] = -1;
  nsent = 0;
  wimp_event (User_Message, b);
  CHECK (nsent == 0, "a paste after that isn't ours to answer");
  /* the client pastes: we ask for text, it saves to <Wimp$Scrap> */
  clip_events = SERVER_CLIP_WANT_TEXT;
  clip_puts = 0;
  nsent = 0;
  wimp_tick ();
  CHECK (nsent == 1 && sent[0][4] == 16 && sent[0][9] == 4 && sent[0][10] == 0xFFF
         && sent[0][11] == -1 && sent_to[0] == 0 && sent[0][5] == -2 && sent[0][6] == 3
         && sent_reason[0] == 18,
         "the client pastes: Message_DataRequest broadcast recorded (text, to our icon)");
  {
    int req_ref = sent[0][2], ack;
    memset (b, 0, sizeof b);
    b[0] = 56; b[1] = 0x7777; b[2] = 62; b[3] = req_ref; b[4] = 1; b[9] = 9; b[10] = 0xFFF;
    strcpy ((char *) &b[11], "TextFile");
    nsent = 0;
    CHECK (wimp_event (User_Message_Recorded, b) == 0 && nsent == 1 && sent[0][4] == 2
           && sent[0][3] == 62 && sent[0][9] == -1 && sent_to[0] == 0x7777
           && strcmp ((const char *) &sent[0][11], "<Wimp$Scrap>") == 0,
           "its DataSave: DataSaveAck, to <Wimp$Scrap>, unsafe");
    ack = sent[0][2];
    memcpy (file_data, "From Edit", 9);
    file_len = 9;
    file_deleted = 0;
    memset (b, 0, sizeof b);
    b[0] = 64; b[1] = 0x7777; b[2] = 63; b[3] = ack; b[4] = 3; b[9] = 9; b[10] = 0xFFF;
    strcpy ((char *) &b[11], "<Wimp$Scrap>");
    nsent = 0;
    wimp_event (User_Message_Recorded, b);
    CHECK (clip_puts == 1 && clip_put_len == 9 && strcmp (clip_put_text, "From Edit") == 0,
           "its DataLoad: the text to the client");
    CHECK (file_deleted == 1 && nsent == 1 && sent[0][4] == 4 && sent[0][3] == 63,
           "the scrap file deleted, DataLoadAck sent");
  }
  /* nobody has the clipboard any more: the request comes back */
  clip_events = SERVER_CLIP_WANT_TEXT;
  clip_puts = 0;
  nsent = 0;
  wimp_tick ();
  memcpy (b, sent[0], sizeof sent[0]);
  wimp_event (User_Message_Acknowledge, b);
  CHECK (clip_puts == 1 && clip_put_len == -1, "a DataRequest nobody answered: failed at once");
  /* nobody answers (but it doesn't come back either) */
  clip_events = SERVER_CLIP_WANT_TEXT;
  clip_puts = 0;
  wimp_tick ();
  now += 150;
  wimp_tick ();
  CHECK (clip_puts == 0, "no answer yet after 1.5 s: still waiting");
  now += 60;
  wimp_tick ();
  CHECK (clip_puts == 1 && clip_put_len == -1, "after 2 s: nothing for the client");
  /* a second paste while the first is being fetched: the server failed the
     first itself, so nothing more for it; the second is asked for */
  clip_events = SERVER_CLIP_WANT_TEXT;
  wimp_tick ();
  clip_events = SERVER_CLIP_WANT_TEXT;
  clip_puts = 0;
  nsent = 0;
  wimp_tick ();
  CHECK (clip_puts == 0 && nsent == 1 && sent[0][4] == 16,
         "a paste while one is being fetched: asked for again, no failure for it");
  now += 250;
  wimp_tick ();
  /* something other than text */
  clip_events = SERVER_CLIP_WANT_TEXT;
  clip_puts = 0;
  nsent = 0;
  wimp_tick ();
  {
    int req_ref = sent[0][2];
    memset (b, 0, sizeof b);
    b[0] = 56; b[1] = 0x7777; b[2] = 70; b[3] = req_ref; b[4] = 1; b[9] = 99; b[10] = 0xAFF;
    nsent = 0;
    wimp_event (User_Message_Recorded, b);
    CHECK (clip_puts == 1 && clip_put_len == -1 && nsent == 0,
           "a Draw file offered: nothing for the client, not taken");
  }
  {
    int i, has15 = 0, has16 = 0, has6 = 0, hasprequit = 0;
    for (i = 0; init_msgs[i]; i++)
      {
        has15 |= init_msgs[i] == 15;
        has16 |= init_msgs[i] == 16;
        has6 |= init_msgs[i] == 6;
        hasprequit |= init_msgs[i] == 8;
      }
    CHECK (has15 && has16 && has6 && hasprequit,
           "Wimp_Initialise's list: PreQuit and the clipboard's messages");
  }
  clip_offer_last = -1;
  wimp_close ();
  CHECK (clip_offer_last == 0, "quitting: no more RISC OS text offered to the client");

  remove (settings);
  remove (log);
  rmdir (dir);
  return fake_done ("RDPServer desktop front end (fake RISC OS)");
}
