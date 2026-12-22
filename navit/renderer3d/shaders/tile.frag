#version 440

layout(location = 0) in vec3 vColor;
layout(location = 1) in vec2 vDash;

layout(location = 0) out vec4 fragColor;

void main()
{
    // the gaps of dashed lines, y is the part of the pattern that is drawn
    if (vDash.y < 1.0 && fract(vDash.x) > vDash.y)
        discard;
    fragColor = vec4(vColor, 1.0);
}
