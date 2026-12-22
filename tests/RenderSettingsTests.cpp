#include "RenderSettings.hpp"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

namespace {
class RenderSettingsFile : public testing::Test {
protected:
    void SetUp() override { std::filesystem::remove(path_); }
    void TearDown() override { std::filesystem::remove(path_); }
    void Write(const std::string& text) const {
        std::ofstream(path_) << text;
    }

    // Tests may run in parallel processes, so each has its own file.
    std::filesystem::path path_ =
        std::filesystem::temp_directory_path() /
        (std::string("nee-render-settings-") +
         testing::UnitTest::GetInstance()->current_test_info()->name() +
         ".json");
};
}  // namespace

TEST_F(RenderSettingsFile, LoadsWhatWasSaved) {
    const RenderSettings saved{
        .shadows = {.resolution = 2048, .pointResolution = 512},
        .reflections = {.enabled = true, .maxSteps = 96, .thickness = 0.25F},
        .bloom = {.strength = 0.5F},
        .toneMapping = {.op = ToneMapOperator::Aces, .exposure = -1.5F}};
    ASSERT_TRUE(SaveRenderSettings(saved, path_));
    const auto loaded = LoadRenderSettings(path_);
    ASSERT_TRUE(loaded);
    EXPECT_EQ(loaded->shadows.resolution, 2048);
    EXPECT_EQ(loaded->shadows.pointResolution, 512);
    EXPECT_TRUE(loaded->reflections.enabled);
    EXPECT_EQ(loaded->reflections.maxSteps, 96);
    EXPECT_FLOAT_EQ(loaded->reflections.thickness, 0.25F);
    EXPECT_FLOAT_EQ(loaded->bloom.strength, 0.5F);
    EXPECT_EQ(loaded->toneMapping.op, ToneMapOperator::Aces);
    EXPECT_FLOAT_EQ(loaded->toneMapping.exposure, -1.5F);
}

TEST_F(RenderSettingsFile, KeepsDefaultsForWhatTheFileLeavesOut) {
    Write(R"({"bloom": {"strength": 0.75}, "fromANewerVersion": 1})");
    const auto loaded = LoadRenderSettings(
        path_, RenderSettings{.shadows = {.resolution = 1024},
                              .bloom = {.radius = 2.0F}});
    ASSERT_TRUE(loaded);
    EXPECT_FLOAT_EQ(loaded->bloom.strength, 0.75F);
    EXPECT_FLOAT_EQ(loaded->bloom.radius, 2.0F);
    EXPECT_EQ(loaded->shadows.resolution, 1024);
}

TEST_F(RenderSettingsFile, RejectsMissingAndMalformedFiles) {
    EXPECT_FALSE(LoadRenderSettings(path_));
    Write(R"({"bloom": {"strength": )");
    EXPECT_FALSE(LoadRenderSettings(path_));
    Write(R"({"toneMapping": {"op": "NoSuchOperator"}})");
    EXPECT_FALSE(LoadRenderSettings(path_));
}
