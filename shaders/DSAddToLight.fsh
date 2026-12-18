#version 460 core

// Folds the screen-space reflections' scratch target into the light
// accumulation target: one additive full-screen blend, so the march never
// samples a texture bound as its own draw buffer (ScreenSpaceReflections::Render).
// The scratch's alpha is 0, so the light target's alpha is left as it was.

uniform sampler2D source;
uniform vec2 targetSize;

layout(location = 0) out vec4 fColor0;

void main()
{
    vec2 uv = gl_FragCoord.xy / targetSize;
    fColor0 = vec4(texture(source, uv).rgb, 0.0);
}
