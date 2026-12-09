#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

#include "backend/termuxgui.h"

struct wlr_tgui_backend *tgui_backend_from_backend(struct wlr_backend *wlr_backend) {
    assert(wlr_backend_is_tgui(wlr_backend));
    return (struct wlr_tgui_backend *) wlr_backend;
}

static bool backend_start(struct wlr_backend *wlr_backend) {
    struct wlr_tgui_backend *backend = tgui_backend_from_backend(wlr_backend);
    backend->started = true;
    wlr_log(WLR_INFO, "Starting Termux:GUI backend");

    wl_signal_emit_mutable(&backend->backend.events.new_input, &backend->keyboard.base);
    wl_signal_emit_mutable(&backend->backend.events.new_input, &backend->pointer.base);
    wl_signal_emit_mutable(&backend->backend.events.new_input, &backend->touch.base);

    for (uint32_t i = 0; i < backend->requested_outputs; i++) {
        wlr_tgui_output_create(&backend->backend);
    }
    return true;
}

static void backend_destroy(struct wlr_backend *wlr_backend) {
    struct wlr_tgui_backend *backend = tgui_backend_from_backend(wlr_backend);
    if (!wlr_backend) {
        return;
    }

    wl_list_remove(&backend->event_loop_destroy.link);
    wl_event_source_remove(backend->tgui_event_source);
    if (backend->evdev_source) {
        wl_event_source_remove(backend->evdev_source);
    }
    if (backend->evdev_fd >= 0) {
        close(backend->evdev_fd);
        backend->evdev_fd = -1;
    }
    if (backend->evdev_sock_path[0] != '\0') {
        unlink(backend->evdev_sock_path);
        backend->evdev_sock_path[0] = '\0';
    }

    struct wlr_tgui_output *output, *output_tmp;
    wl_list_for_each_safe(output, output_tmp, &backend->outputs, link) {
        wlr_output_destroy(&output->wlr_output);
    }

    wlr_allocator_destroy(backend->allocator);
    wlr_pointer_finish(&backend->pointer);
    wlr_touch_finish(&backend->touch);
    wlr_keyboard_finish(&backend->keyboard);
    wlr_backend_finish(wlr_backend);

    tgui_connection_destroy(backend->conn);
    pthread_join(backend->tgui_event_thread, NULL);
    wlr_queue_destroy(&backend->event_queue);

    close(backend->tgui_event_fd);
    free(backend);
}

static const struct wlr_backend_impl backend_impl = {
    .start = backend_start,
    .destroy = backend_destroy,
};

static void handle_event_loop_destroy(struct wl_listener *listener, void *data) {
    struct wlr_tgui_backend *backend = wl_container_of(listener, backend, event_loop_destroy);
    backend_destroy(&backend->backend);
}

static int handle_tgui_event(int fd, uint32_t mask, void *data) {
    struct wlr_tgui_backend *backend = data;

    if ((mask & WL_EVENT_HANGUP) || (mask & WL_EVENT_ERROR)) {
        if (mask & WL_EVENT_ERROR) {
            wlr_log(WLR_ERROR, "Failed to read from tgui event");
            wlr_backend_destroy(&backend->backend);
        }
        return 0;
    }

    eventfd_t event_count = 0;
    if (eventfd_read(backend->tgui_event_fd, &event_count) < 0) {
        return 0;
    }

    struct wl_list *elm = wlr_queue_pull(&backend->event_queue, true);
    if (elm == NULL) {
        wlr_log(WLR_ERROR, "tgui event queue is empty");
        return 0;
    }
    struct wlr_tgui_event *event = wl_container_of(elm, event, link);

    struct wlr_tgui_output *output, *output_tmp;
    if (event->e.type == TGUI_EVENT_KEY) {
        struct wlr_tgui_output *target = NULL;
        wl_list_for_each_safe(output, output_tmp, &backend->outputs, link) {
            if (target == NULL) {
                target = output;
            }
            if (output->foreground) {
                target = output;
                break;
            }
        }
        if (target != NULL) {
            handle_activity_event(&event->e, target);
        }
    } else {
        wl_list_for_each_safe(output, output_tmp, &backend->outputs, link) {
            if (event->e.activity == output->activity) {
                handle_activity_event(&event->e, output);
            }
        }
    }
    tgui_event_destroy(&event->e);
    free(event);

    return 0;
}

static void *tgui_event_thread(void *data) {
    struct wlr_tgui_backend *backend = data;

    while (true) {
        tgui_event event;
        memset(&event, 0, sizeof(event));
        event.activity = -1;
        if (tgui_wait_event(backend->conn, &event) != TGUI_ERR_OK) {
            break;
        }
        struct wlr_tgui_event *wlr_event = calloc(1, sizeof(*wlr_event));
        if (wlr_event) {
            memcpy(&wlr_event->e, &event, sizeof(tgui_event));

            wlr_queue_push(&backend->event_queue, &wlr_event->link);

            eventfd_write(backend->tgui_event_fd, 1);
        } else {
            wlr_log(WLR_ERROR, "tgui event loss: out of memory");
            tgui_event_destroy(&event);
        }
    }

    return 0;
}

struct tgui_evdev_key_pkt {
    uint32_t keycode;
    uint32_t value;
};

static int handle_evdev_kbd_event(int fd, uint32_t mask, void *data) {
    struct wlr_tgui_backend *backend = data;
    (void) mask;

    struct tgui_evdev_key_pkt pkt;
    ssize_t n;
    while ((n = recv(fd, &pkt, sizeof(pkt), MSG_DONTWAIT)) == (ssize_t) sizeof(pkt)) {
        if (pkt.value > 1) {
            continue;
        }
        bool any_foreground = false;
        struct wlr_tgui_output *output;
        wl_list_for_each(output, &backend->outputs, link) {
            if (output->foreground) {
                any_foreground = true;
                break;
            }
        }
        if (!any_foreground && pkt.value != 0) {
            continue;
        }
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        uint32_t time_ms = (uint32_t) ((uint64_t) ts.tv_sec * 1000ULL + (uint64_t) ts.tv_nsec / 1000000ULL);
        struct wlr_keyboard_key_event key = {
            .time_msec = time_ms,
            .keycode = pkt.keycode,
            .state = pkt.value ? WL_KEYBOARD_KEY_STATE_PRESSED : WL_KEYBOARD_KEY_STATE_RELEASED,
            .update_state = true,
        };
        wlr_keyboard_notify_key(&backend->keyboard, &key);
    }

    return 0;
}

const struct wlr_pointer_impl tgui_pointer_impl = {
    .name = "tgui-pointer",
};

const struct wlr_touch_impl tgui_touch_impl = {
    .name = "tgui-touch",
};

const struct wlr_keyboard_impl tgui_keyboard_impl = {
    .name = "tgui-keyboard",
};

struct wlr_backend *wlr_tgui_backend_create(struct wl_event_loop *loop) {
    wlr_log(WLR_INFO, "Creating Termux:GUI backend");

    struct wlr_tgui_backend *backend = calloc(1, sizeof(*backend));
    if (!backend) {
        wlr_log(WLR_ERROR, "Failed to allocate wlr_tgui_backend");
        return NULL;
    }
    wlr_backend_init(&backend->backend, &backend_impl);
    backend->backend.buffer_caps = WLR_BUFFER_CAP_DATA_PTR | WLR_BUFFER_CAP_DMABUF;

    backend->loop = loop;
    backend->tgui_event_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK | EFD_SEMAPHORE);

    if (tgui_connection_create(&backend->conn)) {
        wlr_log(WLR_ERROR, "Failed to create tgui_connection");
        wlr_backend_finish(&backend->backend);
        free(backend);
        return NULL;
    }
    backend->allocator = wlr_tgui_allocator_create(backend);

    wlr_pointer_init(&backend->pointer, &tgui_pointer_impl, "tgui-pointer");
    wlr_touch_init(&backend->touch, &tgui_touch_impl, "tgui-touch");
    wlr_keyboard_init(&backend->keyboard, &tgui_keyboard_impl, "tgui-keyboard");

    wl_list_init(&backend->outputs);

    backend->event_loop_destroy.notify = handle_event_loop_destroy;
    wl_event_loop_add_destroy_listener(loop, &backend->event_loop_destroy);

    uint32_t events = WL_EVENT_READABLE | WL_EVENT_ERROR | WL_EVENT_HANGUP;
    backend->tgui_event_source = wl_event_loop_add_fd(backend->loop, backend->tgui_event_fd,
                                                      events, handle_tgui_event, backend);

    wlr_queue_init(&backend->event_queue);
    pthread_create(&backend->tgui_event_thread, NULL, tgui_event_thread, backend);

    backend->evdev_fd = -1;
    const char *sock_env = getenv("SWAYFX_TGUI_EVDEV_SOCK");
    if (sock_env && sock_env[0] != '\0') {
        snprintf(backend->evdev_sock_path, sizeof(backend->evdev_sock_path), "%s", sock_env);
    } else {
        const char *xdg_runtime = getenv("XDG_RUNTIME_DIR");
        if (xdg_runtime && xdg_runtime[0] != '\0') {
            snprintf(backend->evdev_sock_path, sizeof(backend->evdev_sock_path),
                     "%s/swayfx-evdev-kbd.sock", xdg_runtime);
        }
    }

    if (backend->evdev_sock_path[0] != '\0') {
        int sfd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
        if (sfd >= 0) {
            struct sockaddr_un addr;
            memset(&addr, 0, sizeof(addr));
            addr.sun_family = AF_UNIX;
            if (strlen(backend->evdev_sock_path) < sizeof(addr.sun_path)) {
                snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", backend->evdev_sock_path);
                unlink(backend->evdev_sock_path);
                if (bind(sfd, (struct sockaddr *) &addr, sizeof(addr)) == 0) {
                    chmod(backend->evdev_sock_path, 0666);
                    backend->evdev_fd = sfd;
                    backend->evdev_source = wl_event_loop_add_fd(
                        backend->loop, backend->evdev_fd, WL_EVENT_READABLE,
                        handle_evdev_kbd_event, backend);
                    wlr_log(WLR_INFO, "Listening for evdev keyboard bridge on %s",
                            backend->evdev_sock_path);
                } else {
                    wlr_log(WLR_INFO, "Failed to bind evdev keyboard socket %s: %s",
                            backend->evdev_sock_path, strerror(errno));
                    close(sfd);
                    backend->evdev_sock_path[0] = '\0';
                }
            } else {
                wlr_log(WLR_INFO, "evdev keyboard socket path too long: %s",
                        backend->evdev_sock_path);
                close(sfd);
                backend->evdev_sock_path[0] = '\0';
            }
        } else {
            wlr_log(WLR_INFO, "Failed to create evdev keyboard socket: %s", strerror(errno));
            backend->evdev_sock_path[0] = '\0';
        }
    }

    return &backend->backend;
}

struct wlr_allocator *wlr_tgui_backend_get_allocator(struct wlr_tgui_backend *backend) {
    return backend->allocator;
}

bool wlr_backend_is_tgui(struct wlr_backend *backend) { return backend->impl == &backend_impl; }
