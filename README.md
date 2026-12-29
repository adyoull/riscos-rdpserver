# riscos-rdpserver

An RDP server for RISC OS, so the RISC OS desktop can be used from the
Remote Desktop clients built into Windows, macOS, iOS, Android and Linux.

**Status: 0.3 released.** Runs on a
Raspberry Pi 4 and an ARMX6 with RISC OS 5, used from Windows App on a Mac; also
tested from rdesktop and FreeRDP on Linux.
What's here:

- `server/`: **RDPServer 0.3**, built on xrdp 0.10.8's libxrdp. The server
  is a relocatable module (`src/mod`), so it keeps going while the desktop
  doesn't multitask (a Wimp error box, a program holding the machine, or
  one stopped with Alt-Break: the server restarts and clients reconnect
  by themselves); a desktop front end (icon bar icon, Status and Choices
  windows) runs it. TLS 1.2 (Mbed TLS, in the module; a self-signed
  certificate made from the server's key) for clients that ask for it,
  Standard RDP Security (RC4) for the rest; classic RDP bitmaps (interleaved RLE,
  32 bpp planar) at 8, 15, 16, 24 and 32 bpp, only the changed part of each 64x64 tile,
  areas of one colour as fills (OpaqueRect),
  from any RISC OS screen mode (2 to 256 colours through the palette,
  4096, 32K, 64K and 16M colours, RGB or BGR),
  mouse, scroll wheel and keyboard, RISC OS's own pointer shapes (the
  hourglass included), the clipboard both ways (text), sound to the client if chosen in Choices (RDPSND, PCM at 22 kHz or so),
  the screen compressed on MWC's worker cores too when MWC is loaded,
  a user name and password set in Choices (a login screen for clients
  that don't send them). One client at a time (RISC OS
  has one desktop and one user); heartbeats and network checks for TLS
  clients that take them, so a lost connection doesn't keep the next
  one out. A log, Choices:RDPServer.Log (start-up, connections, anything slow),
  with a detailed log for reporting problems as a Choices option.
  **For your own network only.** Video and 3D in a hardware overlay (Reel,
  EGL/Mesa programs) show as a black window on the client.

## Screenshots

What a client sees when a login is set and it hasn't sent the right
user name and password (Windows' Remote Desktop Connection, say):
nothing of the desktop is shown until the login is right.

![The login screen on the client](docs/images/login-screen.png)

The Choices window: the port, the login, sound, TLS only, and the
detailed log for reporting problems.

![RDPServer's Choices window](docs/images/choices.jpg)

The Status window with Windows App on a Mac connected.

![RDPServer's Status window](docs/images/status.jpg)

## Also here

- `probe/`: **RDPSProbe 0.2**, a test program for a Raspberry Pi. It
  measures how fast the screen can be read and compared, and checks that
  the mouse and keyboard can be driven the way a remote client would.

## Building RDPServer

Needs riscos-crossdev (as below), git and network access to github.com,
and for the Linux tests Xvfb, rdesktop, xfreerdp3, ImageMagick, xdotool and
the Python modules unicorn and pyelftools (pyelftools also for the module's
link: tools/modlink.py), and Pillow for the icons (tools/mksprites.py).

```sh
cd server
tools/fetch.sh                                    # xrdp and Mbed TLS, patched
make RCD_DIR=/path/to/riscos-crossdev             # build/RDPServer-0.3.zip
make RCD_DIR=/path/to/riscos-crossdev host qemu module check
tests/e2e.sh                                      # real clients, Linux build
RCD_DIR=/path/to/riscos-crossdev QEMU=1 tests/e2e.sh   # ARM build, alignment traps on
tests/e2e_module.sh                               # real clients, the module emulated
```

The RISC OS program (`!RDPServer.RDPServer`) is linked with the
toolchain's UnixLib. To use another riscos-unixlib release instead, make a
folder with its `include` (riscos-unixlib's `libunixlib/include` at that
release's tag) and its `libunixlib.a`, and pass `UNIXLIB=<folder>` to
`make`. The module has its own C library and doesn't use UnixLib.

## Building on GitHub

Every push and pull request is built and tested by GitHub Actions
(`.github/workflows/riscos-build.yml`), in the riscos-crossdev container
image for the release named in `.riscos-deps`:

- **build:** `tools/fetch.sh`, then `make all host qemu module check`: the
  RISC OS program, the module and the app zip (kept as the run's
  artifact), with the unit tests (also as ARM code under
  qemu-arm-aligntrap), the Fake RISC OS tests and the module in the
  Unicorn emulator;
- **e2e:** `tests/e2e.sh` and `tests/e2e_module.sh`, with rdesktop and
  FreeRDP in a virtual display against the Linux build and the emulated
  module (their logs are kept if they fail).

Once a day `.github/workflows/riscos-deps-update.yml` looks for a newer
riscos-crossdev release; if there is one, it builds with it and opens a
pull request saying whether that passed. Nothing is merged or released
by itself. (Repository settings: Actions > General > Workflow
permissions "Read and write", and "Allow GitHub Actions to create and
approve pull requests".)

The same build on your own machine, with Docker:

```sh
docker run --rm -v "$PWD":/src ghcr.io/adyoull/riscos-crossdev:1.21 sh -c \
  'apt-get update -qq && apt-get install -y -qq python3-pyelftools python3-pil && cd server && tools/fetch.sh && make RCD_DIR=$RCD_DIR all host qemu module check'
```

## Building RDPSProbe

Needs [riscos-crossdev](https://github.com/adyoull/riscos-crossdev) (a
tagged release, with `make prebuilt` done).

```sh
cd probe
make RCD_DIR=/path/to/riscos-crossdev check   # checks, fake RISC OS and QEMU tests
make RCD_DIR=/path/to/riscos-crossdev         # out/RDPSProbe-0.2.zip
```

On RISC OS, unzip it and double-click `!RDPSProbe`. It needs
SharedUnixLibrary and ARMEABISupport (PackMan). It writes `Report` inside
the application.

## Licence

MIT (see `LICENSE`). The server is built with xrdp's libxrdp and Mbed TLS
(both Apache-2.0), fetched at build time: see `LICENCES.md`.

Parts of this program were written with the help of an AI assistant.
