#version 440

// See RouteRibbon::Vertex
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 normal;

layout(location = 0) out vec3 vColor;
layout(location = 1) out float vDepth;

// The same as MapRenderer::DrawValues
layout(std140, binding = 0) uniform Draw
{
    mat4 matrix;
    vec4 color;
    float flatGround;
    float halfWidth;
    vec2 start;
    vec2 direction; // 0 if the line isn't shortened
};

void main()
{
    vColor = color.rgb;
    vec2 middle = position + direction * max(0.0, dot(start - position, direction));
    vec2 side = middle + normal * halfWidth;
    gl_Position = matrix * vec4(side.x, 0.0, side.y, 1.0);
    vDepth = gl_Position.w;
}
