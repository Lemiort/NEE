#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <glm/ext/vector_float3.hpp>

#include "ModelLoader.hpp"

TEST(ModelMaterials, ComeWithThePartsTheyCover) {
    ModelData model;
    ASSERT_TRUE(LoadModel("models/Mannequin.glb", model));
    ASSERT_EQ(model.parts.size(), 10U);
    std::size_t nextIndex = 0;
    for (const ModelPart& part : model.parts) {
        EXPECT_EQ(part.firstIndex, nextIndex);
        nextIndex += part.indexCount;
    }
    EXPECT_EQ(nextIndex, model.indices.size());

    const auto materialOf = [&model](const char* name) {
        return std::ranges::find(
                   model.parts, name,
                   [](const ModelPart& part) { return part.material.name; })
            ->material;
    };
    const ModelMaterial gold = materialOf("Head");
    EXPECT_FLOAT_EQ(gold.baseColor.g, 0.766F);
    EXPECT_FLOAT_EQ(gold.metallic, 1.0F);
    EXPECT_FLOAT_EQ(gold.roughness, 0.2F);
    EXPECT_EQ(gold.emissive, glm::vec3(0.0F));
    EXPECT_TRUE(gold.baseColorTexture.empty());

    const ModelMaterial steel = materialOf("Torso");
    EXPECT_FLOAT_EQ(steel.metallic, 1.0F);
    EXPECT_FLOAT_EQ(steel.roughness, 1.0F);
    EXPECT_EQ(steel.baseColorTexture, "textures/metal_plate_diff_1k.jpg");
    EXPECT_EQ(steel.normalTexture, "textures/metal_plate_nor_gl_1k.jpg");
    EXPECT_EQ(steel.metallicRoughnessTexture,
              "textures/metal_plate_arm_1k.jpg");
    EXPECT_EQ(steel.occlusionTexture, "textures/metal_plate_arm_1k.jpg");
    EXPECT_TRUE(steel.emissiveTexture.empty());

    const glm::vec3 glow = materialOf("Joints").emissive;
    EXPECT_NEAR(glow.r, 2000.0F, 0.01F);
    EXPECT_NEAR(glow.g, 8000.0F, 0.01F);
    EXPECT_NEAR(glow.b, 10000.0F, 0.01F);
}
