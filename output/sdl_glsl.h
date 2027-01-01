#include "../config.h"

void init_sdl_glsl_window(const struct config_params *p);
void update_sdl_glsl_colors(const struct config_params *p);
void init_sdl_glsl_surface(int *width, int *height, const struct config_params *p);
int init_sdl_glsl_waveform(int fixedbars, int width);
int draw_sdl_glsl(int bars_count, const float bars[], const float previous_bars[],
                  const int waveform_base[], int height, int re_paint, int continuous_rendering);
void cleanup_sdl_glsl(void);
