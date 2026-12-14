#ifndef COLOR_SPACE_HPP_INCLUDED
#define COLOR_SPACE_HPP_INCLUDED

#include <cmath>

// How a texture's 8-bit values are read. Color images (base color, emissive,
// billboards, skyboxes) are stored sRGB-encoded, and reading them as Srgb
// gives linear light; data such as normals, masks and font coverage is
// Linear and read as stored.
enum class ColorSpace { Linear, Srgb };

// The sRGB transfer function (IEC 61966-2-1) and its inverse, for values in
// [0, 1]. The final pass applies LinearToSrgb on the GPU; these let C++ code
// and tests compute the same values.
[[nodiscard]] inline float LinearToSrgb(float linear) {
    constexpr float kLinearLimit = 0.0031308F;
    constexpr float kScale = 12.92F;
    constexpr float kGammaScale = 1.055F;
    constexpr float kGammaExponent = 2.4F;
    constexpr float kOffset = 0.055F;
    if (linear <= kLinearLimit) return linear * kScale;
    return kGammaScale * std::pow(linear, 1.0F / kGammaExponent) - kOffset;
}

[[nodiscard]] inline float SrgbToLinear(float encoded) {
    constexpr float kEncodedLimit = 0.04045F;
    constexpr float kScale = 12.92F;
    constexpr float kGammaScale = 1.055F;
    constexpr float kOffset = 0.055F;
    constexpr float kGammaExponent = 2.4F;
    if (encoded <= kEncodedLimit) return encoded / kScale;
    return std::pow((encoded + kOffset) / kGammaScale, kGammaExponent);
}

#endif  // COLOR_SPACE_HPP_INCLUDED
