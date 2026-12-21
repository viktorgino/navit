VARYING float vDepth;

void MAIN()
{
    // the normals point to the sides of the route
    POSITION = MODELVIEWPROJECTION_MATRIX * vec4(VERTEX + NORMAL * halfWidth, 1.0);
    vDepth = POSITION.w;
}
