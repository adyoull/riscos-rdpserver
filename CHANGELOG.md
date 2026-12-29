# Changelog

## RDPServer 0.3 (29 December 2026)

New
- The client showed a plain arrow for the pointer, never RISC OS's own.
  Now it gets the shape RISC OS is using, with its colours: the Wimp's
  pointers, the hourglass (turning), and none while RISC OS's pointer is
  off. The module watches shapes being defined (OS_Word 21 on WordV) and
  chosen (OS_Byte 106 on ByteV); a pointer set before RDPServer started
  is read from the Wimp's ptr_default sprite. Pointers larger than 32
  pixels go at half size. The login page keeps the arrow.
- There was no clipboard. Text can now be copied on either computer and
  pasted on the other, once logged in (the RDP clipboard channel). The
  front end claims RISC OS's clipboard for the client's text and fetches
  a RISC OS program's text when the client pastes. Text only, up to
  1 MB; RISC OS's Latin1 (with its own characters at &80-&9F) or UTF-8,
  as the alphabet is; line ends changed both ways. Clients that announce
  their clipboard again each time it's read (rdesktop), and RISC OS
  programs that take the clipboard back each time the client is told,
  are slowed to at most one exchange every few seconds. RDPClient shares
  the clipboard with `-r clipboard:active`.
- With MWC loaded, compressing the screen used one core while the
  others did nothing (about 81 ms for a whole 1920 x 1080 screen at
  32 bpp on a Pi 4). Now !RDPServer starts up to three threads on MWC's
  worker cores (`RDPServer$Workers`, 0 to 3) and the module compresses
  the screen's pieces on them and on the first core together; on a Pi 4
  a whole screen took 59 ms on one core and 21 ms on four. The pieces
  are still sent in order from the first core. If a thread doesn't
  finish a piece within 20 cs, the first core sends it itself and uses
  no threads until !RDPServer is run again. Without MWC nothing changes.
  At the first session the Log says how long a whole screen takes on one
  core and on all of them.
- New icons: a monitor showing two windows, with a green arrow across
  them while a client is connected. They have smooth edges, and
  `!Sprites11` has them at twice the size.

Fixed
- Running a newer !RDPServer while an older RDPServer module was still
  loaded (left by a !RDPServer that had been stopped without quitting)
  kept the old module, and the front end stayed on the icon bar with no
  server after saying so. Now !Run replaces an older module, and if it
  can't (another !RDPServer is using it), the front end says why and
  quits.
- An abort in the module ("abort on data transfer"), after something had
  run in the middle of the server's turn for more than 5 seconds, such
  as another program's work run from a callback, an error box and all:
  the module took the turn as lost and started the server again on the
  same stack, and when the turn came back it ran over the new one. Now
  the server waits for it ("the server is waiting: something is running
  in the middle of its turn" in the Log). Only a turn that has really
  gone (a program stopped with Alt-Break) starts the server again.
- RDPServer's memory never shrank: the "RDPServer" dynamic area grew to
  whatever a session needed (about 11 MB at 1920 x 1200, 34 MB at
  3840 x 2160, twice that with the login page shown) and kept it after
  the client had gone. Now the copy of the screen and the login page
  each get an area of their own ("RDPServer buffer"), removed as soon as
  they're not needed, and the "RDPServer" area grows 64 KB at a time
  and gives free memory back when a client goes and every 5 seconds:
  about 1.6 MB with no client and 2.6 MB with one, even at 3840 x 2160.
  Its most is 32 MB (16 MB if RISC OS can't give 32) instead of 128 MB.
  The Log's memory line says how much is the screen's and how much the
  rest.

Security
- Built on xrdp 0.10.8 (was 0.10.6.1), with the security fixes of xrdp
  0.10.7 and 0.10.8, several of them in the parts RDPServer uses
  (channel data, Standard RDP Security, the bitmap compressor, drawing
  orders). RDPServer's own salted-MAC change is dropped, as xrdp does
  it now; RDPClient's 32 bpp colour depth, which xrdp 0.10.8 refuses, is
  still taken.

Build
- The RISC OS program is linked with UnixLib 5.0.3.19 (was 5.0.3.6) and
  built with riscos-crossdev 1.20 (was 1.10); `.riscos-deps` names v1.21
  (the same UnixLib). `make UNIXLIB=<folder>` builds the program with
  another riscos-unixlib release. Pillow is needed for the icons.
- The module (version 0.43, interface 9) has two more entries, for the
  MWC threads and the clipboard; it needs the !RDPServer from the same
  zip.
- Copyright lines on all of RDPServer's own files.

Tests
- The emulated RISC OS models dynamic areas shrinking as RISC OS does,
  several areas, screens up to 4K, pointer definitions on WordV, and
  something running in the middle of the server's turn (the module test
  replays the abort above, and the old code aborts in it).
- The end-to-end tests copy and paste both ways with rdesktop and
  FreeRDP, refuse a 1.2 million character copy and check the next copy
  still arrives, check 200 copies on RISC OS in 10 s give only a few
  offers, and check the pointer's shapes reach the client.

## RDPServer 0.2 (21 October 2026)

The release: 0.2-rc3 with one fix and the code reorganised to be
easier to work on.

Fixed
- If !RDPServer quit (or the desktop closed it) while the module thought
  a turn of the server was still in progress, for example just after a
  program was stopped in the middle of one, the module didn't notice the
  front end had gone and could start the server again behind its back.
  It now stops at its next turn instead.

Removed
- `RDPServer$ThreadMode` and `RDPServer$ExtraTurns`, which were only for
  comparing with earlier versions.

Other
- README: screenshots of the login screen, Choices and Status windows.
- Code: the server (server.c, 2,700 lines) is split by job into
  srv_input.c, srv_session.c, srv_restart.c, srv_updates.c,
  srv_measure.c, srv_keepalive.c and srv_status.c, with srv.h for what
  they share, and a server turn is a sequence of named steps; the
  `RDPServer$` variables for trying other settings are listed in one
  place (tuning.c); the module's memory functions are in heap.c.
- Tests: the end-to-end tests of a client that stops reading no longer
  fail now and then (Linux may let the frozen client's receive buffer
  grow to 32 MB; the takeover check has a server of its own).

## RDPServer 0.2-rc3 (17 October 2026)

Reliability
- Connecting from Windows 11 made the module abort ("the server was
  lost"). libxrdp claimed a buffer for every fast-path PDU it sent, as
  big as the client says it takes (about 1.3 MB from FreeRDP, more from
  Windows 11), without checking the claim; in RISC OS's smaller memory it
  failed, and the mouse pointer was written through a null buffer. The
  buffer is now at most 128 KB (libxrdp patch 0009): the server's PDUs
  are far smaller, and smaller ones than the client takes are allowed.
- Running out of memory no longer aborts the module: it keeps a 1 MB
  block back while serving, given up when a small claim fails so that
  the claim succeeds; the session then ends with "out of memory" in the
  Log (saying whether RISC OS had no more to give or RDPServer reached
  its most), and no connections are taken until there's memory again.
- RDPServer's memory could grow to 48 MB, too little for the login page
  of a 4K screen (the page and a copy of it, 33 MB each): now 128 MB (48
  if RISC OS won't give that much address space). It only grows as
  needed. The Log says how much it has when a client comes up or gets
  the login screen; !Help has a "Memory" section.

Speed
- Converting the screen's pixels to the client's colours took about
  18 ms a whole 1920 x 1200 screen on a Pi 4 (21 ms to 16 bpp clients).
  In 32 bpp screen modes it's now done by NEON where the processor has
  it (3 and 4 ms), else by a simpler loop (8 and 10 ms), each only if at
  start-up it made exactly the same pixels as the general way, in both
  32 bpp pixel orders. The screen is read by NEON too where that's
  quicker than LDM 8. NEON runs in the module's own VFP context
  (VFPSupport), switched to around each scan and each tile and back at
  once, never across a moment when other programs run, so programs
  using VFP or NEON themselves aren't disturbed. The Log says which ways
  are used ("screen read by", "converting by"). *Set RDPServer$NEON 0
  not to use NEON; RDPServer$ScreenCopy 3 reads the screen by NEON
  whichever is quicker.
- Sound was choppy over Wi-Fi: it went as 16-bit stereo at the
  computer's own rate, about 1.5 Mbit/s at 48 kHz, in the same
  connection as the screen. It now goes at half the rate while that's
  still 22 kHz or more (44.1 kHz as 22.05, 48 as 24; each pair of
  samples averaged), half as much to send. A client that won't take the
  lower rate gets the full one; *Set RDPServer$SoundRate 0 always sends
  the full rate. The Log says both rates.

The Log
- The Log recorded every click, key, wheel event and network check, and
  figures every 5 seconds, all the time: about 200 KB an hour while a
  client was connected, and every click's position. That detail is now
  a Choices option, "Detailed log (for reporting problems)", off to
  start with, taking effect at once. Without it the Log keeps start-up,
  connections, logins, security, sound, memory and anything slow (5
  "slow" lines a server run). !Run no longer passes -v. libxrdp's own
  log (XrdpLog) keeps its few lines as each client connects.

Other
- The module is 0.31, its interface 7 (SET_VERBOSE added); the front
  end and module must match.

## RDPServer 0.2-rc2 (15 October 2026)

Security
- TLS 1.2 for clients that ask for it (Windows App, mstsc, FreeRDP and
  rdesktop all do by default), from Mbed TLS built into the module:
  ECDHE-RSA key exchange with ChaCha20-Poly1305, AES-GCM or AES-CBC.
  Clients that don't ask still get Standard RDP Security (RC4).
  - A self-signed certificate is made once from the server's key
    (Choices:RDPServer.key.pem and cert.pem); its SHA-1 and SHA-256
    fingerprints are in the Log and Status window, and !Help says how
    to check them against what a client shows.
  - Choices: "Only allow TLS connections (refuse RC4)", off to start
    with. A client that doesn't ask for TLS is then told the server
    requires it.
  - The Log says which security each client got.
- A login screen. Clients that can't send a user name and password
  (Windows' Remote Desktop Connection has no way to ask for one) were
  just turned away. Now a client without the right login gets a page
  drawn by RDPServer, with user name and password fields, instead of
  the desktop. Nothing of the RISC OS screen is read or sent, and
  nothing typed there reaches RISC OS, until the login is right. A
  wrong password pauses 3 s; after 5 tries, or 2 minutes, the client is
  disconnected. The page types with RISC OS's keyboard layout (UK, USA,
  Germany, France and the Netherlands built in). A password with
  accents set in Choices now matches what the client sends.

Connections
- After a lost connection (a client that went without closing it: a
  mode change on the client, or that computer sleeping), RDPServer
  still thought it was connected and refused every new connection. Now
  a new connection is held for a few seconds while the connected client
  is checked; if it doesn't answer, it's dropped and the new one comes
  in.
- Keep-alive for TLS clients that take it: a heartbeat every 5 s, so the
  client notices if this computer stops answering and reconnects by
  itself, and network checks, so a client that has silently gone is
  dropped. xrdp.ini keepalive=false turns it off.
- Networking could stop altogether: each client's socket asked for a
  256 KB send buffer, held in the network stack's shared mbufs, and a
  slow client could use them up (MbufManager). Now 64 KB; more waits in
  RDPServer's own memory. *Set RDPServer$SendBuffer chooses another size.
- A client that takes nothing for a minute (a RISC OS client whose
  program stopped) is disconnected, and a new connection takes its
  place.
- Shutting down the desktop from a client dropped the connection, so
  Restart couldn't be clicked. Now the server carries on through the
  shutdown (quitting !RDPServer itself still stops it). Clicking Restart
  sends the client a "RISC OS is restarting" page, then the click goes
  to RISC OS and the connection is closed. A client that reconnects by
  itself shows the page until the computer is back, then connects again
  if !RDPServer starts with RISC OS. If no restart follows within 5 s,
  the session ends and the client can connect again. A reset from Break
  sends the page too.

Screen
- Every RISC OS colour mode can be shared. Only some 16 and 32 bpp modes
  worked, and a 256-colour mode ended the session and kept clients out
  until the mode changed back. Now 2, 4, 16 and 256 colours (through
  the screen's palette, followed when a program changes it), 4096, 32K,
  64K and 16M colours, in RGB or BGR order.
- No mouse pointer with RDPClient and other rdesktop-based clients: the
  server never sent a pointer shape. It now sends one.
- Faster:
  - The screen was read a word at a time; it's now read eight words at
    a time (the module's memcpy too, for aligned runs), about five
    times faster on a Pi 4.
  - Each pass reads 1 row in 8, a different row each pass, and the
    whole 64 x 64 tile where one has changed; a pass every 5 cs while
    things change, however often the server gets a turn.
  - Only the changed part of each tile is sent, not all of it.
  - Areas of one colour go as fills to clients that take them (at 32
    bpp, only to RDP 10 clients, as older ones swap red and blue).
  - Bulk compression only for clients that can expand it: a client that
    takes only RDP 4's type got updates it couldn't read.
  - Fewer memory claims per tile; the module's memcmp and memset work in
    words.
- The Log gives figures for finding what's slow: at start-up how fast
  this computer encrypts, reads the screen and encodes; every 5 s what
  was sent and read and how long a pass took; with -v, anything that
  holds the computer up for 10 cs or more.

Input
- Characters that clients send as characters rather than keys (Windows
  App on a Mac, on-screen keyboards, input methods) were dropped, so
  only some characters appeared when typing. They're now typed, in RISC
  OS's alphabet (Latin1, UTF8 or Latin9; any other, ASCII only).
- Settings for comparing click handling: RDPServer$ClickTime (how long
  a click holds the button, 2 to 50 cs; 6) and RDPServer$Clicks 0
  (buttons go down and up exactly as the client sends them).

Sound and the front end
- Sound to the client is a choice in Choices, off to start with (it was
  always sent). Turning it off stops it at once.
- The Status window shows the connection: the client's address and
  computer name, the user, how long it's been connected, its RDP
  version, the security, the screen mode and the client's colour depth,
  keep-alive, sound and what's been sent.

Other
- Settings for comparing: RDPServer$Fills, $BulkCompress, $ScreenCopy,
  $SampleRows and $ScanRows (see !Help).
- The module is 0.25 (interface 6); the front end and module must match.

## RDPServer 0.2-rc1 (14 October 2026)

Release candidate: test13 with its documentation made ready for other
people to try. The server and module are the same as test13 (module
0.13), which played sound from a Pi 4 to Windows App on a Mac.

- !Help: no longer a "test build"; the warning to keep it on your own
  network stays, with "set a login first"; auto-reconnect is now seen
  with Windows App; what isn't done yet lists the clipboard, file and
  printer sharing, H.264, and video and 3D in hardware overlays (Reel,
  EGL/Mesa programs), which show as a black window on the client; a new
  "Reporting problems" section (which logs to send, and the GitHub
  issues page).
- One client at a time is described as what it is, not as something
  still to do: RISC OS has one desktop and one user.
- README: brought up to date (it still described 0.2-test1).

## RDPServer 0.2-test13 (14 October 2026)

- Sound now reaches the client from any player (no sound with Windows
  App on test12). test12's log showed the client agreeing the
  format and the training round trip, then no sound blocks at all: the
  SharedSound "process" handler it used only sees what SharedSound's
  callback handlers make (SharedSound calls process handlers on a
  callback, with its callback buffer), while players that use immediate
  handlers fill the DMA buffer directly and never pass through it.
- The capture now wraps SoundDMA's 16-bit linear handler, which makes
  the final mix: a small position-independent copy in the RMA becomes the
  linear handler, calls the one it replaced (SharedSound's), copies the
  result for the client, and silences it when muted. A SharedSound
  handler is still installed first, only to keep SharedSound the linear
  handler meanwhile. Both are in the RMA copy, so nothing calls the
  module's own code; when the session ends the old handler is put back
  and the copy freed, unless another program took over after us (then it
  stays, passing through).
- Left and right: the linear handler has right in the low half of each
  word; it's swapped for RDP (left first).
- If another program takes the sound output over mid-session, the log
  says so and sound to that client stops.
- The log says what the sound system gave, 5 s in and at the end
  (buffers, how many had sound, the rate, the handler we wrapped), to
  find the next problem quickly.
- The front end's version now comes from the Makefile (test11 and 12
  said "0.2-test10" in the log).
- Also: 8-byte stack alignment in the capture, the handler kept in the
  RMA, the copy freed only when nothing can call it, and a better log.
- The module is 0.13.

## RDPServer 0.2-test12 (14 October 2026)

- test11 wouldn't start: "The RDPServer module loaded is a different
  version", even after *RMKill. Its front end had been built a
  minute before the module interface went to version 2, and the Makefile
  didn't rebuild the front end when the module's headers (src/mod/*.h)
  changed, so the zip paired a version 1 front end with a version 2
  module. Fixed: those headers are now dependencies of every build, and
  making the zip checks that the front end and module agree
  (tools/check-interface.sh, reading an interface tag in the front end).
- The message now says which interface each half has.
- Otherwise the same as test11 (sound to the client, the mute option).
  The module is still 0.12.

## RDPServer 0.2-test11 (14 October 2026)

- Sound to the client. What RISC OS plays (a SharedSound process handler
  in the module, so it hears everything mixed) goes to the client over
  RDP's audio output channel (RDPSND): 16-bit stereo PCM at the
  computer's sample rate, in 40 ms blocks. Clients that ask for sound
  get it (Windows App, mstsc, FreeRDP; rdesktop with -r sound). Tested
  with FreeRDP; Windows App not yet.
- Choices has a new option, "Mute this computer while a client listens"
  (it keeps playing otherwise). It takes effect
  at once, also mid-session, and is kept in Choices:RDPServer.Settings
  (`mute_local 1`). The command-line server has `-m` for the same.
- xrdp.ini: `allow_channels=true` (needed for rdpsnd).
- The module's interface is version 2 (a new entry, SET_MUTE, and the
  option in the start options); the front end and module must match, as
  !Run's RMEnsure 0.12 makes sure.
- Also fixed: the handler is now removed if the module dies or
  is killed with the server still running; a resize no longer starts the
  sound over; sound carries on while the client is minimised; latency is
  capped after a stall; a sample rate change is noticed; stricter
  reassembly of the client's PDUs. All fixed.
- The module is 0.12.

## RDPServer 0.2-test10 (14 October 2026)

- Clients reconnect by themselves after the server restarts ([MS-RDPBCGR]
  automatic reconnection). Once a
  client is up, the server gives it a cookie (a logon id and 16 random
  bytes). When the safety net restarts the server, it now cuts the
  client's connection with a reset instead of closing it, which clients
  take for a broken connection. A client that supports automatic
  reconnection (Windows App, mstsc, rdesktop, FreeRDP with
  /auto-reconnect) then connects again, proving it has the cookie (an
  HMAC-MD5 of the new connection's client random); that stands in for
  the password, for the same user. Tested with FreeRDP; Windows App
  not yet.
- A cookie is only good within 2 minutes of its connection ending, is
  replaced at each login, and is cancelled by Disconnect, by a change of
  logins and by stopping the server.
- Disconnect (the icon's menu) now ends the session properly
  (libxrdp's Disconnect Provider Ultimatum), so the client knows it was
  on purpose and doesn't reconnect: the socket used to be shut down
  first, so the goodbye never went (rdesktop, which has cookies, came
  straight back in the tests).
- libxrdp patch 0004: the server's General Capability Set says
  AUTORECONNECT_SUPPORTED, and the client's auto-reconnect cookie and
  client random are kept in client_info.
- Also fixed: cookie lifetime (now 2 minutes after the end),
  SO_LINGER only on a socket the module still owns, constant-time
  compare. All fixed.
- The Makefile now rebuilds everything when xrdp's headers change (a
  stale object crashed the emulated module).
- The module is 0.11.


## RDPServer 0.2-test9 (14 October 2026)

- Back to test5's speed: the first desktop appears at once again. The
  server thread runs in USR mode again. test8's measurements showed the
  processor equally fast in SVC, SYS and USR mode, but in SYS mode
  (test6 to test8) the first desktop waited 10 s to go out (0 scans in
  the first 10 s), against at once in USR mode. The Internet module does
  its TCP work in transient callbacks, which the kernel runs on returns
  to USR mode, also inside the server's turn; in SYS mode they waited
  until the turn ended.
- A program stopped with Alt-Break while the server is in the middle of
  its turn can still throw the turn away (that was test5's problem): the
  safety net from test6 now notices and starts the server again ("the
  server was lost"), and the client connects again. UnixLib's pthread
  switcher can't take the thread over: a program's own CallBack handler
  only runs with the SVC stack empty (PRM), never inside the thread.
- `RDPServer$ThreadMode SYS` gives test6's SYS mode, for comparing.
  test8's benchmark is gone. The extra turns of test7 are off
  (`RDPServer$ExtraTurns 1` to 8 turns them on); the bigger send buffer
  stays.
- The module is 0.10.


## RDPServer 0.2-test8 (14 October 2026)

A test build to find out why the server's own work is slower since
test6. test7's Log (the first desktop still appears in stripes, where in
test5 it appeared at once) shows the RSA step at 17 cs, against 5 cs
in test5: that's pure arithmetic, almost no SWIs, so the slowdown isn't
only the network or SWIs. The first full picture took 84 cs of work
against 32 cs. The only difference is the thread's processor mode: SYS
since test6, USR before.

- With -v (as !Run has), the module times the same four loops once when
  the server starts: arithmetic, copying memory, 20000 SWIs and 5000
  heap claims, first in its own context (SVC mode), then inside the
  server thread. The Log shows them as "benchmark (...)" lines.
- `*Set RDPServer$ThreadMode USR` before starting runs the thread in USR
  mode as test5 did, for comparing only: in USR mode other programs'
  callbacks come inside the thread. A program stopped with Alt-Break
  then loses it (the safety net starts it again), and UnixLib's pthread
  switcher (whose callback saves whatever USR registers it finds as its
  own thread's) could take it over. The Log says when it's on.
- The module is 0.09.


## RDPServer 0.2-test7 (14 October 2026)

- Redraws on the client were slower in 0.2-test6 than in test5 (the
  Logs: in test6, while the screen changed, many scans waited
  for the client to catch up and steps took up to 8 cs; in test5 almost
  none waited). The Internet module does its TCP work (taking in the
  client's ACKs, sending what's queued) in transient callbacks. With the
  server thread in USR mode those ran inside the server's turn, at every
  SWI; in SYS mode (test6, needed so Alt-Break can't throw the server
  away) they wait until the turn ends, so a turn could only hand over
  what fitted in the socket's send buffer. Now:
  - the client's socket gets a 256 KB send buffer (128 KB or 64 KB if
    the stack won't have that; -v logs the size);
  - after a turn that sent something and has more to do within 1 cs,
    the module asks for its next turn at once instead of at the next
    tick, so the Internet module's callbacks and the server's turns
    interleave; at most 4 such turns within 1 cs, and one burst per
    2 cs, so the desktop keeps at least half its time.
    `*Set RDPServer$ExtraTurns 0` (0 to 8, read when the server starts)
    turns them off, for comparing.
- The module is 0.08.


## RDPServer 0.2-test6 (14 October 2026)

- The server stopped for good when a program that had run away was
  stopped with Alt-Break (a program in a runaway drag; the Log just
  ends). The server thread ran in USR mode, and RISC
  OS runs transient callbacks on every return to USR mode, so they came
  inside the thread, in whatever task was current: with a program
  hogging the machine, that was nearly always that program, and the stop
  came in the middle of the server's turn and threw it away. The thread
  now runs in SYS mode (privileged, with the user stack), where no
  callbacks come; its SWIs still use the SVC stack, which C modules such
  as Internet need.
- A safety net: if the module finds the thread was thrown away anyway
  (a run it started never came back), it says so ("the server was
  lost"), lets go of any keys, closes its sockets and starts the server
  again, unless the front end stopped it or went meanwhile.
- Output switched to a sprite in another program's turn is no longer
  taken for a mode change. The VDU and mode variables are the sprite's
  then; ScreenStart, DisplayStart and TotalScreenSize tell it apart. The
  scan keeps the mode it has meanwhile (0.2-test5 logged "the screen mode
  changed, at the same size" in that Log, probably from this).
- The module is 0.07.


## RDPServer 0.2-test5 (13 October 2026)

- The client flashed at every screen mode change. Resizing the client's
  desktop is the protocol's deactivation-reactivation, and the client
  tears its window down and builds it again. A mode change at the same
  size (other colours, another line length) no longer resizes the
  client: the new mode's picture is just sent again, so there's no
  flash. A change of size still resizes it (and so still flashes once:
  RDP has no other way). A client that can't be resized now keeps going
  through same-size mode changes too.
- The module is 0.06.


## RDPServer 0.2-test4 (13 October 2026)

- 0.2-test3 never switched overlays off when EGL$Overlay was unset (as
  it normally is), so Reel's video stayed black on the client while
  playing (paused, Reel draws the frame itself, so that showed). It
  told "unset" from "too long to read" by the error number of
  OS_ReadVarVal, and had that number wrong. It now asks whether the
  variable exists as UnixLib does (R2 = -1, R2 back is 0 if not),
  relying on no error number; the tests' pretend RISC OS now gives a
  made-up number, so nothing can lean on it again.
- The module is 0.05.


## RDPServer 0.2-test3 (13 October 2026)

- A session ended with "client gone (the screen mode changed)" when the
  mode hadn't changed: a program that double-buffers (it swaps screen
  banks with OS_Byte 113, as Reel does) moves the address of the
  displayed screen, and 0.2-test2 took any new address for a mode
  change. Now only a change of size, colours or line length counts; a
  bank swap is followed, and the bank that's shown is what's sent.
- A real mode change no longer ends the session: the client's desktop is
  resized to the new mode ([MS-RDPBCGR] deactivation-reactivation) and
  the whole screen is sent again. The server waits for the mode to
  settle first. A client that didn't say it can be resized, or one that
  doesn't come back within 30 seconds, is disconnected, as before.
- The log's "longest step" no longer counts time the server spent
  waiting for other programs (a step that waits for the client yields),
  so it shows the server's own work: 0.2-test2 showed 310 cs for the
  key exchange.
- Video shows on the client: hardware overlays (VideoOverlay) never
  reach screen memory, so the client saw a black area where Reel's
  video or an EGL window was. While a client is connected the server
  sets EGL$Overlay to "off", which Reel and riscos-mesa's EGL read at
  every frame: they draw ordinarily instead. What EGL$Overlay was
  before is put back when the client goes (a string literally, a
  number or macro as it was; unset again if it was unset), unless it
  was changed meanwhile; a value it can't read, or a code variable, is
  left alone.
- The module is 0.04 (!Run's RMEnsure asks for it, so test2's 0.03 is
  replaced).


## RDPServer 0.2-test2 (13 October 2026)

- 0.2-test1 crashed on the Pi as soon as the front end started the
  server: "EMT trap" in RDPServer, the abort inside the Internet module
  (`*Where`: Internet +&4A8). The server thread ran in SVC mode on its
  own stack, and C modules such as Internet find their static data from
  the base of the SVC stack: a SWI (or an interrupt handled by a C
  module) with sp anywhere else reads rubbish. The thread now runs in USR
  mode on its own stack, so its SWIs and interrupts use the SVC stack as
  any program's do; it goes back to SVC mode with OS_EnterOS, and the
  user sp and lr of whatever task was current are put back.
- The emulator test now refuses a SWI made in SVC mode with sp off the
  (8 KB) SVC stack, checks that the current task's user sp and lr come
  back unchanged, calls the front end's entries in USR mode, and traps
  unaligned accesses as RISC OS does. 0.2-test1 fails it.
- The module is 0.03 (!Run's RMEnsure asks for it, so a 0.02 left loaded
  by test1 is replaced).


## RDPServer 0.2-test1 (13 October 2026)

- **The server is now a module** (`RDPSMod`, title RDPServer), so a
  session no longer freezes while a RISC OS error box is open. The Wimp
  stops multitasking while `Wimp_ReportError` waits (its loop, "pollit"
  in the Wimp's s/Wimp07), so the old Wimp task got no time at all: the
  client kept its last picture and couldn't click the box. The module
  runs from a transient callback (an OS_CallEvery ticker every 2 cs asks
  for one) and, while an error box is open (Service_WimpReportError),
  from ByteV: the box's loop calls OS_Byte &81 with R1 = R2 = 0 on every
  pass. The client sees the box and its click goes through.
- The server runs on a stack of its own (one coroutine, src/coro_arm.s).
  Wherever it used to wait it now lets other programs run: libxrdp's
  connection sequence (which held the desktop for up to 10 s), a full
  send buffer, and the first picture (sent in slices of 2 cs).
- **Disconnect drops the client at once**, also one that is still
  connecting: the front end shuts the socket down and the server ends the
  session at its next turn.
- No SWIs, *commands or service call numbers to allocate: the front end
  finds the module with OS_Module 18 and calls the table after its header
  (as UnixLib's PThreadTicker is used). The front end attaches; the module
  won't be killed while its front end runs, stops serving if the front end
  goes (Service_WimpCloseDown), and is removed when RDPServer quits.
- The front end (the icon bar icon, Status, Choices) gives the module the
  files libxrdp reads (xrdp.ini, rsakeys.ini, logins), so the module never
  uses FileSwitch. Its WimpSlot drops from 24000K to 8000K: the copy of
  the screen is in the module's dynamic area, "RDPServer".
- `-cli` (the task window version) is gone on RISC OS.
- Tests: the module in the Unicorn emulator with a pretend RISC OS
  around it (tests/modemu.py): loaded at an address it wasn't linked for,
  RMReInit, the entries, an error box (ByteV only, no callbacks),
  finalisation (52 checks); and with real rdesktop and FreeRDP clients
  (tests/e2e_module.sh: the error box reaches the client and its click
  closes it; Disconnect mid-session and mid-handshake). The front end's
  calls against a pretend module (29 checks), the module's printf/scanf
  against the C library's (28). Not yet run on RISC OS.


## RDPServer 0.1-test9 (13 October 2026)

- The held-button watchdog (test7, test8) is gone: Folio 0.0.1-test32
  fixed the window drag that needed it, and it could cut short a slow
  program's drag. Clicks are as in test6 (the release by ticker event);
  drags and held buttons go down and up as the client sends them.
- Kept from test8: `-v` logs waits of 25 cs or more between the server's
  turns, and the longest wait every 5 s.

## RDPServer 0.1-test8 (13 October 2026)

- test7's log: dragging Folio's document window, the watchdog let go
  eight times (the server had no turn for half a second while the button
  was held); Bookshelf and other windows never. The watchdog now waits
  1.5 s, so a program that's only slow keeps its drag.
- `-v` logs each wait of 25 cs or more between the server's turns while a
  client is connected ("no turn for N cs", noting a held button), and the
  5-second line gives the longest wait. That shows how long a program
  held the desktop.

## RDPServer 0.1-test7 (13 October 2026)

- Dragging !Folio's windows by the title bar still froze the desktop
  (other windows were fine). Folio must run its own loop while the button
  is down, without letting other programs run, so the server can't send
  the button-up or the moves until it's let go. A held button now has a
  watchdog: a ticker event lets go of it if the server hasn't run for
  half a second, so such a program stops waiting, and the log says so.
  Dragging those windows from the client still won't follow the pointer.

## RDPServer 0.1-test6 (13 October 2026)

- Double-clicks work (test5 on the Pi), but a click on some title bars
  (!Folio's) left the button down: the window followed the pointer and
  the desktop stopped until the next real click. test5's ticker event only
  added a callback to do the release, and callbacks wait for a return to
  user mode, which never comes while the Wimp's own loop runs. Now the
  ticker event calls KeyV itself, as mouse and keyboard drivers do from
  their interrupt handlers.

## RDPServer 0.1-test5 (13 October 2026)

- test4 broke clicks altogether: pressing and releasing the button in the
  same moment, without letting the desktop run in between, isn't seen as
  a click. Now a click is: the button goes down, the desktop runs (the
  Wimp sees it down), and a ticker event lets go of it 6 cs later, from a
  small routine in the RMA (src/clickup.s), so the release happens even
  while the Filer is busy checking for double-click-and-hold. After a
  click the server goes straight back to the desktop.
- Only a clean click goes that way: a down, small moves, its up. A drag
  that arrives all at once, or other keys in between, go one by one.
- Tests: the RMA routines run in an ARM emulator (Unicorn, through
  riscos-crossdev's emu/): registers kept, the right KeyV call, the
  pending word cleared.

## RDPServer 0.1-test4 (13 October 2026)

- Double-clicks open applications as folders (and files in !Edit): found.
  test3's log shows RISC OS never had Shift held. The Filer, given a
  double-click, loops reading the mouse without letting other programs
  run, and if the button is still down after a delay takes it as
  "double-click and hold", which it treats as Shift (Filer s/Clicks). The
  server pressed the button, then let the Filer run before it could let
  go. Now a button-down waits for its button-up from the client, and both
  go to RISC OS together, the gap between them waited out inside the
  server. A button held longer than a quarter of a second, or dragged,
  goes down on its own as before.
- The pointer on RISC OS crawling after the client's: each step read
  only part of one message from the client (xrdp's reader takes a PDU in
  stages), and on the desktop a step comes about every 2 cs. Now each step
  reads everything waiting (up to 3 cs), and moves in a row are merged, so
  the pointer jumps to where the client's is.
- `-v` adds a line every 5 s: steps, reads, scans, the longest step.
- `-g` (tests): a pause after each step, as on the desktop; the Linux
  tests now run that way, with a 150-move sweep that must land at once.

## RDPServer 0.1-test3 (13 October 2026)

- A desktop program now, not a task window. test2 used about 70% of the
  Pi's time: in a task window, UnixLib's `select()` busy-waits through its
  timeout. Now the server runs from the Wimp poll loop and sleeps in
  `Wimp_PollIdle` until it next needs to look at the screen or the
  network (at most every 2 cs while a client is connected, 25 cs when
  idle). While the client is behind, it waits 2 cs rather than polling.
- Icon bar icon (a different picture while a client is connected); menu
  with Info, Status..., Choices..., Disconnect, Quit. Status shows the
  state, the client, and the last messages. Choices sets the port and the
  user name and password (Save, Clear login).
- The screen is read 128 rows per step on the desktop, the scan period is
  10 cs while things change and 25 cs after 2 s without a change, and a
  client gets 10 s to finish connecting (the desktop waits meanwhile).
- Clicks acting as Shift-clicks: the test2 log shows the client sent no
  Shift, so RISC OS itself must have had Shift held. Before each button
  goes down, the server now reads Shift, Ctrl and Alt (OS_Byte 121) and,
  if RISC OS has one held that the client didn't press, releases it
  (KeyV) and says so in the log. A Shift-click from the client keeps its
  Shift.
- `-v` no longer names ordinary keys in the log (only Shift, Ctrl, Alt,
  the locks and mouse buttons), so a password typed remotely isn't kept.
- Messages go to Choices:RDPServer.Log, libxrdp's to XrdpLog. `-cli` runs
  it in a task window as before.

## RDPServer 0.1-test2 (13 October 2026)

- Clicks: the Pi showed a left click acting oddly (a double-click opened
  the file in !Edit, as with Shift held). Input is now paced: moves go at
  once, each button or key change waits 3 cs after the last move and 2 cs
  after the last change, so RISC OS records the button where the pointer
  is. `-v` (on in !Run for test builds) shows every button, key and wheel
  event and what went to KeyV, to find the rest of the problem.
- The scroll wheel: RDP wheel rotation (120 a notch, small steps added
  up) to PointerV 9, as the USB mouse driver reports it.
- A login: `RDPServer -setlogin NAME PASSWORD` (salted SHA-256 in
  Choices:RDPServer.logins), checked before the client sees anything; a
  wrong one is refused and new connections wait 3 s. `-clearlogin`.
- `RDPServer$Clients` is 1 while a client is connected, for programs
  using hardware video overlays (handoff to Reel and EGL).

## RDPServer 0.1-test1 (13 October 2026)

- First test build. xrdp 0.10.6.1's libxrdp with new
  `os_calls`/`ssl_calls` for UnixLib (crypto from Mbed TLS 3.6.7; RC4
  written here). Standard RDP Security, 2048-bit key made on first run
  (Choices:RDPServer.rsakeys/ini).
- Patches to libxrdp: the desktop is the RISC OS screen's size (0001);
  salted MACs, which FreeRDP sends by default (0002); no Cache Color Table
  order with the 8 bpp palette, which FreeRDP 3 rejects (0003).
- The screen is read a row at a time with memcpy and compared with the
  last frame in 64x64 tiles (RDPSProbe's findings); changed tiles go as
  bitmap updates in the client's depth. 16 and 32 bpp RISC OS modes.
- Input: OS_Word 21,3 for the mouse; KeyV for buttons (left Select,
  middle Menu, right Adjust) and keys (scancode to low-level key number).
  Everything pressed is released when the client goes or resynchronises.
- Output waits while the client hasn't taken the last lot; a client that
  doesn't finish connecting in 30 s is dropped; a failed accept() doesn't
  stop the listener; a screen mode change ends the session.
- Tested on Linux only: unit tests, plat_riscos against the fake RISC OS,
  and tests/e2e.sh (rdesktop at 8/16/24/32 bpp, FreeRDP at 8/15/16/32,
  input, a stalled client), also as ARM code under qemu-arm-aligntrap.

## RDPSProbe 0.2 (13 October 2026)

- 0.1 on a Pi 4 (1920x1080, 32 bpp) read the screen with memcpy at
  680 MB/s, but compared it with memcmp at only 42 MB/s: small loads from
  the screen are slow. 0.2 times two more ways: 32-bit loads straight from
  the screen, and each row copied out with memcpy then compared in memory
  (the copy kept up to date, as a server would).
- `-k` (on in !Run): presses and releases Left Shift through KeyV
  (OS_CallAVector) and checks OS_Byte 121 sees it go down and up.
  Not yet run on RISC OS.

## RDPSProbe 0.1 (13 October 2026)

- First version: reads the screen mode; times copying the screen to
  memory, memory to memory, comparing the screen with a copy, and a 64x64
  tile scan; with `-p`, moves the mouse with OS_Word 21 and checks the
  pointer follows, then puts it back. Not yet run on RISC OS.

