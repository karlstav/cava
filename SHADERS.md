custom shaders
==============

Write your own shaders for cava!

cava can use SDL/OpenGL to render custom glsl shaders.

The shader files are loaded from the folder `$HOME/.config/cava/shaders`

under [output] set `method` to 'sdl_glsl'

use the config options `vertex_shader` and `fragment_shader` to select file.

look in the `bar_spectrum.frag` shader for how the shaders interact with cava.

the custom shaders will use some of the same config parameters as the other output modes, like number of bars.

### Waveform shaders

```ini
[output]
method = sdl_glsl
waveform = 1
```

The default pipeline uses `pass_through.vert`, `waveform.geom` and `waveform.frag`. Set `geometry_shader` and
`fragment_shader` under `[output]` to customize. With `bars = 0`, CAVA uses one column per drawable pixel.
The GPU's maximum texture width limits the column count.

Waveform shaders read `uniform sampler2D waveform_ranges` instead of the spectrum arrays `bars` and
`previous_bars`. The texture has one row of `bars_count` columns, oldest first.
`texelFetch(waveform_ranges, ivec2(i, 0), 0).rg` gives the base and top of column `i`, normalized from 0 at
the bottom to 1 at the top. The texture always contains both extrema. Shaders can use
`uniform bool waveform_underpaint` to fill down to the bottom edge.

The geometry shader interpolates the column minima and maxima separately with cubic curves and fills between
them. This keeps peaks visible even when a column contains several audio cycles. The edges are antialiased
using the foreground color or vertical gradient. With `waveform_underpaint = 1`, the curve follows the column
tops and fills down to the background's bottom edge. Try `bars = 128` under `[general]` for a smoother, less
detailed trace.

CAVA draws one input point per adjacent pair of columns (one point for a single column). Use
`layout(points) in` and index the first column with `gl_PrimitiveIDIn`. The framebuffer is cleared to
`bg_color` and the fragment output is alpha blended over it.

### Contributing shaders

feel free to commit your own shaders (or improvements to the sdl_glsl output mode) and create pull request.

To add a shader to the cava repo do the following:

1. Copy or create your shader in the `$HOME/.config/cava/shaders` folder and load it via the config file.
2. When done writing the shader copy it to the `output/shaders` folder in the cava source code
3. In `config.c`:
    1. Increment `NUMBER_OF_SHADERS` define
    2. Add it to the `INCTXT`, `IDR` lists as well as the `default_shader_data` and the `default_shader_name` arrays at the top of the `config.c`. The orders of the arrays is important! There are two `default_shader_data` arrays one for windows and one for linux.
4. Add it to `cava_win/cava.rc` and the `EXTRA_DIST` list in `Makefile.am`.


The shader will then be compiled into the bionary and written to the `$HOME/.config/cava/shaders` folder on runtime (if it is not already there).
