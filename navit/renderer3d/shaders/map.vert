VARYING vec3 vColor;
VARYING vec2 vDash;
VARYING float vDepth;

void MAIN()
{
    // the vertices are packed, see MeshBuffer::Vertex
    float packed = UV0.y;
    float red = floor(packed / 65536.0);
    float green = floor((packed - red * 65536.0) / 256.0);
    float blue = packed - red * 65536.0 - green * 256.0;
    vColor = vec3(red, green, blue) / 255.0;

    // see MeshBuffer::roof and building.vert
    if (isBuilding)
        vColor = packed < 0.5 ? roofColor : wallColor * (vec3(0.72, 0.72, 0.74) + 0.18 * (packed - 1.0));

    vDash = vec2(UV0.x, flatGround ? VERTEX.y : 2.0);
    POSITION = MODELVIEWPROJECTION_MATRIX * vec4(VERTEX.x, flatGround ? 0.0 : VERTEX.y, VERTEX.z, 1.0);
    vDepth = POSITION.w;
}
