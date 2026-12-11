#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <signal.h>
#include <poll.h>
#include <unistd.h>
#include <errno.h>
#include <getopt.h>
#include "main.h"
#include "vlc.h"
#ifndef __APPLE__
#include "wayland-client.h"
#include "listeners.h"
#include "rendering.h"
#endif

static app_state state = { 0, .is_egl_ready = false, .running = 1, .vlc_notify_fd = -1, .play_audio = true };

void stop_running(int signum) {
    (void)signum;
    state.running = 0;
}

static void print_usage(FILE* stream, const char* program) {
    fprintf(stream,
        #ifdef __APPLE__
        "Usage: %s [options] [filename]\n"
#else
        "Usage: %s [options] <filename>\n"
#endif
        "\n"
        "Options:\n"
        "  -n, --no-audio  play the video without sound\n"
        "  -h, --help      show this help and exit\n",
        program);
}

int main(int argc, char *argv[]) {
    static const struct option options[] = {
        { "no-audio", no_argument, NULL, 'n' },
        { "help",     no_argument, NULL, 'h' },
        { 0 }
    };

    int opt;
    while ((opt = getopt_long(argc, argv, "nh", options, NULL)) != -1) {
        switch (opt) {
            case 'n':
                state.play_audio = false;
                break;
            case 'h':
                print_usage(stdout, argv[0]);
                return 0;
            default: // getopt already printed what was wrong
                print_usage(stderr, argv[0]);
                return 1;
        }
    }

    // getopt moves everything that isn't an option to the end, so only the filename should be left
#ifdef __APPLE__ // this is optional on macos as we can use the GUI status bar options
    if (argc - optind > 1) {
        fprintf(stderr, "%s: only one file can be given\n", argv[0]);
#else
    if (argc - optind != 1) {
        fprintf(stderr, "%s: %s\n", argv[0], optind == argc ? "no file given" : "only one file can be given");
#endif
        print_usage(stderr, argv[0]);
        return 1;
    }

    if (optind < argc) {
        state.filename = strdup(argv[optind]);
        if (!state.filename) {
            perror("strdup");
            return 1;
        }
    }

#ifdef __APPLE__
    return run_macos(&state);
#else
    state.wl_display = wl_display_connect(NULL);
    if (!state.wl_display) {
        fprintf(stderr, "Failed to establish connection with display\n");
        return 1;
    }
    printf("Established connection with wayland display\n");
    state.wl_registry = wl_display_get_registry(state.wl_display);
    wl_registry_add_listener(state.wl_registry, &registry_listener, &state);
    wl_display_roundtrip(state.wl_display);
    create_layer(&state);
    wl_display_roundtrip(state.wl_display);

    struct sigaction sa = {0};
    sa.sa_handler = stop_running;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;
    if(sigaction(SIGINT, &sa, NULL) == -1) {
        perror("sigaction");
        return 1;
    }

    int wl_fd = wl_display_get_fd(state.wl_display);

    while (state.running) {
        // Process any pending Wayland events first
        while (wl_display_prepare_read(state.wl_display) != 0) {
            wl_display_dispatch_pending(state.wl_display);
        }
        
        // Flush outgoing requests
        if (wl_display_flush(state.wl_display) < 0) {
            fprintf(stderr, "Failed to flush Wayland display\n");
            break;
        }

        struct pollfd pfds[2] = {
            {
                .fd = wl_fd,
                .events = POLLIN
            },
            {
                .fd = state.vlc_notify_fd,
                .events = POLLIN
            }
        };

        int ret = poll(pfds, 2, -1);
        
        if (ret == -1) {
            wl_display_cancel_read(state.wl_display);
            if (errno == EINTR && !state.running)
                break;
            perror("poll");
            break;
        }

        if (pfds[0].revents & POLLIN) {
            wl_display_read_events(state.wl_display);
            wl_display_dispatch_pending(state.wl_display);
        } else {
            wl_display_cancel_read(state.wl_display);
        }

        if (pfds[1].revents & POLLIN) {
            handle_vlc_events(&state);
        }

        if (pfds[1].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            fprintf(stderr, "VLC fd error\n");
            break;
        }

        if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            fprintf(stderr, "Wayland fd error\n");
            break;
        }
    }

    cleanup(&state, 0);
#endif
}

void cleanup(app_state* state, uint32_t exit_status) {
    // VLC Resources
    IF_EXISTS_THEN(state->vlc_media_player, libvlc_media_player_stop(state->vlc_media_player));
    IF_EXISTS_THEN(state->vlc_media_player, libvlc_media_player_release(state->vlc_media_player));
    IF_EXISTS_THEN(state->vlc_instance, libvlc_release(state->vlc_instance));
    IF_EXISTS_THEN(state->vlc_notify_fd >= 0, close(state->vlc_notify_fd));
    IF_EXISTS_THEN(state->vlc_notify_fd >= 0, pthread_mutex_destroy(&state->vlc_lock));

#ifndef __APPLE__
    // EGL Resources
    IF_EXISTS_THEN(state->egl_display, eglMakeCurrent(state->egl_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT));
    IF_EXISTS_THEN(state->egl_context, eglDestroyContext(state->egl_display, state->egl_context));
    IF_EXISTS_THEN(state->egl_surface, eglDestroySurface(state->egl_display, state->egl_surface));
    IF_EXISTS_THEN(state->egl_window, wl_egl_window_destroy(state->egl_window));
    IF_EXISTS_THEN(state->egl_display, eglTerminate(state->egl_display));

    // Free WL Resources
    destroy_layer(state);
    IF_EXISTS_THEN(state->frame_callback, wl_callback_destroy(state->frame_callback));
    IF_EXISTS_THEN(state->wl_output, wl_output_destroy(state->wl_output));
    IF_EXISTS_THEN(state->wl_compositor, wl_compositor_destroy(state->wl_compositor));
    IF_EXISTS_THEN(state->wl_registry, wl_registry_destroy(state->wl_registry));
    IF_EXISTS_THEN(state->wl_display, wl_display_disconnect(state->wl_display));
#endif

    exit(exit_status);
}