#version 460 core

// The shadow debug view: the selected shadow map's stored depth as
// grayscale, near black and far white. Fullscreen triangle (vertex shader
// fullscreen.vsh), which passes no uv, so the fragment derives it from its
// own coordinates over the target size; the whole map covers the screen.
uniform sampler2D shadowMap;
uniform vec2 targetSize;

out vec4 fColor;

void main()
{
    vec2 uv = gl_FragCoord.xy / targetSize;
    fColor = vec4(vec3(texture(shadowMap, uv).r), 1.0);
}
