/* RDPServer module: the server as a relocatable module.

   Why a module: a Wimp task gets no time while another program holds the
   desktop, and none at all while a Wimp error box is open (the Wimp stops
   multitasking until it's answered: Wimp source s/Wimp07, "pollit"). A
   module's code is always there, so the server can run whatever task is
   paged in:

   - normally from a transient callback, added every 2 cs by an
     OS_CallEvery ticker (the Wimp lets callbacks run when it's idle:
     s/Wimp03 "triggercallbacks"; and they run whenever a program returns
     to USR mode);
   - while an error box is open (Service_WimpReportError &57, R0 1 opening,
     0 closing: s/Wimp07), from ByteV: the error box's loop calls OS_Byte
     &81 with R1 = R2 = 0 on every pass (pollit), in SVC mode, where
     callbacks never run.

   Either way the server runs in its thread (srvthread.h, coro.h): on its
   own stack, until it next waits. The front end (the !RDPServer task)
   uses the entries in modapi.h.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include <stdint.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <string.h>
#include <kernel.h>
#include <swis.h>

#include "modapi.h"
#include "modrt.h"
#include "../platform.h"
#include "../server.h"
#include "../srvthread.h"
#include "../tiles.h"

/* header.s */
extern void mod_ticker_veneer (void);
extern void mod_callback_veneer (void);
extern void mod_bytev_veneer (void);
extern void mod_wordv_veneer (void);   /* RISC OS's pointer shapes (ptrcap.c) */
extern volatile int mod_errorbox_open;   /* read by the ByteV veneer */

#define ByteV 6
#define WordV 7
#define STACK_BYTES (512 * 1024)
/* The heap's most (logical address space RISC OS keeps for it): the copy
   of the screen and the login page are areas of their own (heap.c), so
   the heap holds libxrdp's and the server's small things, under 3 MB with
   a 4K screen. */
#define HEAP_MAX (32 * 1024 * 1024)
#define TICKER_CS 1                       /* OS_CallEvery: every 2 cs */

static struct
{
  int *private_word;
  int ticker, bytev, wordv;               /* installed */
  volatile int callback_pending;
  volatile int driving;                   /* running the thread: no nesting */
  uintptr_t driving_sp;                   /* the SVC sp where that began */
  unsigned driving_since;                 /* and when (cs) */
  int waiting_said;                       /* "waiting" logged for this turn */
  int started;                            /* mod_start succeeded, no stop since */
  int restart;                            /* start again (the thread was lost) */
  int stop_due;                           /* the front end went during a run: stop at the next */
  int orphan;                             /* left serving at a desktop shutdown */
  unsigned lost;
  int attached_task;                      /* the front end, or 0 */
  int dead;
  void *stack;
  unsigned callbacks, errorbox_steps;
  server_options opt;                     /* what the server runs with */
  rdps_mod_options mopt;
} m;

volatile int mod_errorbox_open;

/* --- messages for the front end ------------------------------------------- */

#define RING 96
#define LINE 200
static struct
{
  unsigned seq;                           /* number of the newest line */
  char line[RING][LINE];                  /* "<tag> <text>" */
} ring;

void
rdps_console_line (char tag, const char *text)
{
  char *l;
  size_t n;
  ring.seq++;
  l = ring.line[ring.seq % RING];
  l[0] = tag;
  l[1] = ' ';
  n = strlen (text);
  if (n > LINE - 3)
    n = LINE - 3;
  memcpy (l + 2, text, n);
  l[2 + n] = 0;
}

static void
say_hook (const char *line)
{
  rdps_console_line ('s', line);
}

int
mod_messages (unsigned *seq, char *buf, int size)
{
  int used = 0;
  unsigned s = *seq;
  if (size <= 0)
    return 0;
  if (ring.seq - s > RING)
    {
      used = rdps_snprintf_buf (buf, (size_t) size, "s (%u lines missed)\n",
                                ring.seq - s - RING);
      if (used >= size)
        return 0;
      s = ring.seq - RING;
    }
  while (s != ring.seq)
    {
      const char *l = ring.line[(s + 1) % RING];
      size_t n = strlen (l);
      if ((int) (used + n + 2) > size)
        break;
      memcpy (buf + used, l, n);
      used += (int) n;
      buf[used++] = '\n';
      s++;
    }
  buf[used < size ? used : size - 1] = 0;
  *seq = s;
  return used;
}

/* --- running the server --------------------------------------------------- */

/* The thread can be run from here (SVC mode): not already running it.
   One that is shows as m.driving set with its frames on the SVC stack
   below driving_sp, so anything that runs meanwhile (an interrupt, a SWI
   it makes) has sp below that. If m.driving is set but sp isn't below
   it, the run that set it has gone: its frames were thrown away (a
   program was stopped while the thread ran in its time, and the stop
   unwound the SVC stack too) and the thread will never yield back to
   it. A transient callback that stops the current task (Alt-Break on a
   runaway program) can come inside the thread, which runs in USR mode:
   then the server starts again. */
static uintptr_t
svc_sp (void)
{
  uintptr_t sp;
  __asm__ volatile ("mov %0, sp" : "=r" (sp));
  return sp;
}

static void
lost (void)
{
  /* Anything nested in the clean-up below sees a run in progress here,
     not another loss. */
  m.driving = 1;
  m.driving_sp = svc_sp ();
  m.driving_since = plat_time_cs ();
  m.lost++;
  rdps_console_line ('s', "the server was lost (a program was stopped in the "
                     "middle of the server's turn): starting it again");
  {
    /* The client's connection is cut, not closed: a reset, with no
       disconnect, is a broken connection to the client, which may then
       connect again by itself with its auto-reconnect cookie. */
    extern int rdps_socket_is_ours (int fd);
    int sck = server_client_socket ();
    if (sck >= 0 && rdps_socket_is_ours (sck))   /* not another program's by now */
      {
        struct linger l;
        l.l_onoff = 1;
        l.l_linger = 0;
        setsockopt (sck, SOL_SOCKET, SO_LINGER, &l, sizeof l);
      }
  }
  rdps_thread_reset ();
  plat_neon_reset ();              /* thrown away between enter and leave */
  rdps_close_all_sockets ();
  plat_click_finish ();
  m.driving = 0;
  m.waiting_said = 0;
  if (rdps_thread_init (m.stack, STACK_BYTES) != 0)
    {
      m.dead = 1;
      return;
    }
  m.restart = m.started && !m.stop_due;
}

static int
take (void)
{
  uintptr_t sp = svc_sp ();
  if (m.dead)
    return 0;
  if (m.driving)
    {
      /* Inside a run (deeper on the SVC stack): no nesting, however long
         it takes. Something has come in the middle of the thread's turn
         and is still running there (a transient callback on a return to
         USR mode, which may run a whole single-tasking program, an error
         box and all): the turn is still there under it, and comes back
         when that ends. Starting the server again meanwhile would put a
         new thread on the stack the old one's frames are on, and when the
         old one came back it would run on rubbish (0.2 on the ARMX6, 28
         Dec 2026: an abort in _swix after minutes of a test program and
         its error box, run from a callback inside the thread). So the
         server waits. Only a turn that has gone (sp not below where it
         began: its frames were thrown away) is lost. */
      if (sp < m.driving_sp)
        {
          if (!m.waiting_said && (int) (plat_time_cs () - m.driving_since) >= 500)
            {
              m.waiting_said = 1;
              rdps_console_line ('s', "the server is waiting: something is running in "
                                 "the middle of its turn");
            }
          return 0;
        }
      lost ();
      if (m.dead)
        return 0;
    }
  m.driving = 1;
  m.driving_sp = sp;
  m.driving_since = plat_time_cs ();
  return 1;
}

static void
give (void)
{
  if (m.waiting_said)
    rdps_console_line ('s', "the server's turn came back: going on");
  m.waiting_said = 0;
  m.driving = 0;
}

static void add_callback (void);

static void
drive (void)
{
  if (!take ())
    return;
  if (m.stop_due)
    {
      m.stop_due = 0;
      m.restart = 0;
      rdps_cmd_stop ();
      m.started = 0;
    }
  if (m.restart)
    {
      m.restart = 0;
      if (rdps_cmd_start (&m.opt) != 0)
        m.started = 0;
    }
  if (rdps_thread_due (plat_time_cs ()))
    rdps_thread_run ();
  give ();
}

/* Asks for the callback, if one isn't on its way. From the ticker
   (interrupts off) and from drive() (interrupts on): the check and the
   request are made with interrupts off, so the ticker can't slip in
   between and ask too (two on the chain, and finalisation would remove
   only one). */
static void
add_callback (void)
{
  int r[10];
  unsigned psr;
  __asm__ volatile ("mrs %0, cpsr\n\torr r0, %0, #0x80\n\tmsr cpsr_c, r0"
                    : "=r" (psr) : : "r0", "memory");
  if (!m.callback_pending && !m.dead)
    {
      memset (r, 0, sizeof r);
      r[0] = (int) mod_callback_veneer;
      r[1] = (int) m.private_word;
      if (rdps_swi (OS_AddCallBack, r) == NULL)
        m.callback_pending = 1;
    }
  __asm__ volatile ("msr cpsr_c, %0" : : "r" (psr) : "memory");
}

/* The ticker (SVC mode, interrupts off): ask for a callback if one isn't
   already on its way. */
void
mod_ticker (void)
{
  add_callback ();
}

/* The callback (SVC mode, interrupts on). */
void
mod_callback (void)
{
  m.callback_pending = 0;
  if (!m.driving && rdps_thread_due (plat_time_cs ()))
    m.callbacks++;
  drive ();
}

/* ByteV, OS_Byte &81 with R1 = R2 = 0 while an error box is open (SVC
   mode, interrupts turned on by the veneer). */
void
mod_bytev (void)
{
  if (!mod_errorbox_open)
    return;
  if (rdps_thread_due (plat_time_cs ()))
    m.errorbox_steps++;
  drive ();
}

/* Service_PreReset: RISC OS is about to reset (Restart after a shutdown,
   say). The client is sent a page saying so, then the connection is
   closed as if the network had gone (no Disconnect: then the client
   reconnects by itself once the computer is back, if RDPServer starts
   with it). The server's turns are run here, up to a second (or 3000
   turns, in case the clock isn't running), until the page has gone to
   the network stack and our side of the connection is shut after it
   (that it then reaches the client depends on the network driver: it
   may already have stopped for the reset). Not claimed. */
static void
prereset (void)
{
  unsigned t0, cpsr;
  int turns, done = 0;
  if (!m.started || m.dead)
    return;
  /* Only from SVC mode with interrupts on (OS_Reset from a program):
     anything else (from an interrupt, say) and the server isn't run,
     only the connection closed. Likewise if the server is in the middle
     of a turn (a reset from inside one: Break from the client). */
  __asm__ volatile ("mrs %0, cpsr" : "=r" (cpsr));
  if ((cpsr & 0x1F) != 0x13 || (cpsr & 0x80) || !take ())
    {
      rdps_close_all_sockets ();
      return;
    }
  rdps_cmd_restarting ();
  give ();
  t0 = plat_time_cs ();
  for (turns = 0; turns < 3000 && !done && (int) (plat_time_cs () - t0) < 100; turns++)
    {
      if (!take ())
        break;
      rdps_thread_run ();
      done = rdps_cmd_restart_done ();
      give ();
    }
  rdps_close_all_sockets ();
  plat_click_finish ();
  plat_set_clients (0);
}

void
mod_service (int r0, int service, int r2)
{
  if (service == 0x45)          /* Service_PreReset */
    prereset ();
  else if (service == 0x80)     /* Service_ShutdownComplete: the Restart box is up */
    {
      if (m.started && !m.dead)
        {
          rdps_cmd_shutdown_complete ();
          rdps_console_line ('s', "the desktop has shut down: a click from the client "
                             "(Restart) gets the restarting page first");
        }
    }
  else if (service == 0x57)     /* Service_WimpReportError: 1 opening, 0 closing */
    mod_errorbox_open = r0 != 0;
  else if (service == 0x53 && r0 == 0 && r2 != 0 && r2 == m.attached_task)
    {
      /* Service_WimpCloseDown for the front end: it has gone (perhaps
         without detaching), so stop serving. */
      if (take ())
        {
          rdps_cmd_stop ();
          m.started = 0;
          m.restart = 0;
          give ();
        }
      else
        {
          /* a run is in progress (deeper on the SVC stack, or the thread
             was lost there): stop at the next, and don't start again */
          m.stop_due = 1;
          m.restart = 0;
        }
      /* and its threads (MWC ends them with it) */
      if (rdps_tiles_cb && rdps_tiles_cb->live)
        tiles_stop (rdps_tiles_cb);
      m.attached_task = 0;
    }
}

void
rdps_fatal (const char *why)
{
  rdps_console_line ('s', why);
  m.dead = 1;
  plat_sound_stop ();              /* SharedSound mustn't call into a dead module */
  rdps_close_all_sockets ();
  plat_click_finish ();
  plat_set_clients (0);
  for (;;)
    {
      extern void co_yield (void);
      extern int co_inside (void);
      if (!co_inside ())
        {
          static const struct { int n; char s[40]; } e =
            { 0x1e6, "RDPServer: the server stopped" };
          int r[10];
          memset (r, 0, sizeof r);
          r[0] = (int) &e;
          rdps_swi (OS_GenerateError, r);
          return;
        }
      co_yield ();   /* never resumed again: dead */
    }
}

/* --- the front end's entries (modapi.h; SVC mode) ------------------------- */

/* The Wimp task is still there (TaskManager_TaskNameFromHandle fails if
   not). */
int
rdps_task_alive (int task)
{
  int r[10];
  if (!task)
    return 0;
  memset (r, 0, sizeof r);
  r[0] = task;
  return rdps_swi (TaskManager_TaskNameFromHandle, r) == NULL;
}

int
rdps_attached_task (void)
{
  return m.attached_task;
}

void mod_stop (void);

int
mod_attach (int task)
{
  if (m.attached_task && m.attached_task != task)
    {
      /* Still there? (TaskManager_TaskNameFromHandle fails if not.) */
      int r[10];
      memset (r, 0, sizeof r);
      r[0] = m.attached_task;
      if (rdps_swi (TaskManager_TaskNameFromHandle, r) == NULL)
        return 1;
    }
  if (m.orphan)
    {
      /* left serving by a front end at a shutdown: this one takes over,
         and starts the server afresh */
      mod_stop ();
      m.orphan = 0;
    }
  m.attached_task = task;
  return 0;
}

void
mod_stop (void)
{
  if (!take ())
    return;
  rdps_cmd_stop ();
  m.started = 0;
  m.restart = 0;
  give ();
}

void
mod_detach (int keep)
{
  if (keep && m.started)
    {
      /* The desktop is shutting down: serve on with no front end, so a
         client can still see the screen and click Restart. */
      m.orphan = 1;
      rdps_console_line ('s', "the desktop is shutting down: serving on with no "
                         "!RDPServer, so a client can restart this computer");
    }
  else
    mod_stop ();
  /* its threads aren't to be used now (if it didn't end them itself:
     they go with its task) */
  if (rdps_tiles_cb && rdps_tiles_cb->live)
    tiles_stop (rdps_tiles_cb);
  m.attached_task = 0;
}

int
mod_set_file (const char *path, const char *data, int len)
{
  if (!path || len < 0)
    return -1;
  return rdps_memfs_set (path, data, (size_t) len);
}

int
mod_start (const rdps_mod_options *o)
{
  int r;
  if (!take ())
    return 1;
  m.started = 0;
  m.restart = 0;
  m.stop_due = 0;
  m.mopt = *o;
  m.mopt.port[sizeof m.mopt.port - 1] = 0;
  m.mopt.address[sizeof m.mopt.address - 1] = 0;
  m.mopt.ini[sizeof m.mopt.ini - 1] = 0;
  m.mopt.logins[sizeof m.mopt.logins - 1] = 0;
  memset (&m.opt, 0, sizeof m.opt);
  m.opt.port = m.mopt.port;
  m.opt.address = m.mopt.address;
  m.opt.ini = m.mopt.ini;
  m.opt.logins = m.mopt.logins;
  m.opt.interval_cs = m.mopt.interval_cs;   /* 0: the server's default */
  m.opt.idle_interval_cs = m.mopt.idle_interval_cs;
  m.opt.handshake_cs = m.mopt.handshake_cs;
  m.opt.rows_per_scan = m.mopt.rows_per_scan;
  m.opt.verbose = m.mopt.verbose;
  m.opt.mute_local = m.mopt.mute_local;
  m.opt.require_tls = m.mopt.require_tls;
  m.opt.send_sound = m.mopt.send_sound;
  m.opt.log_file = NULL;               /* libxrdp's log: to the messages */
  r = rdps_cmd_start (&m.opt);
  m.started = r == 0;
  give ();
  return r;
}

void
mod_disconnect (void)
{
  if (!take ())
    return;
  rdps_cmd_disconnect ();
  give ();
}

int
mod_reload_logins (void)
{
  int r;
  if (!take ())
    return -1;
  r = rdps_cmd_reload_logins ();
  give ();
  return r;
}

int
mod_set_mute (int on)
{
  int r;
  m.mopt.mute_local = on != 0;
  m.opt.mute_local = on != 0;       /* for a restart */
  if (!take ())
    return -1;
  r = rdps_cmd_set_mute (on);
  give ();
  return r;
}

int
mod_set_sound (int on)
{
  int r;
  m.mopt.send_sound = on != 0;
  m.opt.send_sound = on != 0;       /* for a restart */
  if (!take ())
    return -1;
  r = rdps_cmd_set_sound (on);
  give ();
  return r;
}

/* The clipboard (RDPS_MOD_CLIP): clip.c's shared state only; what's due
   goes to the client in the server's next turn. The front end's buffer
   is paged in for the call. */
int
mod_clip (int op, int a, int b)
{
  int r = 0;
  if (!take ())
    return op == RDPS_CLIP_POLL ? 0 : -1;
  switch (op)
    {
    case RDPS_CLIP_POLL:
      r = server_clip_poll ();
      break;
    case RDPS_CLIP_GET:
      r = server_clip_get ((char *) a, b);
      break;
    case RDPS_CLIP_OFFER:
      server_clip_offer (a);
      break;
    case RDPS_CLIP_PUT:
      server_clip_put ((const char *) a, a ? b : -1);
      break;
    default:
      r = -1;
    }
  give ();
  return r;
}

/* Choices' "detailed log". */
int
mod_set_verbose (int on)
{
  int r;
  m.mopt.verbose = on != 0;
  m.opt.verbose = on != 0;          /* for a restart */
  if (!take ())
    return -1;
  r = rdps_cmd_set_verbose (on);
  give ();
  return r;
}

int
mod_set_require_tls (int on)
{
  int r;
  m.mopt.require_tls = on != 0;
  m.opt.require_tls = on != 0;      /* for a restart */
  if (!take ())
    return -1;
  r = rdps_cmd_set_require_tls (on);
  give ();
  return r;
}

int
mod_status (rdps_mod_status *s)
{
  memset (s, 0, sizeof *s);
  server_get_status (&s->st);
  s->st.listening = s->st.listening && rdps_thread_running ();
  s->errorbox_open = mod_errorbox_open;
  s->callbacks = m.callbacks;
  s->errorbox_steps = m.errorbox_steps;
  s->heap_bytes = (unsigned) rdps_heap_used ();
  s->dead = m.dead;
  return 0;
}

/* --- initialisation and finalisation -------------------------------------- */

static const struct { int n; char s[64]; } err_nomem =
  { 0x1e6, "RDPServer: not enough memory for its dynamic area" };
static const struct { int n; char s[64]; } err_inuse =
  { 0x1e6, "RDPServer is in use: quit !RDPServer first" };
static const struct { int n; char s[64]; } err_tidy =
  { 0x1e6, "RDPServer can't be moved while it runs" };

static void
remove_handlers (void)
{
  int r[10];
  if (m.ticker)
    {
      memset (r, 0, sizeof r);
      r[0] = (int) mod_ticker_veneer;
      r[1] = (int) m.private_word;
      rdps_swi (OS_RemoveTickerEvent, r);
      m.ticker = 0;
    }
  memset (r, 0, sizeof r);
  r[0] = (int) mod_callback_veneer;
  r[1] = (int) m.private_word;
  rdps_swi (OS_RemoveCallBack, r);
  m.callback_pending = 0;
  if (m.wordv)
    {
      memset (r, 0, sizeof r);
      r[0] = WordV;
      r[1] = (int) mod_wordv_veneer;
      r[2] = (int) m.private_word;
      rdps_swi (OS_Release, r);
      m.wordv = 0;
    }
  if (m.bytev)
    {
      memset (r, 0, sizeof r);
      r[0] = ByteV;
      r[1] = (int) mod_bytev_veneer;
      r[2] = (int) m.private_word;
      rdps_swi (OS_Release, r);
      m.bytev = 0;
    }
}

/* r12 on entry: the private word. Returns an error or NULL. */
const void *
mod_init (int *private_word)
{
  int r[10];
  memset (&m, 0, sizeof m);
  memset (&ring, 0, sizeof ring);
  mod_errorbox_open = 0;
  m.private_word = private_word;
  *private_word = (int) &m;               /* OS_Module 18 gives this as R4 */
  rdps_ctype_init ();
  /* (if RISC OS is short of address space: 16) */
  if (rdps_heap_init ("RDPServer", HEAP_MAX) != 0
      && rdps_heap_init ("RDPServer", 16 * 1024 * 1024) != 0)
    return &err_nomem;
  m.stack = malloc (STACK_BYTES);
  if (!m.stack || rdps_thread_init (m.stack, STACK_BYTES) != 0)
    {
      rdps_heap_final ();
      return &err_nomem;
    }
  server_set_message_hook (say_hook);

  memset (r, 0, sizeof r);
  r[0] = ByteV;
  r[1] = (int) mod_bytev_veneer;
  r[2] = (int) private_word;
  if (rdps_swi (OS_Claim, r) == NULL)
    m.bytev = 1;
  memset (r, 0, sizeof r);
  r[0] = WordV;
  r[1] = (int) mod_wordv_veneer;
  r[2] = (int) private_word;
  if (rdps_swi (OS_Claim, r) == NULL)
    m.wordv = 1;                /* (without it: the arrow, as before) */
  memset (r, 0, sizeof r);
  r[0] = TICKER_CS;
  r[1] = (int) mod_ticker_veneer;
  r[2] = (int) private_word;
  if (rdps_swi (OS_CallEvery, r) == NULL)
    m.ticker = 1;
  if (!m.ticker || !m.bytev)
    {
      remove_handlers ();
      rdps_heap_final ();
      return &err_nomem;
    }
  rdps_console_line ('s', "module started");
  return NULL;
}

/* fatal: R10 on entry (0 = RMTidy). */
const void *
mod_final (int fatal)
{
  if (!fatal)
    return &err_tidy;
  /* threads on MWC's cores may be in the module's code while their task
     (the front end) is there */
  if (rdps_tiles_cb && rdps_tiles_cb->live && rdps_task_alive (rdps_tiles_cb->owner))
    return &err_inuse;
  if (m.attached_task)
    {
      int r[10];
      memset (r, 0, sizeof r);
      r[0] = m.attached_task;
      if (rdps_swi (TaskManager_TaskNameFromHandle, r) == NULL)
        return &err_inuse;
    }
  if (take ())
    {
      rdps_cmd_stop ();
      m.started = 0;
      m.restart = 0;
      give ();
    }
  remove_handlers ();
  plat_sound_stop ();              /* (the server may not have stopped) */
  plat_click_finish ();
  plat_neon_stop ();
  rdps_close_all_sockets ();
  plat_set_clients (0);
  rdps_memfs_clear ();
  rdps_heap_final ();
  if (m.private_word)
    *m.private_word = 0;
  return NULL;
}
