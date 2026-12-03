#define _GNU_SOURCE
#include "caliv.h"

#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <lauxlib.h>
#include <lua.h>
#include <systemd/sd-bus.h>

/* Read-only status over D-Bus, ported from bar: the network from
   NetworkManager, Bluetooth from BlueZ (both on the system bus), and
   notify's unread count and do not disturb (org.desk.Notify, on the
   session bus). The full services, with actions, come in caliv 0.5. Each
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

static struct {
    struct link link;
    bool present, powered;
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
    network.count = 0;
    if (network.present)
        services_changed(WATCH_NETWORK);
    network.present = false;
    network.kind = NETWORK_OFFLINE;
}

/* Bluetooth */

/* Signal strength and similar chatter while searching don't change what's shown. */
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
        relevant = !strcmp(name, "Connected") || !strcmp(name, "Alias");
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
            (!added && !strcmp(interface, BLUEZ ".Device1")))
            bluetooth.link.refresh = true;
        if (added && (sd_bus_message_skip(message, "a{sv}") < 0 || sd_bus_message_exit_container(message) < 0))
            break;
    }
    return 0;
}

static int bluetooth_owner_changed(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)message, (void)data, (void)error;
    bluetooth.link.request = sd_bus_slot_unref(bluetooth.link.request);
    bluetooth.link.refresh = true;
    return 0;
}

static void bluetooth_result(bool present, bool powered, unsigned connected, int battery, const char *device)
{
    char name[NAME_SIZE];
    copy_utf8(name, sizeof name, device ? device : "");
    if (bluetooth.present != present || bluetooth.powered != powered || bluetooth.connected != connected ||
        bluetooth.battery != battery || strcmp(bluetooth.device, name))
        services_changed(WATCH_BLUETOOTH);
    bluetooth.present = present;
    bluetooth.powered = powered;
    bluetooth.connected = connected;
    bluetooth.battery = battery;
    strcpy(bluetooth.device, name);
}

/* GetManagedObjects: the first adapter by path, and its connected devices.
   The device shown is the first connected one by path, so it doesn't jump. */
static int bluetooth_reply(sd_bus_message *message, void *data, sd_bus_error *error)
{
    (void)data, (void)error;
    bluetooth.link.request = sd_bus_slot_unref(bluetooth.link.request);
    if (sd_bus_message_is_method_error(message, NULL) ||
        sd_bus_message_enter_container(message, 'a', "{oa{sa{sv}}}") <= 0) {
        bluetooth_result(false, false, 0, -1, NULL);
        return 0;
    }
    enum { MAX_LINKS = 16 };
    struct {
        char path[PATH_SIZE], owner[PATH_SIZE], name[NAME_SIZE];
        int battery;
    } links[MAX_LINKS];
    size_t link_count = 0;
    char adapter[PATH_SIZE] = "";
    bool powered = false;
    while (sd_bus_message_enter_container(message, 'e', "oa{sa{sv}}") > 0) {
        const char *path, *alias = NULL, *owner = NULL;
        bool is_adapter = false, is_device = false, on = false, link = false;
        int percent = -1;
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
                int read = 0, flag;
                uint8_t level;
                if (adapter_props && !strcmp(key, "Powered") && !strcmp(type, "b")) {
                    read = sd_bus_message_read(message, "b", &flag);
                    on = read > 0 && flag;
                } else if (device_props && !strcmp(key, "Connected") && !strcmp(type, "b")) {
                    read = sd_bus_message_read(message, "b", &flag);
                    link = read > 0 && flag;
                } else if (device_props && !strcmp(key, "Alias") && !strcmp(type, "s")) {
                    read = sd_bus_message_read(message, "s", &alias);
                } else if (device_props && !strcmp(key, "Adapter") && !strcmp(type, "o")) {
                    read = sd_bus_message_read(message, "o", &owner);
                } else if (battery_props && !strcmp(key, "Percentage") && !strcmp(type, "y")) {
                    read = sd_bus_message_read(message, "y", &level);
                    if (read > 0 && level <= 100)
                        percent = level;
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
            powered = on;
        }
        if (is_device && link && owner && link_count < MAX_LINKS && strlen(path) < PATH_SIZE &&
            strlen(owner) < PATH_SIZE) {
            strcpy(links[link_count].path, path);
            strcpy(links[link_count].owner, owner);
            copy_utf8(links[link_count].name, NAME_SIZE, alias ? alias : "");
            links[link_count++].battery = percent;
        }
    }
    unsigned connected = 0;
    size_t shown = MAX_LINKS;
    for (size_t i = 0; i < link_count; ++i) {
        if (strcmp(links[i].owner, adapter))
            continue;
        ++connected;
        if (shown == MAX_LINKS || strcmp(links[i].path, links[shown].path) < 0)
            shown = i;
    }
    bluetooth_result(*adapter != '\0', powered, connected, shown < MAX_LINKS ? links[shown].battery : -1,
                     shown < MAX_LINKS ? links[shown].name : NULL);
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
                               bluetooth_owner_changed, NULL, NULL) < 0)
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
    bluetooth_result(false, false, 0, -1, NULL);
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
    double soonest = -1;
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

void status_stop(void)
{
    for (size_t i = 0; i < BUS_COUNT; ++i)
        link_close(buses[i].link);
}

/* Lua */

static void push_number_or_nil(lua_State *L, int value)
{
    if (value >= 0)
        lua_pushinteger(L, value);
    else
        lua_pushnil(L);
}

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
    else
        return luaL_error(L, "network has present, kind, connected, ssid and strength, not %s", key);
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
    else
        return luaL_error(L, "bluetooth has present, powered, connected, device and battery, not %s", key);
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

static void proxy(lua_State *L, const char *name, lua_CFunction index)
{
    lua_newtable(L);
    lua_newtable(L);
    lua_pushcfunction(L, index);
    lua_setfield(L, -2, "__index");
    lua_setmetatable(L, -2);
    lua_setglobal(L, name);
}

void status_lua(lua_State *L)
{
    proxy(L, "network", network_index);
    proxy(L, "bluetooth", bluetooth_index);
    proxy(L, "notifications", notifications_index);
}
