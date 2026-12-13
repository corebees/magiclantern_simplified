#define FEATURE_VRAM_RGBA

// A blank features.h still has many features defined.
// Undef some broken or dangerous ones.

// prevent ML attempting stack unwinding in some cases.
// This does not yet work (assumes ARM, not Thumb).  Alex recommends
// a good looking fix:
// http://www.mcternan.me.uk/ArmStackUnwinding/
#undef CONFIG_CRASH_LOG

#undef CONFIG_ADDITIONAL_VERSION
#define CONFIG_PROP_REQUEST_CHANGE
#define FEATURE_WHITE_BALANCE  /* EXPO01A */
#define FEATURE_EXPO_ISO       /* EXPO02A: UI only; PROP_ISO still blocked */
#define FEATURE_EXPO_SHUTTER  /* EXPO03C: read-only validation */
#define FEATURE_EXPO_APERTURE /* EXPO04A: read-only validation */
#define FEATURE_PICSTYLE
#define FEATURE_REC_PICSTYLE /* EXPO06B: HW validation */ /* EXPO05A: read-only validation */
#undef CONFIG_AUTOBACKUP_ROM

#define FEATURE_SHOW_SHUTTER_COUNT

#define FEATURE_SCREENSHOT

// We can't yet rely on image capture.  Cam crashes due to null pointer,
// I think?  If it fails to AF lock, for example.
#define CONFIG_IMAGE_CAPTURE_NOT_WORKING

/*
 * 5D4: keep the Canon GUI dialog alive while the ML menu
 * is displayed in LiveView.
 */
#define CONFIG_MENU_TIMEOUT_FIX


/*
 * TEST72: enable the overlay framework only.
 * Zebra renderer remains disabled.
 */

#define FEATURE_GLOBAL_DRAW
#define FEATURE_HISTOGRAM
#define FEATURE_WAVEFORM
#define FEATURE_ZEBRA

/* SHOOT04-R122-F: legacy TEST240D diagnostic disabled. */
#undef FEATURE_SHOW_GUI_EVENTS

/* SHOOT04-R122-A: restore native ML Intervalometer. */
#define FEATURE_INTERVALOMETER

/* SHOOT07 diagnostic and explicit single shot */
#define FEATURE_5D4_MD03
