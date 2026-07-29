// Jade in-memory WAD file implementation.  This is the only WAD backend in
// the firmware: Jade does not use the desktop filesystem path from DoomGeneric.

#include <limits.h>
#include <string.h>

#include "w_file.h"
#include "w_file_jade.h"
#include "z_zone.h"

typedef struct {
    wad_file_t wad;
} jade_wad_file_t;

static const uint8_t* jade_iwad_data;
static size_t jade_iwad_length;

extern wad_file_class_t jade_wad_file;

void doomgeneric_jade_set_iwad(const uint8_t* data, size_t length)
{
    jade_iwad_data = data;
    jade_iwad_length = length;
}

int doomgeneric_jade_has_iwad(void)
{
    return jade_iwad_data != NULL && jade_iwad_length != 0;
}

static wad_file_t* W_Jade_OpenFile(char* path)
{
    (void)path;

    if (!jade_iwad_data || jade_iwad_length > UINT_MAX) {
        return NULL;
    }

    jade_wad_file_t* const result = Z_Malloc(sizeof(*result), PU_STATIC, NULL);
    result->wad.file_class = &jade_wad_file;
    result->wad.mapped = (byte*)jade_iwad_data;
    result->wad.length = (unsigned int)jade_iwad_length;
    return &result->wad;
}

static void W_Jade_CloseFile(wad_file_t* wad)
{
    Z_Free(wad);
}

static size_t W_Jade_Read(wad_file_t* wad, unsigned int offset, void* buffer, size_t buffer_len)
{
    if (offset > wad->length) {
        return 0;
    }

    const size_t available = wad->length - offset;
    const size_t count = buffer_len < available ? buffer_len : available;
    memcpy(buffer, wad->mapped + offset, count);
    return count;
}

wad_file_class_t jade_wad_file = {
    W_Jade_OpenFile,
    W_Jade_CloseFile,
    W_Jade_Read,
};
