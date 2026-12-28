#version 440

layout(location = 0) in vec2 vSide; // 0 in the middle of the route, with a length of 1 at its sides
layout(location = 1) in float vDepth;

layout(location = 0) out vec4 fragColor;

// The same as FrameValues of MapRenderer
layout(std140, binding = 1) uniform Frame
{
    vec4 fogColor;
    float fogNear;
    float fogFar;
    float fogStrength;
};

// How much the ground has to be seen, from 0 to 1. There is nothing to see in the fog.
void main()
{
    float part = 1.0 - smoothstep(0.4, 1.0, length(vSide));
    fragColor = vec4(part * (1.0 - smoothstep(fogNear, fogFar, vDepth) * fogStrength));
}
