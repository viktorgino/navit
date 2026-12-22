VARYING float vDepth;

void MAIN()
{
    float fog = smoothstep(fogNear, fogFar, vDepth) * fogStrength;
    FRAGCOLOR = vec4(mix(routeColor, fogColor, fog), 1.0);
}
