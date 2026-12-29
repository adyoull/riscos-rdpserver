#!/usr/bin/env python3
"""RDPServer: runs the module in the emulator (tests/modemu.py) as a
server real RDP clients can connect to, for tests/e2e_module.sh.

    modserver.py MODULE KEYSDIR PORT OUTDIR [seconds]

Writes OUTDIR/server.log (the module's messages, as the front end gets
them, and this script's own "emu:" lines) and OUTDIR/input.log ("mouse X
Y" in pixels, "key LL down|up", "wheel DZ DW", "clients N"), and obeys
commands written to OUTDIR/ctl (one per line, read as they appear):

  errorbox    draw a box (magenta, 200..440 x 180..300) and open a pretend
              Wimp error box: Service_WimpReportError 1, then no callbacks,
              only the error box loop's OS_Byte &81 through ByteV, until
              the mouse's Select button goes down (a click from the client);
              then the box goes, Service_WimpReportError 0
  heap        the area's size and what's in use, now and at most
  mode WxH    a pretend mode change (new size, the screen moves)
  disconnect  the front end's Disconnect (drops the client at once)
  mute N      Choices' "mute this computer while a client listens" (0/1)
  requiretls N  Choices' "only allow TLS connections" (0/1)
  takesound   another program takes SoundDMA's linear handler over
  stop        stop and exit

Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE).
"""
import os
import struct
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from modemu import RiscOS, RMA, SW, SH, Fatal  # noqa: E402

ATTACH, DETACH, SET_FILE, START, STOP, DISCONNECT, RELOAD, STATUS, MESSAGES, SET_MUTE, SET_TLS, SET_SOUND, SET_VERBOSE, WORKERS, CLIP = range(15)
MOD, KEYS, PORT, OUT = sys.argv[1], sys.argv[2], int(sys.argv[3]), sys.argv[4]
SECONDS = float(sys.argv[5]) if len(sys.argv) > 5 else 600
HERE = os.path.dirname(os.path.abspath(__file__))
INI_PATH = b"<RDPServer$Dir>/xrdp.ini"
KEYS_PATH = b"<RDPServer$Choices>/rsakeys.ini"
LOGINS_PATH = b"<RDPServer$Choices>/logins"
BOX = (200, 180, 440, 300, (255, 0, 255))

log = open(os.path.join(OUT, "server.log"), "a", buffering=1)
inp = open(os.path.join(OUT, "input.log"), "a", buffering=1)


def say(text):
    log.write("emu: %s\n" % text)


m = RiscOS(MOD, base=RMA + 0x2468 * 4)
m.on_heap_fail = lambda n, rets: say("heap claim of %d refused (stack: %s)" % (n, rets))
# NEON for reading the screen too (0.2-test30), so every picture checked
# went through it (the emulator's NEON is slower than its LDM, so it
# wouldn't be chosen); EMU_SCREENCOPY=2 for LDM 8
m.vars["RDPServer$ScreenCopy"] = os.environ.get("EMU_SCREENCOPY", "3")
if os.environ.get("EMU_EGL_OVERLAY"):  # the user's own setting, to be put back
    m.vars["EGL$Overlay"] = os.environ["EMU_EGL_OVERLAY"]
err = m.init()
if err:
    say("init failed: %s" % err)
    sys.exit(1)
m.alive_tasks = {0x4C0}
m.entry(ATTACH, 0x4C0)
# EMU_WORKERS=n: MWC "loaded", and the front end says it started n threads
# (none run here, so core 0 takes every tile: the batches, the module's
# tiles_send, MWC's wakes)
if os.environ.get("EMU_WORKERS"):
    m.mwc = {"cores": 3}
    info = m.ubuf(size=32, at=0x3000)
    m.entry(WORKERS, 0, 0, info)
    count = m.r32(info)
    say("MWC: the module asked for %d threads" % count)
    m.entry(WORKERS, 1, min(count, int(os.environ["EMU_WORKERS"])), 0)


def set_file(path, data):
    a = m.ubuf(path + b"\0", at=0x1000)
    d = m.ubuf(data, at=0x2000)
    return m.entry(SET_FILE, a, d, len(data))


set_file(INI_PATH, open(os.path.join(HERE, "..", "app", "!RDPServer", "xrdp.ini"), "rb").read())
set_file(KEYS_PATH, open(os.path.join(KEYS, "rsakeys.ini"), "rb").read())
logins = os.path.join(KEYS, "logins")
set_file(LOGINS_PATH, open(logins, "rb").read() if os.path.exists(logins) else b"")
# TLS's key and certificate, as the front end gives them (EMU_NO_TLS: none,
# so clients get Standard RDP Security)
if not os.environ.get("EMU_NO_TLS") and os.path.exists(os.path.join(KEYS, "cert.pem")):
    set_file(b"<RDPServer$Choices>/key.pem", open(os.path.join(KEYS, "key.pem"), "rb").read())
    set_file(b"<RDPServer$Choices>/cert.pem", open(os.path.join(KEYS, "cert.pem"), "rb").read())
opts = struct.pack("<8s64s256s256sIIIiiiii", str(PORT).encode(), b"", INI_PATH, LOGINS_PATH,
                   10, 25, 3000, 128, 1, int(os.environ.get("EMU_MUTE", "0")),
                   int(os.environ.get("EMU_REQUIRE_TLS", "0")),
                   int(os.environ.get("EMU_SOUND", "1")))
seq = [0]


def pump_messages():
    sp = m.ubuf(struct.pack("<I", seq[0]), at=0x10000)
    buf = m.ubuf(size=16384, at=0x11000)
    n = m.entry(MESSAGES, sp, buf, 16384)
    seq[0] = m.r32(sp)
    if n > 0:
        for line in bytes(m.mu.mem_read(buf, n)).decode("latin-1").splitlines():
            log.write(("RDPServer: " if line.startswith("s ") else "xrdp: ") + line[2:] + "\n")


def status():
    a = m.ubuf(size=1024, at=0x20000)
    m.entry(STATUS, a)
    v = struct.unpack_from("<4i", bytes(m.mu.mem_read(a, 16)))
    return v


r = m.entry(START, m.ubuf(opts, at=0x8000))
pump_messages()
if r != 0:
    say("start failed")
    sys.exit(1)

# The Wimp's sprite pool: ptr_default, 8 x 6, mode 8 (2 bits a pixel),
# colours 1-3 in rows (ptrcap.c reads it when the pointer hasn't been set
# since the module started)
def sprite_area():
    w, h = 8, 6
    rows = b""
    for y in range(h):
        v = 1 if y < 2 else 2 if y < 4 else 3
        word = 0
        for x in range(w):
            word |= (v if x < 6 else 0) << (x * 2)
        rows += struct.pack("<I", word)
    spr = struct.pack("<I12s7I", 44 + len(rows), b"ptr_default", 0, h - 1, 0, 15, 44, 44, 8) + rows
    return struct.pack("<III", 1, 16, 16 + len(spr)) + spr
if not os.environ.get("EMU_NO_SPRITES"):
    area = m.ubuf(b"\0\0\0\0" + sprite_area(), at=0x5000)
    m.wimp_sprites = area

# The front end's side of the clipboard (wimpclip.c), as plat_host.c's:
# from-client.txt, to-client.txt in OUT/clip
CLIP_DIR = os.path.join(OUT, "clip")
clip_seen = None
def clip_front():
    global clip_seen
    os.makedirs(CLIP_DIR, exist_ok=True)
    e = m.entry(CLIP, 0, 0, 0)
    if e & 1:
        n = m.entry(CLIP, 1, 0, 0)
        buf = m.ubuf(size=n + 1, at=0x10000)
        n = m.entry(CLIP, 1, buf, n)
        open(os.path.join(CLIP_DIR, "from-client.txt"), "wb").write(bytes(m.mu.mem_read(buf, n)))
    p = os.path.join(CLIP_DIR, "to-client.txt")
    if e & 2:
        if os.path.exists(p):
            data = open(p, "rb").read()
            buf = m.ubuf(data, at=0x10000)
            m.entry(CLIP, 3, buf, len(data))
        else:
            m.entry(CLIP, 3, 0, 0)
    st = os.stat(p).st_mtime_ns if os.path.exists(p) else None
    if st != clip_seen:
        clip_seen = st
        m.entry(CLIP, 2, 1 if st else 0, 0)

ctl_path = os.path.join(OUT, "ctl")
ctl_done = 0
keys_seen = 0
mouse_seen = 0
wheel_seen = 0
clients = None
snd_handlers = 0
snd_mark = (0, 0)
box_open_at = None
slowest = 0.0
slowest_in_box = 0.0
slow_logged = 0
end = time.monotonic() + SECONDS
next_front = 0
try:
    while time.monotonic() < end:
        t = time.monotonic()
        n_swis = len(m.swilog)
        m.swilog_total = getattr(m, "swilog_total", 0)
        m.run_once()
        took = time.monotonic() - t
        if took > 0.25 and slow_logged < 8:
            from collections import Counter
            slow_logged += 1
            say("slow turn %.0f ms: %s" % (took * 1000, dict(Counter(m.swilog[n_swis:]).most_common(6))))
        slowest = max(slowest, took)
        if m.errorbox:
            slowest_in_box = max(slowest_in_box, took)
        # what the server did to "RISC OS"
        for x, y in m.mouse[mouse_seen:]:
            inp.write("mouse %d %d\n" % (x >> 1, m.sh - 1 - (y >> 1)))
        mouse_seen = len(m.mouse)
        for down, k in m.keyv[keys_seen:]:
            inp.write("key %02X %s\n" % (k, "down" if down else "up"))
            if m.errorbox and down and k == 0x70:
                # the client clicked: the error box goes
                m.draw_screen()
                m.service(0, 0x57)
                m.errorbox = False
                say("error box closed by a click from the client after %.1f s"
                    % (time.monotonic() - box_open_at))
        keys_seen = len(m.keyv)
        for dz, dw in m.wheel[wheel_seen:]:
            inp.write("wheel %d %d\n" % (dz if dz < 0x80000000 else dz - (1 << 32),
                                         dw if dw < 0x80000000 else dw - (1 << 32)))
        wheel_seen = len(m.wheel)
        if len(m.snd_handlers) != snd_handlers:
            snd_handlers = len(m.snd_handlers)
            say("sound handlers: %d (buffers so far %d, muted %d, no data %d)"
                % (snd_handlers, m.snd_calls, m.snd_muted, m.snd_silent))
            snd_mark = (m.snd_calls, m.snd_muted)
        if snd_handlers and m.snd_calls - snd_mark[0] >= 50:
            say("sound: %d buffers, %d muted" % (m.snd_calls - snd_mark[0], m.snd_muted - snd_mark[1]))
            snd_mark = (m.snd_calls, m.snd_muted)
        c = m.vars.get("RDPServer$Clients")
        if c != clients and c is not None:
            inp.write("clients %s\n" % c)
            inp.write("overlay %s\n" % m.vars.get("EGL$Overlay", "(unset)"))
            clients = c
        if t >= next_front:
            # the front end's poll: messages, and commands
            next_front = t + 0.1
            pump_messages()
            clip_front()
            if os.path.exists(ctl_path):
                lines = open(ctl_path).read().splitlines()
                for cmd in lines[ctl_done:]:
                    say("command: " + cmd)
                    if cmd == "errorbox":
                        m.draw_screen(BOX)
                        m.service(1, 0x57)
                        m.errorbox = True
                        box_open_at = time.monotonic()
                    elif cmd.startswith("sprite "):
                        m.redirect = int(cmd.split()[1])
                    elif cmd.startswith("pointer "):
                        # "pointer N W H": shape N defined (OS_Word 21,0 through
                        # WordV), W x H, colours 1-3 in bands, hot spot 1,1;
                        # "pointer select N": chosen (OS_Byte 106 through ByteV)
                        a = cmd.split()
                        if a[1] == "select":
                            m.bytev(106, int(a[2]), 0)
                        else:
                            n, w, h = int(a[1]), int(a[2]), int(a[3])
                            wb = (w + 3) // 4
                            rows = bytes(((y * 3 // h) + 1) * 0x55 for y in range(h) for _ in range(wb))
                            data = m.ubuf(rows, at=0x6000)
                            blk = m.ubuf(bytes([0, n, wb, h, 1, 1]) + struct.pack("<I", data), at=0x5800)
                            m.wordv(21, blk)
                    elif cmd == "unwind":
                        m.unwind_next = True       # the thread thrown away (as by Alt-Break)
                    elif cmd == "bank":
                        m.swap_bank()
                    elif cmd.startswith("mode "):
                        w, h = (int(v) for v in cmd[5:].split("x"))
                        m.set_mode(w, h)
                    elif cmd == "disconnect":
                        t0 = time.monotonic()
                        m.entry(DISCONNECT)
                        st = status()
                        say("disconnect took %.0f ms; connecting %d, connected %d"
                            % ((time.monotonic() - t0) * 1000, st[1], st[2]))
                    elif cmd == "takesound":
                        # SharedSound puts itself back as SoundDMA's linear
                        # handler (as after a sound configuration change)
                        m.lin = (m.ss_code, 0x55AA)
                    elif cmd.startswith("requiretls "):
                        say("require TLS: %d" % m.entry(SET_TLS, int(cmd.split()[1])))
                    elif cmd == "shutdowncomplete":
                        m.service(0, 0x80)
                        say("shutdown complete sent")
                    elif cmd == "prereset":
                        t0 = time.monotonic()
                        m.service(0, 0x45)
                        say("prereset done in %.0f ms" % ((time.monotonic() - t0) * 1000))
                    elif cmd.startswith("sound "):
                        say("sound: %d" % m.entry(SET_SOUND, int(cmd.split()[1])))
                    elif cmd.startswith("memfill "):
                        m.memfill(int(cmd.split()[1]) * 1024)
                        say("memfill: %s KB left" % cmd.split()[1])
                    elif cmd == "heap":
                        say("heap: area %d KB (most %d KB), in use %d KB (most %d KB); "
                            "big blocks %d, %d KB (most %d KB)"
                            % (m.da_size // 1024, getattr(m, "da_peak", m.da_size) // 1024,
                               m.heap.in_use() // 1024, getattr(m.heap, "peak", 0) // 1024,
                               len(m.big_areas), sum(n for _, n in m.big_areas.values()) // 1024,
                               m.big_peak // 1024))
                    elif cmd == "memunfill":
                        m.memunfill()
                        say("memunfill")
                    elif cmd.startswith("verbose "):
                        say("verbose: %d" % m.entry(SET_VERBOSE, int(cmd.split()[1])))
                    elif cmd.startswith("mute "):
                        say("mute: %d" % m.entry(SET_MUTE, int(cmd.split()[1])))
                    elif cmd == "status":
                        st = status()
                        say("status: listening %d, connecting %d, connected %d" % st[:3])
                    elif cmd == "stop":
                        end = 0
                ctl_done = len(lines)
        time.sleep(0.002)
    m.entry(STOP)
    pump_messages()
    if os.environ.get("EMU_WORKERS"):
        m.entry(WORKERS, 2, 0, 0)   # as the front end: STOP, they end, GONE
        m.entry(WORKERS, 3, 0, 0)
    m.entry(DETACH)
    err = m.final(1)
    say("finalised: %s" % (err or "ok"))
    say("longest turn %.0f ms (in the error box %.0f ms)" % (slowest * 1000, slowest_in_box * 1000))
except Fatal as e:
    pump_messages()
    say("FATAL: %s" % e)
    say("last SWIs: %s" % " ".join(m.swilog[-30:]))
    sys.exit(3)
