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
    // Only a ground plan is left as it is. A wall of one meter can already hide the whole route behind it.
    float hiding = texture(free, gl_FragCoord.xy * pixel).r * smoothstep(0.2, 0.8, vHeight);
    // the same for what is so close to the camera that it would cover a large part of the picture
    hiding = max(hiding, 1.0 - smoothstep(closeNear, closeFar, vDepth));
    float fog = smoothstep(fogNear, fogFar, vDepth) * fogStrength;
    // the blending needs it multiplied by the alpha
    fragColor = vec4(mix(vColor, fogColor.rgb, fog), 1.0) * (1.0 - 0.8 * hiding);
}
