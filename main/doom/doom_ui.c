#ifndef AMALGAMATED_BUILD
#include "doom_ui.h"
#ifdef CONFIG_DOOM_APP

#include "../button_events.h"
#include "../gui.h"
#include "../ui.h"

// This activity establishes the Jade lifetime and menu wiring before the
// DoomGeneric core is imported. The next change replaces it with the playable
// renderer while preserving this blocking-subflow contract.
void doom_ui_run(void)
{
    gui_activity_t* const previous = gui_current_activity();
    btn_data_t hdrbtns[] = { { .txt = "=", .font = JADE_SYMBOLS_16x16_FONT, .ev_id = BTN_SETTINGS_GAMES_EXIT },
        { .txt = NULL, .font = GUI_DEFAULT_FONT, .ev_id = GUI_BUTTON_EVENT_NONE } };
    btn_data_t menubtns[] = { { .txt = "Doom engine loading", .font = GUI_DEFAULT_FONT, .ev_id = BTN_SETTINGS_GAMES_EXIT } };
    gui_activity_t* const activity = make_menu_activity("Doom", hdrbtns, 2, menubtns, 1);

    gui_set_current_activity(activity);
    gui_activity_wait_event(activity, GUI_BUTTON_EVENT, BTN_SETTINGS_GAMES_EXIT, NULL, NULL, NULL, 0);

    if (previous) {
        gui_set_current_activity(previous);
    }
}

#endif // CONFIG_DOOM_APP
#endif // AMALGAMATED_BUILD
