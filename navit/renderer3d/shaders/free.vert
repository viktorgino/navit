#version 440

// See RouteRibbon::Vertex
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 normal;

layout(location = 0) out vec2 vSide;
layout(location = 1) out float vDepth;

// The same as MapRenderer::DrawValues
layout(std140, binding = 0) uniform Draw
{
    mat4 matrix;
    vec4 color;
    float flatGround;
    float halfWidth;
    vec2 start;
    vec2 direction;
    vec2 margin;
};

void main()
{
    vec2 middle = position + direction * max(0.0, dot(start - position, direction));
    vec2 side = middle + normal * halfWidth;
    vSide = normal;
    gl_Position = matrix * vec4(side.x, 0.0, side.y, 1.0);

    // Far away it would be thinner than a pixel of the texture, and flicker. So it gets a margin around it, whose size
    // is the same everywhere in the picture.
    vec4 outwards = matrix * vec4(normal.x, 0.0, normal.y, 0.0);
    vec4 edge = matrix * vec4(-normal.y, 0.0, normal.x, 0.0);
    vec2 outwardsThere = (outwards.xy * gl_Position.w - gl_Position.xy * outwards.w) / margin;
    vec2 edgeThere = (edge.xy * gl_Position.w - gl_Position.xy * edge.w) / margin;
    vec2 across = vec2(-edgeThere.y, edgeThere.x);
    float size = length(across);
    if (size > 0.0)
        gl_Position.xy += across / size * sign(dot(across, outwardsThere)) * margin * gl_Position.w;
    vDepth = gl_Position.w;
}
