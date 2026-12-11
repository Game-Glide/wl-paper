#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifndef __APPLE__
#include <sys/eventfd.h>
#endif
#include <unistd.h>
#include "vlc.h"
#include "rendering.h"
#include "main.h"

#ifndef __APPLE__ // macOS hands VLC an NSView instead of copying frames into GL
// Yeah bro the documentation sucks balls, I couldn't be bothered to figure this part out T_T
/*
 * Video callbacks. VLC calls these from its own thread, never the main one.
 * The EGL context belongs to the main thread, so NO GL calls in here.
 *
 *   format_setup    when VLC knows the video size (can run several times): allocate the buffer
 *   frame_lock      \
 *   (VLC copies a frame into the buffer)
 *   frame_unlock    /
 *   frame_display   it is time to show that frame
 *   format_cleanup  when that video output closes: free the buffer
 */

static unsigned format_setup(void** opaque, char* chroma, unsigned* width, unsigned* height, unsigned* pitches, unsigned* lines) {
    app_state* state = *opaque;

    // VLC passes the codec's padded size (e.g. 1920x1088 for a 1080p video) and would
    // scale every frame up to it on the CPU, so ask for the real size instead
    unsigned real_width = 0, real_height = 0;
    if (libvlc_video_get_size(state->vlc_media_player, 0, &real_width, &real_height) == 0
        && real_width > 0 && real_width <= *width
        && real_height > 0 && real_height <= *height) {
        *width = real_width;
        *height = real_height;
    }

    // Ask VLC for 4 bytes per pixel, stored in memory as B, G, R, unused
    memcpy(chroma, "RV32", 4);
    pitches[0] = *width * 4; // bytes per row
    lines[0] = *height;      // number of rows

    // VLC requires the buffer to be 32-byte aligned, which malloc doesn't guarantee
    void* frame = NULL;
    if (posix_memalign(&frame, 32, (size_t)pitches[0] * lines[0]) != 0) {
        fprintf(stderr, "Failed to allocate vlc frame buffer\n");
        return 0; // 0 buffers = failure
    }

    pthread_mutex_lock(&state->vlc_lock);
    free(state->vlc_frame);
    state->vlc_frame = frame;
    state->vlc_frame_width = *width;
    state->vlc_frame_height = *height;
    state->vlc_frame_ready = false;
    pthread_mutex_unlock(&state->vlc_lock);

    printf("[vlc] video format %ux%u\n", *width, *height);
    return 1; // number of buffers we allocated
}

static void format_cleanup(void* opaque) {
    app_state* state = opaque;

    pthread_mutex_lock(&state->vlc_lock);
    free(state->vlc_frame);
    state->vlc_frame = NULL;
    state->vlc_frame_ready = false;
    pthread_mutex_unlock(&state->vlc_lock);
}

static void* frame_lock(void* opaque, void** planes) {
    app_state* state = opaque;

    // Stays locked until frame_unlock, so nobody reads a half-written frame
    pthread_mutex_lock(&state->vlc_lock);
    planes[0] = state->vlc_frame; // RV32 is packed, so there is only one plane
    return NULL; // picture id, not needed with a single buffer
}

static void frame_unlock(void* opaque, void* picture, void* const* planes) {
    app_state* state = opaque;
    pthread_mutex_unlock(&state->vlc_lock);
}

static void frame_display(void* opaque, void* picture) {
    app_state* state = opaque;

    pthread_mutex_lock(&state->vlc_lock);
    state->vlc_frame_ready = true;
    pthread_mutex_unlock(&state->vlc_lock);

    uint64_t one = 1;
    if (write(state->vlc_notify_fd, &one, sizeof(uint64_t)) == -1) {
        fprintf(stderr, "Failed to update notification fd\n");
    }
}

#endif

void init_vlc(app_state* state) {
    const char *argv[] = {
#ifndef __APPLE__
        "--no-xlib",
#endif
        "--no-video-title-show",
        state->play_audio == true ? "" : "--no-audio"
    };

    int argc = sizeof(argv) / sizeof(*argv);

    state->vlc_instance = libvlc_new(argc, argv);
    if (state->vlc_instance == NULL) {
        fprintf(stderr, "Failed to create vlc instance");
        cleanup(state, 1);
    }

    state->vlc_media_player = libvlc_media_player_new(state->vlc_instance);
    if (state->vlc_media_player == NULL) {
        fprintf(stderr, "Failed to create vlc media player");
        cleanup(state, 1);
    }

#ifdef __APPLE__
    libvlc_media_player_set_nsobject(state->vlc_media_player, state->ns_view);
#else
    state->vlc_notify_fd = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (state->vlc_notify_fd == -1) {
        fprintf(stderr, "Failed to initialize vlc notification fd");
        cleanup(state, 1);
    }

    // Must be set before play(), otherwise VLC opens a window of its own
    pthread_mutex_init(&state->vlc_lock, NULL);
    libvlc_video_set_callbacks(state->vlc_media_player, frame_lock, frame_unlock, frame_display, state);
    libvlc_video_set_format_callbacks(state->vlc_media_player, format_setup, format_cleanup);
#endif
}

void load_file_vlc(app_state* state, char* filename) {
    libvlc_media_t* media = libvlc_media_new_path(state->vlc_instance, filename);

    if (media == NULL) {
        fprintf(stderr, "Failed to create open media file");
        cleanup(state, 1);
    }

    libvlc_media_add_option(media, ":input-repeat=65535"); // Looping video
    libvlc_media_player_set_media(state->vlc_media_player, media);

    libvlc_media_release(media);

    if (libvlc_media_player_play(state->vlc_media_player) == -1) {
        fprintf(stderr, "Failed to play media file");
        cleanup(state, 1);
    }
}

#ifndef __APPLE__
void handle_vlc_events(app_state * state) {
    uint64_t count = 0;
    if (read(state->vlc_notify_fd, &count, sizeof(uint64_t))) {
        state->needs_redraw = true;
        if (!state->frame_callback) {
            render_frame(state);
        }
    }
}
#endif
