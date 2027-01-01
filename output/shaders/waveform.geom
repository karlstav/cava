#version 330

layout(points) in;
// Up to eight steps, each with a fill quad and two edge quads.
layout(triangle_strip, max_vertices = 96) out;

uniform sampler2D waveform_ranges;
uniform int bars_count;
uniform bool waveform_underpaint;
uniform vec3 u_resolution;

// Segment endpoints in drawable pixels. A zero-length segment marks solid fill.
flat out vec4 segment;

vec2 levels(int i) {
    int column = clamp(i, 0, bars_count - 1);
    vec2 span = texelFetch(waveform_ranges, ivec2(column, 0), 0).rg * u_resolution.y;
    return waveform_underpaint ? vec2(0.0, span.y) : span;
}

// The harmonic mean flattens extrema and keeps the cubic between its endpoints.
float slope(float a, float b) {
    return a * b <= 0.0 ? 0.0 : 2.0 * a * b / (a + b);
}

vec2 slopes(vec2 a, vec2 b) {
    return vec2(slope(a.x, b.x), slope(a.y, b.y));
}

void vertex(vec2 pixel, vec4 ends) {
    segment = ends;
    gl_Position = vec4(2.0 * pixel / u_resolution.xy - 1.0, 0.0, 1.0);
    EmitVertex();
}

void stroke(vec2 a, vec2 b) {
    // Extend both ends for round joins, including on steep sections.
    vec2 along = 2.0 * normalize(b - a);
    vec2 across = vec2(-along.y, along.x);
    vec4 ends = vec4(a, b);
    vertex(a - along - across, ends);
    vertex(a - along + across, ends);
    vertex(b + along - across, ends);
    vertex(b + along + across, ends);
    EndPrimitive();
}

void main() {
    int i = gl_PrimitiveIDIn;
    float dx = u_resolution.x / float(max(1, bars_count - 1));
    vec2 a = levels(i), b = levels(i + 1);
    vec2 left = slopes(a - levels(i - 1), b - a);
    vec2 right = slopes(b - a, levels(i + 2) - b);
    int steps = int(clamp(round(dx), 1.0, 8.0));
    vec3 previous = vec3(float(i) * dx, a);

    for (int j = 1; j <= steps; ++j) {
        float t = float(j) / float(steps);
        vec2 y = mix(a, b, t * t * (3.0 - 2.0 * t))
               + t * (1.0 - t) * mix(left, -right, t);

        // Independent cubic edges can cross between narrow columns.
        vec3 current = vec3((float(i) + t) * dx, min(y.x, y.y), max(y.x, y.y));
        vertex(previous.xy, vec4(0.0));
        vertex(previous.xz, vec4(0.0));
        vertex(current.xy, vec4(0.0));
        vertex(current.xz, vec4(0.0));
        EndPrimitive();

        stroke(previous.xz, current.xz);
        if (!waveform_underpaint)
            stroke(previous.xy, current.xy);
        previous = current;
    }
}
