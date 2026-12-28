#version 440

layout(location = 0) in vec3 vColor;
layout(location = 1) in float vDepth;
layout(location = 2) in float vHeight;

layout(location = 0) out vec4 fragColor;

// The same as FrameValues of MapRenderer
layout(std140, binding = 1) uniform Frame
{
    vec4 fogColor;
    float fogNear;
    float fogFar;
    float fogStrength;
    float heightScale;
    float sinkNear;
    float sinkFar;
    float closeNear;
    float closeFar;
    vec2 pixel;
};

// What has to be seen behind the buildings, see free.frag
layout(binding = 2) uniform sampler2D free;

void main()
{
    // what is low hides nearly nothing, it is left to show where the building stands
    float hiding = texture(free, gl_FragCoord.xy * pixel).r * smoothstep(0.02, 0.1, vHeight);
    float fog = smoothstep(fogNear, fogFar, vDepth) * fogStrength;
    // the blending needs it multiplied by the alpha
    fragColor = vec4(mix(vColor, fogColor.rgb, fog), 1.0) * (1.0 - 0.8 * hiding);
}
