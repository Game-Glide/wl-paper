#include <stdbool.h>
#include <stdio.h>
#include <string.h> 
#include "wayland-client.h"
#include "wayland-egl.h"
#include "glad/glad_egl.h"
#include "glad/glad.h"
#include "listeners.h"
#include "rendering.h"
#include "vlc.h"
#include "main.h"

const struct wl_registry_listener registry_listener = {
    .global = handle_global_bind,
    .global_remove = handle_global_remove
};

const struct zwlr_layer_surface_v1_listener layer_surface_listener = {
    .configure = handle_layer_surface_configure,
    .closed = handle_layer_surface_closed,
};

const struct wl_callback_listener wl_surface_frame_cb_listener = {
    .done = wl_surface_frame_done
};

// Helper function to choose a version for registry objects
static uint32_t min_version(uint32_t advertised, uint32_t wanted) {
    return advertised < wanted ? advertised : wanted;
}

void handle_global_bind(void* data, struct wl_registry* wl_registry, uint32_t name, const char *interface, uint32_t version) {
    app_state* state = data;
    if (strcmp(interface, wl_compositor_interface.name) == 0) {
        state->wl_compositor = wl_registry_bind(wl_registry, name, &wl_compositor_interface, min_version(version, 6));
    }
    else if (strcmp(interface, zwlr_layer_shell_v1_interface.name) == 0) {
        state->layer_shell = wl_registry_bind(wl_registry, name, &zwlr_layer_shell_v1_interface, min_version(version, 5));
    } else if (strcmp(interface, wl_output_interface.name) == 0) {
        state->wl_output = wl_registry_bind(wl_registry, name, &wl_output_interface, min_version(version, 4));
    }
}

void handle_global_remove(void *data, struct wl_registry *wl_registry, uint32_t name) {
    // idrk tbh
}

void handle_layer_surface_configure(void *data, struct zwlr_layer_surface_v1 *zwlr_layer_surface_v1, uint32_t serial, uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) {
        zwlr_layer_surface_v1_ack_configure(zwlr_layer_surface_v1, serial);
        return;
    }
    app_state* state = data;
    state->window_height = height;
    state->window_width = width;

    zwlr_layer_surface_v1_ack_configure(zwlr_layer_surface_v1, serial);

    if (!state->is_egl_ready) {
        init_egl(state);
        init_vlc(state);
        load_file_vlc(state, state->filename);

        render_frame(state);
        state->is_egl_ready = true;
    } else {
        printf("resizing window\n");
        wl_egl_window_resize(
            state->egl_window,
            state->window_width,
            state->window_height,
            0, 0
        );
        if (!state->egl_surface) {
            fprintf(stderr, "Failed to create surface %#x\n", eglGetError());
        }
        eglMakeCurrent(state->egl_display, state->egl_surface, state->egl_surface, state->egl_context);

        state->needs_redraw = true;
        if (!state->frame_callback) {
            render_frame(state);
        }
    }
}

void handle_layer_surface_closed(void *data, struct zwlr_layer_surface_v1 *zwlr_layer_surface_v1) {
    app_state* state = data;
    state->running = 0;
}

void wl_surface_frame_done(void* data, struct wl_callback* cb, uint32_t time) {
    app_state* state = data;
    wl_callback_destroy(cb);
    state->frame_callback = NULL;

    if (state->needs_redraw) {
        render_frame(state);
    }
}
