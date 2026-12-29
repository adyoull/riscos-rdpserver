/* RDPServer: the desktop's side of the shared clipboard (wimpclip.c).
   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#ifndef RDPS_WIMPCLIP_H
#define RDPS_WIMPCLIP_H

/* After Wimp_Initialise and the icon bar icon. */
void wclip_init (int task, int bar_icon);
void wclip_close (void);
/* Each turn of the front end: what the server has for it. */
void wclip_tick (void);
/* A user message (17, 18): 1 if it was the clipboard's. */
int wclip_message (int reason, const int *block);
/* A message of ours came back unanswered (reason 19). */
void wclip_bounce (const int *block);
/* The messages it wants (for Wimp_Initialise's list): how many put. */
int wclip_messages (int *list, int n);

#endif
