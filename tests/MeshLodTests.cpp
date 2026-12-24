#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <span>
#include <vector>

#include "MeshLod.hpp"
#include "ModelLoader.hpp"

namespace {
// How many cells of a fine grid the triangles cover, seen from the front.
std::size_t FrontCoverage(const ModelData& model,
                          std::span<const std::uint32_t> indices) {
    constexpr int kCells = 400;
    constexpr float kCellsPerUnit = 200.0F;
    std::vector<bool> covered(static_cast<std::size_t>(kCells) * kCells);
    for (std::size_t first = 0; first < indices.size(); first += 3) {
        std::array<float, 3> x{};
        std::array<float, 3> y{};
        for (std::size_t corner = 0; corner < 3; ++corner) {
            const auto& position =
                model.vertices[indices[first + corner]].position;
            x[corner] = position[0] * kCellsPerUnit + kCells / 2.0F;
            y[corner] = position[1] * kCellsPerUnit;
        }
        const auto [left, right] = std::ranges::minmax(x);
        const auto [bottom, top] = std::ranges::minmax(y);
        for (int row = std::max(0, static_cast<int>(bottom));
             row <= std::min(kCells - 1, static_cast<int>(top)); ++row) {
            for (int column = std::max(0, static_cast<int>(left));
                 column <= std::min(kCells - 1, static_cast<int>(right));
                 ++column) {
                int positive = 0;
                int negative = 0;
                for (std::size_t corner = 0; corner < 3; ++corner) {
                    const std::size_t next = (corner + 1) % 3;
                    const float side =
                        (x[next] - x[corner]) *
                            (static_cast<float>(row) + 0.5F - y[corner]) -
                        (y[next] - y[corner]) *
                            (static_cast<float>(column) + 0.5F - x[corner]);
                    positive += side > 0.0F ? 1 : 0;
                    negative += side < 0.0F ? 1 : 0;
                }
                if (positive == 3 || negative == 3) {
                    covered[static_cast<std::size_t>(row) * kCells +
                            static_cast<std::size_t>(column)] = true;
                }
            }
        }
    }
    return static_cast<std::size_t>(std::ranges::count(covered, true));
}
}  // namespace

TEST(MeshLod, EveryMannequinLevelIsSmallerAndNoCloser) {
    ModelData model;
    ASSERT_TRUE(LoadModel("models/Mannequin.glb", model));
    const std::size_t originalIndices = model.indices.size();
    BuildLods(model);

    ASSERT_FALSE(model.lods.empty());
    std::size_t appended = 0;
    std::size_t previousTriangles = originalIndices / 3;
    float previousError = 0.0F;
    for (const ModelLod& lod : model.lods) {
        SCOPED_TRACE(lod.error);
        // One range per part of the model, none empty, all inside the
        // index buffer.
        ASSERT_EQ(lod.parts.size(), model.parts.size());
        std::size_t levelIndices = 0;
        for (const IndexRange& range : lod.parts) {
            ASSERT_GT(range.indexCount, 0U);
            ASSERT_LE(range.firstIndex, model.indices.size());
            ASSERT_LE(range.indexCount,
                      model.indices.size() - range.firstIndex);
            EXPECT_EQ(range.indexCount % 3, 0U);
            levelIndices += range.indexCount;
        }
        // Simpler than the level before, and no closer to the truth.
        EXPECT_LT(levelIndices / 3, previousTriangles);
        previousTriangles = levelIndices / 3;
        EXPECT_GE(lod.error, previousError);
        previousError = lod.error;
        appended += levelIndices;
    }
    EXPECT_EQ(model.indices.size(), originalIndices + appended);
}

TEST(MeshLod, LevelsKeepTheWidthOfTheMannequin) {
    ModelData model;
    ASSERT_TRUE(LoadModel("models/Mannequin.glb", model));
    const std::vector<std::uint32_t> original = model.indices;
    BuildLods(model);
    const auto full = static_cast<double>(FrontCoverage(model, original));
    ASSERT_GT(full, 0.0);
    for (const ModelLod& lod : model.lods) {
        SCOPED_TRACE(lod.error);
        const std::size_t first = lod.parts.front().firstIndex;
        const std::size_t end =
            lod.parts.back().firstIndex + lod.parts.back().indexCount;
        EXPECT_NEAR(
            static_cast<double>(FrontCoverage(
                model, std::span(model.indices).subspan(first, end - first))) /
                full,
            1.0, 0.15);
    }
}

TEST(MeshLod, VerySimpleModelsGetNoLevels) {
    ModelData model;
    ASSERT_TRUE(LoadModel("models/cube.obj", model));
    BuildLods(model);
    EXPECT_TRUE(model.lods.empty());
}
