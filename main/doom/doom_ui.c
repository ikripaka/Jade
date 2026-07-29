#ifndef AMALGAMATED_BUILD
#include "doom_ui.h"
#ifdef CONFIG_DOOM_APP

#include "doomgeneric.h"
#include "doomkeys.h"
#include "g_game.h"
#include "w_file_jade.h"

#include "../button_events.h"
#include "../gui.h"
#include "../idletimer.h"
#include "../jade_assert.h"
#include "../ui.h"
#include "../utils/temporary_stack.h"

#include <driver/gpio.h>
#include <esp_heap_caps.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include <setjmp.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

// The engine retains its authentic 320x200 output.  The panel is intentionally
// narrow: it leaves the playable viewport at the original 8:5 aspect ratio.
#define DOOM_PANEL_WIDTH 48
#define DOOM_VIEW_WIDTH (CONFIG_DISPLAY_WIDTH - DOOM_PANEL_WIDTH)
#define DOOM_VIEW_HEIGHT CONFIG_DISPLAY_HEIGHT
#define DOOM_MIN_TIMEOUT_SECS 900
#define DOOM_DOUBLE_CLICK_WINDOW_US (300 * 1000)
#define DOOM_MENU_HOLD_WINDOW_US (500 * 1000)
#define DOOM_MENU_RELEASE_SETTLE_US (100 * 1000)
// Doom's setup reaches deeply through the WAD, renderer, and game state.
// The normal Jade dashboard task has a 12 KiB stack, which is deliberately
// compact.  Initialise the engine on a short-lived PSRAM-backed task instead
// (the same pattern used by the Chess search), then run steady-state tics on
// the dashboard task.
// Doom's initial setup can traverse more deeply than a normal game tic. Keep
// a generous PSRAM stack here so the FreeRTOS stack-canary never turns that
// recoverable startup work into a firmware-wide abort.
#define DOOM_INIT_STACK (96 * 1024)
#define DOOM_STARTUP_ERROR_LEN 120

#if CONFIG_DISPLAY_WIDTH < 320 || CONFIG_DISPLAY_HEIGHT < 170
#error "CONFIG_DOOM_APP requires the 320x170 Jade Plus display (or larger libjade/qemu display)."
#endif

typedef enum {
    DOOM_CONTROL_COMBAT,
    DOOM_CONTROL_MOVE,
} doom_control_t;

typedef enum {
    DOOM_CONTROLS_MAIN,
    DOOM_CONTROLS_ACTIONS,
} doom_controls_page_t;

typedef struct {
    int pressed;
    unsigned char key;
} doom_key_event_t;

typedef enum {
    DOOM_TURN_TAP_NONE,
    DOOM_TURN_TAP_LEFT,
    DOOM_TURN_TAP_RIGHT,
} doom_turn_tap_t;

typedef struct {
    gui_view_node_t* board;
    gui_view_node_t* mode;
    gui_view_node_t* action;
    gui_view_node_t* help;
} doom_nodes_t;

static doom_nodes_t s_nodes;
static Picture s_picture;
static uint16_t* s_jade_frame;
static QueueHandle_t s_raw_events;
static QueueHandle_t s_key_events;
// DoomGeneric's I_GetEvent() drains keys until it sees a key-up. Insert a
// zero-key result after each key-down, so a Jade click is visible to Doom for
// one complete game tic rather than down/up cancelling within the same tic.
static bool s_end_key_poll_after_keydown;
static bool s_engine_created;
static volatile bool s_engine_initialising;
static jmp_buf s_engine_startup_error_jump;
static volatile bool s_engine_startup_error_jump_active;
static char s_engine_startup_error[DOOM_STARTUP_ERROR_LEN];
static doom_control_t s_control = DOOM_CONTROL_COMBAT;
static doom_turn_tap_t s_pending_turn_tap;
static int64_t s_pending_turn_tap_time_us;
static bool s_side_chord_seen;
static bool s_menu_chord_held;
static int64_t s_menu_chord_start_us;
static int64_t s_menu_chord_release_us;
static bool s_menu_chord_discarding_clicks;

// `idf_component_register(EMBED_FILES ...)` creates these symbols when a
// developer has generated main/doom/doom1_jade.wad locally.  The data is not
// versioned because it is game data, not Jade source code.
#ifdef DOOM_JADE_HAS_IWAD
extern const uint8_t doom_iwad_start[] asm("_binary_doom1_jade_wad_start");
extern const uint8_t doom_iwad_end[] asm("_binary_doom1_jade_wad_end");
#endif

static void doom_enqueue_key(const unsigned char key)
{
    if (!s_key_events) return;

    const doom_key_event_t down = { .pressed = 1, .key = key };
    const doom_key_event_t up = { .pressed = 0, .key = key };
    // Key presses are intentionally short. DG_GetKey() yields after the down
    // event so its paired up event is processed by the following game tic.
    (void)xQueueSend(s_key_events, &down, 0);
    (void)xQueueSend(s_key_events, &up, 0);
}

static void doom_clear_pending_turn_tap(void)
{
    s_pending_turn_tap = DOOM_TURN_TAP_NONE;
    s_pending_turn_tap_time_us = 0;
}

static void doom_send_pending_turn_tap(void)
{
    if (s_pending_turn_tap == DOOM_TURN_TAP_LEFT) {
        doom_enqueue_key(KEY_LEFTARROW);
    } else if (s_pending_turn_tap == DOOM_TURN_TAP_RIGHT) {
        doom_enqueue_key(KEY_RIGHTARROW);
    }
    doom_clear_pending_turn_tap();
}

// Combat controls use a single side tap to turn and two quick taps on that
// same side to strafe. Delay the single-turn event until the double-click
// window expires.
static void doom_handle_combat_tap(const doom_turn_tap_t tap)
{
    const int64_t now_us = esp_timer_get_time();

    if (s_pending_turn_tap != DOOM_TURN_TAP_NONE) {
        if (s_pending_turn_tap == tap && now_us - s_pending_turn_tap_time_us <= DOOM_DOUBLE_CLICK_WINDOW_US) {
            doom_clear_pending_turn_tap();
            doom_enqueue_key(tap == DOOM_TURN_TAP_LEFT ? KEY_STRAFE_L : KEY_STRAFE_R);
            return;
        }

        // A different direction (or a late second press) completes the first
        // click as a turn and starts a fresh click for this direction.
        doom_send_pending_turn_tap();
    }

    s_pending_turn_tap = tap;
    s_pending_turn_tap_time_us = now_us;
}

static void doom_flush_pending_turn_tap(void)
{
    if (s_pending_turn_tap != DOOM_TURN_TAP_NONE
        && esp_timer_get_time() - s_pending_turn_tap_time_us > DOOM_DOUBLE_CLICK_WINDOW_US) {
        doom_send_pending_turn_tap();
    }
}

// Jade Plus's normal GUI exposes only click events. Poll its three button GPIOs
// while Doom is running so this game alone can reserve a deliberate all-three
// hold for its control menu. The global Jade navigation gestures stay intact.
static bool doom_poll_menu_chord(void)
{
#if defined(CONFIG_INPUT_BTN_A) && defined(CONFIG_INPUT_BTN_B) && defined(CONFIG_INPUT_FRONT_SW) \
    && CONFIG_INPUT_BTN_A >= 0 && CONFIG_INPUT_BTN_B >= 0 && CONFIG_INPUT_FRONT_SW >= 0
    const bool left_pressed = gpio_get_level(CONFIG_INPUT_BTN_A) == 0;
    const bool right_pressed = gpio_get_level(CONFIG_INPUT_BTN_B) == 0;
    const bool centre_pressed = gpio_get_level(CONFIG_INPUT_FRONT_SW) == 0;
    const int64_t now_us = esp_timer_get_time();

    // The stock navigation input turns a left/right chord into a front click
    // when released. Remember it so Doom can ignore that accidental action.
    if (left_pressed && right_pressed) {
        s_side_chord_seen = true;
    }

    if (!s_menu_chord_held && left_pressed && right_pressed && centre_pressed) {
        if (!s_menu_chord_start_us) {
            s_menu_chord_start_us = now_us;
        } else if (now_us - s_menu_chord_start_us >= DOOM_MENU_HOLD_WINDOW_US) {
            s_menu_chord_held = true;
            s_menu_chord_start_us = 0;
        }
    } else if (!s_menu_chord_held) {
        s_menu_chord_start_us = 0;
    }

    // Wait for all three releases and the input callback's short posting delay
    // before changing activity. That prevents release clicks from selecting an
    // item in the freshly opened menu.
    if (s_menu_chord_held && !left_pressed && !right_pressed && !centre_pressed) {
        s_menu_chord_discarding_clicks = true;
        if (!s_menu_chord_release_us) {
            s_menu_chord_release_us = now_us;
        } else if (now_us - s_menu_chord_release_us >= DOOM_MENU_RELEASE_SETTLE_US) {
            s_menu_chord_held = false;
            s_menu_chord_release_us = 0;
            return true;
        }
    }
#endif
    return false;
}

static void doom_gui_event_handler(void* handler_arg, esp_event_base_t base, int32_t id, void* event_data)
{
    (void)handler_arg;
    (void)base;
    (void)event_data;

    if (s_raw_events) {
        (void)xQueueSend(s_raw_events, &id, 0);
    }
}

static void doom_drain_raw_events(void)
{
    int32_t ignored;
    while (s_raw_events && xQueueReceive(s_raw_events, &ignored, 0) == pdTRUE) {
    }
}

static void doom_release_ui_buffers(void)
{
    if (s_jade_frame) {
        free(s_jade_frame);
        s_jade_frame = NULL;
        memset(&s_picture, 0, sizeof(s_picture));
    }
    if (s_raw_events) {
        vQueueDelete(s_raw_events);
        s_raw_events = NULL;
    }
    if (s_key_events) {
        vQueueDelete(s_key_events);
        s_key_events = NULL;
    }
    s_end_key_poll_after_keydown = false;
    doom_clear_pending_turn_tap();
    s_side_chord_seen = false;
    s_menu_chord_held = false;
    s_menu_chord_start_us = 0;
    s_menu_chord_release_us = 0;
    s_menu_chord_discarding_clicks = false;
}

static void doom_update_control_panel(void)
{
    switch (s_control) {
    case DOOM_CONTROL_COMBAT:
        gui_update_text(s_nodes.mode, "TURN");
        gui_update_text(s_nodes.action, "L/R 2X");
        break;
    case DOOM_CONTROL_MOVE:
        gui_update_text(s_nodes.mode, "MOVE");
        gui_update_text(s_nodes.action, "F/B");
        break;
    }
    gui_update_text(s_nodes.help, "3H:MENU");
}

static void doom_show_loading_panel(void)
{
    gui_update_text(s_nodes.mode, "LOAD");
    gui_update_text(s_nodes.action, "WAIT");
    gui_update_text(s_nodes.help, "DOOM");
}

static gui_activity_t* make_doom_activity(void)
{
    gui_activity_t* const activity = gui_make_activity();
    gui_view_node_t* hsplit;
    gui_make_hsplit(&hsplit, GUI_SPLIT_ABSOLUTE, 2, DOOM_VIEW_WIDTH, DOOM_PANEL_WIDTH);
    gui_set_parent(hsplit, activity->root_node);

    gui_make_picture(&s_nodes.board, NULL);
    gui_set_parent(s_nodes.board, hsplit);

    gui_view_node_t* panel;
    gui_make_vsplit(&panel, GUI_SPLIT_RELATIVE, 5, 20, 20, 20, 20, 20);
    gui_set_parent(panel, hsplit);

    gui_view_node_t* line;
    gui_make_fill(&line, TFT_BLACK, FILL_PLAIN, panel);
    gui_make_text_font(&s_nodes.mode, "TURN", TFT_WHITE, SMALL_FONT);
    gui_set_align(s_nodes.mode, GUI_ALIGN_CENTER, GUI_ALIGN_MIDDLE);
    gui_set_parent(s_nodes.mode, line);

    gui_make_fill(&line, TFT_BLACK, FILL_PLAIN, panel);
    gui_make_text_font(&s_nodes.action, "L/R 2X", TFT_LIGHTGREY, SMALL_FONT);
    gui_set_align(s_nodes.action, GUI_ALIGN_CENTER, GUI_ALIGN_MIDDLE);
    gui_set_parent(s_nodes.action, line);

    gui_view_node_t* text;
    gui_make_fill(&line, TFT_BLACK, FILL_PLAIN, panel);
    gui_make_text_font(&text, "2X STRF", TFT_WHITE, SMALL_FONT);
    gui_set_align(text, GUI_ALIGN_CENTER, GUI_ALIGN_MIDDLE);
    gui_set_parent(text, line);

    gui_make_fill(&line, TFT_BLACK, FILL_PLAIN, panel);
    gui_make_text_font(&text, "MID FIRE", TFT_WHITE, SMALL_FONT);
    gui_set_align(text, GUI_ALIGN_CENTER, GUI_ALIGN_MIDDLE);
    gui_set_parent(text, line);

    gui_make_fill(&line, TFT_BLACK, FILL_PLAIN, panel);
    gui_make_text_font(&s_nodes.help, "3H:MENU", TFT_LIGHTGREY, SMALL_FONT);
    gui_set_align(s_nodes.help, GUI_ALIGN_CENTER, GUI_ALIGN_MIDDLE);
    gui_set_parent(s_nodes.help, line);

    return activity;
}

static gui_activity_t* make_doom_controls_activity(const doom_controls_page_t page)
{
    btn_data_t hdrbtns[] = { { .txt = "=", .font = JADE_SYMBOLS_16x16_FONT,
                                  .ev_id = page == DOOM_CONTROLS_MAIN ? BTN_DOOM_RESUME : BTN_DOOM_PREV },
        { .txt = NULL, .font = GUI_DEFAULT_FONT, .ev_id = GUI_BUTTON_EVENT_NONE } };

    // The native Jade menu helper supports no more than four items. Keep the
    // guide and movement choices together, then place infrequent actions on a
    // second page so a three-button hold cannot enter an invalid activity.
    if (page == DOOM_CONTROLS_MAIN) {
        btn_data_t buttons[] = { { .txt = "Three-button guide", .font = GUI_DEFAULT_FONT, .ev_id = BTN_DOOM_MENU },
            { .txt = "Turn / strafe", .font = GUI_DEFAULT_FONT, .ev_id = BTN_DOOM_TURN },
            { .txt = "Move (forward/back)", .font = GUI_DEFAULT_FONT, .ev_id = BTN_DOOM_MOVE },
            { .txt = "More actions", .font = GUI_DEFAULT_FONT, .ev_id = BTN_DOOM_MORE } };
        return make_menu_activity("Doom controls", hdrbtns, 2, buttons, 4);
    }

    btn_data_t buttons[] = { { .txt = "Use door / switch", .font = GUI_DEFAULT_FONT, .ev_id = BTN_DOOM_USE },
        { .txt = "Show/hide automap", .font = GUI_DEFAULT_FONT, .ev_id = BTN_DOOM_MAP },
        { .txt = "Exit & reset Doom", .font = GUI_DEFAULT_FONT, .ev_id = BTN_DOOM_EXIT },
        { .txt = "Back to controls", .font = GUI_DEFAULT_FONT, .ev_id = BTN_DOOM_PREV } };
    return make_menu_activity("Doom actions", hdrbtns, 2, buttons, 4);
}

static gui_activity_t* make_doom_controls_guide_activity(void)
{
    btn_data_t hdrbtns[] = { { .txt = "=", .font = JADE_SYMBOLS_16x16_FONT, .ev_id = BTN_DOOM_PREV },
        { .txt = NULL, .font = GUI_DEFAULT_FONT, .ev_id = GUI_BUTTON_EVENT_NONE } };
    btn_data_t ftrbtns[] = { { .txt = "Back", .font = GUI_DEFAULT_FONT, .ev_id = BTN_DOOM_PREV } };
    const char* lines[] = {
        "Tap L/R: turn", "2x L/R: strafe", "Centre: fire", "Hold all 3: menu",
    };
    return make_show_message_activity(lines, 4, "Three-button guide", hdrbtns, 2, ftrbtns, 1);
}

// Returns true only when the player explicitly leaves Doom.
static bool run_doom_controls(gui_activity_t* game_activity)
{
    doom_controls_page_t page = DOOM_CONTROLS_MAIN;

    while (true) {
        gui_activity_t* const controls = make_doom_controls_activity(page);
        gui_set_current_activity(controls);

        int32_t event_id = 0;
        if (!gui_activity_wait_event(controls, GUI_BUTTON_EVENT, ESP_EVENT_ANY_ID, NULL, &event_id, NULL, 0)) {
            continue;
        }

        doom_clear_pending_turn_tap();
        switch (event_id) {
        case BTN_DOOM_MENU: {
            gui_activity_t* const guide = make_doom_controls_guide_activity();
            gui_set_current_activity(guide);
            (void)gui_activity_wait_event(guide, GUI_BUTTON_EVENT, ESP_EVENT_ANY_ID, NULL, NULL, NULL, 0);
            page = DOOM_CONTROLS_MAIN;
            continue;
        }
        case BTN_DOOM_MORE:
            page = DOOM_CONTROLS_ACTIONS;
            continue;
        case BTN_DOOM_PREV:
            page = DOOM_CONTROLS_MAIN;
            continue;
        case BTN_DOOM_TURN:
            s_control = DOOM_CONTROL_COMBAT;
            break;
        case BTN_DOOM_MOVE:
            s_control = DOOM_CONTROL_MOVE;
            break;
        case BTN_DOOM_USE:
            doom_enqueue_key(KEY_USE);
            break;
        case BTN_DOOM_MAP:
            doom_enqueue_key(KEY_TAB);
            break;
        case BTN_DOOM_EXIT:
            gui_set_current_activity(game_activity);
            doom_drain_raw_events();
            return true;
        case BTN_DOOM_RESUME:
        default:
            break;
        }

        gui_set_current_activity(game_activity);
        doom_drain_raw_events();
        return false;
    }
}

static void doom_handle_game_event(const int32_t event_id, gui_activity_t* game_activity, bool* running)
{
    JADE_ASSERT(running);

    switch (event_id) {
    case GUI_FRONT_CLICK_EVENT:
        if (s_menu_chord_discarding_clicks || s_side_chord_seen) {
            s_side_chord_seen = false;
            break;
        }
        doom_clear_pending_turn_tap();
        doom_enqueue_key(KEY_FIRE);
        break;
    case GUI_WHEEL_CLICK_EVENT:
        doom_clear_pending_turn_tap();
        doom_enqueue_key(KEY_FIRE);
        break;
    case GUI_WHEEL_LEFT_EVENT:
        if (s_control == DOOM_CONTROL_MOVE) {
            doom_enqueue_key(KEY_UPARROW);
        } else {
            doom_handle_combat_tap(DOOM_TURN_TAP_LEFT);
        }
        break;
    case GUI_WHEEL_RIGHT_EVENT:
        if (s_control == DOOM_CONTROL_MOVE) {
            doom_enqueue_key(KEY_DOWNARROW);
        } else {
            doom_handle_combat_tap(DOOM_TURN_TAP_RIGHT);
        }
        break;
    default:
        break;
    }
}

static bool doom_ensure_buffers(void)
{
    if (!s_jade_frame) {
        // This is the only large Jade-side allocation made by the Doom UI.
        // Do not turn a temporary PSRAM shortage into malloc_ext.h:30's global
        // abort; let the caller show a recoverable, useful error instead.
        s_jade_frame = heap_caps_malloc_prefer(DOOM_VIEW_WIDTH * DOOM_VIEW_HEIGHT * sizeof(*s_jade_frame),
            MALLOC_CAP_DEFAULT | MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
        if (!s_jade_frame) {
            return false;
        }
        s_picture.data = s_jade_frame;
        s_picture.width = DOOM_VIEW_WIDTH;
        s_picture.height = DOOM_VIEW_HEIGHT;
        s_picture.bytes_per_pixel = 2;
    }

    if (!s_raw_events) {
        s_raw_events = xQueueCreate(16, sizeof(int32_t));
        if (!s_raw_events) {
            doom_release_ui_buffers();
            return false;
        }
    }
    if (!s_key_events) {
        s_key_events = xQueueCreate(32, sizeof(doom_key_event_t));
        if (!s_key_events) {
            doom_release_ui_buffers();
            return false;
        }
    }
    return true;
}

// ---- DoomGeneric platform callbacks ---------------------------------------

void DG_Init(void) { }

void DG_DrawFrame(void)
{
    if (!DG_ScreenBuffer || !s_jade_frame || !s_nodes.board) return;

    // i_video.c writes ordinary RGB565 after the -gfxmode rgb565 command-line
    // option. Jade's display pipeline stores RGB565 bytes swapped, so convert
    // while scaling. Nearest-neighbour scaling preserves Doom's pixels and
    // costs only 46,240 16-bit reads per frame on the ESP32-S3.
    const uint16_t* const source = (const uint16_t*)DG_ScreenBuffer;
    for (uint16_t y = 0; y < DOOM_VIEW_HEIGHT; ++y) {
        const uint16_t source_y = (uint32_t)y * 200 / DOOM_VIEW_HEIGHT;
        uint16_t* const destination = s_jade_frame + (size_t)y * DOOM_VIEW_WIDTH;
        for (uint16_t x = 0; x < DOOM_VIEW_WIDTH; ++x) {
            const uint16_t source_x = (uint32_t)x * 320 / DOOM_VIEW_WIDTH;
            const uint16_t pixel = source[(size_t)source_y * 320 + source_x];
            destination[x] = (uint16_t)((pixel >> 8) | (pixel << 8));
        }
    }

    // Engine setup executes on a temporary task.  Do not touch Jade GUI nodes
    // from that task; the first dashboard tic publishes the prepared frame.
    if (!s_engine_initialising) {
        gui_update_picture(s_nodes.board, &s_picture, false);
    }
}

void DG_SleepMs(uint32_t ms)
{
    const TickType_t ticks = pdMS_TO_TICKS(ms);
    if (ticks) {
        vTaskDelay(ticks);
    } else {
        taskYIELD();
    }
}

uint32_t DG_GetTicksMs(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

int DG_GetKey(int* pressed, unsigned char* key)
{
    if (s_end_key_poll_after_keydown) {
        s_end_key_poll_after_keydown = false;
        return 0;
    }

    doom_key_event_t event;
    if (!s_key_events || xQueueReceive(s_key_events, &event, 0) != pdTRUE) {
        return 0;
    }

    *pressed = event.pressed;
    *key = event.key;
    if (event.pressed) {
        s_end_key_poll_after_keydown = true;
    }
    return 1;
}

void DG_SetWindowTitle(const char* title)
{
    (void)title;
}

void DG_FatalError(const char* message)
{
    const char* const fallback = "Doom engine aborted";
    strncpy(s_engine_startup_error, message ? message : fallback, sizeof(s_engine_startup_error) - 1);
    s_engine_startup_error[sizeof(s_engine_startup_error) - 1] = '\0';

    // `I_Error()` is noreturn in the desktop port. During the one-time engine
    // setup we can safely unwind to its task entry and present the actual
    // message in Jade. There is no corresponding safe recovery point during a
    // running game, so preserve the firmware's normal fatal behaviour there.
    if (s_engine_startup_error_jump_active) {
        longjmp(s_engine_startup_error_jump, 1);
    }
    abort();
}

static void doom_show_missing_iwad(void)
{
    btn_data_t hdrbtns[] = { { .txt = "=", .font = JADE_SYMBOLS_16x16_FONT, .ev_id = BTN_SETTINGS_GAMES_EXIT },
        { .txt = NULL, .font = GUI_DEFAULT_FONT, .ev_id = GUI_BUTTON_EVENT_NONE } };
    btn_data_t buttons[] = { { .txt = "Generate doom1_jade.wad first", .font = GUI_DEFAULT_FONT,
        .ev_id = BTN_SETTINGS_GAMES_EXIT } };
    gui_activity_t* const activity = make_menu_activity("Doom data missing", hdrbtns, 2, buttons, 1);
    gui_set_current_activity(activity);
    gui_activity_wait_event(activity, GUI_BUTTON_EVENT, BTN_SETTINGS_GAMES_EXIT, NULL, NULL, NULL, 0);
}

static void doom_show_startup_error(void)
{
    const char* const error = s_engine_startup_error[0] ? s_engine_startup_error : "No error detail received";
    await_error_2("Doom startup failed", error);
}

static void doom_show_memory_error(void)
{
    await_error_2("Doom needs more RAM", "Restart Jade and try again");
}

static void doom_reset_session_to_e1m1(void)
{
    if (s_engine_created) {
        // DoomGeneric does not safely deinitialise, but its normal new-game
        // path fully resets the player and level state without a second large
        // allocation. Process one tic now so the next launch starts at E1M1.
        G_DeferedInitNew(sk_medium, 1, 1);
        doomgeneric_Tick();
    }
}

#ifdef DOOM_JADE_HAS_IWAD
static bool doom_initialise_engine(void* ctx)
{
    (void)ctx;

    s_engine_startup_error[0] = '\0';
    s_engine_startup_error_jump_active = true;
    if (setjmp(s_engine_startup_error_jump) != 0) {
        s_engine_startup_error_jump_active = false;
        return false;
    }

    doomgeneric_jade_set_iwad(doom_iwad_start, (size_t)(doom_iwad_end - doom_iwad_start));
    static char arg0[] = "doom";
    static char arg1[] = "-iwad";
    static char arg2[] = "doom1.wad";
    static char arg3[] = "-warp";
    static char arg4[] = "1";
    static char arg5[] = "1";
    static char arg6[] = "-skill";
        static char arg7[] = "2";
        static char arg8[] = "-mb";
        // Jade's resident firmware leaves insufficient contiguous PSRAM for
        // a 4 MiB zone. The trimmed E1M1 asset has been host-verified through
        // startup and 70 game tics with this 2 MiB zone instead.
        static char arg9[] = "2";
    static char arg10[] = "-gfxmode";
    static char arg11[] = "rgb565";
    static char arg12[] = "-nosound";
    static char arg13[] = "-nomusic";
    // DoomGeneric stores this array in its global command-line state, so it
    // must outlive the short-lived initialisation task as well as its strings.
    static char* argv[] = { arg0, arg1, arg2, arg3, arg4, arg5, arg6, arg7, arg8, arg9, arg10, arg11, arg12,
        arg13 };

    doomgeneric_Create((int)(sizeof(argv) / sizeof(argv[0])), argv);
    s_engine_startup_error_jump_active = false;
    return DG_ScreenBuffer != NULL;
}
#endif

void doom_ui_run(void)
{
    gui_activity_t* const previous = gui_current_activity();

#ifndef DOOM_JADE_HAS_IWAD
    doom_show_missing_iwad();
    if (previous) {
        gui_set_current_activity(previous);
    }
    return;
#else
    if (!doom_ensure_buffers()) {
        doom_show_memory_error();
        if (previous) {
            gui_set_current_activity_ex(previous, true);
        }
        return;
    }
    doom_drain_raw_events();
    doom_clear_pending_turn_tap();
    s_control = DOOM_CONTROL_COMBAT;

    gui_activity_t* const game_activity = make_doom_activity();
    gui_activity_register_event(game_activity, GUI_EVENT, ESP_EVENT_ANY_ID, doom_gui_event_handler, NULL);
    gui_set_current_activity(game_activity);
    doom_show_loading_panel();
    gui_update_picture(s_nodes.board, &s_picture, false);

    idletimer_set_min_timeout_secs(DOOM_MIN_TIMEOUT_SECS);

    if (!s_engine_created) {
        s_engine_initialising = true;
        const bool initialised = run_in_temporary_task(DOOM_INIT_STACK, doom_initialise_engine, NULL);
        s_engine_initialising = false;
        if (!initialised) {
            gui_clear_picture(s_nodes.board);
            idletimer_set_min_timeout_secs(0);
            doom_show_startup_error();
            if (previous) {
                gui_set_current_activity_ex(previous, true);
            }
            doom_release_ui_buffers();
            return;
        }
        s_engine_created = true;
    }

    doom_update_control_panel();
    gui_update_picture(s_nodes.board, &s_picture, false);

    bool running = true;
    while (running) {
        if (doom_poll_menu_chord()) {
            doom_clear_pending_turn_tap();
            doom_drain_raw_events();
            s_side_chord_seen = false;
            s_menu_chord_discarding_clicks = false;
            if (run_doom_controls(game_activity)) {
                running = false;
            }
            continue;
        }

        int32_t event_id;
        while (xQueueReceive(s_raw_events, &event_id, 0) == pdTRUE) {
            doom_handle_game_event(event_id, game_activity, &running);
        }
        if (running) {
            doom_flush_pending_turn_tap();
            doomgeneric_Tick();
        }
    }

    // DoomGeneric has no safe reinitialisation API.  Keep its session resident
    // and reuse its normal new-game path rather than allocating a second zone.
    // Detach this activity before restoring Jade UI.
    doom_reset_session_to_e1m1();
    gui_clear_picture(s_nodes.board);
    idletimer_set_min_timeout_secs(0);
    if (previous) {
        // All Doom screens are managed activities. Free them together on exit
        // so reopening Doom cannot accumulate UI allocations in a long-lived
        // engine session.
        gui_set_current_activity_ex(previous, true);
    }
    doom_release_ui_buffers();
#endif
}

#endif // CONFIG_DOOM_APP
#endif // AMALGAMATED_BUILD
