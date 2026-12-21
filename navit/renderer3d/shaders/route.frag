VARYING float vDepth;

void MAIN()
{
    float fog = smoothstep(fogNear, fogFar, vDepth) * fogStrength;
    FRAGCOLOR = vec4(mix(routeColor.rgb, fogColor.rgb, fog), 1.0);
}
