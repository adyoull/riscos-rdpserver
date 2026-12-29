/* RDPServer module: how the desktop front end talks to it.

   The module has no SWIs, *commands or service call numbers of its own
   (nothing to allocate), like UnixLib's PThreadTicker: the front end
   finds it with OS_Module 18 ("RDPServer"), which gives the module's
   address and its workspace, and reads the table that follows the module
   header at &34. Each entry is called from USR mode as an ordinary
   function (arguments in R0-R3, result in R0, R4-R11 and SP kept) with
   R12 = the workspace; it goes into SVC mode itself, so the module's
   callback can't run in the middle of it.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#ifndef RDPS_MODAPI_H
#define RDPS_MODAPI_H

#include "../server.h"

#define RDPS_MOD_TITLE "RDPServer"
#define RDPS_MOD_MAGIC 0x73504452u        /* "RDPs" */
#define RDPS_MOD_INTERFACE 9  /* 7: SET_VERBOSE; 8: WORKERS; 9: CLIP */
#define RDPS_MOD_TABLE 0x34

/* The entries, in the table's order. */
enum
{
  RDPS_MOD_ATTACH,        /* int (int task): 0, or 1 if another task has it */
  RDPS_MOD_DETACH,        /* void (int keep): stops the server too, unless
                             keep: then it carries on without a front end
                             (the desktop is shutting down: a client can
                             still use it, to click Restart) */
  RDPS_MOD_SET_FILE,      /* int (const char *path, const char *data, int len):
                             a file libxrdp reads, held in memory; data NULL
                             forgets it */
  RDPS_MOD_START,         /* int (const rdps_mod_options *): 0, or 1 (see
                             the messages) */
  RDPS_MOD_STOP,          /* void (void) */
  RDPS_MOD_DISCONNECT,    /* void (void): drops the client at once */
  RDPS_MOD_RELOAD_LOGINS, /* int (void): after SET_FILE of the logins file */
  RDPS_MOD_STATUS,        /* int (rdps_mod_status *) */
  RDPS_MOD_MESSAGES,      /* int (unsigned *seq, char *buf, int size): the
                             lines after *seq, each "<tag> <text>\n" (tag s:
                             the server's, x: libxrdp's log); returns the
                             bytes written, updates *seq */
  RDPS_MOD_SET_MUTE,      /* int (int on): mute this computer while a client
                             listens, from now */
  RDPS_MOD_SET_REQUIRE_TLS, /* int (int on): refuse clients that don't use
                             TLS, from the next one */
  RDPS_MOD_SET_SOUND,     /* int (int on): send this computer's sound to the
                             client; off stops it now, on is from the next
                             client */
  RDPS_MOD_SET_VERBOSE,   /* int (int on): the detailed log, from now */
  RDPS_MOD_WORKERS,       /* int (int op, int n, rdps_mod_workers *): the
                             threads on MWC's worker cores (tiles.h), op
                             RDPS_WORKERS_* */
  RDPS_MOD_CLIP,          /* int (int op, int a, int b): the clipboard
                             (server.h's server_clip_*), op RDPS_CLIP_* */
  RDPS_MOD_ENTRIES
};
/* The same as a number, for the front end's interface tag (modclient.c) */
#define RDPS_MOD_ENTRIES_N 15
typedef char rdps_mod_entries_n_check[RDPS_MOD_ENTRIES == RDPS_MOD_ENTRIES_N ? 1 : -1];

typedef struct
{
  unsigned magic, version, entries;
  unsigned offset[RDPS_MOD_ENTRIES];      /* from the module's start */
} rdps_mod_table;

/* What RDPS_MOD_START needs (copied: the front end's memory is only
   there while it's paged in). */
typedef struct
{
  char port[8];
  char address[64];
  char ini[256];            /* path of xrdp.ini, as given to SET_FILE */
  char logins[256];         /* path of the logins file, likewise */
  unsigned interval_cs, idle_interval_cs, handshake_cs;
  int rows_per_scan;
  int verbose;
  int mute_local;           /* silence this computer while a client listens */
  int require_tls;          /* refuse clients that don't use TLS (interface 3) */
  int send_sound;           /* send the sound to the client (interface 5) */
} rdps_mod_options;

/* RDPS_MOD_WORKERS's ops. QUERY fills in the rdps_mod_workers (count 0:
   none; MWC isn't loaded, RDPServer$Workers is 0, or they're running);
   the front end makes that many MWC threads (MWC_ThreadCreate: entry,
   arg[i], a stack of its own; MWC's SWIs are at swi_base), then STARTED
   with how many it made. To end them: STOP, then wait for them to finish
   (MWC_ThreadInfo; MWC_Kill if one doesn't), MWC_ThreadFree, then GONE. */
enum { RDPS_WORKERS_QUERY, RDPS_WORKERS_STARTED, RDPS_WORKERS_STOP, RDPS_WORKERS_GONE };
#define RDPS_WORKERS_MAX 3
typedef struct
{
  int count;
  unsigned entry;                   /* the threads' entry (module code) */
  unsigned arg[RDPS_WORKERS_MAX];   /* each one's argument (its r0) */
  unsigned swi_base;                /* MWC's SWI chunk */
} rdps_mod_workers;

/* RDPS_MOD_CLIP's ops: POLL () returns SERVER_CLIP_* bits; GET (char
   *buf, int size) copies the client's text, returns its length; OFFER
   (int elsewhere); PUT (const char *text or 0, int len). */
enum { RDPS_CLIP_POLL, RDPS_CLIP_GET, RDPS_CLIP_OFFER, RDPS_CLIP_PUT };

typedef struct
{
  server_status st;
  int errorbox_open;        /* a Wimp error box is open */
  unsigned callbacks;       /* times the callback ran the server */
  unsigned errorbox_steps;  /* times it ran from inside an error box */
  unsigned heap_bytes;      /* the module's dynamic area */
  int dead;                 /* the server stopped for good (see the log) */
} rdps_mod_status;

#endif
