#version 460 core

// Folds the screen-space reflections' source target — the scratch, or the
// blend target on the temporal path — into the light accumulation target:
// one additive full-screen blend, so the pass never samples a texture
// bound as its own draw buffer (ScreenSpaceReflections::Render). The fold
// reads the colour alone — the source's alpha marks reflected pixels for
// the temporal blend — and writes alpha 0, so the light target's alpha is
// left as it was.

uniform sampler2D source;
uniform vec2 targetSize;

layout(location = 0) out vec4 fColor0;

void main()
{
    vec2 uv = gl_FragCoord.xy / targetSize;
    fColor0 = vec4(texture(source, uv).rgb, 0.0);
}
