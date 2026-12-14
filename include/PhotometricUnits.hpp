#ifndef PHOTOMETRIC_UNITS_HPP_INCLUDED
#define PHOTOMETRIC_UNITS_HPP_INCLUDED

#include <cmath>
#include <numbers>

// Photometric quantities in SI units: luminous power (lumen), luminous
// intensity (candela), illuminance (lux) and luminance (nit, cd/m^2). Each is
// a distinct strong type tagged by its unit, so two units can never mix by
// accident; the literals _lm, _cd, _lx, _nit and _fc construct them.
// Exposure quotes scene brightness on the EV100 log2 scale and converts to
// and from the camera settings (aperture, shutter, ISO) that expose it.

// A photometric quantity: a float value tagged by its unit. Construct it with
// the unit's literal or explicitly from a float; read it back with Get().
template <typename Tag>
class Quantity {
public:
    constexpr Quantity() noexcept = default;
    constexpr explicit Quantity(float value) noexcept : value_{value} {}

    [[nodiscard]] constexpr float Get() const noexcept { return value_; }

private:
    float value_{};
};

struct LumenTag {};
struct CandelaTag {};
struct LuxTag {};
struct NitTag {};
struct FootCandleTag {};

using LuminousPower = Quantity<LumenTag>;       // lm: visible light emitted
using LuminousIntensity = Quantity<CandelaTag>; // cd: lm per steradian
using Illuminance = Quantity<LuxTag>;           // lx: lm arriving per m^2
using Luminance = Quantity<NitTag>;             // nit: cd per m^2
using FootCandles = Quantity<FootCandleTag>;    // lm per ft^2

// User-defined literals for the photometric units, for float and integer
// literals alike.
[[nodiscard]] constexpr LuminousPower operator""_lm(long double value) noexcept {
    return LuminousPower{static_cast<float>(value)};
}
[[nodiscard]] constexpr LuminousPower operator""_lm(unsigned long long value) noexcept {
    return LuminousPower{static_cast<float>(value)};
}

[[nodiscard]] constexpr LuminousIntensity operator""_cd(long double value) noexcept {
    return LuminousIntensity{static_cast<float>(value)};
}
[[nodiscard]] constexpr LuminousIntensity operator""_cd(unsigned long long value) noexcept {
    return LuminousIntensity{static_cast<float>(value)};
}

[[nodiscard]] constexpr Illuminance operator""_lx(long double value) noexcept {
    return Illuminance{static_cast<float>(value)};
}
[[nodiscard]] constexpr Illuminance operator""_lx(unsigned long long value) noexcept {
    return Illuminance{static_cast<float>(value)};
}

[[nodiscard]] constexpr Luminance operator""_nit(long double value) noexcept {
    return Luminance{static_cast<float>(value)};
}
[[nodiscard]] constexpr Luminance operator""_nit(unsigned long long value) noexcept {
    return Luminance{static_cast<float>(value)};
}

[[nodiscard]] constexpr FootCandles operator""_fc(long double value) noexcept {
    return FootCandles{static_cast<float>(value)};
}
[[nodiscard]] constexpr FootCandles operator""_fc(unsigned long long value) noexcept {
    return FootCandles{static_cast<float>(value)};
}

// A full sphere covers 4*pi steradians.
inline constexpr float kSphereSolidAngle = 4.0F * std::numbers::pi_v<float>;

// An isotropic point source spreads its lumens over the whole sphere, so its
// intensity is the power over 4*pi: a lamp of 800 lm is 63.66 cd.
[[nodiscard]] inline LuminousIntensity IntensityFromPower(LuminousPower power) noexcept {
    return LuminousIntensity{power.Get() / kSphereSolidAngle};
}
[[nodiscard]] inline LuminousPower PowerFromIntensity(LuminousIntensity intensity) noexcept {
    return LuminousPower{intensity.Get() * kSphereSolidAngle};
}

// The illuminance an isotropic point source casts at distance d, by the
// inverse-square law: E = I / d^2. One candela at one metre is one lux.
[[nodiscard]] inline Illuminance IlluminanceAtDistance(LuminousIntensity intensity,
                                                       float distance) noexcept {
    return Illuminance{intensity.Get() / (distance * distance)};
}

// The foot is 0.3048 m exactly, so a square foot is 0.09290304 m^2 and one
// lux is 10.76391 foot-candles.
inline constexpr float kLuxPerFootCandle = 0.09290304F;

[[nodiscard]] inline Illuminance IlluminanceFromFootCandles(FootCandles footCandles) noexcept {
    return Illuminance{footCandles.Get() * kLuxPerFootCandle};
}
[[nodiscard]] inline FootCandles FootCandlesFromIlluminance(Illuminance illuminance) noexcept {
    return FootCandles{illuminance.Get() / kLuxPerFootCandle};
}

// Exposure: how much light the sensor collects, quoted as EV100 - the log2
// scale on which scene brightness is measured. Sunny daylight is about EV100
// 14 to 15; a candlelit room is about 0. A camera with aperture (f-number N),
// shutter time t (seconds) and film speed ISO S exposes that scene when
// log2(N^2/t) = EV100 + log2(S/100).
struct Exposure {
    float ev100{};

    constexpr Exposure() noexcept = default;
    constexpr explicit Exposure(float ev100Value) noexcept : ev100(ev100Value) {}
};

// The exposure value of an aperture and a shutter time: EV = log2(N^2/t).
[[nodiscard]] inline float ExposureValue(float fNumber, float shutterSeconds) noexcept {
    return std::log2(fNumber * fNumber / shutterSeconds);
}

// The same on the ISO 100 basis, the scale scene brightness is quoted on:
// EV100 = EV - log2(ISO/100).
[[nodiscard]] inline float ExposureValue100(float fNumber, float shutterSeconds,
                                            float iso) noexcept {
    return ExposureValue(fNumber, shutterSeconds) - std::log2(iso / 100.0F);
}

// The aperture that exposes a scene of EV100 at film speed iso with the given
// shutter time: N = sqrt(t * 2^(EV100 + log2(ISO/100))).
[[nodiscard]] inline float ApertureForExposure(float ev100, float iso,
                                               float shutterSeconds) noexcept {
    return std::sqrt(shutterSeconds * std::pow(2.0F, ev100 + std::log2(iso / 100.0F)));
}

// The shutter time that exposes it with the given aperture:
// t = N^2 / 2^(EV100 + log2(ISO/100)).
[[nodiscard]] inline float ShutterForExposure(float ev100, float iso,
                                              float fNumber) noexcept {
    return (fNumber * fNumber) / std::pow(2.0F, ev100 + std::log2(iso / 100.0F));
}

#endif  // PHOTOMETRIC_UNITS_HPP_INCLUDED