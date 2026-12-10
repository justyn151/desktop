/* xprobe: an X11 client for livia's checks, through XWayland. It prints what
   it sees, a line each, "NAME EVENT ...":

   xprobe NAME W H [nodeco] [menu] [fullscreen]
     A window titled and classed NAME, W by H. nodeco asks for no
     decorations (Motif hints), as Steam and games do. menu opens an
     override-redirect window, 120 by 80, at the pointer on each left click,
     printed as "NAME-menu ..."; a click on the menu closes it. fullscreen
     maps it fullscreen (_NET_WM_STATE), as games do.

   Lines on its input, as a game changing modes: "windowed W H" asks for W
   by H, then to leave fullscreen; "fullscreen" asks for it; "remap W H"
   unmaps, takes fullscreen off its state, sizes itself and maps again;
   "place X Y W H" moves and sizes itself there (fullscreen the old way,
   over a whole output, as ETS2 does); "iconify" asks to be minimized
   (WM_CHANGE_STATE, as Wine does for a game losing focus).

   Prints: mapped, configure X Y W H (root coordinates of the window's
   inside), focus, unfocus, pointer (entered), key CODE, button N X Y,
   state iconic|normal (WM_STATE, as the window manager sets it), close
   (asked to, and quits), gone. */
#define _GNU_SOURCE
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>
#include <xcb/xcb.h>

static xcb_connection_t *c;
static const char *name;
static xcb_window_t window, menu;

static xcb_atom_t atom(const char *text)
{
    xcb_intern_atom_reply_t *reply = xcb_intern_atom_reply(c, xcb_intern_atom(c, 0, (uint16_t)strlen(text), text), NULL);
    xcb_atom_t result = reply ? reply->atom : XCB_ATOM_NONE;
    free(reply);
    return result;
}

static void say(xcb_window_t from, const char *format, ...) __attribute__((format(printf, 2, 3)));

static void say(xcb_window_t from, const char *format, ...)
{
    va_list args;
    va_start(args, format);
    printf("%s%s ", name, from == menu ? "-menu" : "");
    vprintf(format, args);
    printf("\n");
    fflush(stdout);
    va_end(args);
}

static xcb_window_t create(xcb_screen_t *screen, int16_t x, int16_t y, uint16_t w, uint16_t h, bool override)
{
    xcb_window_t id = xcb_generate_id(c);
    uint32_t mask = XCB_CW_BACK_PIXEL | XCB_CW_OVERRIDE_REDIRECT | XCB_CW_EVENT_MASK;
    uint32_t values[] = {
        override ? 0x3060c0u : 0xc06030u,
        override,
        XCB_EVENT_MASK_STRUCTURE_NOTIFY | XCB_EVENT_MASK_FOCUS_CHANGE | XCB_EVENT_MASK_KEY_PRESS |
            XCB_EVENT_MASK_BUTTON_PRESS | XCB_EVENT_MASK_ENTER_WINDOW | XCB_EVENT_MASK_PROPERTY_CHANGE,
    };
    xcb_create_window(c, XCB_COPY_FROM_PARENT, id, screen->root, x, y, w, h, 0, XCB_WINDOW_CLASS_INPUT_OUTPUT,
                      screen->root_visual, mask, values);
    return id;
}

/* The window's inside in root coordinates. */
static void report_geometry(xcb_window_t from)
{
    xcb_get_geometry_reply_t *g = xcb_get_geometry_reply(c, xcb_get_geometry(c, from), NULL);
    xcb_translate_coordinates_reply_t *t = g ? xcb_translate_coordinates_reply(
                                                   c, xcb_translate_coordinates(c, from, g->root, 0, 0), NULL)
                                             : NULL;
    if (g && t)
        say(from, "configure %d %d %u %u", t->dst_x, t->dst_y, g->width, g->height);
    free(g);
    free(t);
}

static xcb_atom_t net_wm_state, state_fullscreen, wm_state, wm_change_state;

/* _NET_WM_STATE's fullscreen, asked of the window manager while mapped. */
static void ask_fullscreen(xcb_screen_t *screen, bool on)
{
    xcb_client_message_event_t message = {
        .response_type = XCB_CLIENT_MESSAGE, .format = 32, .window = window, .type = net_wm_state,
        .data.data32 = {on ? 1 : 0, state_fullscreen, 0, 1, 0},
    };
    xcb_send_event(c, 0, screen->root,
                   XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY, (const char *)&message);
}

static void resize(int w, int h)
{
    uint32_t size[] = {(uint32_t)w, (uint32_t)h};
    xcb_configure_window(c, window, XCB_CONFIG_WINDOW_WIDTH | XCB_CONFIG_WINDOW_HEIGHT, size);
}

static void command(xcb_screen_t *screen, const char *line)
{
    int x, y, w, h;
    if (sscanf(line, "windowed %d %d", &w, &h) == 2) {
        resize(w, h);
        ask_fullscreen(screen, false);
    } else if (strncmp(line, "fullscreen", 10) == 0) {
        ask_fullscreen(screen, true);
    } else if (sscanf(line, "place %d %d %d %d", &x, &y, &w, &h) == 4) {
        uint32_t values[] = {(uint32_t)x, (uint32_t)y, (uint32_t)w, (uint32_t)h};
        xcb_configure_window(c, window,
                             XCB_CONFIG_WINDOW_X | XCB_CONFIG_WINDOW_Y | XCB_CONFIG_WINDOW_WIDTH |
                                 XCB_CONFIG_WINDOW_HEIGHT,
                             values);
    } else if (strncmp(line, "iconify", 7) == 0) {
        xcb_client_message_event_t message = {
            .response_type = XCB_CLIENT_MESSAGE, .format = 32, .window = window, .type = wm_change_state,
            .data.data32 = {3 /* IconicState */, 0, 0, 0, 0},
        };
        xcb_send_event(c, 0, screen->root, XCB_EVENT_MASK_SUBSTRUCTURE_REDIRECT | XCB_EVENT_MASK_SUBSTRUCTURE_NOTIFY,
                       (const char *)&message);
    } else if (sscanf(line, "remap %d %d", &w, &h) == 2) {
        xcb_unmap_window(c, window);
        xcb_delete_property(c, window, net_wm_state);
        resize(w, h);
        xcb_map_window(c, window);
    }
    xcb_flush(c);
}

int main(int argc, char **argv)
{
    if (argc < 4) {
        fprintf(stderr, "usage: xprobe NAME W H [nodeco] [menu]\n");
        return 2;
    }
    name = argv[1];
    bool nodeco = false, with_menu = false, fullscreen = false;
    for (int i = 4; i < argc; ++i) {
        nodeco |= strcmp(argv[i], "nodeco") == 0;
        with_menu |= strcmp(argv[i], "menu") == 0;
        fullscreen |= strcmp(argv[i], "fullscreen") == 0;
    }
    c = xcb_connect(NULL, NULL);
    if (xcb_connection_has_error(c)) {
        fprintf(stderr, "xprobe: can't connect to X\n");
        return 1;
    }
    xcb_screen_t *screen = xcb_setup_roots_iterator(xcb_get_setup(c)).data;
    window = create(screen, 0, 0, (uint16_t)atoi(argv[2]), (uint16_t)atoi(argv[3]), false);

    xcb_change_property(c, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_NAME, XCB_ATOM_STRING, 8,
                        (uint32_t)strlen(name), name);
    char class[256];
    int length = snprintf(class, sizeof class, "%s%c%s", name, 0, name);
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, window, XCB_ATOM_WM_CLASS, XCB_ATOM_STRING, 8,
                        (uint32_t)length + 1, class);
    xcb_atom_t protocols = atom("WM_PROTOCOLS"), delete = atom("WM_DELETE_WINDOW");
    xcb_change_property(c, XCB_PROP_MODE_REPLACE, window, protocols, XCB_ATOM_ATOM, 32, 1, &delete);
    if (nodeco) {
        xcb_atom_t motif = atom("_MOTIF_WM_HINTS");
        uint32_t hints[5] = {2, 0, 0, 0, 0}; /* Decorations given, none. */
        xcb_change_property(c, XCB_PROP_MODE_REPLACE, window, motif, motif, 32, 5, hints);
    }
    net_wm_state = atom("_NET_WM_STATE"), state_fullscreen = atom("_NET_WM_STATE_FULLSCREEN");
    wm_state = atom("WM_STATE"), wm_change_state = atom("WM_CHANGE_STATE");
    if (fullscreen)
        xcb_change_property(c, XCB_PROP_MODE_REPLACE, window, net_wm_state, XCB_ATOM_ATOM, 32, 1, &state_fullscreen);
    xcb_map_window(c, window);
    xcb_flush(c);

    int last[4] = {-1, -1, -1, -1};
    char line[256];
    size_t used = 0;
    struct pollfd fds[2] = {{xcb_get_file_descriptor(c), POLLIN, 0}, {STDIN_FILENO, POLLIN, 0}};
    for (;;) {
        xcb_generic_event_t *event = xcb_poll_for_event(c);
        if (!event) {
            if (xcb_connection_has_error(c))
                break;
            if (poll(fds, 2, -1) < 0)
                break;
            if (fds[1].revents & POLLIN) {
                ssize_t n = read(STDIN_FILENO, line + used, sizeof line - 1 - used);
                if (n <= 0) {
                    fds[1].fd = -1; /* No more input: events only. */
                    continue;
                }
                used += (size_t)n;
                line[used] = 0;
                char *end;
                while ((end = strchr(line, '\n'))) {
                    *end = 0;
                    command(screen, line);
                    used -= (size_t)(end + 1 - line);
                    memmove(line, end + 1, used + 1);
                }
                if (used == sizeof line - 1)
                    used = 0;
            } else if (fds[1].revents & (POLLHUP | POLLERR)) {
                fds[1].fd = -1;
            }
            continue;
        }
        switch (event->response_type & 0x7f) {
        case XCB_MAP_NOTIFY: {
            xcb_map_notify_event_t *e = (void *)event;
            say(e->window, "mapped");
            report_geometry(e->window);
            break;
        }
        case XCB_CONFIGURE_NOTIFY: {
            xcb_configure_notify_event_t *e = (void *)event;
            if (e->window != window)
                break;
            /* Synthetic ones carry root coordinates; real ones the parent's. */
            xcb_translate_coordinates_reply_t *t = xcb_translate_coordinates_reply(
                c, xcb_translate_coordinates(c, window, screen->root, 0, 0), NULL);
            int now[4] = {t ? t->dst_x : e->x, t ? t->dst_y : e->y, e->width, e->height};
            free(t);
            if (memcmp(now, last, sizeof now)) {
                memcpy(last, now, sizeof now);
                say(window, "configure %d %d %d %d", now[0], now[1], now[2], now[3]);
            }
            break;
        }
        case XCB_FOCUS_IN:
            if (((xcb_focus_in_event_t *)event)->mode != XCB_NOTIFY_MODE_GRAB)
                say(((xcb_focus_in_event_t *)event)->event, "focus");
            break;
        case XCB_FOCUS_OUT:
            if (((xcb_focus_out_event_t *)event)->mode != XCB_NOTIFY_MODE_GRAB)
                say(((xcb_focus_out_event_t *)event)->event, "unfocus");
            break;
        case XCB_PROPERTY_NOTIFY: {
            xcb_property_notify_event_t *e = (void *)event;
            if (e->window != window || e->atom != wm_state || e->state != XCB_PROPERTY_NEW_VALUE)
                break;
            xcb_get_property_reply_t *p =
                xcb_get_property_reply(c, xcb_get_property(c, 0, window, wm_state, wm_state, 0, 2), NULL);
            if (p && xcb_get_property_value_length(p) >= 4) {
                static int said = -1;
                int value = (int)*(uint32_t *)xcb_get_property_value(p);
                if (value != said && (value == 1 || value == 3))
                    say(window, "state %s", value == 3 ? "iconic" : "normal");
                said = value;
            }
            free(p);
            break;
        }
        case XCB_ENTER_NOTIFY: say(((xcb_enter_notify_event_t *)event)->event, "pointer"); break;
        case XCB_KEY_PRESS: say(((xcb_key_press_event_t *)event)->event, "key %u", ((xcb_key_press_event_t *)event)->detail); break;
        case XCB_BUTTON_PRESS: {
            xcb_button_press_event_t *e = (void *)event;
            say(e->event, "button %u %d %d", e->detail, e->event_x, e->event_y);
            if (e->event == menu) {
                xcb_destroy_window(c, menu);
                say(menu, "gone");
                menu = 0;
            } else if (with_menu && e->detail == 1 && !menu) {
                menu = create(screen, e->root_x, e->root_y, 120, 80, true);
                xcb_map_window(c, menu);
            }
            xcb_flush(c);
            break;
        }
        case XCB_CLIENT_MESSAGE: {
            xcb_client_message_event_t *e = (void *)event;
            if (e->type == protocols && e->data.data32[0] == delete) {
                say(window, "close");
                free(event);
                xcb_disconnect(c);
                printf("%s gone\n", name);
                return 0;
            }
            break;
        }
        default: break;
        }
        free(event);
    }
    printf("%s gone\n", name);
    return 0;
}
