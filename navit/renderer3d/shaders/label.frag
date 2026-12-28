#version 440

layout(location = 0) in vec2 vPlace;
layout(location = 1) in vec4 vColor;
layout(location = 2) in vec2 vDistances; // the largest one in the texture, and how much larger the shape is drawn

layout(location = 0) out vec4 fragColor;

layout(binding = 1) uniform sampler2D fields;

void main()
{
    // the distance from the edge in pixels, see GlyphField. It covers the pixel step by step.
    float inside = (texture(fields, vPlace).r * 2.0 - 1.0) * vDistances.x + vDistances.y;
    fragColor = vColor * clamp(inside + 0.5, 0.0, 1.0);
}
