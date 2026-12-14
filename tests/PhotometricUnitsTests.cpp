#include <gtest/gtest.h>

#include <cmath>

#include "PhotometricUnits.hpp"

TEST(PhotometricUnits, TheLiteralsBuildTheStrongTypes) {
    // Each unit has its own suffix, for float and integer literals alike.
    // The parentheses keep a following member access out of the literal: a
    // numeric literal and a dot after it lex as a single pp-number.
    EXPECT_FLOAT_EQ((800.0_lm).Get(), 800.0F);
    EXPECT_FLOAT_EQ((400_cd).Get(), 400.0F);
    EXPECT_FLOAT_EQ((100000.0_lx).Get(), 100000.0F);
    EXPECT_FLOAT_EQ((300.0_nit).Get(), 300.0F);
    EXPECT_FLOAT_EQ((10_fc).Get(), 10.0F);
    // A default quantity is zero, and the explicit constructor takes a float.
    EXPECT_FLOAT_EQ(LuminousPower{}.Get(), 0.0F);
    EXPECT_FLOAT_EQ(LuminousIntensity{12.5F}.Get(), 12.5F);
}

TEST(PhotometricUnits, AnIsotropicLampOf800LumensIs6366Candelas) {
    // An isotropic source spreads its lumens over the full sphere (4 pi sr).
    EXPECT_NEAR(IntensityFromPower(800.0_lm).Get(), 63.66F, 0.01F);
    // And back: 63.66 cd isotropic is about 800 lm.
    EXPECT_NEAR(PowerFromIntensity(63.66_cd).Get(), 800.0F, 0.5F);
}

TEST(PhotometricUnits, TheInverseSquareLawFallsOffWithTheSquareOfTheDistance) {
    // One candela at one metre is one lux; at two metres, a quarter.
    EXPECT_FLOAT_EQ(IlluminanceAtDistance(1.0_cd, 1.0F).Get(), 1.0F);
    EXPECT_FLOAT_EQ(IlluminanceAtDistance(1.0_cd, 2.0F).Get(), 0.25F);
    EXPECT_FLOAT_EQ(IlluminanceAtDistance(100.0_cd, 3.0F).Get(), 100.0F / 9.0F);
}

TEST(PhotometricUnits, LuxAndFootCandlesConvert) {
    // A square foot is 0.09290304 m^2, so 1000 lx is 10763.91 fc.
    EXPECT_NEAR(FootCandlesFromIlluminance(1000.0_lx).Get(), 10763.91F, 0.1F);
    EXPECT_NEAR(IlluminanceFromFootCandles(10.0_fc).Get(), 0.9290304F, 1e-6F);
    // Round trip.
    EXPECT_NEAR(FootCandlesFromIlluminance(IlluminanceFromFootCandles(250.0_fc)).Get(),
                250.0F, 1e-3F);
}

TEST(PhotometricUnits, TheExposureValueComesFromApertureAndShutter) {
    // f/2.8 at 1/125 s: EV = log2(2.8^2 * 125) = log2(980) = 9.937.
    EXPECT_NEAR(ExposureValue(2.8F, 1.0F / 125.0F), 9.9368F, 1e-3F);
    // Doubling the shutter time halves N^2/t: the settings now expose a
    // scene one stop darker.
    EXPECT_NEAR(ExposureValue(2.8F, 2.0F / 125.0F) - ExposureValue(2.8F, 1.0F / 125.0F),
                -1.0F, 1e-4F);
    // Stopping the aperture down by sqrt(2) doubles N^2/t: one stop brighter.
    const float sqrt2 = std::sqrt(2.0F);
    EXPECT_NEAR(ExposureValue(2.0F * sqrt2, 1.0F / 125.0F)
                    - ExposureValue(2.0F, 1.0F / 125.0F),
                1.0F, 1e-4F);
}

TEST(PhotometricUnits, ExposureValue100RoundTripsWithTheCameraSettings) {
    // f/2.8 at 1/125 s at ISO 200 is one stop below the ISO 100 basis.
    const float ev100 = ExposureValue100(2.8F, 1.0F / 125.0F, 200.0F);
    EXPECT_NEAR(ev100, 8.9368F, 1e-3F);
    // Solving the aperture back at the same ISO and shutter returns f/2.8.
    EXPECT_NEAR(ApertureForExposure(ev100, 200.0F, 1.0F / 125.0F), 2.8F, 1e-3F);
    // Solving the shutter back at the same ISO and aperture returns 1/125 s.
    EXPECT_NEAR(ShutterForExposure(ev100, 200.0F, 2.8F), 1.0F / 125.0F, 1e-5F);
}

TEST(PhotometricUnits, SunnyDaylightSitsNearEv100Fourteen) {
    // The sunny sixteen rule: f/16 at 1/100 s on ISO 100 is EV100 14.64,
    // the scale the demo quotes daylight on (about EV100 14 to 15).
    EXPECT_NEAR(ExposureValue100(16.0F, 1.0F / 100.0F, 100.0F), 14.6439F, 1e-3F);
    // A faster film exposes a scene one stop darker with the same settings.
    EXPECT_NEAR(ExposureValue100(16.0F, 1.0F / 100.0F, 200.0F), 13.6439F, 1e-3F);
}

TEST(PhotometricUnits, ExposureHoldsItsEv100) {
    EXPECT_FLOAT_EQ(Exposure{14.0F}.ev100, 14.0F);
    EXPECT_FLOAT_EQ(Exposure{}.ev100, 0.0F);
}