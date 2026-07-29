#ifndef DOOM_GENERIC
#define DOOM_GENERIC

#include <stdlib.h>
#include <stdint.h>

// Jade has external PSRAM and enables ESP-IDF's external-BSS linker section.
// The renderer's largest persistent work arrays live there so the firmware
// leaves enough internal DRAM for the wallet and FreeRTOS.
#ifdef ESP_PLATFORM
#include "esp_attr.h"
#define DG_EXTERNAL_BSS EXT_RAM_BSS_ATTR
#else
#define DG_EXTERNAL_BSS
#endif

#ifndef DOOMGENERIC_RESX
#define DOOMGENERIC_RESX 640
#endif  // DOOMGENERIC_RESX

#ifndef DOOMGENERIC_RESY
#define DOOMGENERIC_RESY 400
#endif  // DOOMGENERIC_RESY


#ifdef CMAP256

typedef uint8_t pixel_t;

#else  // CMAP256

typedef uint32_t pixel_t;

#endif  // CMAP256


extern pixel_t* DG_ScreenBuffer;

#ifdef __cplusplus
extern "C" {
#endif

void doomgeneric_Create(int argc, char **argv);
void doomgeneric_Tick();


//Implement below functions for your platform
void DG_Init();
void DG_DrawFrame();
void DG_SleepMs(uint32_t ms);
uint32_t DG_GetTicksMs();
int DG_GetKey(int* pressed, unsigned char* key);
void DG_SetWindowTitle(const char * title);
// Optional platform fatal-error hook. Jade uses it only while the engine is
// starting, so Doom's detailed error is shown instead of aborting firmware.
void DG_FatalError(const char* message);

#ifdef __cplusplus
}
#endif

#endif //DOOM_GENERIC
