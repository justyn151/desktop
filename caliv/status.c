#define _GNU_SOURCE
#include "caliv.h"

#include <poll.h>
#include <pwd.h>
#include <unistd.h>
#include <stdarg.h>
#include <stdlib.h>
#include <strings.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <lauxlib.h>
#include <lua.h>
#include <systemd/sd-bus.h>

/* Status over D-Bus: the network from NetworkManager, with Wi-Fi in full
   for its panel, Bluetooth from BlueZ in full, with its actions and a
   pairing agent (both on the system bus), and notify's unread count and do
   not disturb (org.desk.Notify, on the session bus). Each
   bus is opened again 3 s after it fails, so caliv starting before
   NetworkManager or notify is fine. */

#define PATH_SIZE 256
#define NAME_SIZE 128
#define CONNECTIONS 16
#define RETRY_SECONDS 3.0

#define DBUS_PROPERTIES "org.freedesktop.DBus.Properties"
#define NM_SERVICE "org.freedesktop.NetworkManager"
#define NM_ROOT "/org/freedesktop/NetworkManager"
#define NM_ACTIVE NM_SERVICE ".Connection.Active"
#define NM_WIRELESS NM_SERVICE ".Device.Wireless"
#define NM_AP NM_SERVICE ".AccessPoint"
#define BLUEZ "org.bluez"
#define NOTIFY_NAME "org.freedesktop.Notifications"
#define NOTIFY_PATH "/org/desk/Notify"
#define NOTIFY_INTERFACE "org.desk.Notify"

/* A bus and its one request in flight. */
struct link {
    sd_bus *bus;
    sd_bus_slot *request;
    double retry, next_refresh;
    bool refresh, refresh_ap;
    bool busy; /* More was queued than one turn processes. */
};

enum network_kind { NETWORK_OFFLINE, NETWORK_ETHERNET, NETWORK_WIFI, NETWORK_OTHER };

static struct {
    struct link link;
    char paths[CONNECTIONS][PATH_SIZE];
    size_t count, index;
    bool other;
    char device[PATH_SIZE], ap[PATH_SIZE];
    enum network_kind kind;
    bool present; /* NetworkManager answered. */
    int strength;
    char ssid[64];
} network = {.strength = -1};

#define MAX_DEVICES 64
#define MAX_CALLS 8
#define SCAN_SECONDS 60.0
#define AGENT_PATH "/org/desk/caliv/agent"

struct bt_device {
    char path[PATH_SIZE], name[NAME_SIZE], icon[48], address[18];
    bool paired, trusted, bonded, connected;
    int battery; /* -1: not told. */
};

enum bt_op { OP_NONE, OP_CONNECT, OP_DISCONNECT, OP_PAIR };
enum prompt_kind { PROMPT_NONE, PROMPT_CONFIRM, PROMPT_AUTHORIZE, PROMPT_DISPLAY, PROMPT_PIN, PROMPT_PASSKEY };

/* A connect, disconnect or pair waiting for BlueZ. */
struct bt_call {
    char path[PATH_SIZE];
    enum bt_op op;
    sd_bus_slot *slot;
};

static struct {
    struct link link;
    bool present, powered, discovering, pairable;
    char adapter[PATH_SIZE];
    struct bt_device devices[MAX_DEVICES];
    size_t count;
    struct bt_call calls[MAX_CALLS];
    bool scanning, restore_pairable; /* We started a search; and made the adapter pairable for it. */
    double scan_until;
    char owner[NAME_SIZE]; /* BlueZ's unique name: the agent answers only it. */
    bool agent;
    struct {
        enum prompt_kind kind;
        char device[PATH_SIZE], code[16], service[32];
        unsigned entered;
        sd_bus_message *request; /* NULL for a code shown to type. */
    } prompt;
    char notice[200];
    double notice_until;
    /* The bar's summary. */
    unsigned connected;
    int battery;
    char device[NAME_SIZE];
} bluetooth = {.battery = -1};

static struct {
    struct link link;
    bool present, dnd;
    uint32_t unread;
} notify;

/* Helpers */

static void push_number_or_nil(lua_State *L, int value)
{
    if (value >= 0)
        lua_pushinteger(L, value);
    else
        lua_pushnil(L);
}

static int next_property(sd_bus_message *message, const char **name, const char **type)
{
    int result = sd_bus_message_enter_container(message, 'e', "sv");
    if (result <= 0)
        return result;
    if (sd_bus_message_read(message, "s", name) <= 0 || sd_bus_message_peek_type(message, NULL, type) <= 0 ||
        sd_bus_message_enter_container(message, 'v', *type) <= 0)
        return -1;
    return 1;
}

static bool finish_property(sd_bus_message *message, int read, const char *type)
{
    return read >= 0 && (read || sd_bus_message_skip(message, type) >= 0) &&
           sd_bus_message_exit_container(message) >= 0 && sd_bus_message_exit_container(message) >= 0;
}

static bool copy_path(char *dest, const char *path)
{
    if (!path || !strcmp(path, "/") || strlen(path) >= PATH_SIZE)
        return false;
    strcpy(dest, path);
    return true;
}

/* Copy at most size - 1 bytes, cutting only between UTF-8 characters. */
static void copy_utf8(char *dest, size_t size, const char *text)
{
    size_t length = strlen(text);
    if (length >= size) {
        length = size - 1;
        while (length && ((unsigned char)text[length] & 0xc0) == 0x80)
            --length;
    }
    memcpy(dest, text, length);
    dest[length] = '\0';
}

static int get_properties(struct link *link, const char *service, const char *path, const char *interface,
                          const char *property, sd_bus_message_handler_t reply)
{
    sd_bus_message *message = NULL;
    int result = sd_bus_message_new_method_call(link->bus, &message, service, path, DBUS_PROPERTIES,
                                                property ? "Get" : "GetAll");
    if (result >= 0)
        result = sd_bus_message_set_auto_start(message, 0);
    if (result >= 0)
        result = property ? sd_bus_message_append(message, "ss", interface, property)
                          : sd_bus_message_append(message, "s", interface);
    if (result >= 0)
        result = sd_bus_call_async(link->bus, &link->request, message, reply, NULL, 0);
    sd_bus_message_unref(message);
    return result;
}

static void link_close(struct link *link)
{
    link->request = sd_bus_slot_unref(link->request);
    link->bus = sd_bus_close_unref(link->bus);
    link->refresh = link->refresh_ap = false;
}

/* The network */

static int wifi_signal(sd_bus_message *message, void *data, sd_bus_error *error);
static void wifi_lost(void);

static void network_result(enum network_kind kind, int strength, const char *ssid)
{
    if (network.kind != kind || network.strength != strength || strcmp(network.ssid, ssid) || !network.present)
        services_changed(WATCH_NETWORK);
    network.present = true;
    network.kind = kind;
    network.strength = strength;
    snprintf(network.ssid, sizeof network.ssid, "%s", ssid);
    if (kind != NETWORK_WIFI) {
        network.device[0] = network.ap[0] = '\0';
        network.link.refresh_ap = false;
    }
}

static int access_point_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    network.link.request = sd_bus_slot_unref(network.link.request);
    int strength = -1;
    char ssid[64] = "";
    if (sd_bus_message_enter_container(message, 'a', "{sv}") > 0) {
        const char *name, *type;
        while (next_property(message, &name, &type) > 0) {
            int result = 0;
            if (!strcmp(name, "Strength")) {
                uint8_t value;
                result = sd_bus_message_read(message, "y", &value);
                if (result > 0 && value <= 100)
                    strength = value;
            } else if (!strcmp(name, "Ssid")) {
                const void *bytes;
                size_t length;
                result = sd_bus_message_read_array(message, 'y', &bytes, &length);
                if (result > 0 && length < sizeof ssid) {
                    const unsigned char *raw = bytes;
                    for (size_t i = 0; i < length; ++i)
                        ssid[i] = raw[i] < 0x20 || raw[i] == 0x7f ? ' ' : (char)raw[i];
                    ssid[length] = 0;
                }
            }
            if (!finish_property(message, result, type))
                break;
        }
    }
    network_result(NETWORK_WIFI, strength, ssid);
    return 0;
}

static int wireless_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    network.link.request = sd_bus_slot_unref(network.link.request);
    network.ap[0] = '\0';
    const char *path;
    if (sd_bus_message_read(message, "v", "o", &path) > 0 && copy_path(network.ap, path) &&
        get_properties(&network.link, NM_SERVICE, network.ap, NM_AP, NULL, access_point_reply) >= 0)
        return 0;
    network_result(NETWORK_WIFI, -1, "");
    return 0;
}

static void next_connection(void);

static int connection_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    network.link.request = sd_bus_slot_unref(network.link.request);
    const char *connection_type = "", *device = NULL;
    uint32_t state = 0;
    if (sd_bus_message_enter_container(message, 'a', "{sv}") > 0) {
        const char *name, *type;
        while (next_property(message, &name, &type) > 0) {
            int result = 0;
            if (!strcmp(name, "State")) {
                result = sd_bus_message_read(message, "u", &state);
            } else if (!strcmp(name, "Type")) {
                result = sd_bus_message_read(message, "s", &connection_type);
            } else if (!strcmp(name, "Devices")) {
                result = sd_bus_message_enter_container(message, 'a', "o");
                if (result > 0) {
                    sd_bus_message_read(message, "o", &device);
                    while (sd_bus_message_skip(message, "o") > 0)
                        ;
                    result = sd_bus_message_exit_container(message) < 0 ? -1 : 1;
                }
            }
            if (!finish_property(message, result, type))
                break;
        }
    }
    enum { NM_ACTIVATED = 2 };
    if (state == NM_ACTIVATED && !strcmp(connection_type, "802-3-ethernet")) {
        network_result(NETWORK_ETHERNET, -1, "");
    } else if (state == NM_ACTIVATED && !strcmp(connection_type, "802-11-wireless")) {
        network.device[0] = network.ap[0] = '\0';
        if (!copy_path(network.device, device) ||
            get_properties(&network.link, NM_SERVICE, network.device, NM_WIRELESS, "ActiveAccessPoint",
                           wireless_reply) < 0)
            network_result(NETWORK_WIFI, -1, "");
    } else {
        if (state == NM_ACTIVATED && *connection_type && strcmp(connection_type, "loopback"))
            network.other = true;
        next_connection();
    }
    return 0;
}

static void next_connection(void)
{
    while (network.index < network.count) {
        const char *path = network.paths[network.index++];
        if (get_properties(&network.link, NM_SERVICE, path, NM_ACTIVE, NULL, connection_reply) >= 0)
            return;
    }
    network_result(network.other ? NETWORK_OTHER : NETWORK_OFFLINE, -1, "");
}

/* The primary connection first, then the other active ones. */
static int network_root_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    network.link.request = sd_bus_slot_unref(network.link.request);
    network.index = network.count = 0;
    network.other = false;
    if (sd_bus_message_is_method_error(message, NULL)) {
        if (network.present)
            services_changed(WATCH_NETWORK);
        network.present = false;
        return 0;
    }
    const char *primary = NULL;
    if (sd_bus_message_enter_container(message, 'a', "{sv}") > 0) {
        const char *name, *type;
        while (next_property(message, &name, &type) > 0) {
            int result = 0;
            if (!strcmp(name, "PrimaryConnection")) {
                result = sd_bus_message_read(message, "o", &primary);
            } else if (!strcmp(name, "ActiveConnections")) {
                result = sd_bus_message_enter_container(message, 'a', "o");
                if (result > 0) {
                    const char *path;
                    while (sd_bus_message_read(message, "o", &path) > 0)
                        if (network.count < CONNECTIONS && copy_path(network.paths[network.count], path))
                            ++network.count;
                    result = sd_bus_message_exit_container(message) < 0 ? -1 : 1;
                }
            }
            if (!finish_property(message, result, type))
                break;
        }
    }
    char path[PATH_SIZE];
    if (copy_path(path, primary)) {
        size_t i = 0;
        while (i < network.count && strcmp(network.paths[i], path))
            ++i;
        if (i == network.count && network.count < CONNECTIONS)
            ++network.count;
        if (i == CONNECTIONS)
            --i;
        memmove(network.paths + 1, network.paths, i * sizeof network.paths[0]);
        strcpy(network.paths[0], path);
    }
    next_connection();
    return 0;
}

static int network_properties_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *interface, *path = sd_bus_message_get_path(message);
    if (!path || sd_bus_message_read(message, "s", &interface) <= 0)
        return 0;
    if ((!strcmp(interface, NM_SERVICE) && !strcmp(path, NM_ROOT)) ||
        (!strcmp(interface, NM_WIRELESS) && !strcmp(path, network.device))) {
        network.link.refresh = true;
    } else if (!strcmp(interface, NM_AP) && !strcmp(path, network.ap)) {
        network.link.refresh_ap = true;
    } else if (!strcmp(interface, NM_ACTIVE)) {
        for (size_t i = 0; i < network.count; ++i) {
            if (!strcmp(path, network.paths[i])) {
                network.link.refresh = true;
                break;
            }
        }
    }
    return 0;
}

static int network_owner_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *new_owner;
    if (sd_bus_message_read(message, "sss", (const char **)NULL, (const char **)NULL, &new_owner) > 0) {
        network.link.request = sd_bus_slot_unref(network.link.request);
        network.count = 0;
        if (network.present)
            services_changed(WATCH_NETWORK);
        network.present = false;
        network.kind = NETWORK_OFFLINE;
        network.link.refresh = *new_owner != '\0';
    }
    return 0;
}

static bool network_open(struct link *link)
{
    if (sd_bus_open_system(&link->bus) < 0)
        return false;
    sd_bus_set_method_call_timeout(link->bus, 3000000);
    if (sd_bus_add_match_async(link->bus, NULL,
                               "type='signal',sender='" NM_SERVICE "',interface='" DBUS_PROPERTIES
                               "',member='PropertiesChanged'",
                               network_properties_changed, NULL, NULL) < 0 ||
        sd_bus_add_match_async(link->bus, NULL, "type='signal',sender='" NM_SERVICE "'", wifi_signal, NULL, NULL) < 0 ||
        sd_bus_add_match_async(link->bus, NULL,
                               "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                               "member='NameOwnerChanged',arg0='" NM_SERVICE "'",
                               network_owner_changed, NULL, NULL) < 0)
        return false;
    link->refresh = true;
    return true;
}

static int network_request(struct link *link)
{
    if (link->refresh) {
        link->refresh = link->refresh_ap = false;
        return get_properties(link, NM_SERVICE, NM_ROOT, NM_SERVICE, NULL, network_root_reply);
    }
    if (link->refresh_ap) {
        link->refresh_ap = false;
        if (network.ap[0])
            return get_properties(link, NM_SERVICE, network.ap, NM_AP, NULL, access_point_reply);
    }
    return 0;
}

static void network_lost(void)
{
    wifi_lost();
    network.count = 0;
    if (network.present)
        services_changed(WATCH_NETWORK);
    network.present = false;
    network.kind = NETWORK_OFFLINE;
}

/* Wi-Fi: the first wireless device's networks, the saved profiles, and
   joining, leaving and forgetting, for the panel. Read only while the
   panel reads it (network.networks()), so access points' chatter costs
   nothing otherwise. Ported from net. */

#define NM_SETTINGS NM_SERVICE ".Settings"
#define NM_SETTINGS_PATH "/org/freedesktop/NetworkManager/Settings"
#define NM_DEVICE NM_SERVICE ".Device"
#define MAX_APS 96
#define MAX_PROFILES 64
#define SSID_SIZE 32

enum wifi_security { SECURITY_OPEN, SECURITY_WEP, SECURITY_WPA, SECURITY_SAE, SECURITY_ENTERPRISE };

struct wifi_ap {
    char path[PATH_SIZE];
    unsigned char ssid[SSID_SIZE];
    size_t ssid_length;
    int strength;
    uint32_t frequency;
    enum wifi_security security;
};

struct wifi_profile {
    char path[PATH_SIZE];
    unsigned char ssid[SSID_SIZE];
    size_t ssid_length;
};

struct wifi_model {
    bool loaded; /* Read at least once. */
    bool enabled, hardware, device_found;
    char device[PATH_SIZE], active_ap[PATH_SIZE];
    uint32_t state, reason; /* The device's. */
    struct wifi_ap aps[MAX_APS];
    size_t ap_count;
    struct wifi_profile profiles[MAX_PROFILES];
    size_t profile_count;
};

/* One reply in a refresh: which refresh, and for what object. */
struct wifi_call {
    unsigned generation;
    char path[PATH_SIZE];
};

static struct {
    struct wifi_model model, next; /* Shown, and being read. */
    unsigned generation;
    int pending;
    bool building, failed, dirty;
    double wanted, next_build;
    struct {
        bool on, failed, needs_password, created; /* created: the profile is new, made by this attempt. */
        unsigned char ssid[SSID_SIZE];
        size_t ssid_length;
        char name[NAME_SIZE], active[PATH_SIZE], profile[PATH_SIZE];
        double deadline;
    } attempt;
    char notice[200];
    double notice_until;
} wifi;

static void ssid_text(char *out, size_t size, const unsigned char *ssid, size_t length)
{
    char raw[SSID_SIZE + 1];
    for (size_t i = 0; i < length; ++i)
        raw[i] = ssid[i] < 0x20 || ssid[i] == 0x7f ? ' ' : (char)ssid[i];
    raw[length] = '\0';
    copy_utf8(out, size, raw);
}

static bool same_ssid(const unsigned char *a, size_t a_length, const unsigned char *b, size_t b_length)
{
    return a_length == b_length && !memcmp(a, b, a_length);
}

static void wifi_notice(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void wifi_notice(const char *format, ...)
{
    va_list list;
    va_start(list, format);
    vsnprintf(wifi.notice, sizeof wifi.notice, format, list);
    va_end(list);
    wifi.notice_until = now_seconds() + 6;
    services_changed(WATCH_WIFI);
}

static const char *nm_error(const sd_bus_error *error)
{
    if (error->name && strstr(error->name, "PermissionDenied"))
        return "not allowed";
    return error->message && *error->message ? error->message : "it failed";
}

/* Reading it all */

static void wifi_reply_done(void)
{
    if (--wifi.pending > 0)
        return;
    wifi.building = false;
    if (wifi.failed) {
        wifi.dirty = true;
        return;
    }
    wifi.model = wifi.next;
    wifi.model.loaded = true;
    services_changed(WATCH_WIFI);
}

static void free_call(void *data)
{
    free(data);
}

/* A call in the refresh: false when it couldn't be sent. */
static bool wifi_send(const char *path, const char *interface, const char *method, sd_bus_message_handler_t reply,
                      const char *argument)
{
    struct wifi_call *call = malloc(sizeof *call);
    if (!call)
        return false;
    call->generation = wifi.generation;
    snprintf(call->path, sizeof call->path, "%s", path);
    sd_bus_slot *slot = NULL;
    int result = argument ? sd_bus_call_method_async(network.link.bus, &slot, NM_SERVICE, path, interface, method,
                                                     reply, call, "s", argument)
                          : sd_bus_call_method_async(network.link.bus, &slot, NM_SERVICE, path, interface, method,
                                                     reply, call, "");
    if (result < 0) {
        free(call);
        wifi.failed = true;
        return false;
    }
    sd_bus_slot_set_destroy_callback(slot, free_call);
    sd_bus_slot_set_floating(slot, 1);
    sd_bus_slot_unref(slot);
    ++wifi.pending;
    return true;
}

/* A reply for this refresh, or one left over from an earlier one. */
static bool current(sd_bus_message *message, const struct wifi_call *call)
{
    if (call->generation != wifi.generation)
        return false;
    if (sd_bus_message_is_method_error(message, NULL))
        wifi.failed = true;
    return true;
}

static int read_ssid(sd_bus_message *message, unsigned char *ssid, size_t *length)
{
    const void *bytes;
    size_t size;
    int result = sd_bus_message_read_array(message, 'y', &bytes, &size);
    if (result > 0) {
        *length = size < SSID_SIZE ? size : SSID_SIZE;
        memcpy(ssid, bytes, *length);
    }
    return result;
}

static int ap_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    struct wifi_call *call = data;
    if (!current(message, call))
        return 0;
    struct wifi_ap ap = {.strength = -1};
    uint32_t flags = 0, wpa = 0, rsn = 0;
    if (!wifi.failed && sd_bus_message_enter_container(message, 'a', "{sv}") > 0) {
        const char *name, *type;
        while (next_property(message, &name, &type) > 0) {
            int result = 0;
            uint8_t strength;
            if (!strcmp(name, "Ssid") && !strcmp(type, "ay")) {
                result = read_ssid(message, ap.ssid, &ap.ssid_length);
            } else if (!strcmp(name, "Strength") && !strcmp(type, "y")) {
                result = sd_bus_message_read(message, "y", &strength);
                if (result > 0)
                    ap.strength = strength > 100 ? 100 : strength;
            } else if (!strcmp(name, "Frequency") && !strcmp(type, "u")) {
                result = sd_bus_message_read(message, "u", &ap.frequency);
            } else if (!strcmp(type, "u") && (!strcmp(name, "Flags") || !strcmp(name, "WpaFlags") ||
                                              !strcmp(name, "RsnFlags"))) {
                result = sd_bus_message_read(message, "u", name[0] == 'F' ? &flags : name[0] == 'W' ? &wpa : &rsn);
            }
            if (!finish_property(message, result, type))
                break;
        }
        /* Key management: 0x100 a passphrase, 0x200 802.1X, 0x400 SAE (WPA3), 0x800 OWE. */
        uint32_t keys = wpa | rsn;
        ap.security = keys & 0x200                     ? SECURITY_ENTERPRISE
                      : (rsn & 0x400) && !(keys & 0x100) ? SECURITY_SAE
                      : keys & 0x100                     ? SECURITY_WPA
                      : keys & 0x800                     ? SECURITY_OPEN
                      : flags & 1                        ? SECURITY_WEP
                                                         : SECURITY_OPEN;
        /* Hidden networks (no name) aren't listed. */
        if (ap.ssid_length && wifi.next.ap_count < MAX_APS) {
            snprintf(ap.path, sizeof ap.path, "%s", call->path);
            wifi.next.aps[wifi.next.ap_count++] = ap;
        }
    }
    wifi_reply_done();
    return 0;
}

static int wireless_props_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    struct wifi_call *call = data;
    if (!current(message, call))
        return 0;
    if (!wifi.failed && sd_bus_message_enter_container(message, 'a', "{sv}") > 0) {
        const char *name, *type, *path;
        while (next_property(message, &name, &type) > 0) {
            int result = 0;
            if (!strcmp(name, "ActiveAccessPoint") && !strcmp(type, "o")) {
                result = sd_bus_message_read(message, "o", &path);
                if (result > 0 && !copy_path(wifi.next.active_ap, path))
                    wifi.next.active_ap[0] = '\0';
            } else if (!strcmp(name, "AccessPoints") && !strcmp(type, "ao")) {
                result = sd_bus_message_enter_container(message, 'a', "o");
                if (result > 0) {
                    while (sd_bus_message_read(message, "o", &path) > 0)
                        wifi_send(path, DBUS_PROPERTIES, "GetAll", ap_reply, NM_AP);
                    result = sd_bus_message_exit_container(message) < 0 ? -1 : 1;
                }
            }
            if (!finish_property(message, result, type))
                break;
        }
    }
    wifi_reply_done();
    return 0;
}

static int device_props_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    struct wifi_call *call = data;
    if (!current(message, call))
        return 0;
    uint32_t kind = 0, state = 0, reason = 0;
    if (!wifi.failed && sd_bus_message_enter_container(message, 'a', "{sv}") > 0) {
        const char *name, *type;
        while (next_property(message, &name, &type) > 0) {
            int result = 0;
            if (!strcmp(name, "DeviceType") && !strcmp(type, "u"))
                result = sd_bus_message_read(message, "u", &kind);
            else if (!strcmp(name, "State") && !strcmp(type, "u"))
                result = sd_bus_message_read(message, "u", &state);
            else if (!strcmp(name, "StateReason") && !strcmp(type, "(uu)"))
                result = sd_bus_message_read(message, "(uu)", &state, &reason);
            if (!finish_property(message, result, type))
                break;
        }
    }
    enum { NM_DEVICE_TYPE_WIFI = 2 };
    if (!wifi.failed && kind == NM_DEVICE_TYPE_WIFI && !wifi.next.device_found) {
        wifi.next.device_found = true;
        snprintf(wifi.next.device, sizeof wifi.next.device, "%s", call->path);
        wifi.next.state = state;
        wifi.next.reason = reason;
        wifi_send(call->path, DBUS_PROPERTIES, "GetAll", wireless_props_reply, NM_WIRELESS);
    }
    wifi_reply_done();
    return 0;
}

static int devices_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    if (!current(message, data))
        return 0;
    const char *path;
    if (!wifi.failed && sd_bus_message_enter_container(message, 'a', "o") > 0) {
        while (sd_bus_message_read(message, "o", &path) > 0)
            wifi_send(path, DBUS_PROPERTIES, "GetAll", device_props_reply, NM_DEVICE);
    }
    wifi_reply_done();
    return 0;
}

static int root_props_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    if (!current(message, data))
        return 0;
    if (!wifi.failed && sd_bus_message_enter_container(message, 'a', "{sv}") > 0) {
        const char *name, *type;
        while (next_property(message, &name, &type) > 0) {
            int result = 0, flag = 0;
            if (!strcmp(type, "b") && (!strcmp(name, "WirelessEnabled") || !strcmp(name, "WirelessHardwareEnabled"))) {
                result = sd_bus_message_read(message, "b", &flag);
                if (result > 0)
                    *(name[8] == 'E' ? &wifi.next.enabled : &wifi.next.hardware) = flag;
            }
            if (!finish_property(message, result, type))
                break;
        }
    }
    wifi_reply_done();
    return 0;
}

/* A saved profile: kept when it's for Wi-Fi. */
static int profile_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    struct wifi_call *call = data;
    if (!current(message, call))
        return 0;
    if (sd_bus_message_is_method_error(message, NULL)) {
        /* A profile we may not read (another user's) is no failure. */
        wifi.failed = false;
        wifi_reply_done();
        return 0;
    }
    struct wifi_profile profile = {0};
    bool is_wifi = false;
    if (sd_bus_message_enter_container(message, 'a', "{sa{sv}}") > 0) {
        while (sd_bus_message_enter_container(message, 'e', "sa{sv}") > 0) {
            const char *setting, *name, *type, *text;
            if (sd_bus_message_read(message, "s", &setting) <= 0 ||
                sd_bus_message_enter_container(message, 'a', "{sv}") <= 0)
                break;
            while (next_property(message, &name, &type) > 0) {
                int result = 0;
                if (!strcmp(setting, "connection") && !strcmp(name, "type") && !strcmp(type, "s")) {
                    result = sd_bus_message_read(message, "s", &text);
                    is_wifi = result > 0 && !strcmp(text, "802-11-wireless");
                } else if (!strcmp(setting, "802-11-wireless") && !strcmp(name, "ssid") && !strcmp(type, "ay")) {
                    result = read_ssid(message, profile.ssid, &profile.ssid_length);
                }
                if (!finish_property(message, result, type))
                    break;
            }
            if (sd_bus_message_exit_container(message) < 0 || sd_bus_message_exit_container(message) < 0)
                break;
        }
    }
    if (is_wifi && profile.ssid_length && wifi.next.profile_count < MAX_PROFILES) {
        snprintf(profile.path, sizeof profile.path, "%s", call->path);
        wifi.next.profiles[wifi.next.profile_count++] = profile;
    }
    wifi_reply_done();
    return 0;
}

static int profiles_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    if (!current(message, data))
        return 0;
    const char *path;
    if (!wifi.failed && sd_bus_message_enter_container(message, 'a', "o") > 0) {
        while (sd_bus_message_read(message, "o", &path) > 0)
            wifi_send(path, NM_SETTINGS ".Connection", "GetSettings", profile_reply, NULL);
    }
    wifi_reply_done();
    return 0;
}

static void wifi_build(double now)
{
    ++wifi.generation;
    memset(&wifi.next, 0, sizeof wifi.next);
    wifi.pending = 0;
    wifi.failed = false;
    wifi.building = true;
    wifi.dirty = false;
    wifi.next_build = now + 0.5;
    /* Each send counts itself; the extra one is dropped once all are sent,
       so replies that come first can't finish it early. */
    ++wifi.pending;
    wifi_send(NM_ROOT, DBUS_PROPERTIES, "GetAll", root_props_reply, NM_SERVICE);
    wifi_send(NM_ROOT, NM_SERVICE, "GetDevices", devices_reply, NULL);
    wifi_send(NM_SETTINGS_PATH, NM_SETTINGS, "ListConnections", profiles_reply, NULL);
    wifi_reply_done();
}

/* The attempt to join */

static void attempt_failed(const char *why, bool password)
{
    wifi.attempt.on = false;
    wifi.attempt.failed = true;
    wifi.attempt.needs_password = password;
    /* A profile made with a wrong password isn't kept. */
    if (password && wifi.attempt.created && wifi.attempt.profile[0] && network.link.bus)
        sd_bus_call_method_async(network.link.bus, NULL, NM_SERVICE, wifi.attempt.profile, NM_SETTINGS ".Connection",
                                 "Delete", NULL, NULL, "");
    wifi_notice("%s", why);
    wifi.dirty = true;
}

/* An active connection's state: 2 activated, 4 deactivated; reasons 9 and
   10 are missing or refused secrets. The device's reasons say more: 7 no
   secrets, 8 to 11 the supplicant gave up (usually a wrong password). */
static void attempt_state(uint32_t state, uint32_t reason)
{
    if (!wifi.attempt.on)
        return;
    if (state == 2) {
        wifi.attempt.on = false;
        wifi_notice("Connected to %s", wifi.attempt.name);
        wifi.dirty = true;
    } else if (state == 4) {
        uint32_t device = wifi.model.reason;
        bool password = reason == 9 || reason == 10 || device == 7 || (device >= 8 && device <= 11);
        char why[200];
        snprintf(why, sizeof why, password ? "Couldn't join %s: check the password" : "Couldn't join %s",
                 wifi.attempt.name);
        attempt_failed(why, password);
    }
}

static int active_state_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    uint32_t state;
    if (sd_bus_message_read(message, "v", "u", &state) > 0)
        attempt_state(state, 0);
    return 0;
}

static int activation_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    bool created = data != NULL;
    if (!wifi.attempt.on)
        return 0;
    const sd_bus_error *failed = sd_bus_message_get_error(message);
    if (failed) {
        char why[200];
        snprintf(why, sizeof why, "Couldn't join %s: %s", wifi.attempt.name, nm_error(failed));
        attempt_failed(why, false);
        return 0;
    }
    const char *profile = NULL, *active = NULL;
    int result = created ? sd_bus_message_read(message, "oo", &profile, &active)
                         : sd_bus_message_read(message, "o", &active);
    if (result <= 0 || !active || !strcmp(active, "/")) {
        attempt_failed("NetworkManager didn't start the connection", false);
        return 0;
    }
    if (profile)
        snprintf(wifi.attempt.profile, sizeof wifi.attempt.profile, "%s", profile);
    wifi.attempt.created = created;
    snprintf(wifi.attempt.active, sizeof wifi.attempt.active, "%s", active);
    /* Its state may have changed before this reply came. */
    sd_bus_call_method_async(network.link.bus, NULL, NM_SERVICE, active, DBUS_PROPERTIES, "Get", active_state_reply,
                             NULL, "ss", NM_ACTIVE, "State");
    return 0;
}

/* Every signal from NetworkManager: something may have changed. */
static int wifi_signal(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    wifi.dirty = true;
    const char *path = sd_bus_message_get_path(message);
    uint32_t state, reason;
    if (wifi.attempt.on && path && !strcmp(path, wifi.attempt.active) &&
        sd_bus_message_is_signal(message, NM_ACTIVE, "StateChanged") &&
        sd_bus_message_read(message, "uu", &state, &reason) > 0)
        attempt_state(state, reason);
    return 0;
}

static void wifi_lost(void)
{
    ++wifi.generation;
    memset(&wifi.model, 0, sizeof wifi.model);
    wifi.building = false;
    wifi.pending = 0;
    if (wifi.attempt.on)
        attempt_failed("NetworkManager stopped", false);
    services_changed(WATCH_WIFI);
}

static bool wifi_wanted(double now)
{
    return now - wifi.wanted < 2;
}

static void wifi_tick(double now)
{
    if (network.link.bus && wifi.dirty && !wifi.building && wifi_wanted(now) && now >= wifi.next_build)
        wifi_build(now);
    if (wifi.attempt.on && now >= wifi.attempt.deadline) {
        char why[200];
        snprintf(why, sizeof why, "%s didn't answer in time", wifi.attempt.name);
        attempt_failed(why, false);
    }
    if (wifi.notice[0] && now >= wifi.notice_until) {
        wifi.notice[0] = '\0';
        services_changed(WATCH_WIFI);
    }
}

static double wifi_deadline(double now)
{
    double soonest = -1;
    if (network.link.bus && wifi.dirty && !wifi.building && wifi_wanted(now))
        soonest = wifi.next_build > now ? wifi.next_build : now;
    if (wifi.attempt.on && (soonest < 0 || wifi.attempt.deadline < soonest))
        soonest = wifi.attempt.deadline;
    if (wifi.notice[0] && (soonest < 0 || wifi.notice_until < soonest))
        soonest = wifi.notice_until;
    return soonest;
}

/* Lua */

/* The networks, one entry per name: its strongest access point. */
struct wifi_network {
    const struct wifi_ap *ap;
    bool connected, connecting, saved;
};

static bool ap_active(const struct wifi_ap *ap)
{
    return wifi.model.active_ap[0] && !strcmp(ap->path, wifi.model.active_ap);
}

static size_t wifi_networks(struct wifi_network *out)
{
    size_t count = 0;
    for (size_t i = 0; i < wifi.model.ap_count; ++i) {
        const struct wifi_ap *ap = &wifi.model.aps[i];
        struct wifi_network *network_entry = NULL;
        for (size_t j = 0; j < count && !network_entry; ++j) {
            if (same_ssid(out[j].ap->ssid, out[j].ap->ssid_length, ap->ssid, ap->ssid_length))
                network_entry = &out[j];
        }
        if (!network_entry) {
            network_entry = &out[count++];
            *network_entry = (struct wifi_network){.ap = ap};
            for (size_t k = 0; k < wifi.model.profile_count; ++k) {
                const struct wifi_profile *profile = &wifi.model.profiles[k];
                network_entry->saved |= same_ssid(profile->ssid, profile->ssid_length, ap->ssid, ap->ssid_length);
            }
        } else if (ap->strength > network_entry->ap->strength) {
            network_entry->ap = ap;
        }
        /* Device states: 40 to 90 on the way, 100 activated. */
        if (ap_active(ap)) {
            network_entry->connected |= wifi.model.state == 100;
            network_entry->connecting |= wifi.model.state >= 40 && wifi.model.state < 100;
        }
    }
    for (size_t i = 0; i < count; ++i) {
        if (wifi.attempt.on && same_ssid(out[i].ap->ssid, out[i].ap->ssid_length, wifi.attempt.ssid,
                                         wifi.attempt.ssid_length))
            out[i].connecting = !out[i].connected;
    }
    return count;
}

static int network_order(const void *a, const void *b)
{
    const struct wifi_network *x = a, *y = b;
    if (x->connected != y->connected)
        return x->connected ? -1 : 1;
    if (x->saved != y->saved)
        return x->saved ? -1 : 1;
    if (x->ap->strength != y->ap->strength)
        return y->ap->strength - x->ap->strength;
    return memcmp(x->ap->ssid, y->ap->ssid, x->ap->ssid_length < y->ap->ssid_length ? x->ap->ssid_length
                                                                                       : y->ap->ssid_length);
}

static const char *security_name(enum wifi_security security)
{
    static const char *const names[] = {"open", "wep", "wpa", "wpa3", "enterprise"};
    return names[security];
}

/* network.networks(): connected first, then saved, then by signal, each
   { ssid, strength, security, secure, saved, connected, connecting, band }. */
static int network_networks(lua_State *L)
{
    script_reads(L, WATCH_WIFI);
    double now = now_seconds();
    if (!wifi_wanted(now))
        wifi.dirty = true; /* Not read for a while: read it all again. */
    wifi.wanted = now;
    static struct wifi_network list[MAX_APS];
    size_t count = wifi_networks(list);
    qsort(list, count, sizeof *list, network_order);
    lua_createtable(L, (int)count, 0);
    for (size_t i = 0; i < count; ++i) {
        const struct wifi_network *entry = &list[i];
        char name[NAME_SIZE];
        ssid_text(name, sizeof name, entry->ap->ssid, entry->ap->ssid_length);
        lua_createtable(L, 0, 8);
        lua_pushstring(L, name);
        lua_setfield(L, -2, "ssid");
        push_number_or_nil(L, entry->ap->strength);
        lua_setfield(L, -2, "strength");
        lua_pushstring(L, security_name(entry->ap->security));
        lua_setfield(L, -2, "security");
        lua_pushboolean(L, entry->ap->security != SECURITY_OPEN);
        lua_setfield(L, -2, "secure");
        lua_pushboolean(L, entry->saved);
        lua_setfield(L, -2, "saved");
        lua_pushboolean(L, entry->connected);
        lua_setfield(L, -2, "connected");
        lua_pushboolean(L, entry->connecting);
        lua_setfield(L, -2, "connecting");
        uint32_t f = entry->ap->frequency;
        lua_pushstring(L, f >= 5925 ? "6" : f >= 4900 ? "5" : f ? "2.4" : NULL);
        lua_setfield(L, -2, "band");
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    return 1;
}

static int wifi_failed_result(lua_State *L, const char *why)
{
    lua_pushboolean(L, false);
    lua_pushstring(L, why);
    return 2;
}

static const char *wifi_ready(lua_State *L, const char *what)
{
    script_no_binding(L, what);
    if (!network.link.bus || !network.present)
        return "NetworkManager isn't running";
    if (!wifi.model.device_found)
        return "there's no Wi-Fi device";
    return NULL;
}

/* network.set_wifi(on) */
static int network_set_wifi(lua_State *L)
{
    script_no_binding(L, "network.set_wifi()");
    bool on = lua_toboolean(L, 1);
    if (!network.link.bus)
        return wifi_failed_result(L, "NetworkManager isn't running");
    if (sd_bus_call_method_async(network.link.bus, NULL, NM_SERVICE, NM_ROOT, DBUS_PROPERTIES, "Set", NULL, NULL,
                                 "ssv", NM_SERVICE, "WirelessEnabled", "b", (int)on) < 0)
        return wifi_failed_result(L, "couldn't ask NetworkManager");
    wifi.model.enabled = on; /* Shown at once; the next read confirms it. */
    wifi.dirty = true;
    services_changed(WATCH_WIFI);
    lua_pushboolean(L, true);
    return 1;
}

/* network.scan(): look for networks again (NetworkManager also does, now and then). */
static int network_scan(lua_State *L)
{
    const char *why = wifi_ready(L, "network.scan()");
    if (why)
        return wifi_failed_result(L, why);
    sd_bus_message *call = NULL;
    int result = sd_bus_message_new_method_call(network.link.bus, &call, NM_SERVICE, wifi.model.device, NM_WIRELESS,
                                                "RequestScan");
    if (result >= 0)
        result = sd_bus_message_append(call, "a{sv}", 0);
    if (result >= 0)
        result = sd_bus_call_async(network.link.bus, NULL, call, NULL, NULL, 0);
    sd_bus_message_unref(call);
    if (result < 0)
        return wifi_failed_result(L, "couldn't ask NetworkManager");
    lua_pushboolean(L, true);
    return 1;
}

static const struct wifi_network *find_network(const char *ssid, struct wifi_network *list, size_t count)
{
    char name[NAME_SIZE];
    for (size_t i = 0; i < count; ++i) {
        ssid_text(name, sizeof name, list[i].ap->ssid, list[i].ap->ssid_length);
        if (!strcmp(name, ssid))
            return &list[i];
    }
    return NULL;
}

static const struct wifi_profile *find_profile(const unsigned char *ssid, size_t length)
{
    for (size_t i = 0; i < wifi.model.profile_count; ++i) {
        if (same_ssid(wifi.model.profiles[i].ssid, wifi.model.profiles[i].ssid_length, ssid, length))
            return &wifi.model.profiles[i];
    }
    return NULL;
}

/* A new profile, owned by this user (so no administrator is asked), saved
   to disk, then activated. */
static int add_and_activate(const struct wifi_ap *ap, const char *password)
{
    struct passwd *user = getpwuid(getuid());
    char permission[96];
    snprintf(permission, sizeof permission, "user:%s", user ? user->pw_name : "");
    sd_bus_message *call = NULL;
    int result = sd_bus_message_new_method_call(network.link.bus, &call, NM_SERVICE, NM_ROOT, NM_SERVICE,
                                                "AddAndActivateConnection2");
    if (result >= 0)
        result = sd_bus_message_sensitive(call);
    if (result >= 0)
        result = sd_bus_message_open_container(call, 'a', "{sa{sv}}");
    if (result >= 0)
        result = user ? sd_bus_message_append(call, "{sa{sv}}", "connection", 2, "type", "s", "802-11-wireless",
                                              "permissions", "as", 1, permission)
                      : sd_bus_message_append(call, "{sa{sv}}", "connection", 1, "type", "s", "802-11-wireless");
    if (result >= 0)
        result = sd_bus_message_open_container(call, 'e', "sa{sv}");
    if (result >= 0)
        result = sd_bus_message_append(call, "s", "802-11-wireless");
    if (result >= 0)
        result = sd_bus_message_open_container(call, 'a', "{sv}");
    if (result >= 0)
        result = sd_bus_message_append(call, "{sv}", "mode", "s", "infrastructure");
    if (result >= 0)
        result = sd_bus_message_open_container(call, 'e', "sv");
    if (result >= 0)
        result = sd_bus_message_append(call, "s", "ssid");
    if (result >= 0)
        result = sd_bus_message_open_container(call, 'v', "ay");
    if (result >= 0)
        result = sd_bus_message_append_array(call, 'y', ap->ssid, ap->ssid_length);
    for (int i = 0; i < 4 && result >= 0; ++i)
        result = sd_bus_message_close_container(call);
    if (result >= 0 && ap->security != SECURITY_OPEN)
        result = sd_bus_message_append(call, "{sa{sv}}", "802-11-wireless-security", 2, "key-mgmt", "s",
                                       ap->security == SECURITY_SAE ? "sae" : "wpa-psk", "psk", "s", password);
    if (result >= 0)
        result = sd_bus_message_close_container(call);
    if (result >= 0)
        result = sd_bus_message_append(call, "ooa{sv}", wifi.model.device, ap->path, 1, "persist", "s", "disk");
    if (result >= 0)
        result = sd_bus_call_async(network.link.bus, NULL, call, activation_reply, (void *)1, 60000000);
    sd_bus_message_unref(call);
    return result;
}

/* network.connect(ssid, password): join a network. A saved one needs no
   password (given one, it's saved again with it); a new secured one does.
   Returns true, or false and why; how it ends comes as network.attempt
   and network.notice. */
static int network_connect(lua_State *L)
{
    const char *why = wifi_ready(L, "network.connect()");
    const char *ssid = luaL_checkstring(L, 1);
    const char *password = luaL_optstring(L, 2, NULL);
    if (why)
        return wifi_failed_result(L, why);
    if (!wifi.model.enabled)
        return wifi_failed_result(L, "Wi-Fi is off");
    static struct wifi_network list[MAX_APS];
    size_t count = wifi_networks(list);
    const struct wifi_network *target = find_network(ssid, list, count);
    if (!target)
        return wifi_failed_result(L, "that network is out of range");
    const struct wifi_ap *ap = target->ap;
    if (ap->security == SECURITY_ENTERPRISE)
        return wifi_failed_result(L, "an enterprise network: set it up in net");
    if (ap->security == SECURITY_WEP)
        return wifi_failed_result(L, "WEP isn't safe, and isn't supported here");
    if (wifi.attempt.on)
        return wifi_failed_result(L, "already joining a network");
    if (password && *password && ap->security != SECURITY_OPEN &&
        (strlen(password) < 8 || strlen(password) > 63))
        return wifi_failed_result(L, "a Wi-Fi password is 8 to 63 characters");
    const struct wifi_profile *profile = find_profile(ap->ssid, ap->ssid_length);
    bool given = password && *password;
    if (!profile && ap->security != SECURITY_OPEN && !given)
        return wifi_failed_result(L, "it needs a password");

    memset(&wifi.attempt, 0, sizeof wifi.attempt);
    memcpy(wifi.attempt.ssid, ap->ssid, ap->ssid_length);
    wifi.attempt.ssid_length = ap->ssid_length;
    ssid_text(wifi.attempt.name, sizeof wifi.attempt.name, ap->ssid, ap->ssid_length);
    int result;
    if (profile && !given) {
        snprintf(wifi.attempt.profile, sizeof wifi.attempt.profile, "%s", profile->path);
        result = sd_bus_call_method_async(network.link.bus, NULL, NM_SERVICE, NM_ROOT, NM_SERVICE,
                                          "ActivateConnection", activation_reply, NULL, "ooo", profile->path,
                                          wifi.model.device, ap->path);
    } else {
        /* A new password replaces the saved profiles for this network. */
        for (size_t i = 0; i < wifi.model.profile_count; ++i) {
            const struct wifi_profile *old = &wifi.model.profiles[i];
            if (same_ssid(old->ssid, old->ssid_length, ap->ssid, ap->ssid_length))
                sd_bus_call_method_async(network.link.bus, NULL, NM_SERVICE, old->path, NM_SETTINGS ".Connection",
                                         "Delete", NULL, NULL, "");
        }
        result = add_and_activate(ap, given ? password : "");
    }
    if (result < 0)
        return wifi_failed_result(L, "couldn't ask NetworkManager");
    wifi.attempt.on = true;
    wifi.attempt.deadline = now_seconds() + 60;
    wifi.dirty = true;
    services_changed(WATCH_WIFI);
    lua_pushboolean(L, true);
    return 1;
}

/* network.disconnect(): leave the Wi-Fi network. */
static int network_disconnect(lua_State *L)
{
    const char *why = wifi_ready(L, "network.disconnect()");
    if (why)
        return wifi_failed_result(L, why);
    if (sd_bus_call_method_async(network.link.bus, NULL, NM_SERVICE, wifi.model.device, NM_DEVICE, "Disconnect",
                                 NULL, NULL, "") < 0)
        return wifi_failed_result(L, "couldn't ask NetworkManager");
    wifi.dirty = true;
    lua_pushboolean(L, true);
    return 1;
}

static int forget_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const sd_bus_error *failed = sd_bus_message_get_error(message);
    if (failed)
        wifi_notice("Couldn't forget it: %s", nm_error(failed));
    return 0;
}

/* network.forget(ssid): delete its saved profiles. */
static int network_forget(lua_State *L)
{
    const char *why = wifi_ready(L, "network.forget()");
    const char *ssid = luaL_checkstring(L, 1);
    if (why)
        return wifi_failed_result(L, why);
    unsigned deleted = 0;
    char name[NAME_SIZE];
    for (size_t i = 0; i < wifi.model.profile_count; ++i) {
        const struct wifi_profile *profile = &wifi.model.profiles[i];
        ssid_text(name, sizeof name, profile->ssid, profile->ssid_length);
        if (!strcmp(name, ssid) && sd_bus_call_method_async(network.link.bus, NULL, NM_SERVICE, profile->path,
                                                            NM_SETTINGS ".Connection", "Delete", forget_reply, NULL,
                                                            "") >= 0)
            ++deleted;
    }
    if (!deleted)
        return wifi_failed_result(L, "it isn't saved");
    wifi_notice("Forgot %s", ssid);
    wifi.dirty = true;
    lua_pushboolean(L, true);
    return 1;
}

static void push_attempt(lua_State *L)
{
    if (!wifi.attempt.on && !wifi.attempt.failed) {
        lua_pushnil(L);
        return;
    }
    lua_createtable(L, 0, 3);
    lua_pushstring(L, wifi.attempt.name);
    lua_setfield(L, -2, "ssid");
    lua_pushstring(L, wifi.attempt.on ? "connecting" : "failed");
    lua_setfield(L, -2, "state");
    lua_pushboolean(L, wifi.attempt.needs_password);
    lua_setfield(L, -2, "needs_password");
}

/* network.dismiss(): forget the last failed attempt. */
static int network_dismiss(lua_State *L)
{
    script_no_binding(L, "network.dismiss()");
    if (!wifi.attempt.on && wifi.attempt.failed) {
        wifi.attempt.failed = wifi.attempt.needs_password = false;
        services_changed(WATCH_WIFI);
    }
    return 0;
}

/* Bluetooth: BlueZ's first adapter, every device it knows or hears, the
   actions on them, and a pairing agent whose questions the panel answers.
   Ported from blue. */

/* Device1 changes worth reading everything again for: not the chatter of
   a search (signal strength, advertised data). */
static bool bluetooth_relevant(const char *interface, sd_bus_message *message)
{
    if (!strcmp(interface, BLUEZ ".Adapter1") || !strcmp(interface, BLUEZ ".Battery1"))
        return true;
    if (strcmp(interface, BLUEZ ".Device1") || sd_bus_message_enter_container(message, 'a', "{sv}") <= 0)
        return false;
    bool relevant = false;
    while (!relevant && sd_bus_message_enter_container(message, 'e', "sv") > 0) {
        const char *name;
        if (sd_bus_message_read(message, "s", &name) <= 0)
            break;
        relevant = strcmp(name, "RSSI") && strcmp(name, "TxPower") && strcmp(name, "ManufacturerData") &&
                   strcmp(name, "ServiceData");
        if (sd_bus_message_skip(message, "v") < 0 || sd_bus_message_exit_container(message) < 0)
            break;
    }
    return relevant;
}

static int bluetooth_properties_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *interface;
    if (sd_bus_message_read(message, "s", &interface) > 0 && bluetooth_relevant(interface, message))
        bluetooth.link.refresh = true;
    return 0;
}

static int bluetooth_interfaces_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    bool added = !strcmp(sd_bus_message_get_member(message), "InterfacesAdded");
    const char *path, *interface;
    if (sd_bus_message_read(message, "o", &path) <= 0 ||
        sd_bus_message_enter_container(message, 'a', added ? "{sa{sv}}" : "s") <= 0)
        return 0;
    for (;;) {
        if (added && sd_bus_message_enter_container(message, 'e', "sa{sv}") <= 0)
            break;
        if (sd_bus_message_read(message, "s", &interface) <= 0)
            break;
        if (!strcmp(interface, BLUEZ ".Adapter1") || !strcmp(interface, BLUEZ ".Battery1") ||
            !strcmp(interface, BLUEZ ".Device1"))
            bluetooth.link.refresh = true;
        if (added && (sd_bus_message_skip(message, "a{sv}") < 0 || sd_bus_message_exit_container(message) < 0))
            break;
    }
    return 0;
}

static void bluetooth_notice(const char *format, ...) __attribute__((format(printf, 1, 2)));
static void bluetooth_notice(const char *format, ...)
{
    va_list list;
    va_start(list, format);
    vsnprintf(bluetooth.notice, sizeof bluetooth.notice, format, list);
    va_end(list);
    bluetooth.notice_until = now_seconds() + 6;
    services_changed(WATCH_BLUETOOTH);
}

/* BlueZ's errors, said plainly. */
static const char *bluez_error(const sd_bus_error *error)
{
    static const struct {
        const char *name, *text;
    } known[] = {
        {BLUEZ ".Error.AuthenticationFailed", "the codes didn't match"},
        {BLUEZ ".Error.AuthenticationCanceled", "it was canceled"},
        {BLUEZ ".Error.AuthenticationRejected", "it was refused"},
        {BLUEZ ".Error.AuthenticationTimeout", "it took too long"},
        {BLUEZ ".Error.ConnectionAttemptFailed", "the device didn't answer"},
        {BLUEZ ".Error.NotReady", "Bluetooth is off"},
        {BLUEZ ".Error.InProgress", "it's already under way"},
        {BLUEZ ".Error.AlreadyConnected", "it's already connected"},
        {BLUEZ ".Error.DoesNotExist", "the device is gone"},
        {"org.freedesktop.DBus.Error.NoReply", "the device didn't answer in time"},
    };
    for (size_t i = 0; i < sizeof known / sizeof *known; ++i) {
        if (error->name && !strcmp(error->name, known[i].name))
            return known[i].text;
    }
    return error->message && *error->message ? error->message : error->name ? error->name : "it failed";
}

static struct bt_device *bluetooth_find(const char *path)
{
    for (size_t i = 0; i < bluetooth.count; ++i) {
        if (!strcmp(bluetooth.devices[i].path, path))
            return &bluetooth.devices[i];
    }
    return NULL;
}

static const char *bluetooth_name(const char *path)
{
    const struct bt_device *device = bluetooth_find(path);
    return device ? device->name : "the device";
}

/* Questions from the agent */

static void prompt_close(const char *error)
{
    if (bluetooth.prompt.request) {
        if (error)
            sd_bus_reply_method_errorf(bluetooth.prompt.request, error, "Canceled");
        bluetooth.prompt.request = sd_bus_message_unref(bluetooth.prompt.request);
    }
    if (bluetooth.prompt.kind != PROMPT_NONE)
        services_changed(WATCH_BLUETOOTH);
    memset(&bluetooth.prompt, 0, sizeof bluetooth.prompt);
}

static bool from_bluez(sd_bus_message *message)
{
    const char *sender = sd_bus_message_get_sender(message);
    return sender && bluetooth.owner[0] && !strcmp(sender, bluetooth.owner);
}

/* One question at a time; it's answered later, from the panel. */
static int prompt_begin(sd_bus_message *message, enum prompt_kind kind, const char *device)
{
    if (!from_bluez(message))
        return sd_bus_reply_method_errorf(message, BLUEZ ".Error.Rejected", "Not from BlueZ");
    if (bluetooth.prompt.request)
        return sd_bus_reply_method_errorf(message, BLUEZ ".Error.Rejected", "Busy with another request");
    prompt_close(NULL);
    bluetooth.prompt.kind = kind;
    snprintf(bluetooth.prompt.device, sizeof bluetooth.prompt.device, "%s", device);
    bluetooth.prompt.request = sd_bus_message_ref(message);
    services_changed(WATCH_BLUETOOTH);
    return 1;
}

static int agent_release(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    bluetooth.agent = false;
    prompt_close(BLUEZ ".Error.Canceled");
    return sd_bus_reply_method_return(message, "");
}

static int agent_request_pin(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *device;
    int result = sd_bus_message_read(message, "o", &device);
    return result < 0 ? result : prompt_begin(message, PROMPT_PIN, device);
}

static int agent_request_passkey(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *device;
    int result = sd_bus_message_read(message, "o", &device);
    return result < 0 ? result : prompt_begin(message, PROMPT_PASSKEY, device);
}

static int agent_request_confirmation(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *device;
    uint32_t passkey;
    int result = sd_bus_message_read(message, "ou", &device, &passkey);
    if (result < 0)
        return result;
    result = prompt_begin(message, PROMPT_CONFIRM, device);
    if (bluetooth.prompt.kind == PROMPT_CONFIRM)
        snprintf(bluetooth.prompt.code, sizeof bluetooth.prompt.code, "%06u", passkey % 1000000);
    return result;
}

static int agent_request_authorization(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *device;
    int result = sd_bus_message_read(message, "o", &device);
    return result < 0 ? result : prompt_begin(message, PROMPT_AUTHORIZE, device);
}

/* What a service UUID is for, in a word or two. */
static const char *service_name(const char *uuid)
{
    static const struct {
        const char *prefix, *name;
    } services[] = {
        {"0000110a", "audio"},          {"0000110b", "audio"},          {"0000110d", "audio"},
        {"0000110c", "media controls"}, {"0000110e", "media controls"}, {"0000111e", "calls"},
        {"0000111f", "calls"},          {"00001108", "calls"},          {"00001112", "calls"},
        {"00001124", "input"},          {"00001812", "input"},          {"00001105", "file transfer"},
        {"00001106", "file transfer"},  {"00001115", "networking"},     {"00001116", "networking"},
    };
    for (size_t i = 0; i < sizeof services / sizeof *services; ++i) {
        if (!strncasecmp(uuid, services[i].prefix, 8))
            return services[i].name;
    }
    return "a service";
}

static int agent_authorize_service(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *device, *uuid;
    int result = sd_bus_message_read(message, "os", &device, &uuid);
    if (result < 0)
        return result;
    result = prompt_begin(message, PROMPT_AUTHORIZE, device);
    if (bluetooth.prompt.kind == PROMPT_AUTHORIZE)
        snprintf(bluetooth.prompt.service, sizeof bluetooth.prompt.service, "%s", service_name(uuid));
    return result;
}

/* Codes to type on the device: answered at once, shown until pairing ends. */
static int agent_display(sd_bus_message *message, const char *device, const char *code, unsigned entered)
{
    if (!from_bluez(message))
        return sd_bus_reply_method_errorf(message, BLUEZ ".Error.Rejected", "Not from BlueZ");
    if (bluetooth.prompt.request)
        return sd_bus_reply_method_errorf(message, BLUEZ ".Error.Rejected", "Busy with another request");
    bluetooth.prompt.kind = PROMPT_DISPLAY;
    snprintf(bluetooth.prompt.device, sizeof bluetooth.prompt.device, "%s", device);
    snprintf(bluetooth.prompt.code, sizeof bluetooth.prompt.code, "%s", code);
    bluetooth.prompt.entered = entered;
    services_changed(WATCH_BLUETOOTH);
    return sd_bus_reply_method_return(message, "");
}

static int agent_display_pin(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *device, *pin;
    int result = sd_bus_message_read(message, "os", &device, &pin);
    return result < 0 ? result : agent_display(message, device, pin, 0);
}

static int agent_display_passkey(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *device;
    uint32_t passkey;
    uint16_t entered;
    int result = sd_bus_message_read(message, "ouq", &device, &passkey, &entered);
    if (result < 0)
        return result;
    char code[16];
    snprintf(code, sizeof code, "%06u", passkey % 1000000);
    return agent_display(message, device, code, entered);
}

static int agent_cancel(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    if (!from_bluez(message))
        return sd_bus_reply_method_errorf(message, BLUEZ ".Error.Rejected", "Not from BlueZ");
    if (bluetooth.prompt.kind != PROMPT_NONE) {
        /* BlueZ gave up on the call: there's nothing left to answer. */
        bluetooth.prompt.request = sd_bus_message_unref(bluetooth.prompt.request);
        prompt_close(NULL);
        bluetooth_notice("Pairing canceled");
    }
    return sd_bus_reply_method_return(message, "");
}

static const sd_bus_vtable agent_vtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Release", "", "", agent_release, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestPinCode", "o", "s", agent_request_pin, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DisplayPinCode", "os", "", agent_display_pin, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestPasskey", "o", "u", agent_request_passkey, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DisplayPasskey", "ouq", "", agent_display_passkey, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestConfirmation", "ou", "", agent_request_confirmation, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestAuthorization", "o", "", agent_request_authorization, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AuthorizeService", "os", "", agent_authorize_service, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Cancel", "", "", agent_cancel, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END,
};

static int agent_default_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    bluetooth.agent = !sd_bus_message_is_method_error(message, NULL);
    return 0;
}

static int agent_registered(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const sd_bus_error *failed = sd_bus_message_get_error(message);
    if (failed && strcmp(failed->name, BLUEZ ".Error.AlreadyExists"))
        return 0;
    /* The default agent also answers pairing a phone or a keyboard starts. */
    sd_bus_call_method_async(bluetooth.link.bus, NULL, BLUEZ, "/org/bluez", BLUEZ ".AgentManager1",
                             "RequestDefaultAgent", agent_default_reply, NULL, "o", AGENT_PATH);
    return 0;
}

static void agent_register(void)
{
    sd_bus_call_method_async(bluetooth.link.bus, NULL, BLUEZ, "/org/bluez", BLUEZ ".AgentManager1", "RegisterAgent",
                             agent_registered, NULL, "os", AGENT_PATH, "KeyboardDisplay");
}

static int bluez_owner_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *owner;
    if (sd_bus_message_is_method_error(message, NULL) || sd_bus_message_read(message, "s", &owner) <= 0)
        return 0;
    snprintf(bluetooth.owner, sizeof bluetooth.owner, "%s", owner);
    agent_register();
    return 0;
}

static int bluetooth_owner_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const char *name, *old, *owner;
    bluetooth.link.request = sd_bus_slot_unref(bluetooth.link.request);
    bluetooth.link.refresh = true;
    if (sd_bus_message_read(message, "sss", &name, &old, &owner) <= 0)
        return 0;
    /* BlueZ restarted, or left: what it was asking and doing is gone. */
    prompt_close(NULL);
    bluetooth.agent = bluetooth.scanning = bluetooth.restore_pairable = false;
    for (size_t i = 0; i < MAX_CALLS; ++i) {
        bluetooth.calls[i].slot = sd_bus_slot_unref(bluetooth.calls[i].slot);
        bluetooth.calls[i].op = OP_NONE;
    }
    snprintf(bluetooth.owner, sizeof bluetooth.owner, "%s", owner);
    if (*owner)
        agent_register();
    return 0;
}

/* The model */

static void bluetooth_result(bool present)
{
    /* The bar's summary: the first connected device by path, so it doesn't jump. */
    unsigned connected = 0;
    const struct bt_device *shown = NULL;
    for (size_t i = 0; i < bluetooth.count; ++i) {
        const struct bt_device *device = &bluetooth.devices[i];
        if (!device->connected)
            continue;
        ++connected;
        if (!shown || strcmp(device->path, shown->path) < 0)
            shown = device;
    }
    bluetooth.present = present;
    bluetooth.connected = connected;
    bluetooth.battery = shown ? shown->battery : -1;
    snprintf(bluetooth.device, sizeof bluetooth.device, "%s", shown ? shown->name : "");
    services_changed(WATCH_BLUETOOTH);
}

static int device_order(const void *a, const void *b)
{
    const struct bt_device *x = a, *y = b;
    if (x->paired != y->paired)
        return x->paired ? -1 : 1;
    if (x->connected != y->connected)
        return x->connected ? -1 : 1;
    int names = strcasecmp(x->name, y->name);
    return names ? names : strcmp(x->path, y->path);
}

/* GetManagedObjects: the first adapter by path, and its devices. */
static int bluetooth_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    bluetooth.link.request = sd_bus_slot_unref(bluetooth.link.request);
    if (sd_bus_message_is_method_error(message, NULL) ||
        sd_bus_message_enter_container(message, 'a', "{oa{sa{sv}}}") <= 0) {
        bluetooth.count = 0;
        bluetooth.adapter[0] = '\0';
        bluetooth_result(false);
        return 0;
    }
    static struct {
        struct bt_device device;
        char owner[PATH_SIZE];
    } found[MAX_DEVICES];
    size_t found_count = 0;
    char adapter[PATH_SIZE] = "";
    bool powered = false, discovering = false, pairable = false;
    while (sd_bus_message_enter_container(message, 'e', "oa{sa{sv}}") > 0) {
        const char *path, *alias = NULL, *owner = NULL, *icon = NULL, *address = NULL;
        bool is_adapter = false, is_device = false, named = false;
        bool on = false, finding = false, open = false;
        struct bt_device device = {.battery = -1};
        if (sd_bus_message_read(message, "o", &path) <= 0 ||
            sd_bus_message_enter_container(message, 'a', "{sa{sv}}") <= 0)
            break;
        while (sd_bus_message_enter_container(message, 'e', "sa{sv}") > 0) {
            const char *interface, *key, *type;
            if (sd_bus_message_read(message, "s", &interface) <= 0)
                break;
            bool adapter_props = !strcmp(interface, BLUEZ ".Adapter1");
            bool device_props = !strcmp(interface, BLUEZ ".Device1");
            bool battery_props = !strcmp(interface, BLUEZ ".Battery1");
            is_adapter |= adapter_props;
            is_device |= device_props;
            if (sd_bus_message_enter_container(message, 'a', "{sv}") <= 0)
                break;
            while (next_property(message, &key, &type) > 0) {
                int read = 0, flag = 0;
                uint8_t level;
                const char *text;
                if (adapter_props && !strcmp(type, "b") &&
                    (!strcmp(key, "Powered") || !strcmp(key, "Discovering") || !strcmp(key, "Pairable"))) {
                    read = sd_bus_message_read(message, "b", &flag);
                    bool *to = key[0] == 'P' && key[1] == 'o' ? &on : key[0] == 'D' ? &finding : &open;
                    *to = read > 0 && flag;
                } else if (device_props && !strcmp(type, "b") &&
                           (!strcmp(key, "Connected") || !strcmp(key, "Paired") || !strcmp(key, "Trusted") ||
                            !strcmp(key, "Bonded"))) {
                    read = sd_bus_message_read(message, "b", &flag);
                    bool value = read > 0 && flag;
                    if (key[0] == 'C')
                        device.connected = value;
                    else if (key[0] == 'P')
                        device.paired = value;
                    else if (key[0] == 'T')
                        device.trusted = value;
                    else
                        device.bonded = value;
                } else if (device_props && !strcmp(key, "Alias") && !strcmp(type, "s")) {
                    read = sd_bus_message_read(message, "s", &alias);
                } else if (device_props && !strcmp(key, "Name") && !strcmp(type, "s")) {
                    read = sd_bus_message_read(message, "s", &text);
                    named = read > 0 && *text;
                } else if (device_props && !strcmp(key, "Icon") && !strcmp(type, "s")) {
                    read = sd_bus_message_read(message, "s", &icon);
                } else if (device_props && !strcmp(key, "Address") && !strcmp(type, "s")) {
                    read = sd_bus_message_read(message, "s", &address);
                } else if (device_props && !strcmp(key, "Adapter") && !strcmp(type, "o")) {
                    read = sd_bus_message_read(message, "o", &owner);
                } else if (battery_props && !strcmp(key, "Percentage") && !strcmp(type, "y")) {
                    read = sd_bus_message_read(message, "y", &level);
                    if (read > 0 && level <= 100)
                        device.battery = level;
                }
                if (!finish_property(message, read, type))
                    break;
            }
            if (sd_bus_message_exit_container(message) < 0 || sd_bus_message_exit_container(message) < 0)
                break;
        }
        sd_bus_message_exit_container(message);
        sd_bus_message_exit_container(message);
        if (is_adapter && strlen(path) < sizeof adapter && (!*adapter || strcmp(path, adapter) < 0)) {
            strcpy(adapter, path);
            powered = on, discovering = finding, pairable = open;
        }
        /* A device heard nearby but never named is a beacon or the like: left out. */
        if (is_device && owner && found_count < MAX_DEVICES && strlen(path) < PATH_SIZE &&
            strlen(owner) < PATH_SIZE && (named || device.paired || device.connected)) {
            strcpy(device.path, path);
            copy_utf8(device.name, sizeof device.name, alias ? alias : address ? address : "");
            copy_utf8(device.icon, sizeof device.icon, icon ? icon : "");
            copy_utf8(device.address, sizeof device.address, address ? address : "");
            found[found_count].device = device;
            strcpy(found[found_count++].owner, owner);
        }
    }
    bluetooth.count = 0;
    for (size_t i = 0; i < found_count; ++i) {
        if (!strcmp(found[i].owner, adapter))
            bluetooth.devices[bluetooth.count++] = found[i].device;
    }
    qsort(bluetooth.devices, bluetooth.count, sizeof *bluetooth.devices, device_order);
    strcpy(bluetooth.adapter, adapter);
    bluetooth.powered = powered;
    bluetooth.discovering = discovering;
    bluetooth.pairable = pairable;
    bluetooth_result(*adapter != '\0');
    return 0;
}

static bool bluetooth_open(struct link *link)
{
    if (sd_bus_open_system(&link->bus) < 0)
        return false;
    sd_bus_set_method_call_timeout(link->bus, 3000000);
    if (sd_bus_add_match_async(link->bus, NULL,
                               "type='signal',sender='" BLUEZ "',interface='" DBUS_PROPERTIES
                               "',member='PropertiesChanged'",
                               bluetooth_properties_changed, NULL, NULL) < 0 ||
        sd_bus_add_match_async(link->bus, NULL,
                               "type='signal',sender='" BLUEZ "',interface='org.freedesktop.DBus.ObjectManager'",
                               bluetooth_interfaces_changed, NULL, NULL) < 0 ||
        sd_bus_add_match_async(link->bus, NULL,
                               "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                               "member='NameOwnerChanged',arg0='" BLUEZ "'",
                               bluetooth_owner_changed, NULL, NULL) < 0 ||
        sd_bus_add_object_vtable(link->bus, NULL, AGENT_PATH, BLUEZ ".Agent1", agent_vtable, NULL) < 0 ||
        sd_bus_call_method_async(link->bus, NULL, "org.freedesktop.DBus", "/org/freedesktop/DBus",
                                 "org.freedesktop.DBus", "GetNameOwner", bluez_owner_reply, NULL, "s", BLUEZ) < 0)
        return false;
    link->refresh = true;
    return true;
}

/* A refresh reads everything again, at most four times a second. */
static int bluetooth_request(struct link *link)
{
    double now = now_seconds();
    if (!link->refresh || now < link->next_refresh)
        return 0;
    link->refresh = false;
    link->next_refresh = now + 0.25;
    sd_bus_message *call = NULL;
    int result = sd_bus_message_new_method_call(link->bus, &call, BLUEZ, "/", "org.freedesktop.DBus.ObjectManager",
                                                "GetManagedObjects");
    if (result >= 0)
        result = sd_bus_message_set_auto_start(call, 0);
    if (result >= 0)
        result = sd_bus_call_async(link->bus, &link->request, call, bluetooth_reply, NULL, 0);
    sd_bus_message_unref(call);
    return result;
}

static void bluetooth_lost(void)
{
    prompt_close(NULL);
    for (size_t i = 0; i < MAX_CALLS; ++i) {
        bluetooth.calls[i].slot = sd_bus_slot_unref(bluetooth.calls[i].slot);
        bluetooth.calls[i].op = OP_NONE;
    }
    bluetooth.agent = bluetooth.scanning = bluetooth.restore_pairable = false;
    bluetooth.owner[0] = bluetooth.adapter[0] = '\0';
    bluetooth.count = 0;
    bluetooth.powered = bluetooth.discovering = false;
    bluetooth_result(false);
}

/* Actions */

static int simple_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    const sd_bus_error *failed = sd_bus_message_get_error(message);
    if (failed)
        bluetooth_notice("Couldn't %s: %s", (const char *)data, bluez_error(failed));
    return 0;
}

static void set_flag(const char *path, const char *interface, const char *name, bool value, const char *what)
{
    sd_bus_call_method_async(bluetooth.link.bus, NULL, BLUEZ, path, DBUS_PROPERTIES, "Set", simple_reply,
                             (void *)what, "ssv", interface, name, "b", (int)value);
}

static struct bt_call *call_for(const char *path)
{
    for (size_t i = 0; i < MAX_CALLS; ++i) {
        if (bluetooth.calls[i].op != OP_NONE && !strcmp(bluetooth.calls[i].path, path))
            return &bluetooth.calls[i];
    }
    return NULL;
}

static bool device_call(const char *path, enum bt_op op);

static int device_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)error;
    struct bt_call *call = data;
    enum bt_op op = call->op;
    char path[PATH_SIZE];
    strcpy(path, call->path);
    call->slot = sd_bus_slot_unref(call->slot);
    call->op = OP_NONE;
    const sd_bus_error *failed = sd_bus_message_get_error(message);
    const char *name = bluetooth_name(path);
    services_changed(WATCH_BLUETOOTH);
    if (op == OP_PAIR) {
        if (bluetooth.prompt.kind == PROMPT_DISPLAY && !strcmp(bluetooth.prompt.device, path))
            prompt_close(NULL);
        if (failed && strcmp(failed->name, BLUEZ ".Error.AlreadyExists")) {
            bluetooth_notice("Couldn't pair with %s: %s", name, bluez_error(failed));
            return 0;
        }
        /* Paired: trusted, so it may connect again on its own, then connected. */
        set_flag(path, BLUEZ ".Device1", "Trusted", true, "trust it");
        device_call(path, OP_CONNECT);
        return 0;
    }
    if (failed)
        bluetooth_notice("Couldn't %s %s: %s", op == OP_CONNECT ? "connect to" : "disconnect", name,
                         bluez_error(failed));
    else
        bluetooth_notice("%s %s", op == OP_CONNECT ? "Connected to" : "Disconnected", name);
    return 0;
}

static bool device_call(const char *path, enum bt_op op)
{
    static const char *const methods[] = {[OP_CONNECT] = "Connect", [OP_DISCONNECT] = "Disconnect", [OP_PAIR] = "Pair"};
    static const uint64_t timeouts[] = {[OP_CONNECT] = 30000000, [OP_DISCONNECT] = 10000000, [OP_PAIR] = 60000000};
    struct bt_call *call = NULL;
    for (size_t i = 0; i < MAX_CALLS && !call; ++i) {
        if (bluetooth.calls[i].op == OP_NONE)
            call = &bluetooth.calls[i];
    }
    if (!call)
        return false;
    sd_bus_message *message = NULL;
    int result =
        sd_bus_message_new_method_call(bluetooth.link.bus, &message, BLUEZ, path, BLUEZ ".Device1", methods[op]);
    if (result >= 0)
        result = sd_bus_call_async(bluetooth.link.bus, &call->slot, message, device_reply, call, timeouts[op]);
    sd_bus_message_unref(message);
    if (result < 0)
        return false;
    snprintf(call->path, sizeof call->path, "%s", path);
    call->op = op;
    services_changed(WATCH_BLUETOOTH);
    return true;
}

static void scan_stop(void)
{
    if (!bluetooth.scanning)
        return;
    bluetooth.scanning = false;
    if (bluetooth.link.bus && bluetooth.adapter[0]) {
        sd_bus_call_method_async(bluetooth.link.bus, NULL, BLUEZ, bluetooth.adapter, BLUEZ ".Adapter1",
                                 "StopDiscovery", NULL, NULL, "");
        if (bluetooth.restore_pairable)
            set_flag(bluetooth.adapter, BLUEZ ".Adapter1", "Pairable", false, "stop being pairable");
    }
    bluetooth.restore_pairable = false;
    services_changed(WATCH_BLUETOOTH);
}

static int scan_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const sd_bus_error *failed = sd_bus_message_get_error(message);
    if (failed && strcmp(failed->name, BLUEZ ".Error.InProgress")) {
        scan_stop();
        bluetooth_notice("Couldn't search: %s", bluez_error(failed));
    }
    return 0;
}

/* Lua: the actions, refused in bindings. */

static const char *bluetooth_ready(lua_State *L, const char *what)
{
    script_no_binding(L, what);
    if (!bluetooth.link.bus || !bluetooth.adapter[0])
        return "there's no Bluetooth adapter";
    return NULL;
}

static const struct bt_device *checked_device(lua_State *L, int index)
{
    const struct bt_device *device = bluetooth_find(luaL_checkstring(L, index));
    if (!device)
        luaL_argerror(L, index, "no such device");
    return device;
}

/* Each returns true, or false and why. */
static int bluetooth_failed(lua_State *L, const char *why)
{
    lua_pushboolean(L, false);
    lua_pushstring(L, why);
    return 2;
}

static int bluetooth_done(lua_State *L)
{
    lua_pushboolean(L, true);
    return 1;
}

/* bluetooth.set_powered(on) */
static int bluetooth_set_powered(lua_State *L)
{
    const char *why = bluetooth_ready(L, "bluetooth.set_powered()");
    bool on = lua_toboolean(L, 1);
    if (why)
        return bluetooth_failed(L, why);
    if (!on)
        scan_stop();
    set_flag(bluetooth.adapter, BLUEZ ".Adapter1", "Powered", on, on ? "turn Bluetooth on" : "turn Bluetooth off");
    bluetooth.powered = on; /* Shown at once; BlueZ's answer confirms or corrects it. */
    services_changed(WATCH_BLUETOOTH);
    return bluetooth_done(L);
}

/* bluetooth.scan(on): search for devices nearby, for at most a minute. */
static int bluetooth_scan(lua_State *L)
{
    const char *why = bluetooth_ready(L, "bluetooth.scan()");
    bool on = lua_toboolean(L, 1);
    if (why)
        return on ? bluetooth_failed(L, why) : bluetooth_done(L);
    if (!on) {
        scan_stop();
        return bluetooth_done(L);
    }
    if (!bluetooth.powered)
        return bluetooth_failed(L, "Bluetooth is off");
    bluetooth.scan_until = now_seconds() + SCAN_SECONDS;
    if (bluetooth.scanning)
        return bluetooth_done(L);
    /* Pairable while searching, so the device found can pair. */
    if (!bluetooth.pairable) {
        set_flag(bluetooth.adapter, BLUEZ ".Adapter1", "Pairable", true, "become pairable");
        bluetooth.restore_pairable = true;
    }
    if (sd_bus_call_method_async(bluetooth.link.bus, NULL, BLUEZ, bluetooth.adapter, BLUEZ ".Adapter1",
                                 "StartDiscovery", scan_reply, NULL, "") < 0)
        return bluetooth_failed(L, "couldn't ask BlueZ");
    bluetooth.scanning = true;
    services_changed(WATCH_BLUETOOTH);
    return bluetooth_done(L);
}

static int device_action(lua_State *L, enum bt_op op, const char *what)
{
    const char *why = bluetooth_ready(L, what);
    if (why)
        return bluetooth_failed(L, why);
    const struct bt_device *device = checked_device(L, 1);
    if (call_for(device->path))
        return bluetooth_failed(L, "it's already under way");
    if (op != OP_DISCONNECT && !bluetooth.powered)
        return bluetooth_failed(L, "Bluetooth is off");
    if (!device_call(device->path, op))
        return bluetooth_failed(L, "couldn't ask BlueZ");
    return bluetooth_done(L);
}

/* bluetooth.connect(id), disconnect(id), pair(id): pairing trusts the
   device and connects it once paired. */
static int bluetooth_connect(lua_State *L) { return device_action(L, OP_CONNECT, "bluetooth.connect()"); }
static int bluetooth_disconnect(lua_State *L) { return device_action(L, OP_DISCONNECT, "bluetooth.disconnect()"); }
static int bluetooth_pair(lua_State *L) { return device_action(L, OP_PAIR, "bluetooth.pair()"); }

/* bluetooth.forget(id): unpair it and drop it from the list. */
static int bluetooth_forget(lua_State *L)
{
    const char *why = bluetooth_ready(L, "bluetooth.forget()");
    if (why)
        return bluetooth_failed(L, why);
    const struct bt_device *device = checked_device(L, 1);
    if (sd_bus_call_method_async(bluetooth.link.bus, NULL, BLUEZ, bluetooth.adapter, BLUEZ ".Adapter1",
                                 "RemoveDevice", simple_reply, (void *)"forget it", "o", device->path) < 0)
        return bluetooth_failed(L, "couldn't ask BlueZ");
    bluetooth_notice("Forgot %s", device->name);
    return bluetooth_done(L);
}

/* bluetooth.answer(yes, text): the agent's question. text is the PIN or
   passkey it asked for; a display prompt is only dismissed. */
static int bluetooth_answer(lua_State *L)
{
    script_no_binding(L, "bluetooth.answer()");
    bool yes = lua_toboolean(L, 1);
    const char *text = luaL_optstring(L, 2, "");
    sd_bus_message *request = bluetooth.prompt.request;
    enum prompt_kind kind = bluetooth.prompt.kind;
    if (kind == PROMPT_NONE)
        return bluetooth_failed(L, "nothing was asked");
    if (!request) {
        /* A code shown to type: stop pairing if it's declined. */
        if (!yes && bluetooth.link.bus)
            sd_bus_call_method_async(bluetooth.link.bus, NULL, BLUEZ, bluetooth.prompt.device, BLUEZ ".Device1",
                                     "CancelPairing", NULL, NULL, "");
        prompt_close(NULL);
        return bluetooth_done(L);
    }
    if (!yes) {
        prompt_close(BLUEZ ".Error.Rejected");
        return bluetooth_done(L);
    }
    if (kind == PROMPT_PIN) {
        if (!*text || strlen(text) > 16)
            return bluetooth_failed(L, "a PIN is 1 to 16 characters");
        sd_bus_reply_method_return(request, "s", text);
    } else if (kind == PROMPT_PASSKEY) {
        char *end;
        unsigned long passkey = strtoul(text, &end, 10);
        if (!*text || *end || passkey > 999999)
            return bluetooth_failed(L, "a passkey is a number up to 999999");
        sd_bus_reply_method_return(request, "u", (uint32_t)passkey);
    } else {
        sd_bus_reply_method_return(request, "");
    }
    bluetooth.prompt.request = sd_bus_message_unref(bluetooth.prompt.request);
    prompt_close(NULL);
    return bluetooth_done(L);
}

/* bluetooth.devices(): paired devices first (connected first, then by
   name), then those heard nearby, each { id, name, icon, address, paired,
   connected, trusted, battery, busy }. busy is "connecting",
   "disconnecting" or "pairing". */
static int bluetooth_devices(lua_State *L)
{
    script_reads(L, WATCH_BLUETOOTH);
    static const char *const busy[] = {NULL, "connecting", "disconnecting", "pairing"};
    lua_createtable(L, (int)bluetooth.count, 0);
    for (size_t i = 0; i < bluetooth.count; ++i) {
        const struct bt_device *device = &bluetooth.devices[i];
        lua_createtable(L, 0, 9);
        lua_pushstring(L, device->path);
        lua_setfield(L, -2, "id");
        lua_pushstring(L, device->name);
        lua_setfield(L, -2, "name");
        lua_pushstring(L, device->icon);
        lua_setfield(L, -2, "icon");
        lua_pushstring(L, device->address);
        lua_setfield(L, -2, "address");
        lua_pushboolean(L, device->paired || device->bonded);
        lua_setfield(L, -2, "paired");
        lua_pushboolean(L, device->connected);
        lua_setfield(L, -2, "connected");
        lua_pushboolean(L, device->trusted);
        lua_setfield(L, -2, "trusted");
        push_number_or_nil(L, device->battery);
        lua_setfield(L, -2, "battery");
        const struct bt_call *call = call_for(device->path);
        if (call) {
            lua_pushstring(L, busy[call->op]);
            lua_setfield(L, -2, "busy");
        }
        lua_rawseti(L, -2, (lua_Integer)i + 1);
    }
    return 1;
}

static void push_prompt(lua_State *L)
{
    static const char *const kinds[] = {NULL, "confirm", "authorize", "display", "pin", "passkey"};
    if (bluetooth.prompt.kind == PROMPT_NONE) {
        lua_pushnil(L);
        return;
    }
    lua_createtable(L, 0, 5);
    lua_pushstring(L, kinds[bluetooth.prompt.kind]);
    lua_setfield(L, -2, "kind");
    lua_pushstring(L, bluetooth.prompt.device);
    lua_setfield(L, -2, "id");
    lua_pushstring(L, bluetooth_name(bluetooth.prompt.device));
    lua_setfield(L, -2, "device");
    if (bluetooth.prompt.code[0]) {
        lua_pushstring(L, bluetooth.prompt.code);
        lua_setfield(L, -2, "code");
    }
    if (bluetooth.prompt.service[0]) {
        lua_pushstring(L, bluetooth.prompt.service);
        lua_setfield(L, -2, "service");
    }
    if (bluetooth.prompt.kind == PROMPT_DISPLAY) {
        lua_pushinteger(L, bluetooth.prompt.entered);
        lua_setfield(L, -2, "entered");
    }
}

/* Called from status_dispatch: a search ends after a minute, a notice after six seconds. */
static void bluetooth_tick(double now)
{
    if (bluetooth.scanning && now >= bluetooth.scan_until)
        scan_stop();
    if (bluetooth.notice[0] && now >= bluetooth.notice_until) {
        bluetooth.notice[0] = '\0';
        services_changed(WATCH_BLUETOOTH);
    }
}

static double bluetooth_deadline(void)
{
    double soonest = -1;
    if (bluetooth.scanning)
        soonest = bluetooth.scan_until;
    if (bluetooth.notice[0] && (soonest < 0 || bluetooth.notice_until < soonest))
        soonest = bluetooth.notice_until;
    return soonest;
}

/* Notifications */

static void notify_result(bool present, bool dnd, uint32_t unread)
{
    if (notify.present != present || notify.dnd != dnd || notify.unread != unread)
        services_changed(WATCH_NOTIFICATIONS);
    notify.present = present;
    notify.dnd = dnd;
    notify.unread = unread;
}

static int notify_properties_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)message, (void)data, (void)error;
    notify.link.refresh = true;
    return 0;
}

static int notify_owner_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)message, (void)data, (void)error;
    notify.link.request = sd_bus_slot_unref(notify.link.request);
    notify.link.refresh = true;
    return 0;
}

/* GetAll's answer; an error means notify isn't running (caliv doesn't start it). */
static int notify_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    notify.link.request = sd_bus_slot_unref(notify.link.request);
    if (sd_bus_message_is_method_error(message, NULL) || sd_bus_message_enter_container(message, 'a', "{sv}") <= 0) {
        notify_result(false, false, 0);
        return 0;
    }
    bool dnd = false;
    uint32_t unread = 0;
    while (sd_bus_message_enter_container(message, 'e', "sv") > 0) {
        const char *name;
        if (sd_bus_message_read(message, "s", &name) <= 0)
            break;
        int r;
        if (!strcmp(name, "Unread")) {
            r = sd_bus_message_read(message, "v", "u", &unread);
        } else if (!strcmp(name, "Dnd")) {
            int value = 0;
            r = sd_bus_message_read(message, "v", "b", &value);
            dnd = value;
        } else {
            r = sd_bus_message_skip(message, "v");
        }
        if (r < 0 || sd_bus_message_exit_container(message) < 0)
            break;
    }
    notify_result(true, dnd, unread);
    return 0;
}

static bool notify_open(struct link *link)
{
    if (sd_bus_open_user(&link->bus) < 0)
        return false;
    sd_bus_set_method_call_timeout(link->bus, 3000000);
    if (sd_bus_add_match_async(link->bus, NULL,
                               "type='signal',interface='" DBUS_PROPERTIES "',member='PropertiesChanged',"
                               "path='" NOTIFY_PATH "'",
                               notify_properties_changed, NULL, NULL) < 0 ||
        sd_bus_add_match_async(link->bus, NULL,
                               "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                               "member='NameOwnerChanged',arg0='" NOTIFY_NAME "'",
                               notify_owner_changed, NULL, NULL) < 0)
        return false;
    link->refresh = true;
    return true;
}

static int notify_request(struct link *link)
{
    if (!link->refresh)
        return 0;
    link->refresh = false;
    return get_properties(link, NOTIFY_NAME, NOTIFY_PATH, NOTIFY_INTERFACE, NULL, notify_reply);
}

static void notify_lost(void)
{
    notify_result(false, false, 0);
}

/* The three, driven alike */

static const struct bus_service {
    struct link *link;
    bool (*open)(struct link *link);
    int (*request)(struct link *link);
    void (*lost)(void);
} buses[] = {
    {&network.link, network_open, network_request, network_lost},
    {&bluetooth.link, bluetooth_open, bluetooth_request, bluetooth_lost},
    {&notify.link, notify_open, notify_request, notify_lost},
};

#define BUS_COUNT (sizeof buses / sizeof *buses)

static void bus_failed(const struct bus_service *service, double now)
{
    link_close(service->link);
    service->lost();
    service->link->retry = now + RETRY_SECONDS;
}

/* Open what's closed and due, read what came, send what's wanted. */
void status_dispatch(double now)
{
    bluetooth_tick(now);
    wifi_tick(now);
    for (size_t i = 0; i < BUS_COUNT; ++i) {
        const struct bus_service *service = &buses[i];
        struct link *link = service->link;
        if (!link->bus && now >= link->retry && !service->open(link)) {
            bus_failed(service, now);
            continue;
        }
        if (!link->bus)
            continue;
        int result = 0;
        for (int turn = 0; turn < 32; ++turn) {
            result = sd_bus_process(link->bus, NULL);
            if (result <= 0)
                break;
        }
        link->busy = result > 0; /* Give Wayland a turn before the rest. */
        if (result >= 0 && !link->request)
            result = service->request(link);
        if (result < 0)
            bus_failed(service, now);
    }
}

size_t status_pollfds(struct pollfd *fds)
{
    for (size_t i = 0; i < BUS_COUNT; ++i) {
        sd_bus *bus = buses[i].link->bus;
        int fd = bus ? sd_bus_get_fd(bus) : -1, events = bus ? sd_bus_get_events(bus) : 0;
        fds[i] = (struct pollfd){fd >= 0 && events >= 0 ? fd : -1, (short)(events > 0 ? events : 0), 0};
    }
    return BUS_COUNT;
}

double status_deadline(double now)
{
    double soonest = bluetooth_deadline();
    double wifi_at = wifi_deadline(now);
    if (wifi_at >= 0 && (soonest < 0 || wifi_at < soonest))
        soonest = wifi_at;
    for (size_t i = 0; i < BUS_COUNT; ++i) {
        const struct link *link = buses[i].link;
        double when = -1;
        uint64_t timeout;
        if (!link->bus) {
            when = link->retry;
        } else if (link->busy) {
            when = now;
        } else if (link->refresh && !link->request) {
            when = link->next_refresh > now ? link->next_refresh : now;
        } else if (sd_bus_get_timeout(link->bus, &timeout) >= 0 && timeout != UINT64_MAX) {
            /* sd-bus's clock is CLOCK_MONOTONIC in µs, as now_seconds is. */
            when = (double)timeout / 1e6;
        }
        if (when >= 0 && (soonest < 0 || when < soonest))
            soonest = when;
    }
    return soonest;
}

/* Brightness, set through logind's SetBrightness as dwl's keys do: no
   root or udev rule. On the network's system bus, or Bluetooth's when the
   network's isn't open; the kernel's uevent brings the new level back. */
static int brightness_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    const sd_bus_error *failed = sd_bus_message_get_error(message);
    if (failed)
        fprintf(stderr, "caliv: couldn't set the brightness: %s\n", failed->message ? failed->message : failed->name);
    return 0;
}

bool status_set_brightness(const char *device, uint32_t value)
{
    sd_bus *bus = network.link.bus ? network.link.bus : bluetooth.link.bus;
    if (!bus)
        return false;
    return sd_bus_call_method_async(bus, NULL, "org.freedesktop.login1", "/org/freedesktop/login1/session/auto",
                                    "org.freedesktop.login1.Session", "SetBrightness", brightness_reply, NULL,
                                    "ssu", "backlight", device, value) >= 0;
}

void status_stop(void)
{
    for (size_t i = 0; i < BUS_COUNT; ++i)
        link_close(buses[i].link);
}

/* Lua */


static int network_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2);
    script_reads(L, WATCH_NETWORK);
    static const char *const kinds[] = {"offline", "ethernet", "wifi", "other"};
    if (strcmp(key, "present") == 0)
        lua_pushboolean(L, network.present);
    else if (strcmp(key, "kind") == 0)
        lua_pushstring(L, kinds[network.kind]);
    else if (strcmp(key, "connected") == 0)
        lua_pushboolean(L, network.kind != NETWORK_OFFLINE);
    else if (strcmp(key, "ssid") == 0)
        lua_pushstring(L, network.kind == NETWORK_WIFI && network.ssid[0] ? network.ssid : NULL);
    else if (strcmp(key, "strength") == 0)
        push_number_or_nil(L, network.kind == NETWORK_WIFI ? network.strength : -1);
    else if (strcmp(key, "wifi") == 0) {
        /* The Wi-Fi device's state, read with the networks. */
        script_reads(L, WATCH_WIFI);
        lua_createtable(L, 0, 4);
        lua_pushboolean(L, wifi.model.loaded);
        lua_setfield(L, -2, "ready");
        lua_pushboolean(L, wifi.model.device_found);
        lua_setfield(L, -2, "present");
        lua_pushboolean(L, wifi.model.enabled);
        lua_setfield(L, -2, "enabled");
        lua_pushboolean(L, wifi.model.hardware);
        lua_setfield(L, -2, "hardware");
    } else if (strcmp(key, "attempt") == 0) {
        script_reads(L, WATCH_WIFI);
        push_attempt(L);
    } else if (strcmp(key, "notice") == 0) {
        script_reads(L, WATCH_WIFI);
        lua_pushstring(L, wifi.notice[0] ? wifi.notice : NULL);
    } else
        return luaL_error(L, "network has present, kind, connected, ssid, strength, wifi, attempt, notice and its "
                             "functions, not %s", key);
    return 1;
}

static int bluetooth_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2);
    script_reads(L, WATCH_BLUETOOTH);
    if (strcmp(key, "present") == 0)
        lua_pushboolean(L, bluetooth.present);
    else if (strcmp(key, "powered") == 0)
        lua_pushboolean(L, bluetooth.powered);
    else if (strcmp(key, "connected") == 0)
        lua_pushinteger(L, bluetooth.connected);
    else if (strcmp(key, "device") == 0)
        lua_pushstring(L, bluetooth.connected ? bluetooth.device : NULL);
    else if (strcmp(key, "battery") == 0)
        push_number_or_nil(L, bluetooth.connected ? bluetooth.battery : -1);
    else if (strcmp(key, "scanning") == 0)
        lua_pushboolean(L, bluetooth.scanning || bluetooth.discovering);
    else if (strcmp(key, "prompt") == 0)
        push_prompt(L);
    else if (strcmp(key, "notice") == 0)
        lua_pushstring(L, bluetooth.notice[0] ? bluetooth.notice : NULL);
    else
        return luaL_error(L, "bluetooth has present, powered, connected, device, battery, scanning, prompt, notice "
                             "and its functions, not %s", key);
    return 1;
}

static int notifications_index(lua_State *L)
{
    const char *key = luaL_checkstring(L, 2);
    script_reads(L, WATCH_NOTIFICATIONS);
    if (strcmp(key, "present") == 0)
        lua_pushboolean(L, notify.present);
    else if (strcmp(key, "dnd") == 0)
        lua_pushboolean(L, notify.dnd);
    else if (strcmp(key, "unread") == 0)
        lua_pushinteger(L, notify.unread);
    else
        return luaL_error(L, "notifications has present, dnd and unread, not %s", key);
    return 1;
}

/* A table whose fields are read live through index, with functions beside them. */
static void proxy(lua_State *L, const char *name, lua_CFunction index, const luaL_Reg *functions)
{
    lua_newtable(L);
    if (functions)
        luaL_setfuncs(L, functions, 0);
    lua_newtable(L);
    lua_pushcfunction(L, index);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setglobal(L, name);
}

void status_lua(lua_State *L)
{
    static const luaL_Reg bluetooth_functions[] = {
        {"devices", bluetooth_devices},   {"set_powered", bluetooth_set_powered}, {"scan", bluetooth_scan},
        {"connect", bluetooth_connect},   {"disconnect", bluetooth_disconnect},   {"pair", bluetooth_pair},
        {"forget", bluetooth_forget},     {"answer", bluetooth_answer},           {NULL, NULL},
    };
    static const luaL_Reg network_functions[] = {
        {"networks", network_networks}, {"set_wifi", network_set_wifi},     {"scan", network_scan},
        {"connect", network_connect},   {"disconnect", network_disconnect}, {"forget", network_forget},
        {"dismiss", network_dismiss},   {NULL, NULL},
    };
    proxy(L, "network", network_index, network_functions);
    proxy(L, "bluetooth", bluetooth_index, bluetooth_functions);
    proxy(L, "notifications", notifications_index, NULL);
}
