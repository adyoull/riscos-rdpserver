#!/bin/bash
# RDPServer: end-to-end test of the module (build/module/RDPServer,ffa) with
# real RDP clients. The module runs in the Unicorn emulator with a pretend
# RISC OS around it (tests/modserver.py, tests/modemu.py): loaded at an
# address it wasn't linked for, run from the ticker's callbacks, its
# sockets real ones.
#
# What's checked beyond tests/e2e.sh: while a Wimp error box is open (no
# callbacks, only the box's OS_Byte &81 through ByteV), the client still
# sees the screen change and can click the box away; Disconnect drops a
# client at once, mid-session and mid-handshake; nothing waits.
#
#   tests/e2e_module.sh       (from the server folder, after make module host)
# Needs: Xvfb, rdesktop, xfreerdp3, ImageMagick, xdotool, python3 unicorn.
#
# Copyright (c) 2026 Andrew Youll. MIT licence (see LICENSE).
set -u
cd "$(dirname "$0")/.."
# The clients connect to this computer: never through a web proxy (FreeRDP
# takes https_proxy and the like for any connection).
unset http_proxy https_proxy HTTP_PROXY HTTPS_PROXY all_proxy ALL_PROXY
OUT=$PWD/build/tests/e2e-module
RDESKTOP=$PWD/tests/rdesktop-yes.sh   # accepts the server's new certificate
export RDESKTOP_HOME=$PWD/build/tests/rdesktop-home
PORT=${PORT:-33898}
DISP=${DISP:-:96}
rm -rf "$OUT"; mkdir -p "$OUT/keys"
fails=0
ok () { echo "ok   $1"; }
bad () { echo "FAIL $1"; fails=$((fails + 1)); }
export DISPLAY=$DISP

# A key and a login (test / x) from the host build.
RDPS_CHOICES="$OUT/keys" RDPS_RESOURCES='app/!RDPServer' build/host/rdpserver -setlogin test x >/dev/null 2>&1
RDPS_CHOICES="$OUT/keys" RDPS_RESOURCES='app/!RDPServer' timeout 120 build/host/rdpserver -p $((PORT + 1)) -t 1 >/dev/null 2>&1
[ -f "$OUT/keys/rsakeys.ini" ] || { bad "no key"; exit 1; }

Xvfb "$DISP" -screen 0 1024x768x24 >/dev/null 2>&1 & XPID=$!
sleep 1
# (no alignment check here: it makes each memory access a Python call, and
# the RSA step then takes minutes; tests/test_module.py has it)
EMU_ALIGN=0 python3 tests/modserver.py build/module/RDPServer,ffa "$OUT/keys" $PORT "$OUT" 900 & SPID=$!
trap 'kill $SPID $XPID 2>/dev/null' EXIT
for i in $(seq 1 30); do grep -q "listening on port" "$OUT/server.log" 2>/dev/null && break; sleep 1; done
grep -q "listening on port $PORT" "$OUT/server.log" && ok "the module is listening" || { bad "the module didn't start"; cat "$OUT/server.log"; exit 1; }
# NEON (0.2-test30): the screen read by it (forced: RDPServer$ScreenCopy 3,
# modserver.py) and the tiles converted by it, so every picture below
# went through both
for i in $(seq 1 20); do grep -q "converting by" "$OUT/server.log" && break; sleep 0.5; done
grep -q "screen read by NEON (RDPServer\$ScreenCopy)" "$OUT/server.log" \
  && grep -q "converting by NEON (32 bpp screens" "$OUT/server.log" \
  && ok "NEON reads the screen and converts the tiles" \
  || bad "NEON not used: $(grep 'screen read by\|converting by\|NEON' "$OUT/server.log" | tr '\n' ' ')"
ctl () { echo "$1" >>"$OUT/ctl"; }
ups () { grep -c "client up" "$OUT/server.log"; }
gones () { grep -c "client gone" "$OUT/server.log"; }

pixel () { convert "$1" -format "%[fx:int(255*p{$2,$3}.r)],%[fx:int(255*p{$2,$3}.g)],%[fx:int(255*p{$2,$3}.b)]" info:; }
near () {
  local IFS=,; set -- $1 $2
  for d in $(( $1 - $4 )) $(( $2 - $5 )) $(( $3 - $6 )); do
    [ ${d#-} -le 12 ] || return 1
  done
}
shot () { import -window root "$OUT/$1.png" 2>/dev/null; }
expect () {  # shot x,y r,g,b what
  local p; p=$(pixel "$OUT/$1.png" ${2%,*} ${2#*,})
  near "$p" "$3" && ok "$1: $4 at $2" || bad "$1: $4 at $2 is $p"
}
wait_for () {  # count-command target seconds
  for i in $(seq 1 $(( $3 * 4 ))); do [ "$($1)" -ge "$2" ] && return 0; sleep 0.25; done
  return 1
}
quarters () {
  expect "$1" 100,200 255,0,0 red; expect "$1" 500,100 0,255,0 green
  expect "$1" 100,300 0,0,255 blue; expect "$1" 500,400 128,128,128 grey
  expect "$1" 30,90 255,255,255 white-square
}

# --- 1: a client, its picture and input --------------------------------
$RDESKTOP -u test -p x -a 32 -N localhost:$PORT >"$OUT/rdesktop-32.log" 2>&1 & CPID=$!
wait_for ups 1 60 && ok "rdesktop (32 bpp) connected" || bad "rdesktop didn't come up"
sleep 3; shot rdesktop-32; quarters rdesktop-32
grep -q "^clients 1$" "$OUT/input.log" && ok "RDPServer\$Clients set" || bad "RDPServer\$Clients not set"
grep -A1 "^clients 1$" "$OUT/input.log" | grep -q "^overlay off$" && ok "EGL\$Overlay off while a client is connected" || bad "EGL\$Overlay not off with a client"
: >"$OUT/input.log"
xdotool mousemove 200 150 click 1 >/dev/null 2>&1; sleep 1
xdotool key a >/dev/null 2>&1; sleep 1
grep -q "^mouse 200 150$" "$OUT/input.log" && ok "mouse moved to 200,150" || bad "mouse: $(head -3 "$OUT/input.log" | tr '\n' ' ')"
grep -q "^key 70 down$" "$OUT/input.log" && grep -q "^key 70 up$" "$OUT/input.log" \
  && ok "click: Select down and up" || bad "click not seen"
grep -q "^key 3C down$" "$OUT/input.log" && ok "A key: &3C" || bad "A key not seen"

# --- 2: an error box opens on RISC OS ------------------------------------
ctl errorbox
sleep 3; shot errorbox
expect errorbox 320,240 255,0,255 "the error box (sent while it's open)"
expect errorbox 100,300 0,0,255 "the rest of the screen"
xdotool mousemove 320 240 click 1 >/dev/null 2>&1
for i in $(seq 1 20); do grep -q "error box closed by a click" "$OUT/server.log" && break; sleep 0.5; done
grep -q "error box closed by a click from the client" "$OUT/server.log" \
  && ok "the client's click reached RISC OS while the box was open" || bad "the click never arrived"
sleep 3; shot after-box
expect after-box 320,240 128,128,128 "the box gone again"
quarters after-box

# --- 3: Disconnect, mid-session ------------------------------------------
g=$(gones)
ctl disconnect
wait_for gones $((g + 1)) 5 && ok "Disconnect: the client is dropped at once" || bad "Disconnect didn't drop the client"
grep -q "client gone (disconnected from this computer)" "$OUT/server.log" && ok "and the log says why" || bad "no reason logged"
for i in $(seq 1 20); do kill -0 $CPID 2>/dev/null || break; sleep 0.5; done
kill -0 $CPID 2>/dev/null && { bad "rdesktop still connected"; kill $CPID; } || ok "rdesktop saw the connection close"
! grep -q 'auto-reconnect: "test" is back' "$OUT/server.log" && ok "and didn't connect again by itself (Disconnect is on purpose)" || bad "the client came back after Disconnect"
wait $CPID 2>/dev/null
grep -q "^clients 0$" "$OUT/input.log" && ok "RDPServer\$Clients back to 0" || bad "RDPServer\$Clients not cleared"
grep -A1 "^clients 0$" "$OUT/input.log" | grep -q "^overlay (unset)$" && ok "EGL\$Overlay unset again, as it was" || bad "EGL\$Overlay not put back"

# --- 4: Disconnect, mid-handshake ----------------------------------------
exec 3<>/dev/tcp/127.0.0.1/$PORT; printf '\x03' >&3
sleep 1.5
ctl status
sleep 0.5
grep "emu: status" "$OUT/server.log" | tail -1 | grep -q "connecting 1" && ok "a silent client is mid-handshake" || bad "not connecting: $(grep 'emu: status' "$OUT/server.log" | tail -1)"
g=$(gones)
ctl disconnect
wait_for gones $((g + 1)) 3 && ok "Disconnect mid-handshake drops it at once" || bad "Disconnect mid-handshake didn't"
exec 3>&-

# --- 5: the next client is fine ------------------------------------------
sleep 1
ctl "verbose 1"     # (the pointer's shapes are in the detailed log)
sleep 1
xfreerdp3 /v:localhost:$PORT /u:test /p:x /sec:rdp /cert:ignore /bpp:16 +clipboard >"$OUT/freerdp-16.log" 2>&1 & CPID=$!
u=$(ups)
wait_for ups $((u + 1)) 60 && ok "FreeRDP (16 bpp) connected" || bad "FreeRDP didn't come up"
sleep 3; shot freerdp-16; quarters freerdp-16
# RISC OS's pointer (0.3-test8): at first the Wimp's ptr_default sprite
# (8 x 6), as nothing has set one since the module started; then shape 2
# defined through WordV and chosen through ByteV; then off; then back
grep -q "pointer: RISC OS's shape 1 (8 x 6, hot spot 0,0)" "$OUT/server.log" \
  && ok "pointer: the Wimp's ptr_default sent at the start" || bad "pointer: $(grep 'pointer:' "$OUT/server.log" | head -2)"
ctl "pointer 2 20 10"; ctl "pointer select 2"
for i in $(seq 1 20); do grep -q "pointer: RISC OS's shape 2 (20 x 10, hot spot 1,1)" "$OUT/server.log" && break; sleep 0.5; done
grep -q "pointer: RISC OS's shape 2 (20 x 10, hot spot 1,1)" "$OUT/server.log" \
  && ok "pointer: a shape defined (OS_Word 21) and chosen (OS_Byte 106) goes to the client" \
  || bad "pointer: shape 2 not sent: $(grep 'pointer:' "$OUT/server.log" | tail -2)"
ctl "pointer select 0"
for i in $(seq 1 20); do grep -q "pointer: hidden" "$OUT/server.log" && break; sleep 0.5; done
grep -q "pointer: hidden" "$OUT/server.log" && ok "pointer: off (shape 0): hidden on the client" || bad "pointer: not hidden"
ctl "pointer select 1"
# The clipboard through the module (its entry, as the front end calls it;
# the alphabet here is Latin1): copied on the client
if command -v xclip >/dev/null; then
  printf 'From the client \xc2\xa3\xe2\x82\xac' | xclip -selection clipboard -i
  for i in $(seq 1 10); do [ -s "$OUT/clip/from-client.txt" ] && break; sleep 1; done
  printf 'From the client \xa3\x80' >"$OUT/clip-want1.txt"
  cmp -s "$OUT/clip/from-client.txt" "$OUT/clip-want1.txt" \
    && ok "clipboard (module): the client's text reached RISC OS in Latin1 (pound, euro &80)" \
    || bad "clipboard (module): from the client: $(od -c "$OUT/clip/from-client.txt" 2>&1 | head -2)"
  printf 'From RISC OS caf\xe9 \x80\n2' >"$OUT/clip/to-client.txt"
  sleep 2
  timeout 10 xclip -selection clipboard -o 2>/dev/null | tr -d '\r' >"$OUT/clip-got2.txt"
  printf 'From RISC OS caf\xc3\xa9 \xe2\x82\xac\n2' >"$OUT/clip-want2.txt"
  cmp -s "$OUT/clip-got2.txt" "$OUT/clip-want2.txt" \
    && ok "clipboard (module): RISC OS's Latin1 text pasted on the client as Unicode" \
    || bad "clipboard (module): to the client: $(od -c "$OUT/clip-got2.txt" 2>&1 | head -2)"
  pkill -x xclip 2>/dev/null
fi
# an error box while FreeRDP watches
ctl errorbox
sleep 3; shot freerdp-errorbox
expect freerdp-errorbox 320,240 255,0,255 "the error box"
xdotool mousemove 330 250 click 1 >/dev/null 2>&1
for i in $(seq 1 20); do [ "$(grep -c "error box closed by a click" "$OUT/server.log")" -ge 2 ] && break; sleep 0.5; done
[ "$(grep -c "error box closed by a click" "$OUT/server.log")" -ge 2 ] && ok "FreeRDP's click closed it" || bad "FreeRDP's click didn't arrive"
# another screen bank shown (double-buffering): not a mode change
g=$(gones)
ctl bank
sleep 3
[ "$(gones)" -eq "$g" ] && ! grep -q "desktop is now" "$OUT/server.log" \
  && ok "a screen bank swap isn't taken for a mode change" || bad "a bank swap ended or resized the session"
# output switched to a sprite in some program's turn (a runaway program,
# say), for many reads: the sprite's mode isn't the screen's
ctl "sprite 40"
sleep 8; shot freerdp-sprite
! grep -q "screen mode changed" "$OUT/server.log" && [ "$(gones)" -eq "$g" ] \
  && ok "output redirected to a sprite isn't taken for a mode change" || bad "redirected output: $(grep 'mode changed' "$OUT/server.log" | tail -1)"
expect freerdp-sprite 100,400 0,0,255 "the screen still sent while output is redirected: blue"
# a mode change while FreeRDP watches: the client is resized, carries on
ctl "mode 800x600"
for i in $(seq 1 30); do grep -q "desktop is now 800 x 600" "$OUT/server.log" && break; sleep 0.5; done
sleep 4; shot freerdp-resized
grep -q "the client's desktop is now 800 x 600" "$OUT/server.log" && ok "mode change: the client resized to 800 x 600" || bad "no resize"
expect freerdp-resized 700,550 128,128,128 "the new screen's grey"
expect freerdp-resized 100,400 0,0,255 "blue"
[ "$(gones)" -eq "$g" ] && ok "the session carried on through the mode change" || bad "the session ended at the mode change"
ctl "mode 640x480"
for i in $(seq 1 30); do grep -q "desktop is now 640 x 480" "$OUT/server.log" && break; sleep 0.5; done
grep -q "the client's desktop is now 640 x 480" "$OUT/server.log" && ok "and back" || bad "no resize back"
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null

# --- 5b: auto-reconnect ----------------------------------------------------
# The server thread thrown away (as when Alt-Break stops a program in the
# middle of the server's turn): the module starts the server again and cuts
# the connection; FreeRDP with /auto-reconnect connects again by itself,
# with the auto-reconnect cookie the server gave it.
sleep 2
u=$(ups)
backs () { grep -c 'auto-reconnect: "test" is back' "$OUT/server.log"; }
losts () { grep -c "the server was lost" "$OUT/server.log"; }
b=$(backs); l=$(losts)
# over TLS (0.2-test14), as Windows App now connects
xfreerdp3 /v:localhost:$PORT /u:test /p:x /sec:tls /cert:ignore /bpp:32 /auto-reconnect \
  /auto-reconnect-max-retries:10 >"$OUT/freerdp-arc.log" 2>&1 & CPID=$!
for i in $(seq 1 30); do [ "$(ups)" -gt "$u" ] && break; sleep 1; done
sleep 2
ctl unwind
for i in $(seq 1 40); do [ "$(backs)" -gt "$b" ] && break; sleep 1; done
[ "$(losts)" -gt "$l" ] && ok "the thread thrown away: the module started the server again" || bad "no restart after the thread was thrown away"
[ "$(backs)" -gt "$b" ] && [ "$(ups)" -ge $((u + 2)) ] \
  && ok "FreeRDP connected again by itself over TLS, with its auto-reconnect cookie" \
  || bad "no auto-reconnect ($(tail -3 "$OUT/freerdp-arc.log" | tr '\n' ' '))"
sleep 3; shot freerdp-arc
expect freerdp-arc 100,400 0,0,255 "after reconnecting: blue"
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null

# --- 5c: sound ------------------------------------------------------------
# The module's SharedSound process handler copies the pretend 48 kHz stream
# (every 7th buffer with no data, to be made silence) to the client over
# rdpsnd; Choices' mute (the SET_MUTE entry) silences the computer from
# then on while the client still gets the sound.
sleep 2
u=$(ups)
sums () { grep -c "sound ended: [0-9]* blocks sent" "$OUT/server.log"; }
s0=$(sums)
xfreerdp3 /v:localhost:$PORT /u:test /p:x /sec:rdp /cert:ignore /bpp:32 /sound:sys:fake >"$OUT/freerdp-sound.log" 2>&1 & CPID=$!
for i in $(seq 1 30); do [ "$(ups)" -gt "$u" ] && break; sleep 1; done
sleep 4
n0=$(grep -c "sound: to the client, 24000 Hz 16-bit stereo (from 48000 Hz" "$OUT/server.log")
[ "$n0" -ge 1 ] && ok "sound: the client takes 24 kHz 16-bit stereo (half the computer's 48)" || bad "sound: no format agreed: $(grep 'sound' "$OUT/server.log" | tail -2)"
grep -q "emu: sound handlers: 1" "$OUT/server.log" && ok "a SharedSound process handler is installed" || bad "no sound handler"
ctl "mute 1"
sleep 3
grep -q "emu: mute: 0" "$OUT/server.log" && ok "Choices' mute reaches the module" || bad "mute entry: $(grep 'emu: mute' "$OUT/server.log")"
grep "emu: sound: [0-9]* buffers, [1-9][0-9]* muted" "$OUT/server.log" >/dev/null \
  && ok "this computer muted from then on" || bad "not muted: $(grep 'emu: sound:' "$OUT/server.log" | tail -2 | tr '\n' ' ')"
ctl "mute 0"
sleep 3
[ "$(grep 'emu: sound: ' "$OUT/server.log" | tail -1 | sed -n 's/.* \([0-9]*\) muted/\1/p')" = 0 ] \
  && ok "and unmuted" || bad "still muted: $(grep 'emu: sound:' "$OUT/server.log" | tail -1)"
ctl takesound
for i in $(seq 1 12); do grep -q "another program took over the sound output" "$OUT/server.log" && break; sleep 0.5; done
grep -q "another program took over the sound output" "$OUT/server.log" \
  && ok "the sound output taken over: noticed, sound to the client stops, nothing breaks" || bad "takeover not noticed"
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null
for i in $(seq 1 20); do grep -q "emu: sound handlers: 0" "$OUT/server.log" && [ "$(grep -c 'emu: sound handlers: 0' "$OUT/server.log")" -ge "$(grep -c 'emu: sound handlers: 1' "$OUT/server.log")" ] && break; sleep 0.5; done
[ "$(grep -c 'emu: sound handlers: 0' "$OUT/server.log")" -ge "$(grep -c 'emu: sound handlers: 1' "$OUT/server.log")" ] \
  && ok "the handler is removed when the client goes" || bad "a sound handler left installed"
wait_for sums $((s0 + 1)) 10
line=$(grep "sound ended: [0-9]* blocks sent" "$OUT/server.log" | tail -1)
sent=$(echo "$line" | sed -n 's/.*sound ended: \([0-9]*\) blocks sent, \([0-9]*\) confirmed.*/\1/p')
conf=$(echo "$line" | sed -n 's/.*sound ended: \([0-9]*\) blocks sent, \([0-9]*\) confirmed.*/\2/p')
[ "${sent:-0}" -ge 100 ] && [ "${conf:-0}" -ge $((sent - 10)) ] && [ "${conf:-0}" -le "${sent:-0}" ] \
  && ok "sound: $sent blocks sent, $conf confirmed" || bad "sound: '$line'"
grep "sound ended: the sound system gave" "$OUT/server.log" | tail -1 | grep -q "gave [1-9][0-9]* buffers, [1-9][0-9]* with sound" \
  && ok "the log says what the sound system gave" || bad "no sound-system figures: '$line'"
grep -q "sound after 5 s: [1-9][0-9]* blocks sent" "$OUT/server.log" \
  && ok "and a report 5 s in" || bad "no 5 s report"
grep -q "sound after 5 s: output handler before ours &[0-9A-F]* (SharedSound's); SharedSound kept on" "$OUT/server.log" \
  && ok "the capture wrapped SharedSound's output handler" || bad "handler: $(grep 'output handler' "$OUT/server.log" | tail -1)"
# Choices' "send this computer's sound to the client" (SET_SOUND,
# 0.2-test22): off stops it at once; a client after that gets none.
u=$(ups)
xfreerdp3 /v:localhost:$PORT /u:test /p:x /sec:rdp /cert:ignore /bpp:32 /sound:sys:fake >"$OUT/freerdp-sound2.log" 2>&1 & CPID=$!
for i in $(seq 1 30); do [ "$(ups)" -gt "$u" ] && break; sleep 1; done
for i in $(seq 1 20); do [ "$(grep -c 'sound: to the client, 24000' "$OUT/server.log")" -gt "$n0" ] && break; sleep 0.5; done
h1=$(grep -c 'emu: sound handlers: 1' "$OUT/server.log")
ctl "sound 0"
for i in $(seq 1 20); do grep -q "sound: stopped (Choices)" "$OUT/server.log" && break; sleep 0.5; done
grep -q "emu: sound: 0" "$OUT/server.log" && grep -q "sound: stopped (Choices)" "$OUT/server.log" \
  && ok "Choices' sound off reaches the module and stops the sound at once" || bad "sound off: $(grep 'emu: sound: \|stopped (Choices)' "$OUT/server.log" | tr '\n' ' ')"
for i in $(seq 1 20); do [ "$(grep -c 'emu: sound handlers: 0' "$OUT/server.log")" -ge "$h1" ] && break; sleep 0.5; done
[ "$(grep -c 'emu: sound handlers: 0' "$OUT/server.log")" -ge "$h1" ] \
  && ok "and the handler is removed, the client still connected" || bad "handler left after sound off"
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null
sleep 2
u=$(ups)
n1=$(grep -c "sound: to the client, 24000" "$OUT/server.log")
xfreerdp3 /v:localhost:$PORT /u:test /p:x /sec:rdp /cert:ignore /bpp:32 /sound:sys:fake >"$OUT/freerdp-sound3.log" 2>&1 & CPID=$!
for i in $(seq 1 30); do [ "$(ups)" -gt "$u" ] && break; sleep 1; done
sleep 3
grep -q "sound: not sent (Choices" "$OUT/server.log" && [ "$(grep -c 'sound: to the client, 24000' "$OUT/server.log")" -eq "$n1" ] \
  && ok "with sound off, the next client gets none (and the log says why)" || bad "sound off, next client: $(grep 'sound' "$OUT/server.log" | tail -2 | tr '\n' ' ')"
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null
ctl "sound 1"
sleep 2

# --- 5f: running out of memory (0.2-test31; a tester's Windows 11 client
# made the module abort in libxrdp_send_pointer: a stream claim that failed
# went unchecked). With RISC OS giving no more memory and only so much
# free in the heap, a client connecting at each of these must never
# crash the module: the session ends with "out of memory", and the module
# goes on listening. Then, memory back, a client comes up as ever.
lost0=$(grep -c "the server was lost" "$OUT/server.log")
for keep in 64 512 1100 1600 2200 3000 4500 7000; do
  ctl "memfill $keep"
  sleep 1
  timeout 12 xfreerdp3 /v:localhost:$PORT /u:test /p:x /sec:rdp /cert:ignore /bpp:32 >"$OUT/freerdp-mem$keep.log" 2>&1
  ctl "memunfill"
  sleep 1
done
{ ! kill -0 $SPID 2>/dev/null || grep -qi "emu: fatal" "$OUT/server.log" \
    || [ "$(grep -c "the server was lost" "$OUT/server.log")" -gt "$lost0" ]; } \
  && bad "running out of memory: the module died or was lost ($(grep -i 'emu: fatal\|the server was lost' "$OUT/server.log" | tail -2 | tr '\n' ' '))" \
  || ok "running out of memory at 8 points: no abort, the server never lost"
grep -q "out of memory" "$OUT/server.log" \
  && ok "and the Log says so ($(grep -c 'out of memory' "$OUT/server.log") times)" \
  || bad "no 'out of memory' in the Log"
u=$(ups)
xfreerdp3 /v:localhost:$PORT /u:test /p:x /sec:rdp /cert:ignore /bpp:32 >"$OUT/freerdp-mem-after.log" 2>&1 & CPID=$!
for i in $(seq 1 30); do [ "$(ups)" -gt "$u" ] && break; sleep 1; done
[ "$(ups)" -gt "$u" ] && grep -q "memory: [0-9]* MB in use: [0-9]* MB for the screen, [0-9]* MB of RDPServer's most" "$OUT/server.log" \
  && ok "memory back: a client comes up, and the Log says the memory in use" \
  || bad "no client up after the memory came back"
grep -q "The client takes fast-path PDUs of up to [0-9]* bytes: 128 KB used" "$OUT/server.log" \
  && ok "FreeRDP's fast-path size capped at 128 KB (libxrdp patch 0009)" \
  || bad "no fast-path cap in the Log"
ctl heap; sleep 1
# (with EMU_WORKERS, the tile slots for MWC's threads are a second one)
blocks=1; [ -n "${EMU_WORKERS:-}" ] && blocks=2
grep "heap: area" "$OUT/server.log" | tail -1 | grep -q "big blocks $blocks," \
  && ok "the copy of the screen is an area of its own${EMU_WORKERS:+, the tile slots another}" \
  || bad "the screen's copy: $(grep 'heap: area' "$OUT/server.log" | tail -1)"
g=$(gones)
kill $CPID 2>/dev/null; sleep 1; kill -9 $CPID 2>/dev/null; wait $CPID 2>/dev/null
for i in $(seq 1 20); do [ "$(gones)" -gt "$g" ] && break; sleep 0.5; done
sleep 2
# the client gone: its areas removed, the heap given back to its size
# before (about 1.6 MB: the server, its key, and the 1 MB kept back)
ctl heap; sleep 1
h=$(grep "heap: area" "$OUT/server.log" | tail -1)
area=$(echo "$h" | sed -n 's/.*heap: area \([0-9]*\) KB.*/\1/p')
echo "$h" | grep -q "big blocks 0," && [ "${area:-99999}" -le 3072 ] \
  && ok "memory given back when the client went (heap ${area} KB, no other areas)" \
  || bad "memory not given back: $h"

# --- 5e: Choices' detailed log (SET_VERBOSE, 0.2-test26): off stops the
# 5-second figures at once, on brings them back, the client connected -----
u=$(ups)
xfreerdp3 /v:localhost:$PORT /u:test /p:x /sec:rdp /cert:ignore /bpp:32 >"$OUT/freerdp-verbose.log" 2>&1 & CPID=$!
for i in $(seq 1 30); do [ "$(ups)" -gt "$u" ] && break; sleep 1; done
sleep 6
f0=$(grep -c 'last 5 s:' "$OUT/server.log")
ctl "verbose 0"
for i in $(seq 1 10); do grep -q "detailed log off" "$OUT/server.log" && break; sleep 0.5; done
f1=$(grep -c 'last 5 s:' "$OUT/server.log")
sleep 11
f2=$(grep -c 'last 5 s:' "$OUT/server.log")
grep -q "emu: verbose: 0" "$OUT/server.log" && grep -q "detailed log off" "$OUT/server.log" \
  && [ "$f0" -gt 0 ] && [ "$f2" -eq "$f1" ] \
  && ok "Choices' detailed log off: no more 5-second figures ($f0 before)" \
  || bad "detailed log off: before $f0, at off $f1, 11 s later $f2"
ctl "verbose 1"
for i in $(seq 1 16); do [ "$(grep -c 'last 5 s:' "$OUT/server.log")" -gt "$f2" ] && break; sleep 0.5; done
grep -q "detailed log on" "$OUT/server.log" && [ "$(grep -c 'last 5 s:' "$OUT/server.log")" -gt "$f2" ] \
  && ok "and on again: the figures come back" || bad "detailed log on: $(grep -c 'last 5 s:' "$OUT/server.log") figures"
kill $CPID 2>/dev/null; sleep 1; kill -9 $CPID 2>/dev/null; wait $CPID 2>/dev/null
sleep 2

# --- 5d: only TLS (Choices) -------------------------------------------------
ctl "requiretls 1"
sleep 1
grep -q "emu: require TLS: 0" "$OUT/server.log" && ok "Choices' only-TLS reaches the module" || bad "requiretls entry: $(grep 'require TLS' "$OUT/server.log")"
u=$(ups)
timeout 20 xfreerdp3 /v:localhost:$PORT /u:test /p:x /sec:rdp /cert:ignore /bpp:32 >"$OUT/freerdp-rc4-refused.log" 2>&1
sleep 2
[ "$(ups)" -eq "$u" ] && grep -q "refused: it didn't ask for TLS" "$OUT/server.log" \
  && ok "a client without TLS is refused (the server requires TLS)" || bad "RC4 client with TLS required: $(grep -i 'requires\|client up' "$OUT/server.log" | tail -2 | tr '\n' ' ')"
xfreerdp3 /v:localhost:$PORT /u:test /p:x /sec:tls /cert:ignore /bpp:32 >"$OUT/freerdp-tls-only.log" 2>&1 & CPID=$!
wait_for ups $((u + 1)) 60 && ok "a TLS client still comes in" || bad "TLS client refused too"
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null
ctl "requiretls 0"
sleep 2

# --- 6: a wrong password --------------------------------------------------
sleep 2
u=$(ups)
$RDESKTOP -u test -p wrong -a 32 -N localhost:$PORT >"$OUT/wrongpw.log" 2>&1 & CPID=$!
for i in $(seq 1 60); do grep -q "the login screen for" "$OUT/server.log" && break; sleep 1; done
sleep 5
shot login
g=$(gones)
kill $CPID 2>/dev/null; wait $CPID 2>/dev/null
wait_for gones $((g + 1)) 30
grep -q 'the login screen for "test" (a wrong password sent)' "$OUT/server.log" && [ "$(ups)" -eq "$u" ] \
  && ok "a wrong password: the login screen, not the desktop" || bad "a wrong password: $(grep -i 'login' "$OUT/server.log" | tail -2 | tr '\n' ' ')"
grep -q "the login screen types with the UK keyboard layout (RISC OS keyboard 1)" "$OUT/server.log" \
  && ok "its keyboard layout read from RISC OS (OS_Byte 71)" || bad "login keyboard: $(grep 'keyboard layout' "$OUT/server.log" | tail -1)"
expect login 100,200 238,238,238 "the login panel, not the RISC OS screen"

# --- 6b: the desktop shut down (Service_ShutdownComplete, 0.2-test25) -------
# A click then may be the box's Restart: the page goes first, then the
# click; no reset follows here, so after 5 s it's over.
sleep 5
u=$(ups)
xfreerdp3 /v:localhost:$PORT /u:test /p:x /sec:tls /cert:ignore /bpp:32 /auto-reconnect \
  /auto-reconnect-max-retries:30 >"$OUT/freerdp-shutdown.log" 2>&1 & CPID=$!
wait_for ups $((u + 1)) 60 || bad "the client for the shutdown didn't come up"
sleep 3
ctl shutdowncomplete
sleep 1
xdotool mousemove 300 300 click 1 >/dev/null 2>&1
for i in $(seq 1 20); do grep -q "RISC OS is restarting: the client was told so" "$OUT/server.log" && break; sleep 0.5; done
sleep 1; shot shutdown-click
grep -q "the desktop has shut down: a click from the client" "$OUT/server.log" \
  && awk '/RISC OS is restarting: the client was told so/ && !p {p=NR} /click &70|KeyV down &70/ && p && !c {c=NR} END {exit !(p && c)}' "$OUT/server.log" \
  && ok "Service_ShutdownComplete, then a click: the page went, then the click" || bad "shutdown click: $(grep -i 'shut down\|restarting\|click' "$OUT/server.log" | tail -3 | tr '\n' ' ')"
expect shutdown-click 590,278 238,238,238 "the page, before the click reached RISC OS"
for i in $(seq 1 20); do grep -q "no restart followed the page" "$OUT/server.log" && break; sleep 0.5; done
grep -q "no restart followed the page" "$OUT/server.log" && ok "no reset followed: over after 5 s" || bad "the page state didn't end"
# (FreeRDP reconnecting by itself ignores SIGTERM: then -9)
kill $CPID 2>/dev/null; sleep 1; kill -9 $CPID 2>/dev/null; wait $CPID 2>/dev/null

# --- 7: RISC OS restarting (Service_PreReset, 0.2-test24) -------------------
# The page goes to the client before the reset; then the connection is
# closed (as the reset would) without a Disconnect. (After it the
# emulated server carries on with every socket closed under it, the
# listener too: on RISC OS the reset follows at once.)
sleep 5                         # (the wrong password above: 3 s of refusals)
u=$(ups)
xfreerdp3 /v:localhost:$PORT /u:test /p:x /sec:tls /cert:ignore /bpp:32 /auto-reconnect \
  /auto-reconnect-max-retries:30 >"$OUT/freerdp-reset.log" 2>&1 & CPID=$!
wait_for ups $((u + 1)) 60 || bad "the client for the restart didn't come up"
sleep 3
ctl prereset
for i in $(seq 1 20); do grep -q "emu: prereset done" "$OUT/server.log" && break; sleep 0.5; done
sleep 2; shot reset
grep -q "RISC OS is restarting: the client was told so" "$OUT/server.log" && grep -q "emu: prereset done" "$OUT/server.log" \
  && ok "Service_PreReset: the client is told, and the call returns" || bad "prereset: $(grep -i 'restart\|prereset' "$OUT/server.log" | tail -3 | tr '\n' ' ')"
expect reset 100,400 42,51,69 "the restarting page's background"
expect reset 590,278 238,238,238 "the restarting page's panel"
kill $CPID 2>/dev/null; sleep 1; kill -9 $CPID 2>/dev/null; wait $CPID 2>/dev/null

ctl stop
wait $SPID; st=$?
[ $st -eq 0 ] && ok "the emulated module ran without a fault" || { bad "modserver exit $st"; grep "FATAL\|last SWIs" "$OUT/server.log"; }
grep -q "emu: finalised: ok" "$OUT/server.log" && ok "the module was killed cleanly" || bad "finalisation: $(grep 'finalised' "$OUT/server.log")"
grep "longest turn" "$OUT/server.log"
echo "e2e (module): $fails failed"
[ $fails -eq 0 ]
