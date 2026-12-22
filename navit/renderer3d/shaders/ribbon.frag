#version 440

layout(location = 0) in vec3 vColor;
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

void main()
{
    float fog = smoothstep(fogNear, fogFar, vDepth) * fogStrength;
    fragColor = vec4(mix(vColor, fogColor.rgb, fog), 1.0);
}
