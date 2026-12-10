#include <stdlib.h>
#include <stdio.h>
#include <time.h>
#include <string.h>
#include "wayland-client.h"
#include "wayland-egl.h"
#include "glad/glad_egl.h"
#include "glad/glad.h"
#include "rendering.h"
#include "listeners.h"
#include "main.h"

// Legacy GLSL as we're using OpenGLES (p.s I dont even know how to do ancient glsl gang)
static const char* vertex_src =
    "attribute vec2 pos;\n"   // input - one corner of the quad
    "varying vec2 uv;\n"      // output - which part of the video goes here
    "void main() {\n"
    "    gl_Position = vec4(pos, 0.0, 1.0);\n"
    "    uv = vec2(pos.x * 0.5 + 0.5, 0.5 - pos.y * 0.5);\n"
    "}\n";

static const char* fragment_src =
    "precision mediump float;\n"
    "varying vec2 uv;\n"        // input - comes from the vertex shader
    "uniform sampler2D tex;\n"  // final video texture
    "void main() {\n"
    "    gl_FragColor = vec4(texture2D(tex, uv).bgr, 1.0);\n"
    "}\n";

static GLuint compile_shaders(app_state* state, GLenum type, const char* src) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &src, NULL);
    glCompileShader(shader);

    GLint ok;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(shader, sizeof(log), NULL, log);
        fprintf(stderr, "Failed to compile shader: %s\n", log);
        cleanup(state, 1);
    }

    return shader;
}

static void init_shaders(app_state* state) {
    GLuint vert_shader = compile_shaders(state, GL_VERTEX_SHADER, vertex_src);
    GLuint frag_shader = compile_shaders(state, GL_FRAGMENT_SHADER, fragment_src);

    state->program_id = glCreateProgram();
    glAttachShader(state->program_id, vert_shader);
    glAttachShader(state->program_id, frag_shader);
    glBindAttribLocation(state->program_id, 0, "pos");
    glLinkProgram(state->program_id);

    GLint ok;
    glGetProgramiv(state->program_id, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetProgramInfoLog(state->program_id, sizeof(log), NULL, log);
        fprintf(stderr, "Failed to link shader program: %s\n", log);
        cleanup(state, 1);
    }

    glDeleteShader(vert_shader);
    glDeleteShader(frag_shader);
}

static void init_texture(app_state* state) {
    glGenTextures(1, &state->tex_id);
    glBindTexture(GL_TEXTURE_2D, state->tex_id);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);	
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
}

void init_egl(app_state* state) {
    if (!strstr(eglQueryString(EGL_NO_DISPLAY, EGL_EXTENSIONS), "EGL_KHR_platform_wayland")) {
        fprintf(stderr, "EGL_KHR_platform_wayland not supported\n");
        cleanup(state, 1);
    }
    state->egl_display = eglGetPlatformDisplay(EGL_PLATFORM_WAYLAND_KHR, state->wl_display, NULL);
    if (state->egl_display == EGL_NO_DISPLAY) {
        fprintf(stderr, "Failed to get EGL display\n");
        cleanup(state, 1);
    }
    if (!eglInitialize(state->egl_display, NULL, NULL)) {
        fprintf(stderr, "Failed to initialize EGL\n");
        cleanup(state, 1);
    }
    
    const EGLint win_attrib[] = {
        EGL_SURFACE_TYPE, EGL_WINDOW_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT,
        EGL_RED_SIZE, 8,
        EGL_GREEN_SIZE, 8,
        EGL_BLUE_SIZE, 8,
        EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    
    EGLint num_config;
    if (!eglChooseConfig(state->egl_display, win_attrib, &state->egl_config, 1, &num_config)) {
        fprintf(stderr, "Failed to set EGL frame buffer config\n");
        cleanup(state, 1);
    }
    
    eglBindAPI(EGL_OPENGL_ES_API);
    
    state->egl_context = NULL;
    const EGLint ctx_attrib[] = {
        EGL_CONTEXT_CLIENT_VERSION, 2,
        EGL_NONE
    };
    
    state->egl_context = eglCreateContext(state->egl_display, state->egl_config, EGL_NO_CONTEXT, ctx_attrib);
    if (state->egl_context) {
        fprintf(stderr, "OpenGL ES %i EGL context created\n", 2);
    }
    
    if (!state->egl_context) {
        fprintf(stderr, "Failed to create EGL context\n");
        cleanup(state, 1);
    }
    
    state->egl_window = wl_egl_window_create(state->wl_surface, state->window_width, state->window_height);
    if (state->egl_window) {
        state->egl_surface = eglCreatePlatformWindowSurface(state->egl_display, state->egl_config, state->egl_window, NULL);

        if (!state->egl_surface) {
            fprintf(stderr, "Failed to create surface %#x\n", eglGetError());
        }
    } else {
        fprintf(stderr, "Failed to create egl window %#x\n", eglGetError());
    }
    
    if (!eglMakeCurrent(state->egl_display, state->egl_surface, state->egl_surface, state->egl_context)) {
        fprintf(stderr, "Failed to make context current\n");
        cleanup(state, 1);
    }
    
    if (!gladLoadGLES2Loader((GLADloadproc)eglGetProcAddress)) {
        fprintf(stderr, "Failed to load OpenGL\n");
        cleanup(state, 1);
    }

    // Initialize Shaders and Texture for VLC
    init_shaders(state);
    eglSwapInterval(state->egl_display, 0);
    init_texture(state);
}

void create_layer(app_state* state) {
    if (!state->layer_shell) {
        fprintf(stderr, "Your distribution does not appear to support zwlr_layer_shell_v1");
        cleanup(state, 1);
    }

    state->wl_surface = wl_compositor_create_surface(state->wl_compositor);
    if (wl_surface_get_version(state->wl_surface) >= WL_SURFACE_SET_BUFFER_SCALE_SINCE_VERSION) {
        wl_surface_set_buffer_scale(state->wl_surface, 1);
    }

    state->layer_surface = zwlr_layer_shell_v1_get_layer_surface(state->layer_shell, state->wl_surface, state->wl_output, ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND, "wlpaper");
    zwlr_layer_surface_v1_add_listener(state->layer_surface, &layer_surface_listener, state);
    
    zwlr_layer_surface_v1_set_anchor(state->layer_surface,ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT);
    zwlr_layer_surface_v1_set_exclusive_zone(state->layer_surface, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(state->layer_surface, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    zwlr_layer_surface_v1_set_size(state->layer_surface, 0, 0);

    wl_surface_commit(state->wl_surface);
}

static void upload_frame(app_state* state) {
    pthread_mutex_lock(&state->vlc_lock);
    if (state->vlc_frame_ready == true) {
        // Update texture size if not up to date then upload VLC video frame.
        glBindTexture(GL_TEXTURE_2D, state->tex_id);
        if (state->vlc_frame_height != state->tex_h || state->vlc_frame_width != state->tex_w) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, state->vlc_frame_width, state->vlc_frame_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, state->vlc_frame);
            state->tex_w = state->vlc_frame_width;
            state->tex_h = state->vlc_frame_height;
        } else {
            // Texture size is up to date. Upload new VLC video frame.
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, state->tex_w, state->tex_h, GL_RGBA, GL_UNSIGNED_BYTE, state->vlc_frame);
        }

        state->vlc_frame_ready = false;
    }
    pthread_mutex_unlock(&state->vlc_lock);
}

void draw(app_state* state) {
    glViewport(0, 0, state->window_width, state->window_height);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);

    upload_frame(state);

    if (state->tex_w == 0) {
        // No VLC video output yet.
        return;
    }

    // Thanks learnopengl :)
    static const GLfloat screen_quad[] = {
        -1, -1,   // bottom left
         1, -1,   // bottom right
        -1,  1,   // top left
         1,  1    // top right
    };

    glUseProgram(state->program_id);
    glBindTexture(GL_TEXTURE_2D, state->tex_id);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, screen_quad);
    glEnableVertexAttribArray(0);

    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

void render_frame(app_state* state) {
    state->frame_callback = wl_surface_frame(state->wl_surface);
    wl_callback_add_listener(state->frame_callback, &wl_surface_frame_cb_listener, state);

    draw(state);
    state->needs_redraw = false;

    if (!eglSwapBuffers(state->egl_display, state->egl_surface)) {
        fprintf(stderr, "eglSwapBuffers failed %#x\n", eglGetError());
    }
}

void destroy_layer(app_state* state) {
    IF_EXISTS_THEN(state->layer_surface, zwlr_layer_surface_v1_destroy(state->layer_surface));
    if (state->layer_shell) {
        // Older compositors don't know the destroy request, so only free our side of the object
        if (zwlr_layer_shell_v1_get_version(state->layer_shell) >= ZWLR_LAYER_SHELL_V1_DESTROY_SINCE_VERSION) {
            zwlr_layer_shell_v1_destroy(state->layer_shell);
        } else {
            wl_proxy_destroy((struct wl_proxy*)state->layer_shell);
        }
    }
    IF_EXISTS_THEN(state->wl_surface, wl_surface_destroy(state->wl_surface));
}