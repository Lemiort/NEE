#version 460 core

// Maps the HDR light of the frame to the screen: add the bloom, scale by
// 2^exposure (the exposure correction in stops), then compress with the
// tone-mapping operator. 0 clamps, 1 is Reinhard, 2 is the ACES filmic fit by
// Krzysztof Narkowicz, and finally encode it as sRGB for the window.
uniform sampler2D hdrSampler;
uniform sampler2D bloomSampler;
uniform float bloomStrength;
uniform float exposure;  // EV correction in stops, 0 leaves the light as is
uniform int toneMapOperator;

out vec4 fColor;

vec3 Aces(vec3 x)
{
    return (x * (2.51 * x + 0.03)) / (x * (2.43 * x + 0.59) + 0.14);
}

// The sRGB transfer function (IEC 61966-2-1): everything before this pass is
// linear light, and the window shows sRGB-encoded values.
vec3 LinearToSrgb(vec3 linear)
{
    vec3 low = linear * 12.92;
    vec3 high = 1.055 * pow(linear, vec3(1.0 / 2.4)) - 0.055;
    return mix(high, low, lessThanEqual(linear, vec3(0.0031308)));
}

void main()
{
    vec3 color = texelFetch(hdrSampler, ivec2(gl_FragCoord.xy), 0).rgb;
    // A NaN or infinite pixel shows black rather than whatever the clamp
    // makes of it.
    if (any(isnan(color)) || any(isinf(color)))
        color = vec3(0.0);
    if (bloomStrength > 0.0) {
        vec2 uv = gl_FragCoord.xy / vec2(textureSize(hdrSampler, 0));
        color += texture(bloomSampler, uv).rgb * bloomStrength;
    }
    color *= pow(2.0, exposure);
    if (toneMapOperator == 1)
        color = color / (1.0 + color);
    else if (toneMapOperator == 2)
        color = Aces(color);
    fColor = vec4(LinearToSrgb(clamp(color, 0.0, 1.0)), 1.0);
}
