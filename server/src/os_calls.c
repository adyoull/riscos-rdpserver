/* RDPServer: the parts of xrdp's os_calls interface (common/os_calls.h)
   that libxrdp and the common files it uses need, written for UnixLib
   (and any POSIX system, for the Linux test build). IPv4 only; no Unix
   domain or VSOCK sockets, no processes, no shared memory.

   What each call returns follows xrdp 0.10.8's os_calls.c.

   Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE). */
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <poll.h>
#include <time.h>
#include <sys/time.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <netdb.h>

#include "arch.h"
#include "os_calls.h"
#include "thread_calls.h"
#include "platform.h"
#include "srvthread.h"
#include "coro.h"

/* --- text output ---------------------------------------------------------- */

void
g_printf (const char *format, ...)
{
  va_list ap;
  va_start (ap, format);
  vfprintf (stdout, format, ap);
  va_end (ap);
}

void
g_sprintf (char *dest, const char *format, ...)
{
  va_list ap;
  va_start (ap, format);
  vsprintf (dest, format, ap);
  va_end (ap);
}

int
g_snprintf (char *dest, int len, const char *format, ...)
{
  int n;
  va_list ap;
  va_start (ap, format);
  n = vsnprintf (dest, (size_t) len, format, ap);
  va_end (ap);
  return n;
}

void
g_writeln (const char *format, ...)
{
  va_list ap;
  va_start (ap, format);
  vfprintf (stdout, format, ap);
  va_end (ap);
  fputc ('\n', stdout);
}

char *
g_get_strerror (void)
{
  return strerror (errno);
}

/* --- sockets -------------------------------------------------------------- */

int
g_tcp_socket (void)
{
  int s = socket (AF_INET, SOCK_STREAM, 0);
  if (s >= 0)
    {
      int one = 1;
      setsockopt (s, IPPROTO_TCP, TCP_NODELAY, (char *) &one, sizeof one);
    }
  return s;
}

int
g_tcp4_socket (void)
{
  return g_tcp_socket ();
}

int
g_tcp6_socket (void)
{
  errno = EAFNOSUPPORT;
  return -1;
}

int
g_sck_local_socket (void)
{
  errno = EAFNOSUPPORT;
  return -1;
}

int
g_sck_vsock_socket (void)
{
  errno = EAFNOSUPPORT;
  return -1;
}

int
g_sck_set_reuseaddr (int sck)
{
  int one = 1;
  return setsockopt (sck, SOL_SOCKET, SO_REUSEADDR, (char *) &one, sizeof one);
}

void
g_sck_close (int sck)
{
  if (sck >= 0)
    close (sck);
}

int
g_sck_set_non_blocking (int sck)
{
  int f = fcntl (sck, F_GETFL, 0);
  if (f < 0)
    return -1;
  return fcntl (sck, F_SETFL, f | O_NONBLOCK) < 0 ? -1 : 0;
}

static int
fill_addr (struct sockaddr_in *sa, const char *port, const char *address)
{
  memset (sa, 0, sizeof *sa);
  sa->sin_family = AF_INET;
  sa->sin_port = htons ((unsigned short) atoi (port));
  if (address == NULL || address[0] == 0 || strcmp (address, "0.0.0.0") == 0)
    sa->sin_addr.s_addr = htonl (INADDR_ANY);
  else if (strcmp (address, "localhost") == 0)
    sa->sin_addr.s_addr = htonl (INADDR_LOOPBACK);
  else if (inet_aton (address, &sa->sin_addr) == 0)
    {
      struct hostent *h = gethostbyname (address);
      if (h == NULL || h->h_addrtype != AF_INET)
        return -1;
      memcpy (&sa->sin_addr, h->h_addr_list[0], 4);
    }
  return 0;
}

int
g_tcp_bind_address (int sck, const char *port, const char *address)
{
  struct sockaddr_in sa;
  if (fill_addr (&sa, port, address) != 0)
    return -1;
  return bind (sck, (struct sockaddr *) &sa, sizeof sa);
}

int
g_tcp4_bind_address (int sck, const char *port, const char *address)
{
  return g_tcp_bind_address (sck, port, address);
}

int
g_tcp6_bind_address (int sck, const char *port, const char *address)
{
  (void) sck; (void) port; (void) address;
  return -1;
}

int
g_sck_local_bind (int sck, const char *port)
{
  (void) sck; (void) port;
  return -1;
}

int
g_sck_vsock_bind_address (int sck, const char *port, const char *address)
{
  (void) sck; (void) port; (void) address;
  return -1;
}

int
g_tcp_connect (int sck, const char *address, const char *port)
{
  struct sockaddr_in sa;
  if (fill_addr (&sa, port, address) != 0)
    return -1;
  return connect (sck, (struct sockaddr *) &sa, sizeof sa);
}

int
g_sck_local_connect (int sck, const char *port)
{
  (void) sck; (void) port;
  return -1;
}

int
g_sck_listen (int sck)
{
  return listen (sck, 2);
}

/* The client's send buffer, as big as the stack allows (bytes; 0 if
   none could be set), and bytes sent in all: see srvthread.h. */
int rdps_sndbuf;
int rdps_sndbuf_want;          /* RDPServer$SendBuffer, bytes; 0: ours */
unsigned rdps_bytes_sent;

int
g_sck_accept (int sck)
{
  struct sockaddr_in sa;
  socklen_t len = sizeof sa;
  int s = accept (sck, (struct sockaddr *) &sa, &len);
  if (s >= 0)
    {
      /* A send buffer big enough for the Internet module to keep sending
         between turns, but not so big that a slow client ties up the
         stack's mbufs: they're shared by every socket, and when
         MbufManager runs out the stack stops altogether (a tester, 0.2-rc1
         with 256 KB: "I think mbufmanager ran out of space and networking
         stopped"). More waits in RDPServer's own memory (trans wait_s).
         Tried smaller until the stack takes it. */
      int sizes[] = { 64 * 1024, 64 * 1024, 32 * 1024 };
      size_t i;
      if (rdps_sndbuf_want > 0)
        sizes[0] = rdps_sndbuf_want;   /* for trying others: RDPServer$SendBuffer */
      rdps_sndbuf = 0;
      for (i = 0; i < sizeof sizes / sizeof sizes[0]; i++)
        if (setsockopt (s, SOL_SOCKET, SO_SNDBUF, (char *) &sizes[i],
                        sizeof sizes[i]) == 0)
          {
            rdps_sndbuf = sizes[i];
            break;
          }
    }
  return s;
}

int
g_sck_recv (int sck, void *ptr, unsigned int len, int flags)
{
  return (int) recv (sck, ptr, len, flags);
}

int
g_sck_send (int sck, const void *ptr, unsigned int len, int flags)
{
  int n = (int) send (sck, ptr, len, flags);
  if (n > 0)
    rdps_bytes_sent += (unsigned) n;
  return n;
}

int
g_sck_last_error_would_block (int sck)
{
  (void) sck;
  return errno == EWOULDBLOCK || errno == EAGAIN || errno == EINPROGRESS;
}

int
g_sck_socket_ok (int sck)
{
  int opt = 0;
  socklen_t len = sizeof opt;
  return getsockopt (sck, SOL_SOCKET, SO_ERROR, (char *) &opt, &len) == 0
         && opt == 0;
}

static int
poll_now (int sck, short events, int millis)
{
  struct pollfd p;
  if (sck < 0)
    return 0;
  p.fd = sck;
  p.events = events;
  p.revents = 0;
  return poll (&p, 1, millis) > 0 && (p.revents & (events | POLLHUP | POLLERR)) != 0;
}

/* Inside the server thread a wait never blocks: look, and if the socket
   isn't ready, let other programs run for a centisecond and look again
   (srvthread.h). libxrdp's waits are short (100 ms) and in loops that
   check is_term, so a dropped client or a stop ends them. */
static int
poll_one (int sck, short events, int millis)
{
  unsigned until;
  if (millis <= 0 || !co_inside ())
    {
#ifdef RDPS_MODULE
      millis = 0;   /* never wait in the module outside the thread */
#endif
      return poll_now (sck, events, millis);
    }
  until = plat_time_cs () + (unsigned) (millis + 9) / 10;
  for (;;)
    {
      if (poll_now (sck, events, 0))
        return 1;
      if ((int) (plat_time_cs () - until) >= 0 || rdps_thread_ending ())
        return 0;
      rdps_wait_cs (1);
    }
}

int
g_sck_can_send (int sck, int millis)
{
  return poll_one (sck, POLLOUT, millis);
}

int
g_sck_can_recv (int sck, int millis)
{
  return poll_one (sck, POLLIN, millis);
}

const char *
g_sck_get_peer_ip_address (int sck, char *ip, unsigned int bytes,
                           unsigned short *port)
{
  struct sockaddr_in sa;
  socklen_t len = sizeof sa;
  if (bytes == 0)
    return ip;
  ip[0] = 0;
  if (port)
    *port = 0;
  if (getpeername (sck, (struct sockaddr *) &sa, &len) == 0
      && sa.sin_family == AF_INET)
    {
      snprintf (ip, bytes, "%s", inet_ntoa (sa.sin_addr));
      if (port)
        *port = ntohs (sa.sin_port);
    }
  return ip;
}

const char *
g_sck_get_peer_description (int sck, char *desc, unsigned int bytes)
{
  char ip[32];
  unsigned short port;
  g_sck_get_peer_ip_address (sck, ip, sizeof ip, &port);
  if (bytes > 0)
    snprintf (desc, bytes, "%s:%u", ip[0] ? ip : "?", (unsigned) port);
  return desc;
}

/* --- time ----------------------------------------------------------------- */

void
g_sleep (int msecs)
{
  rdps_wait_cs ((unsigned) (msecs + 9) / 10);
}

int
g_time3 (void)
{
  struct timeval tp;
  gettimeofday (&tp, 0);
  return (int) ((tp.tv_sec * 1000) + (tp.tv_usec / 1000));
}

/* --- misc ----------------------------------------------------------------- */

/* Random bytes from /dev/urandom: on RISC OS, UnixLib serves it from the
   CryptRandom module. If that fails there is no safe fallback for keys
   and session randoms, so the program stops. */
void
g_random (char *data, int len)
{
  int fd = open ("/dev/urandom", O_RDONLY);
  int got = 0;
  if (fd >= 0)
    {
      while (got < len)
        {
          int n = (int) read (fd, data + got, (size_t) (len - got));
          if (n <= 0)
            break;
          got += n;
        }
      close (fd);
    }
  if (got != len)
    {
      fprintf (stderr, "RDPServer: no random numbers (/dev/urandom; on RISC OS "
               "the CryptRandom module)\n");
      exit (EXIT_FAILURE);
    }
}

int
g_abs (int i)
{
  return i < 0 ? -i : i;
}

int
g_memcmp (const void *s1, const void *s2, int len)
{
  return memcmp (s1, s2, (size_t) len);
}

char *
g_getenv (const char *name)
{
  return getenv (name);
}

int
g_getpid (void)
{
  return (int) getpid ();
}

/* --- files ---------------------------------------------------------------- */

int
g_file_open_ro (const char *file_name)
{
  return open (file_name, O_RDONLY);
}

int
g_file_close (int fd)
{
  return close (fd);
}

int
g_file_read (int fd, char *ptr, int len)
{
  return (int) read (fd, ptr, (size_t) len);
}

int
g_file_write (int fd, const char *ptr, int len)
{
  return (int) write (fd, ptr, (size_t) len);
}

int
g_file_seek (int fd, int offset)
{
  return (int) lseek (fd, offset, SEEK_SET);
}

int
g_file_set_cloexec (int fd, int status)
{
  (void) fd; (void) status;
  return 0;
}

int
g_chmod_hex (const char *filename, int flags)
{
  (void) filename; (void) flags;
  return 0;
}

int
g_file_readable (const char *filename)
{
  return access (filename, R_OK) == 0;
}

int
g_create_path (const char *path)
{
  (void) path;
  return 1;
}

int
g_file_delete (const char *filename)
{
  return unlink (filename) == 0;
}

int
g_file_get_size (const char *filename)
{
  struct stat st;
  if (stat (filename, &st) == 0)
    return (int) st.st_size;
  return -1;
}

/* --- memory kept out of swap (xrdp 0.10.7) ------------------------------------
   RISC OS doesn't page memory out, and the Linux test build doesn't need
   it: ordinary memory, cleared. With g_pagesize 0, libxrdp asks for no
   quota. (xrdp_sec clears itself before g_free_nonpaged, as upstream.) */

void *
g_malloc_nonpaged (size_t size)
{
  return calloc (1, size ? size : 1);
}

void
g_free_nonpaged (void *addr, size_t size)
{
  (void) size;
  free (addr);
}

size_t
g_pagesize (void)
{
  return 0;
}

void
g_request_nonpaged (unsigned int pagecount)
{
  (void) pagecount;
}

/* --- threads: there's only one --------------------------------------------- */

tbus
tc_get_threadid (void)
{
  return 0;
}
