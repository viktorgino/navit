VARYING vec3 vColor;
VARYING vec2 vDash;
VARYING float vDepth;

void MAIN()
{
    // the gaps of dashed lines, y is the part of the pattern that is drawn
    if (vDash.y < 1.0 && fract(vDash.x) > vDash.y)
        discard;
    float fog = smoothstep(fogNear, fogFar, vDepth) * fogStrength;
    FRAGCOLOR = vec4(mix(vColor, fogColor.rgb, fog), 1.0);
}
