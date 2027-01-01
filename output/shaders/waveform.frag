#version 330

flat in vec4 segment;
out vec4 fragColor;

uniform vec3 u_resolution;
uniform vec3 fg_color;
uniform int gradient_count;
uniform vec3 gradient_colors[8];

void main() {
    vec3 color = fg_color;
    if (gradient_count > 1) {
        float position = gl_FragCoord.y / u_resolution.y * float(gradient_count - 1);
        int i = int(position);
        color = mix(gradient_colors[i], gradient_colors[i + 1], fract(position));
    }

    float coverage = 1.0;
    vec2 direction = segment.zw - segment.xy;
    float lengthSquared = dot(direction, direction);
    if (lengthSquared > 0.0) {
        vec2 offset = gl_FragCoord.xy - segment.xy;
        float t = clamp(dot(offset, direction) / lengthSquared, 0.0, 1.0);
        coverage = 1.0 - smoothstep(0.5, 1.5, length(offset - t * direction));
    }

    fragColor = vec4(color, coverage);
}
