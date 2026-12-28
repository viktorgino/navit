#version 440

// The vertices have a shade instead of a colour, see MeshBuffer::roof
layout(location = 0) in vec3 position;
layout(location = 1) in vec2 paint;

layout(location = 0) out vec3 vColor;
layout(location = 1) out float vDepth;
layout(location = 2) out float vHeight; // a part of the height of the camera

// The pass for the depth and the one for the colours have to agree, whatever is optimized
precise gl_Position;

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
    vec4 plan;
};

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

void main()
{
    // the walls are a bit blue, like the shadow on a clear day
    vec3 color = paint.y < 0.5 ? roof.rgb : wall.rgb * (vec3(0.72, 0.72, 0.74) + 0.18 * (paint.y - 1.0));

    // Far away they end as their ground plan. What stands below the lower edge of the picture doesn't reach far into it.
    // Both ends of a wall are at the same place, so it stays upright.
    vec4 ground = matrix * vec4(position.x, 0.0, position.z, 1.0);
    float rise = 1.0 - smoothstep(sinkNear, sinkFar, ground.w);
    float height = position.y * rise * smoothstep(closeNear, closeFar, ground.w);
    vColor = mix(plan.rgb, color, rise);
    vHeight = height * heightScale;
    gl_Position = ground + matrix[1] * height;
    vDepth = gl_Position.w;
}
