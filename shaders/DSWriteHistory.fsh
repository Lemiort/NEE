#version 460 core

// The history write of the screen-space reflections' temporal path: one
// pass copying the blend target into the two history textures — the
// radiance history takes the colour, the depth history the alpha, which
// carries the surface distance the next frame's reject compares against
// (DSTemporalReflections.fsh). The blend target is the only source, so
// the history textures are written, never sampled while bound as a draw
// buffer (the scratch/fold discipline of decision 3;
// ScreenSpaceReflections::Render).

uniform sampler2D source;
uniform vec2 targetSize;

layout(location = 0) out vec4 fRadiance;
layout(location = 1) out float fDepth;

void main()
{
    vec2 uv = gl_FragCoord.xy / targetSize;
    vec4 blended = texture(source, uv);
    fRadiance = blended;
    fDepth = blended.a;
}
