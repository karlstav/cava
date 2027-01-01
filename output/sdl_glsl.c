#define GL_GLEXT_PROTOTYPES 0
#ifdef _WIN32
#include <GL/glew.h>
#else
#include <SDL2/SDL_opengl.h>
#endif
#include "sdl_cava.h"
#include "sdl_glsl.h"
#include <SDL2/SDL.h>

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "../util.h"

SDL_Window *glWindow = NULL;
GLuint shading_program;
GLint uniform_bars;
GLint uniform_previous_bars;
GLint uniform_bars_count;
GLint uniform_time;
GLint uniform_input_texture;
GLuint fbo;
GLuint texture;
static GLuint waveform_texture;
static GLfloat (*waveform_ranges)[2];
static bool waveform_redraw;
uint64_t start_counter;
double perf_freq;

SDL_GLContext glContext = NULL;

struct colors {
    uint16_t R;
    uint16_t G;
    uint16_t B;
};

static void parse_color(char *color_string, struct colors *color) {
    if (color_string[0] == '#') {
        sscanf(++color_string, "%02hx%02hx%02hx", &color->R, &color->G, &color->B);
    }
}

GLuint get_shader(GLenum, const char *);

GLuint custom_shaders(const char *, const char *, const char *);

const char *read_file(const char *);

GLuint compile_shader(GLenum type, const char **);
GLuint program_check(GLuint);

static void init_spectrum(int width, int height);

void init_sdl_glsl_window(const struct config_params *p) {
    int width = p->sdl_width, height = p->sdl_height, x = p->sdl_x, y = p->sdl_y;
    if (SDL_Init(SDL_INIT_VIDEO) < 0) {
        fprintf(stderr, "SDL could not initialize! SDL_Error: %s\n", SDL_GetError());
        exit(1);
    }

    int display = sdl_cursor_display();
    if (x == -1)
        x = SDL_WINDOWPOS_CENTERED_DISPLAY(display);

    if (y == -1)
        y = SDL_WINDOWPOS_CENTERED_DISPLAY(display);

#ifdef __APPLE__
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 4);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 1);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
#endif

    Uint32 sdl_flags = SDL_WINDOW_SHOWN | SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE;

    if (sdl_load_full_screen(p->sdl_full_screen) == 1)
        sdl_flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;

    glWindow = SDL_CreateWindow("cava", x, y, width, height, sdl_flags);
    if (glWindow == NULL) {
        fprintf(stderr, "Window could not be created! SDL_Error: %s\n", SDL_GetError());
        exit(1);
    }
    glContext = SDL_GL_CreateContext(glWindow);
    if (glContext == NULL) {
        fprintf(stderr, "GLContext could not be created! SDL Error: %s\n", SDL_GetError());
        exit(1);
    }

#ifdef _WIN32
    // Initialize GLEW
    glewExperimental = GL_TRUE;
    GLenum glewError = glewInit();
    if (glewError != GLEW_OK) {
        fprintf(stderr, "Error initializing GLEW! %s\n", glewGetErrorString(glewError));
        exit(1);
    }
#endif

    // Use Vsync
    if (SDL_GL_SetSwapInterval(1) < 0) {
        printf("Warning: Unable to set VSync! SDL Error: %s\n", SDL_GetError());
    }

    perf_freq = (double)SDL_GetPerformanceFrequency();
    start_counter = SDL_GetPerformanceCounter();

    shading_program = custom_shaders(p->vertex_shader, p->geometry_shader, p->fragment_shader);
    glReleaseShaderCompiler();
    if (shading_program == 0) {
        fprintf(stderr, "could not compile shaders: %s\n", SDL_GetError());
        exit(1);
    }

    glUseProgram(shading_program);
    uniform_bars_count = glGetUniformLocation(shading_program, "bars_count");
    uniform_time = glGetUniformLocation(shading_program, "shader_time");

    GLuint gVAO = 0;
    glGenVertexArrays(1, &gVAO);
    glBindVertexArray(gVAO);

    if (p->waveform) {
        GLint sampler = glGetUniformLocation(shading_program, "waveform_ranges");
        if (sampler == -1) {
            fprintf(stderr, "Waveform shader must use sampler2D waveform_ranges.\n");
            exit(1);
        }
        uniform_input_texture = -1;
        glUniform1i(sampler, 0);
        glUniform1i(glGetUniformLocation(shading_program, "waveform_underpaint"),
                    p->waveform_underpaint);
        glGenTextures(1, &waveform_texture);
        glBindTexture(GL_TEXTURE_2D, waveform_texture);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    } else {
        init_spectrum(width, height);
    }

    int error = glGetError();
    if (error != 0) {
        fprintf(stderr, "glError on init: %d\n", error);
        exit(1);
    }
}

static void init_spectrum(int width, int height) {
    GLint gVertexPos2DLocation = -1;

    gVertexPos2DLocation = glGetAttribLocation(shading_program, "vertexPosition_modelspace");
    if (gVertexPos2DLocation == -1) {
        fprintf(stderr, "could not find vertex position shader variable!\n");
        exit(1);
    }

    glClearColor(0.f, 0.f, 0.f, 1.f);

    GLfloat vertexData[] = {-1.0f, -1.0f, 1.0f, -1.0f, 1.0f, 1.0f, -1.0f, 1.0f};

    GLuint indexData[] = {0, 1, 2, 3};

    GLuint gVBO = 0;
    glGenBuffers(1, &gVBO);
    glBindBuffer(GL_ARRAY_BUFFER, gVBO);
    glBufferData(GL_ARRAY_BUFFER, 2 * 4 * sizeof(GLfloat), vertexData, GL_STATIC_DRAW);

    GLuint gIBO = 0;
    glGenBuffers(1, &gIBO);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, gIBO);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, 4 * sizeof(GLuint), indexData, GL_STATIC_DRAW);

    glEnableVertexAttribArray(gVertexPos2DLocation);
    glVertexAttribPointer(gVertexPos2DLocation, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(GLfloat), NULL);

    uniform_bars = glGetUniformLocation(shading_program, "bars");
    uniform_previous_bars = glGetUniformLocation(shading_program, "previous_bars");
    uniform_input_texture = glGetUniformLocation(shading_program, "inputTexture");

    if (uniform_input_texture != -1) {
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);

        // Create a texture to attach to the framebuffer
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);

        // Check if the framebuffer is complete
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            fprintf(stderr, "Framebuffer not complete!\n");
            exit(1);
        }

        // Unbind the framebuffer
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
}

void update_sdl_glsl_colors(const struct config_params *p) {
    struct colors color = {0};

    GLint uniform_bg_col;
    uniform_bg_col = glGetUniformLocation(shading_program, "bg_color");
    parse_color(waveform_texture && !strcmp(p->bcolor, "default") ? "#111111" : p->bcolor, &color);
    if (waveform_texture) {
        glClearColor(color.R / 255.f, color.G / 255.f, color.B / 255.f, 1.f);
        waveform_redraw = true;
    }
    glUniform3f(uniform_bg_col, (float)color.R / 255.0, (float)color.G / 255.0,
                (float)color.B / 255.0);

    GLint uniform_fg_col;
    uniform_fg_col = glGetUniformLocation(shading_program, "fg_color");
    parse_color(waveform_texture && !strcmp(p->color, "default") ? "#33cccc" : p->color, &color);
    glUniform3f(uniform_fg_col, (float)color.R / 255.0, (float)color.G / 255.0,
                (float)color.B / 255.0);

    GLint uniform_gradient_count;
    uniform_gradient_count = glGetUniformLocation(shading_program, "gradient_count");
    int gradient_count = p->gradient ? p->gradient_count : 0;
    glUniform1i(uniform_gradient_count, gradient_count);

    GLint uniform_gradient_colors;
    uniform_gradient_colors = glGetUniformLocation(shading_program, "gradient_colors");
    float gradient_colors[8][3] = {0};
    for (int i = 0; i < gradient_count; i++) {
        parse_color(p->gradient_colors[i], &color);
        gradient_colors[i][0] = (float)color.R / 255.0;
        gradient_colors[i][1] = (float)color.G / 255.0;
        gradient_colors[i][2] = (float)color.B / 255.0;
    }
    glUniform3fv(uniform_gradient_colors, 8, (const GLfloat *)gradient_colors);
}

void init_sdl_glsl_surface(int *w, int *h, const struct config_params *p) {
    update_sdl_glsl_colors(p);
    if (waveform_texture) {
        SDL_GL_GetDrawableSize(glWindow, w, h);
        glViewport(0, 0, *w, *h);
    } else {
        SDL_GetWindowSize(glWindow, w, h);
    }

    glUniform3f(glGetUniformLocation(shading_program, "u_resolution"), (float)*w, (float)*h, 0.0f);
    if (waveform_texture)
        return; // Draw once the first waveform has been uploaded.

    glUniform1i(glGetUniformLocation(shading_program, "bar_width"), p->bar_width);
    glUniform1i(glGetUniformLocation(shading_program, "bar_spacing"), p->bar_spacing);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glDrawElements(GL_TRIANGLE_FAN, 4, GL_UNSIGNED_INT, NULL);
    SDL_GL_SwapWindow(glWindow);
}

int init_sdl_glsl_waveform(int fixedbars, int width) {
    GLint limit;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
    if (fixedbars < 0 || fixedbars > limit) {
        fprintf(stderr, "sdl_glsl waveform bars must be between 0 and %d on this GPU\n", limit);
        exit(1);
    }

    int columns = fixedbars ? fixedbars : SDL_clamp(width, 1, limit);
    free(waveform_ranges);
    waveform_ranges = malloc(columns * sizeof(*waveform_ranges));
    if (!waveform_ranges) {
        fprintf(stderr, "Could not allocate GLSL waveform ranges.\n");
        exit(1);
    }

    glTexImage2D(GL_TEXTURE_2D, 0, GL_RG32F, columns, 1, 0, GL_RG, GL_FLOAT, NULL);
    return columns;
}

int draw_sdl_glsl(int bars_count, const float bars[], const float previous_bars[],
                  const int waveform_base[], int height, int re_paint, int continuous_rendering) {

    int rc = 0;
    SDL_Event event;

    if ((re_paint || continuous_rendering || waveform_redraw) && (!waveform_base || height > 0)) {
        if (uniform_input_texture != -1) {
            glActiveTexture(GL_TEXTURE0);
            glBindTexture(GL_TEXTURE_2D, texture);
            glUniform1i(uniform_input_texture, 0);
        }
        if (waveform_base) {
            for (int i = 0; i < bars_count; i++) {
                waveform_ranges[i][0] = (float)waveform_base[i] / height;
                waveform_ranges[i][1] = bars[i] / height;
            }
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, bars_count, 1, GL_RG, GL_FLOAT,
                            waveform_ranges);
            waveform_redraw = false;
        } else {
            if (uniform_bars != -1)
                glUniform1fv(uniform_bars, bars_count, bars);
            if (uniform_previous_bars != -1)
                glUniform1fv(uniform_previous_bars, bars_count, previous_bars);
        }

        if (uniform_bars_count != -1)
            glUniform1i(uniform_bars_count, bars_count);
        if (uniform_time != -1) {
            uint64_t now = SDL_GetPerformanceCounter();
            double elapsed = (double)(now - start_counter) / perf_freq;
            float wrapped = (float)fmod(elapsed, 4096.0);
            glUniform1f(uniform_time, wrapped);
        }

        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        if (waveform_base)
            glDrawArrays(GL_POINTS, 0, SDL_max(1, bars_count - 1));
        else
            glDrawElements(GL_TRIANGLE_FAN, 4, GL_UNSIGNED_INT, NULL);

        SDL_GL_SwapWindow(glWindow);

        if (uniform_input_texture != -1) {
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            glDrawElements(GL_TRIANGLE_FAN, 4, GL_UNSIGNED_INT, NULL);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        }
    }
    while (SDL_PollEvent(&event)) {
        if (waveform_texture && event.type == SDL_WINDOWEVENT &&
            event.window.event == SDL_WINDOWEVENT_EXPOSED)
            waveform_redraw = true;
        if (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
            glViewport(0, 0, event.window.data1, event.window.data2);
            if (uniform_input_texture != -1) {
                glBindFramebuffer(GL_FRAMEBUFFER, fbo);
                glViewport(0, 0, event.window.data1, event.window.data2);
                glBindTexture(GL_TEXTURE_2D, texture);
                glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, event.window.data1, event.window.data2, 0,
                             GL_RGBA, GL_UNSIGNED_BYTE, NULL);

                glBindFramebuffer(GL_FRAMEBUFFER, 0);
            }
            rc = -1;
        }
        if (event.type == SDL_KEYDOWN) {
            if (event.key.keysym.sym == SDLK_q || event.key.keysym.sym == SDLK_ESCAPE)
                rc = -2;
            if (event.key.keysym.sym == SDLK_F11 && !event.key.repeat) {
                sdl_toggle_full_screen(glWindow);
                rc = -1;
            }
        }
        if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_LEFT &&
            event.button.clicks == 2) {
            sdl_toggle_full_screen(glWindow);
            rc = -1;
        }
        if (event.type == SDL_QUIT)
            rc = -2;
    }

    return rc;
}

// general: cleanup
void cleanup_sdl_glsl(void) {
    if (waveform_texture) {
        glDeleteTextures(1, &waveform_texture);
        waveform_texture = 0;
        waveform_redraw = false;
        free(waveform_ranges);
        waveform_ranges = NULL;
    }
    if (fbo != 0) {
        glDeleteFramebuffers(1, &fbo);
        fbo = 0;
    }
    if (texture != 0) {
        glDeleteTextures(1, &texture);
        texture = 0;
    }
    if (glContext != NULL) {
        SDL_GL_DeleteContext(glContext);
        glContext = NULL;
    }
    if (glWindow != NULL) {
        SDL_DestroyWindow(glWindow);
        glWindow = NULL;
    }
    SDL_Quit();
}

const char *read_file(const char *filename) {
    long length = 0;
    char *result = NULL;
    FILE *file = fopen(filename, "r");
    if (file) {
        int status = fseek(file, 0, SEEK_END);
        if (status != 0) {
            fclose(file);
            return NULL;
        }
        length = ftell(file);
        status = fseek(file, 0, SEEK_SET);
        if (status != 0) {
            fclose(file);
            return NULL;
        }
        result = malloc((length + 1) * sizeof(char));
        if (result) {
            size_t actual_length = fread(result, sizeof(char), length, file);
            result[actual_length++] = '\0';
        }
        fclose(file);
        return result;
    }
    fprintf(stderr, "Couldn't open shader file %s", filename);
    exit(1);
    return NULL;
}

GLuint custom_shaders(const char *vsPath, const char *gsPath, const char *fsPath) {
    GLuint vertexShader;
    GLuint fragmentShader;

    vertexShader = get_shader(GL_VERTEX_SHADER, vsPath);
    fragmentShader = get_shader(GL_FRAGMENT_SHADER, fsPath);

    shading_program = glCreateProgram();

    glAttachShader(shading_program, vertexShader);
    if (gsPath)
        glAttachShader(shading_program, get_shader(GL_GEOMETRY_SHADER, gsPath));
    glAttachShader(shading_program, fragmentShader);

    glLinkProgram(shading_program);

    // Error Checking
    GLuint status;
    status = program_check(shading_program);
    if (status == GL_FALSE)
        return 0;
    return shading_program;
}

GLuint get_shader(GLenum eShaderType, const char *filename) {

    const char *shaderSource = read_file(filename);
    GLuint shader = compile_shader(eShaderType, &shaderSource);
    free((char *)shaderSource);
    return shader;
}

GLuint compile_shader(GLenum type, const char **sources) {

    GLuint shader;
    GLint success, len;
    GLsizei srclens[1];

    srclens[0] = (GLsizei)strlen(sources[0]);

    shader = glCreateShader(type);
    glShaderSource(shader, 1, sources, srclens);
    glCompileShader(shader);

    glGetShaderiv(shader, GL_COMPILE_STATUS, &success);
    if (!success) {
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &len);
        if (len > 1) {
            char *log;
            log = malloc(len);
            glGetShaderInfoLog(shader, len, NULL, log);
            fprintf(stderr, "%s\n\n", log);
            free(log);
        }
        fprintf(stderr, "Error compiling shader.\n");
        exit(1);
    }
    return shader;
}

GLuint program_check(GLuint program) {
    // Error Checking
    GLint status;
    glValidateProgram(program);
    glGetProgramiv(program, GL_LINK_STATUS, &status);
    if (!status) {
        GLint len;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &len);
        if (len > 1) {
            char *log;
            log = malloc(len);
            glGetProgramInfoLog(program, len, &len, log);
            fprintf(stderr, "%s\n\n", log);
            free(log);
        }
        SDL_Log("Error linking shader default program.\n");
        return GL_FALSE;
    }
    return GL_TRUE;
}
