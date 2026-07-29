# Doom app for Jade Plus — Design

**Status:** firmware build verified; device launch diagnosis in progress.

**Target:** a personal, unlocked Jade Plus development device. This is an
optional toy application, not an upstream Jade feature and not wallet software.

## Scope

The app is available at `Options → Settings → Games → Doom` when
`CONFIG_DOOM_APP=y`. It starts Doom 1 E1M1 at Hurt Me Plenty, without sound or
music. Its purpose is a compact, playable Doom proof of concept that behaves
like the adjacent chess app: normal Jade activity, standard input events, and
the usual firmware build/flash workflow.

The initial version deliberately does not support a full campaign, saves,
networking, audio, or a safe engine teardown. Leaving Doom returns to Jade's
dashboard and resets the in-engine game to E1M1. The engine allocation remains
resident until reboot, but reopening Doom never resumes the previous level or
player state.

## Engine and assets

`components/doomgeneric/` vendors DoomGeneric (GPL-2.0-or-later) from the local
reference checkout. Jade implements its six `DG_*` callbacks in
`main/doom/doom_ui.c`, advancing the engine one tick at a time from the normal
Jade activity loop.

The one-off Doom setup is intentionally different: it runs on a short-lived
96 KiB PSRAM-backed task, because the regular Jade dashboard task has only a
12 KiB stack and Doom's WAD/renderer initialization is substantially deeper.
During this transition the app shows `LOAD / WAIT`; the temporary task prepares
the first framebuffer but does not access Jade GUI nodes. The dashboard task
publishes that frame and continues all subsequent game ticks and input.

During that startup window, DoomGeneric's fatal handler unwinds back to the
temporary task and Jade displays its original error text. This is deliberately
limited to initialization: a desktop-style `exit()` would otherwise invoke
Jade's global abort wrapper and hide the real error as `WRAPPED:0`.

The source tree ships no IWAD. `tools/doom/strip_wad.c` takes a Doom 1 IWAD the
owner is entitled to use and makes `main/doom/doom1_jade.wad`, a git-ignored
input to the local build. The tool retains E1M1 and only the sprites/flats
needed there; it strips music, sound effects, demos, and other maps. The WAD is
embedded into the firmware, where `w_file_jade.c` exposes it as an in-memory
IWAD rather than a host filesystem file.

## Display and controls

The native DoomGeneric framebuffer is 320×200 RGB565. Jade nearest-neighbour
scales it to a 272×170 viewport, leaving 48 pixels for a control panel. The
build rejects displays below 320×170, so use Jade Plus or a matching larger
development display.

| Input | Default action |
| --- | --- |
| One left/right device-button press | Turn left/right |
| Hold left and right buttons together | Move forward until either button is released |
| Centre/front button | Fire |
| Hold left + centre + right for 150 ms, then release | Open control menu |
| `Settings → Games → Doom controls` | A dedicated device screen that states the four gameplay gestures |
| **Doom controls**: Turn / forward | Restore the default side-button and side-chord mapping |
| **Doom controls**: Move (forward/back) | Left/right buttons become forward/back |
| **Doom controls**: More actions | One-shot Use door/switch, Show/hide automap, and Exit & reset Doom |

Each physical navigation click produces one Doom game-tic of that action. In
Combat mode directly maps one side click to a turn. The simultaneous left/right
chord holds Doom's forward key until either side button is released, rather
than becoming an accidental centre-button fire. The
game alone polls the Jade Plus button GPIOs to recognize the three-button menu
chord; no general Jade input gesture or normal navigation behavior is changed.
The existing left/right chord is therefore not allowed to fire Doom's weapon.
The
in-game panel labels the deliberate chord `3H:MENU`; it also shows the active
mapping (`TURN`/`L+R HOLD` or `MOVE`/`F/B`), `GO FWD`, and `MID FIRE`. The
controls menu uses Jade's maximum of four menu items per page: the first page
includes the dedicated **Three-button guide**, and its **More actions** entry
opens the second page. This keeps all requested actions available without
causing Jade's menu-size assertion.

Move is retained as a deliberate menu-selected mode for forward/back travel.
Centre/fire remains available in either mode. Use-door/switch and automap are
one-shot menu actions that immediately return to the game. Exit is available
only from this control menu and requests DoomGeneric's normal new-game path,
so the next launch starts cleanly at E1M1.

## Memory and flash budget

Jade Plus's standard partition table has two 4,024 KiB OTA application slots.
The renderer's large persistent arrays (`visplanes`, `openings`, and the view
angle lookup) carry `EXT_RAM_BSS_ATTR`, placing them in Jade Plus PSRAM instead
of internal DRAM. Dynamic Doom allocations larger than the ESP-IDF internal
allocation threshold also prefer PSRAM. Doom starts with a 2 MiB zone
(`-mb 2`): a 4 MiB zone cannot be reserved alongside the running Jade firmware,
while the E1M1 asset has been verified through startup and 70 game ticks at
2 MiB.

The Doom viewport buffer is released when the app exits, as are the input
queues and managed Doom activities. This avoids accumulating GUI/frame
allocations across repeated opens. DoomGeneric itself remains resident until
reboot because it has no safe deinitialization API; its supported deferred
new-game path resets E1M1 state on exit without allocating a second zone. If
the viewport allocation cannot be made, Jade reports `Doom needs more RAM`
rather than aborting at `malloc_ext.h:30`; reboot before retrying.

With the reference asset used for the first build:

| Item | Measurement |
| --- | ---: |
| Generated E1M1 WAD | 2,081,038 bytes (1.98 MiB) |
| Final Jade image | 3,750,000 bytes (3.58 MiB) |
| OTA application slot | 4,120,576 bytes (4,024 KiB) |

The image fits with roughly 372 KiB of flash capacity remaining. The generated
WAD is input-specific; always rebuild and verify the final image after changing
the source IWAD or port.

## Build and device workflow

Create the local `doom1_jade.wad`, select `jade_v2 --dev --doom`, and build
with `idf.py all && idf.py size` in the pinned `blockstream/jade_builder`
container. The exact copy-and-paste Docker and host-flashing commands are in
the repository [Doom app guide](../../../README.md#build-and-flash-on-a-jade-plus-development-device).
Flash only the bootloader (`0x0`), partition table (`0x8000`), OTA data
(`0x1a000`), and application (`0x20000`) partitions. Do not write the NVS
partition at `0xA000`. If automatic flashing cannot connect, power the
development device off and hold Select + Power for ten seconds; its blank
screen indicates download mode.

## Validation

The source has been built with the pinned `blockstream/jade_builder` ESP-IDF
container using `jade_v2 --dev --doom`. The build first exposed
internal-DRAM overflow, then passed after moving the renderer's persistent
arrays to PSRAM. E1M1, the game controls, and one-tic input delivery have been
confirmed on an unlocked Jade Plus. The continuing acceptance test is: enter
Doom from the Games menu, verify the game-local three-button chord, single
side-button turns, the simultaneous left/right forward chord, forward/back
movement mode, fire, use a door, automap, and exit/reopen at a fresh E1M1
state without an allocation error.
