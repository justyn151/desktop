#define _GNU_SOURCE
#include "notify.h"

#include <ctype.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>

/* notify: the command line for the desktop's notifications. callia is the
   server (org.freedesktop.Notifications, and org.desk.Notify beside it);
   this sends to it, as any application would, and drives its do not
   disturb and history panel. */

/* The command line: sending, as any application would. */

static void usage(FILE *out)
{
    fputs("usage: notify send [-a APP] [-i ICON] [-u low|normal|critical] [-t MS] [-r ID] SUMMARY [BODY]\n"
          "       notify close ID\n"
          "       notify osd volume|microphone|brightness|KIND PERCENT [--muted]\n"
          "       notify dnd [on|off|toggle]\n"
          "       notify history | clear\n"
          "       notify -v | --version\n",
          out);
}

static bool parse_u32(const char *text, uint32_t *value)
{
    char *end;
    errno = 0;
    unsigned long v = strtoul(text, &end, 10);
    if (errno || end == text || *end || v > UINT32_MAX || text[0] == '-')
        return false;
    *value = (uint32_t)v;
    return true;
}

static int client_bus(sd_bus **bus)
{
    int r = sd_bus_open_user(bus);
    if (r < 0) {
        fprintf(stderr, "notify: can't connect to the session bus: %s\n", strerror(-r));
        return EXIT_FAILED;
    }
    sd_bus_set_method_call_timeout(*bus, (uint64_t)SEND_TIMEOUT * 1000);
    return EXIT_OK;
}

static int run_send(int argc, char **argv)
{
    const char *app = "notify", *icon = "", *summary = NULL, *body = "";
    int urgency = URGENCY_NORMAL;
    int32_t timeout = -1;
    uint32_t replaces = 0;
    int i = 2;
    for (; i < argc && argv[i][0] == '-' && argv[i][1]; ++i) {
        const char *option = argv[i];
        if (strcmp(option, "--") == 0) {
            ++i;
            break;
        }
        if (i + 1 >= argc || option[2]) {
            usage(stderr);
            return EXIT_USAGE;
        }
        const char *value = argv[++i];
        switch (option[1]) {
        case 'a':
            app = value;
            break;
        case 'i':
            icon = value;
            break;
        case 'u':
            urgency = strcmp(value, "low") == 0        ? URGENCY_LOW
                    : strcmp(value, "normal") == 0     ? URGENCY_NORMAL
                    : strcmp(value, "critical") == 0   ? URGENCY_CRITICAL
                                                       : -1;
            if (urgency < 0) {
                fprintf(stderr, "notify: urgency is low, normal or critical\n");
                return EXIT_USAGE;
            }
            break;
        case 't': {
            char *end;
            long v = strtol(value, &end, 10);
            if (end == value || *end || v < -1 || v > INT32_MAX) {
                fprintf(stderr, "notify: -t takes milliseconds (-1 for the default, 0 for never)\n");
                return EXIT_USAGE;
            }
            timeout = (int32_t)v;
            break;
        }
        case 'r':
            if (!parse_u32(value, &replaces)) {
                fprintf(stderr, "notify: -r takes a notification ID\n");
                return EXIT_USAGE;
            }
            break;
        default:
            usage(stderr);
            return EXIT_USAGE;
        }
    }
    if (i >= argc || argc - i > 2) {
        usage(stderr);
        return EXIT_USAGE;
    }
    summary = argv[i];
    if (i + 1 < argc)
        body = argv[i + 1];

    sd_bus *bus;
    if (client_bus(&bus))
        return EXIT_FAILED;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    int r = sd_bus_call_method(bus, NOTIFY_NAME, NOTIFY_PATH, NOTIFY_INTERFACE, "Notify", &error, &reply,
                               "susssasa{sv}i", app, replaces, icon, summary, body, 0, 1, "urgency", "y",
                               (uint8_t)urgency, timeout);
    uint32_t id = 0;
    if (r >= 0)
        r = sd_bus_message_read_basic(reply, 'u', &id);
    if (r < 0)
        fprintf(stderr, "notify: no notification server answered: %s\n",
                error.message ? error.message : strerror(-r));
    else
        printf("%u\n", id);
    sd_bus_error_free(&error);
    sd_bus_message_unref(reply);
    sd_bus_flush_close_unref(bus);
    return r < 0 ? EXIT_FAILED : EXIT_OK;
}

static int run_close(int argc, char **argv)
{
    uint32_t id;
    if (argc != 3 || !parse_u32(argv[2], &id)) {
        usage(stderr);
        return EXIT_USAGE;
    }
    sd_bus *bus;
    if (client_bus(&bus))
        return EXIT_FAILED;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    int r = sd_bus_call_method(bus, NOTIFY_NAME, NOTIFY_PATH, NOTIFY_INTERFACE, "CloseNotification", &error, NULL,
                               "u", id);
    if (r < 0)
        fprintf(stderr, "notify: no notification server answered: %s\n",
                error.message ? error.message : strerror(-r));
    sd_bus_error_free(&error);
    sd_bus_flush_close_unref(bus);
    return r < 0 ? EXIT_FAILED : EXIT_OK;
}

/* The icon name for an OSD of a kind at a level. */
static const char *osd_icon(const char *kind, int value, bool muted)
{
    if (strcmp(kind, "volume") == 0) {
        if (muted || value == 0)
            return "audio-volume-muted";
        return value < 34 ? "audio-volume-low" : value < 67 ? "audio-volume-medium" : "audio-volume-high";
    }
    if (strcmp(kind, "microphone") == 0)
        return muted ? "audio-input-microphone-muted" : "audio-input-microphone";
    if (strcmp(kind, "brightness") == 0)
        return "display-brightness";
    return kind;
}

/* notify osd: the level popup, sent without waiting for an answer, so a
   held key never waits on the bus. */
static int run_osd(int argc, char **argv)
{
    bool muted = argc == 5 && strcmp(argv[4], "--muted") == 0;
    uint32_t value;
    if ((argc != 4 && !muted) || !argv[2][0] || !parse_u32(argv[3], &value) || value > MAX_OSD_VALUE) {
        usage(stderr);
        return EXIT_USAGE;
    }
    const char *kind = argv[2];
    char summary[MAX_TAG];
    snprintf(summary, sizeof summary, "%s", kind);
    summary[0] = (char)toupper((unsigned char)summary[0]);

    sd_bus *bus;
    if (client_bus(&bus))
        return EXIT_FAILED;
    sd_bus_message *m = NULL;
    int r = sd_bus_message_new_method_call(bus, &m, NOTIFY_NAME, NOTIFY_PATH, NOTIFY_INTERFACE, "Notify");
    if (r >= 0)
        r = sd_bus_message_append(m, "susssasa{sv}i", "notify", 0, osd_icon(kind, (int)value, muted), summary, "", 0,
                                  4, "value", "i", (int32_t)value, "x-canonical-private-synchronous", "s", kind,
                                  "muted", "b", muted, "transient", "b", 1, -1);
    if (r >= 0)
        r = sd_bus_message_set_expect_reply(m, 0);
    if (r >= 0)
        r = sd_bus_send(bus, m, NULL);
    if (r >= 0)
        r = sd_bus_flush(bus);
    if (r < 0)
        fprintf(stderr, "notify: can't send the OSD: %s\n", strerror(-r));
    sd_bus_message_unref(m);
    sd_bus_flush_close_unref(bus);
    return r < 0 ? EXIT_FAILED : EXIT_OK;
}

/* notify dnd, history and clear: org.desk.Notify's methods, which callia
   serves beside the notifications. */
static int run_desk(int argc, char **argv)
{
    const char *method = NULL;
    int on = 0;
    bool query = false, print = false;
    if (strcmp(argv[1], "dnd") == 0) {
        print = true;
        if (argc == 2)
            query = true;
        else if (argc == 3 && strcmp(argv[2], "toggle") == 0)
            method = "ToggleDnd";
        else if (argc == 3 && (strcmp(argv[2], "on") == 0 || strcmp(argv[2], "off") == 0))
            method = "SetDnd", on = strcmp(argv[2], "on") == 0;
    } else if (argc == 2) {
        method = strcmp(argv[1], "history") == 0 ? "ToggleHistory" : "Clear";
    }
    if (!method && !query) {
        usage(stderr);
        return EXIT_USAGE;
    }
    sd_bus *bus;
    if (client_bus(&bus))
        return EXIT_FAILED;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    sd_bus_message *reply = NULL;
    int dnd = 0, r;
    if (query)
        r = sd_bus_get_property_trivial(bus, NOTIFY_NAME, DESK_NOTIFY_PATH, DESK_NOTIFY_INTERFACE, "Dnd", &error,
                                        'b', &dnd);
    else if (strcmp(method, "SetDnd") == 0)
        r = sd_bus_call_method(bus, NOTIFY_NAME, DESK_NOTIFY_PATH, DESK_NOTIFY_INTERFACE, method, &error, &reply,
                               "b", on);
    else
        r = sd_bus_call_method(bus, NOTIFY_NAME, DESK_NOTIFY_PATH, DESK_NOTIFY_INTERFACE, method, &error, &reply,
                               "");
    if (r >= 0 && !query && print)
        r = sd_bus_message_read_basic(reply, 'b', &dnd);
    if (r < 0)
        fprintf(stderr, "notify: no notification server answered: %s\n",
                error.message ? error.message : strerror(-r));
    else if (print)
        puts(dnd ? "on" : "off");
    sd_bus_error_free(&error);
    sd_bus_message_unref(reply);
    sd_bus_flush_close_unref(bus);
    return r < 0 ? EXIT_FAILED : EXIT_OK;
}

int main(int argc, char **argv)
{
    if (argc == 1) {
        fputs("notify: the notification server is callia now; this sends to it\n", stderr);
        usage(stderr);
        return EXIT_USAGE;
    }
    if (strcmp(argv[1], "send") == 0)
        return run_send(argc, argv);
    if (strcmp(argv[1], "close") == 0)
        return run_close(argc, argv);
    if (strcmp(argv[1], "osd") == 0)
        return run_osd(argc, argv);
    if (strcmp(argv[1], "dnd") == 0 || strcmp(argv[1], "history") == 0 || strcmp(argv[1], "clear") == 0)
        return run_desk(argc, argv);
    if (argc == 2 && (strcmp(argv[1], "-v") == 0 || strcmp(argv[1], "--version") == 0)) {
        puts("notify " NOTIFY_VERSION);
        return EXIT_OK;
    }
    if (argc == 2 && (strcmp(argv[1], "-h") == 0 || strcmp(argv[1], "--help") == 0)) {
        usage(stdout);
        return EXIT_OK;
    }
    usage(stderr);
    return EXIT_USAGE;
}
