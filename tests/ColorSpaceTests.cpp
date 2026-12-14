#include <gtest/gtest.h>

#include <cmath>

#include "ColorSpace.hpp"

TEST(ColorSpace, TransferFunctionsMatchTheStandard) {
    // Half encoded is the standard 0.214041 linear, and back again.
    EXPECT_NEAR(SrgbToLinear(0.5F), 0.214041F, 1e-5F);
    EXPECT_NEAR(LinearToSrgb(0.214041F), 0.5F, 1e-5F);
    // Black and white encode to themselves.
    EXPECT_FLOAT_EQ(LinearToSrgb(0.0F), 0.0F);
    EXPECT_FLOAT_EQ(LinearToSrgb(1.0F), 1.0F);
    EXPECT_NEAR(SrgbToLinear(1.0F), 1.0F, 1e-6F);
}

TEST(ColorSpace, TheLinearSegmentJoinsThePowerCurve) {
    // Near the break points the linear segment and the power curve agree.
    EXPECT_NEAR(LinearToSrgb(0.0031308F), 0.04045F, 1e-5F);
    EXPECT_NEAR(SrgbToLinear(0.04045F), 0.0031308F, 1e-6F);
}

TEST(ColorSpace, RoundTripsEveryByte) {
    // Every stored byte survives the decode and the encode unchanged.
    for (int value = 0; value <= 255; ++value) {
        SCOPED_TRACE(value);
        const float encoded =
            LinearToSrgb(SrgbToLinear(value / 255.0F)) * 255.0F;
        EXPECT_EQ(static_cast<int>(std::round(encoded)), value);
    }
}
