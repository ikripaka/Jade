#ifndef DOOM_UI_H_
#define DOOM_UI_H_

#include <sdkconfig.h>

#ifdef CONFIG_DOOM_APP

// Run the optional Doom app. The app owns an activity and returns to the
// caller when the player exits, like the Chess app.
void doom_ui_run(void);

#endif // CONFIG_DOOM_APP

#endif /* DOOM_UI_H_ */
