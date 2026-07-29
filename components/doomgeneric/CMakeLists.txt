# DoomGeneric core, used only by the optional CONFIG_DOOM_APP Jade game.
# Platform callbacks live in main/doom/doom_ui.c; this component deliberately
# carries no desktop (X11/SDL) backend.
if(CONFIG_DOOM_APP)
    idf_component_register(SRC_DIRS "doomgeneric"
                           INCLUDE_DIRS "doomgeneric")

    # The Doom renderer itself is 320x200. Keeping its backing buffer at that
    # native resolution avoids the 640x400 default allocation; Jade performs
    # the final 320x200 -> 272x170 RGB565 scale in its display adapter.
    target_compile_definitions(${COMPONENT_LIB} PRIVATE DOOMGENERIC_RESX=320 DOOMGENERIC_RESY=200 DOOMGENERIC_JADE=1)

    # The imported 1990s/Chocolate-Doom-derived sources trigger numerous legacy
    # diagnostics under Jade's project-wide -Werror=all policy. Keep that policy
    # for Jade's adapter while compiling this third-party component without
    # warning diagnostics.
    target_compile_options(${COMPONENT_LIB} PRIVATE -w)
else()
    # Keep the component discoverable without compiling imported Doom code into
    # a normal Jade build.
    idf_component_register()
endif()
