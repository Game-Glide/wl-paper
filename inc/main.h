#ifndef MAIN_H
#define MAIN_H
#include <stdbool.h>
#include <stdint.h>
#include <pthread.h>
#include <signal.h>
#ifndef __APPLE__
#include <wayland-client.h>
#include <EGL/egl.h>
#include <wayland-egl.h>
#include "zwlr-layer-shell-unstable-v1.h"
#endif
#include "vlc/vlc.h"

#define IF_EXISTS_THEN(obj, code) \
    do {                          \
        if (obj) {                \
            code;                 \
        }                         \
    } while (0)

typedef struct app_state {
#ifdef __APPLE__
    void* ns_view;
#else
    struct wl_display* wl_display;
    struct wl_registry* wl_registry;
    struct wl_compositor* wl_compositor;
    struct wl_surface* wl_surface;
    struct wl_output* wl_output;
    struct zwlr_layer_shell_v1* layer_shell;
    struct zwlr_layer_surface_v1* layer_surface;

    struct wl_egl_window* egl_window;
    EGLContext egl_context;
    EGLSurface egl_surface;
    EGLDisplay egl_display;
    EGLConfig egl_config;
    uint32_t window_width, window_height, window_scale;

    struct wl_callback* frame_callback;
#endif
    char* filename;
    bool play_audio;

    libvlc_instance_t* vlc_instance;
    libvlc_media_player_t* vlc_media_player;

    // Written by VLC's video thread, read by the main thread: only touch these while holding vlc_lock
    pthread_mutex_t vlc_lock;
    uint8_t* vlc_frame;
    unsigned vlc_frame_width, vlc_frame_height;
    bool vlc_frame_ready;

    bool is_egl_ready;
    bool needs_redraw;

    volatile sig_atomic_t running;
    int vlc_notify_fd;

    // GL Variables
    unsigned int tex_h, tex_w, tex_id, program_id;
} app_state;

void cleanup(app_state* state, uint32_t exit_status);
#ifdef __APPLE__
int run_macos(app_state* state);
#endif

#endif