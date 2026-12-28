#version 440

// The vertices have a shade instead of a colour, see MeshBuffer::roof
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 paint;

layout(location = 0) out vec3 vColor;
layout(location = 1) out float vDepth;

// The same as MapRenderer::DrawValues
layout(std140, binding = 0) uniform Draw
{
    mat4 matrix;
    vec4 roof;
    float flatGround;
    float halfWidth;
    vec2 start;
    vec2 direction;
    vec4 wall;
};

void main()
{
    // the walls are a bit blue, like the shadow on a clear day
    vColor = paint.y < 0.5 ? roof.rgb : wall.rgb * (vec3(0.72, 0.72, 0.74) + 0.18 * (paint.y - 1.0));
    gl_Position = matrix * vec4(position, 1.0);
    vDepth = gl_Position.w;
}
