// Jade in-memory IWAD source for DoomGeneric.

#ifndef DOOMGENERIC_W_FILE_JADE_H
#define DOOMGENERIC_W_FILE_JADE_H

#include <stddef.h>
#include <stdint.h>

// Set the single IWAD exposed to the Doom engine before doomgeneric_Create().
// The data must remain valid until the engine is shut down.
void doomgeneric_jade_set_iwad(const uint8_t* data, size_t length);

// True after a non-empty IWAD has been registered.
int doomgeneric_jade_has_iwad(void);

#endif
