#ifndef NOTIFY_H
#define NOTIFY_H

#define NOTIFY_VERSION "0.3.0"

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

/* Why a notification closed, as NotificationClosed reports it. */
enum {
    CLOSE_EXPIRED = 1,
    CLOSE_DISMISSED = 2,
    CLOSE_CALLED = 3,   /* CloseNotification */
    CLOSE_UNDEFINED = 4, /* Dropped from a flood, or the daemon shutting down. */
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
    MAX_VISIBLE = 5,
    MAX_WAITING = 256,
    MAX_IMAGE_SIDE = 2048,  /* image-data larger than this is refused. */
    ICON_KEEP = 256,        /* Decoded icons are kept at most this big. */
};

/* Timeouts in milliseconds, for an expiry of -1 (the server's choice). */
enum {
    TIMEOUT_NORMAL = 5000,
    TIMEOUT_LOW = 3000,
    HOVER_GRACE = 1000, /* Added to every timer when the pointer leaves. */
    SEND_TIMEOUT = 3000, /* notify send gives up on the server after this. */
    OSD_TIMEOUT = 1500,
};

/* Sizes in logical pixels. */
enum {
    CARD_WIDTH = 360,
    STACK_MARGIN = 12,
    CARD_GAP = 8,
    CARD_PADDING = 12,
    CARD_BORDER = 2,
    ICON_SIZE = 48,
    FONT_SIZE = 13,
    SMALL_FONT_SIZE = 11,
    ICON_FONT_SIZE = 30,
    SUMMARY_LINES = 2,
    BODY_LINES = 5,
    OSD_WIDTH = 300,
    OSD_HEIGHT = 56,
    OSD_MARGIN = 120,   /* Above the bottom edge. */
    OSD_PADDING = 16,
    OSD_ICON = 32,
    OSD_BAR = 6,
    MAX_TAG = 64,
    MAX_OSD_VALUE = 999,
};

#endif
