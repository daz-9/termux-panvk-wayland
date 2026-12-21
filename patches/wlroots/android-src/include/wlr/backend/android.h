#ifndef WLR_BACKEND_ANDROID_H
#define WLR_BACKEND_ANDROID_H

#include <stdbool.h>
#include <wlr/backend.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_output.h>

struct wlr_backend *wlr_android_backend_create(struct wl_event_loop *loop);
struct wlr_output *wlr_android_output_create(struct wlr_backend *backend);

bool wlr_backend_is_android(struct wlr_backend *backend);
bool wlr_output_is_android(struct wlr_output *output);

void wlr_android_buffer_set_acquire_fence(struct wlr_buffer *buffer, int fence_fd);
int wlr_android_buffer_take_acquire_fence(struct wlr_buffer *buffer);

#endif
