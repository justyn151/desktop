#ifndef NOTIFY_H
#define NOTIFY_H

#define NOTIFY_VERSION "0.5.0"

/* Exit statuses. */
enum {
    EXIT_OK = 0,
    EXIT_FAILED = 1, /* No bus, or no server answered. */
    EXIT_USAGE = 2,
};

#define NOTIFY_NAME "org.freedesktop.Notifications"
#define NOTIFY_PATH "/org/freedesktop/Notifications"
#define NOTIFY_INTERFACE "org.freedesktop.Notifications"

/* callia's own interface, on the same name. */
#define DESK_NOTIFY_PATH "/org/desk/Notify"
#define DESK_NOTIFY_INTERFACE "org.desk.Notify"

enum { URGENCY_LOW, URGENCY_NORMAL, URGENCY_CRITICAL };

enum {
    SEND_TIMEOUT = 3000, /* Milliseconds: send gives up on the server after this. */
    MAX_TAG = 64,
    MAX_OSD_VALUE = 999,
};

#endif
