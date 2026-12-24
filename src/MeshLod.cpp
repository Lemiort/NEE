#include "MeshLod.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <ranges>
#include <utility>
#include <vector>

#include "meshoptimizer.h"

namespace {
constexpr std::array kLodRatios{0.5F, 0.25F, 0.05F, 0.007F};
// No level may stray from the original by more than this share of its size.
constexpr float kLargestLodError = 0.2F;
// A level must save at least this share of the level before it.
constexpr float kSmallestLodSaving = 0.2F;
}  // namespace

void BuildLods(ModelData& model) {
    if (!model.lods.empty() || model.vertices.empty()) {
        return;
    }
    std::vector<IndexRange> parts;
    for (const ModelPart& part : model.parts) {
        parts.push_back({part.firstIndex, part.indexCount});
    }
    if (parts.empty()) {
        parts.push_back({0, static_cast<std::uint32_t>(model.indices.size())});
    }
    const float* positions = model.vertices.front().position.data();
    const float* normals = model.vertices.front().normal.data();
    constexpr std::array kNormalWeights{0.5F, 0.5F, 0.5F};
    // Permissive lets hard edges and texture seams go; without it most models
    // barely shrink.
    constexpr unsigned int kOptions = meshopt_SimplifySparse |
                                      meshopt_SimplifyErrorAbsolute |
                                      meshopt_SimplifyPermissive;
    const std::size_t vertexCount = model.vertices.size();
    const float size =
        meshopt_simplifyScale(positions, vertexCount, sizeof(ModelVertex));

    std::size_t previousCount = model.indices.size();
    float previousError = 0.0F;
    for (const float ratio : kLodRatios) {
        ModelLod lod{.error = previousError};
        std::vector<std::uint32_t> levelIndices;
        for (const IndexRange& part : parts) {
            std::vector<std::uint32_t> simplified(part.indexCount);
            // The target must be whole triangles.
            const std::size_t target =
                static_cast<std::size_t>(
                    static_cast<float>(part.indexCount / 3) * ratio) *
                3;
            float error = 0.0F;
            simplified.resize(meshopt_simplifyWithAttributes(
                simplified.data(), model.indices.data() + part.firstIndex,
                part.indexCount, positions, vertexCount, sizeof(ModelVertex),
                normals, sizeof(ModelVertex), kNormalWeights.data(),
                kNormalWeights.size(), nullptr, target, size, kOptions,
                &error));
            lod.error = std::max(lod.error, error);
            lod.parts.push_back(
                {static_cast<std::uint32_t>(model.indices.size() +
                                            levelIndices.size()),
                 static_cast<std::uint32_t>(simplified.size())});
            levelIndices.append_range(simplified);
        }
        if (levelIndices.empty() || lod.error > kLargestLodError * size ||
            static_cast<float>(levelIndices.size()) >
                static_cast<float>(previousCount) *
                    (1.0F - kSmallestLodSaving)) {
            break;
        }
        previousCount = levelIndices.size();
        previousError = lod.error;
        model.indices.append_range(levelIndices);
        model.lods.push_back(std::move(lod));
    }
}
