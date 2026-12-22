#version 440

// Covers all of the target, see MapRenderer::updateFade()
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 pixel;

layout(location = 0) out vec2 vPixel;

void main()
{
    vPixel = pixel;
    gl_Position = vec4(position, 0.0, 1.0);
}
