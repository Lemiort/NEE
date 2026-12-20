#version 460 core

// The temporal stage of the screen-space reflections: reprojection,
// reject and accumulate. The reflecting surface's world position is
// reprojected with the stored previous view-projection to the history uv,
// where the history radiance and depth are sampled; the pixel is rejected
// when the surface that was visible there lies elsewhere now
// (disocclusion or motion) and takes its own colour, and kept pixels
// accumulate mix(history, current, 1 - kDefaultHistoryWeight). Rejected
// pixels take weight zero.
//
// The two cameras keep the reject honest through motion: it runs against
// the surface's distance from the previous camera — the camera the history
// was written from — and the depth it stores is this frame's camera
// distance, which next frame is the previous one. The output feeds the
// fold (the colour) and the history write (the colour and the depth): the
// alpha carries the very quantity ScreenSpaceReflections.cpp's
// HistoryDepthConsistent runs.
//
// Sources only: the scratch, the history textures and the G-buffer
// position — none of them the bound draw buffer (the scratch/fold
// discipline of decision 3; ScreenSpaceReflections::Render).

// The reject threshold's scale and the accumulation's blend weight: the
// twins of ScreenSpaceReflections.hpp's kHistoryRejectScale and
// kDefaultHistoryWeight.
const float kHistoryRejectScale = 0.05;
const float kDefaultHistoryWeight = 0.75;

uniform sampler2D source;           // the march's scratch target
uniform sampler2D historyRadiance;  // the previous frame's blend colours
uniform sampler2D historyDepth;     // the previous frame's surface distances
uniform sampler2D gPosition;        // the G-buffer's world positions
uniform mat4 prevViewProjection;
uniform vec3 cameraPosition;
uniform vec3 previousCameraPosition;
// Whether the history holds a usable frame: without it the pixel takes
// its own colour and the pass seeds the history with it.
uniform float historyValid = 0.0;
uniform vec2 targetSize;

layout(location = 0) out vec4 fColor0;

void main()
{
    vec2 uv = gl_FragCoord.xy / targetSize;
    vec4 current = texture(source, uv);

    // The march had nothing to reflect here — a discarded pixel leaves
    // the scratch cleared — so there is nothing to accumulate and nothing
    // worth storing: the next frame rejects on the zero depth anyway.
    if (current.a < 0.5)
    {
        fColor0 = vec4(0.0);
        return;
    }

    vec3 position = texture(gPosition, uv).xyz;
    // The reject's distance: the surface from the previous camera — the
    // camera the history was written from — the twin of
    // HistoryDepthConsistent's first term.
    float previousDistance = length(previousCameraPosition - position);

    float historyWeight = 0.0;
    vec3 historyColor = vec3(0.0);
    if (historyValid > 0.5)
    {
        // Reproject the surface's position through the previous
        // view-projection: where it lay on the screen last frame.
        vec4 clip = prevViewProjection * vec4(position, 1.0);
        if (clip.w > 1e-6)
        {
            vec2 historyUv = 0.5 * clip.xy / clip.w + 0.5;
            if (historyUv.x >= 0.0 && historyUv.x <= 1.0 &&
                historyUv.y >= 0.0 && historyUv.y <= 1.0)
            {
                // The reject: the surface's distance from the previous
                // camera must match the depth the history stored for it
                // within a threshold scaled by the distance, or the
                // surface that was visible at the history uv lies
                // elsewhere now. The twin of HistoryDepthConsistent.
                historyColor = texture(historyRadiance, historyUv).rgb;
                float storedDepth = texture(historyDepth, historyUv).r;
                if (abs(previousDistance - storedDepth) <=
                    kHistoryRejectScale * previousDistance)
                    historyWeight = kDefaultHistoryWeight;
            }
        }
    }

    // The accumulation: the history keeps its weight, the current frame
    // takes the rest; at weight zero — a rejected pixel, or no history at
    // all — the pixel takes its own colour. The twin of
    // ScreenSpaceReflections.cpp's BlendWithHistory.
    vec3 blended = mix(historyColor, current.rgb, 1.0 - historyWeight);
    // The depth the next frame's reject compares against: this frame's
    // camera to the reflecting surface's position — next frame it is the
    // previous camera, and the compare runs against it.
    fColor0 = vec4(blended, length(cameraPosition - position));
}
