#version 440

// See LabelMesh::Vertex
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 place;
layout(location = 2) in vec4 color;
layout(location = 3) in vec2 distances;

layout(location = 0) out vec2 vPlace;
layout(location = 1) out vec4 vColor;
layout(location = 2) out vec2 vDistances;

layout(std140, binding = 0) uniform Labels
{
    mat4 matrix;
    float pixelRatio; // pixels of the hardware for one of the user interface
};

void main()
{
    vPlace = place;
    // the blending needs it multiplied by the alpha
    vColor = vec4(color.rgb * color.a, color.a);
    vDistances = distances * pixelRatio;
    gl_Position = matrix * vec4(position, 0.0, 1.0);
}
