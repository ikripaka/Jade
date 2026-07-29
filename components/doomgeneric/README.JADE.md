# DoomGeneric in Jade

This directory vendors the portable DoomGeneric core from the local reference
checkout at `../doomgeneric`, revision `dcb7a8d` (2026-07-29).

The original desktop backend is intentionally not included.  Jade supplies
the six `DG_*` platform callbacks in `main/doom/doom_ui.c`, and
`w_file_jade.c` reads the game IWAD from firmware-provided memory rather than
a host filesystem.

The DoomGeneric and Doom engine sources are GPL-2.0-or-later; their complete
license is in [LICENSE](LICENSE).  No IWAD/game data is included here.  The
firmware asset workflow must use game data the device owner is entitled to
use, and generated WAD files stay out of version control.
