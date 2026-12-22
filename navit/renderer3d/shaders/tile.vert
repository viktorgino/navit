#version 440

// The vertices are packed, see MeshBuffer::Vertex
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 paint; // position along a line, and the colour

layout(location = 0) out vec3 vColor;
layout(location = 1) out vec2 vDash;
layout(location = 2) out float vDepth;

// The same as MapRenderer::DrawValues
layout(std140, binding = 0) uniform Draw
{
    mat4 matrix;
    vec4 color;
    float flatGround; // 1 for the ground, 0 for buildings
    float halfWidth;
    vec2 start;
    vec2 direction;
};

void main()
{
    float red = floor(paint.y / 65536.0);
    float green = floor((paint.y - red * 65536.0) / 256.0);
    float blue = paint.y - red * 65536.0 - green * 256.0;
    vColor = vec3(red, green, blue) / 255.0;

    // on the ground, the height is the part of the dash pattern that is drawn
    bool flat_ground = flatGround > 0.5;
    vDash = vec2(paint.x, flat_ground ? position.y : 2.0);
    gl_Position = matrix * vec4(position.x, flat_ground ? 0.0 : position.y, position.z, 1.0);
    vDepth = gl_Position.w;
}
