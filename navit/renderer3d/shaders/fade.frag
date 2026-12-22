#version 440

layout(location = 0) in vec2 vPixel;

layout(location = 0) out vec4 fragColor;

// How much of it can be seen is decided by the blend constants
layout(binding = 0) uniform sampler2D picture;

void main()
{
    fragColor = vec4(texture(picture, vPixel).rgb, 1.0);
}
