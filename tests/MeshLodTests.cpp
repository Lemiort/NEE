#include <gtest/gtest.h>

#include <cstddef>

#include "MeshLod.hpp"
#include "ModelLoader.hpp"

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

TEST(MeshLod, VerySimpleModelsGetNoLevels) {
    ModelData model;
    ASSERT_TRUE(LoadModel("models/cube.obj", model));
    BuildLods(model);
    EXPECT_TRUE(model.lods.empty());
}
