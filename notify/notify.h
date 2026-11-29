#ifndef NOTIFY_H
#define NOTIFY_H

#define NOTIFY_VERSION "0.4.0"

/* Exit statuses. */
enum {
    EXIT_OK = 0,
    EXIT_FAILED = 1, /* No bus, no compositor, the name is taken, or no server answered. */
    EXIT_USAGE = 2,
};

#define NOTIFY_NAME "org.freedesktop.Notifications"
#define NOTIFY_PATH "/org/freedesktop/Notifications"
#define NOTIFY_INTERFACE "org.freedesktop.Notifications"
#define NOTIFY_SPEC_VERSION "1.2"

/* notify's own interface, for bar and the command line, on the same name. */
#define DESK_NOTIFY_PATH "/org/desk/Notify"
#define DESK_NOTIFY_INTERFACE "org.desk.Notify"

/* Why a notification closed, as NotificationClosed reports it. */
enum {
    CLOSE_EXPIRED = 1,
    CLOSE_DISMISSED = 2,
    CLOSE_CALLED = 3,   /* CloseNotification */
    CLOSE_UNDEFINED = 4, /* The OSD's slot taken over, or the daemon shutting down. */
    CLOSE_INVOKED = 100, /* Internal: an action ran; senders are told 2. */
};

enum { URGENCY_LOW, URGENCY_NORMAL, URGENCY_CRITICAL };

/* What a sender can make the daemon keep. Longer strings are cut on a
   character boundary. */
enum {
    MAX_APP = 256,
    MAX_SUMMARY = 1024,
    MAX_BODY = 16384,
    MAX_PATH_BYTES = 4096,
    MAX_LABEL = 128,
    MAX_BUTTONS = 3,
    MAX_VISIBLE_LIMIT = 20, /* [popup] max_visible's ceiling. */
    MAX_BODY_LINES = 20,    /* [popup] max_body_lines' ceiling. */
    MAX_HISTORY = 1000,     /* [history] size's ceiling. */
    MAX_WAITING = 256,
    MAX_IMAGE_SIDE = 2048,  /* image-data larger than this is refused. */
    ICON_KEEP = 256,        /* Decoded icons are kept at most this big. */
};

/* Timeouts in milliseconds. The popup and OSD timeouts are in the config. */
enum {
    HOVER_GRACE = 1000, /* Added to every timer when the pointer leaves. */
    SEND_TIMEOUT = 3000, /* notify send gives up on the server after this. */
};

/* Sizes in logical pixels. Card width, margins, gaps and font size are in
   the config; the small and icon fonts scale with its size (11 and 30 at
   13). */
enum {
    CARD_PADDING = 12,
    CARD_BORDER = 2,
    ICON_SIZE = 48,
    SUMMARY_LINES = 2,
    OSD_HEIGHT = 56,
    OSD_MARGIN = 120,   /* Above the bottom edge. */
    OSD_PADDING = 16,
    OSD_ICON = 32,
    OSD_BAR = 6,
    PANEL_PADDING = 12,
    MAX_TAG = 64,
    MAX_OSD_VALUE = 999,
};

#endif
