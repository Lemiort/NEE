#include "MeshLod.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <glm/geometric.hpp>
#include <glm/vec3.hpp>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "meshoptimizer.h"

namespace {
constexpr std::array kLodRatios{0.5F, 0.25F, 0.12F, 0.05F, 0.02F, 0.007F};
// Levels below this ratio may join triangles across the borders between
// parts; they could not get this simple otherwise.
constexpr float kSmallestRatioWithBorders = 0.05F;
// No level may stray from the original by more than this share of its size.
constexpr float kLargestLodError = 0.2F;
// A level must save at least this share of the level before it.
constexpr float kSmallestLodSaving = 0.2F;

glm::vec3 Position(const ModelVertex& vertex) {
    return {vertex.position[0], vertex.position[1], vertex.position[2]};
}

// The part each vertex belongs to; the loader's parts share no vertices.
std::vector<std::size_t> PartOfVertices(const ModelData& model,
                                        std::span<const IndexRange> parts) {
    std::vector<std::size_t> partOf(model.vertices.size());
    for (std::size_t part = 0; part < parts.size(); ++part) {
        for (const std::uint32_t index :
             std::span(model.indices)
                 .subspan(parts[part].firstIndex, parts[part].indexCount)) {
            partOf[index] = part;
        }
    }
    return partOf;
}

// Simplifying cuts corners, which makes thin shapes such as limbs thinner.
// This moves a level's vertices out again until its surface is as large as
// the original's.
class Inflation {
public:
    // Vertices at the same position have the same entry in `welded` and move
    // together, so no cracks open.
    Inflation(std::span<const ModelVertex> vertices,
              std::span<const std::uint32_t> welded,
              std::span<const std::uint32_t> indices)
        : vertices_(vertices),
          welded_(welded),
          indices_(indices),
          directions_(vertices.size()) {
        for (std::size_t first = 0; first < indices.size(); first += 3) {
            const auto triangle = indices.subspan(first, 3);
            const glm::vec3 normal = ScaledNormal(triangle, 0.0F);
            for (const std::uint32_t index : triangle) {
                directions_[welded[index]] += normal;
            }
        }
        for (glm::vec3& direction : directions_) {
            const float length = glm::length(direction);
            if (length > 0.0F) direction /= length;
        }
    }

    void MatchArea(float area, float limit) {
        // Moving the walls of a room outwards shrinks it; leave those alone.
        if (Area(limit) <= Area(0.0F)) return;
        float tooFar = limit;
        for (int step = 0; step < 10; ++step) {
            const float middle = (distance_ + tooFar) / 2.0F;
            (Area(middle) < area ? distance_ : tooFar) = middle;
        }
    }

    [[nodiscard]] glm::vec3 Moved(std::uint32_t index) const {
        return Moved(index, distance_);
    }

    [[nodiscard]] float Area(float distance) const {
        float area = 0.0F;
        for (std::size_t first = 0; first < indices_.size(); first += 3) {
            const auto triangle = indices_.subspan(first, 3);
            area += glm::length(ScaledNormal(triangle, distance)) / 2.0F;
        }
        return area;
    }

private:
    [[nodiscard]] glm::vec3 Moved(std::uint32_t index, float distance) const {
        return Position(vertices_[index]) +
               directions_[welded_[index]] * distance;
    }

    // As long as twice the triangle's area.
    [[nodiscard]] glm::vec3 ScaledNormal(
        std::span<const std::uint32_t> triangle, float distance) const {
        const glm::vec3 corner = Moved(triangle[0], distance);
        return glm::cross(Moved(triangle[1], distance) - corner,
                          Moved(triangle[2], distance) - corner);
    }

    std::span<const ModelVertex> vertices_;
    std::span<const std::uint32_t> welded_;
    std::span<const std::uint32_t> indices_;
    std::vector<glm::vec3> directions_;
    float distance_{};
};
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
    const std::vector<ModelVertex> vertices = model.vertices;
    const std::vector<std::uint32_t> original = model.indices;
    const float* positions = vertices.front().position.data();
    const float* normals = vertices.front().normal.data();
    // Higher weights keep the shading closer but simplify far less; much lower
    // ones make the switch between levels visible.
    constexpr std::array kNormalWeights{0.35F, 0.35F, 0.35F};
    // Permissive lets hard edges and texture seams go; without it most models
    // barely shrink.
    constexpr unsigned int kOptions =
        meshopt_SimplifyErrorAbsolute | meshopt_SimplifyPermissive;
    const std::size_t vertexCount = vertices.size();
    const float size =
        meshopt_simplifyScale(positions, vertexCount, sizeof(ModelVertex));

    std::vector<std::uint32_t> welded(vertexCount);
    meshopt_generatePositionRemap(welded.data(), positions, vertexCount,
                                  sizeof(ModelVertex));
    const std::vector<std::size_t> partOf = PartOfVertices(model, parts);
    std::vector<unsigned char> borders(vertexCount);
    for (std::size_t vertex = 0; vertex < vertexCount; ++vertex) {
        if (partOf[vertex] != partOf[welded[vertex]]) {
            borders[vertex] = meshopt_SimplifyVertex_Protect;
            borders[welded[vertex]] = meshopt_SimplifyVertex_Protect;
        }
    }
    const float area = Inflation(vertices, welded, original).Area(0.0F);

    std::size_t previousCount = original.size();
    float previousError = 0.0F;
    for (const float ratio : kLodRatios) {
        std::vector<std::uint32_t> simplified(original.size());
        // The target must be whole triangles.
        const std::size_t target =
            static_cast<std::size_t>(static_cast<float>(original.size() / 3) *
                                     ratio) *
            3;
        ModelLod lod;
        simplified.resize(meshopt_simplifyWithAttributes(
            simplified.data(), original.data(), original.size(), positions,
            vertexCount, sizeof(ModelVertex), normals, sizeof(ModelVertex),
            kNormalWeights.data(), kNormalWeights.size(),
            ratio < kSmallestRatioWithBorders ? nullptr : borders.data(),
            target, size, kOptions, &lod.error));
        lod.error = std::max(lod.error, previousError);
        if (simplified.empty() || lod.error > kLargestLodError * size ||
            static_cast<float>(simplified.size()) >
                static_cast<float>(previousCount) *
                    (1.0F - kSmallestLodSaving)) {
            break;
        }
        previousCount = simplified.size();
        previousError = lod.error;

        Inflation inflation(vertices, welded, simplified);
        inflation.MatchArea(area, lod.error);
        std::vector<std::optional<std::uint32_t>> copies(vertexCount);
        for (std::size_t part = 0; part < parts.size(); ++part) {
            const std::size_t firstIndex = model.indices.size();
            for (std::size_t first = 0; first < simplified.size(); first += 3) {
                const auto triangle = std::span(simplified).subspan(first, 3);
                if (partOf[triangle[0]] != part) continue;
                for (const std::uint32_t index : triangle) {
                    std::optional<std::uint32_t>& copy = copies[index];
                    if (!copy) {
                        copy =
                            static_cast<std::uint32_t>(model.vertices.size());
                        const glm::vec3 moved = inflation.Moved(index);
                        ModelVertex vertex = vertices[index];
                        vertex.position = {moved.x, moved.y, moved.z};
                        model.vertices.push_back(vertex);
                        if (!model.skin.empty()) {
                            const VertexSkin skin = model.skin[index];
                            model.skin.push_back(skin);
                        }
                    }
                    model.indices.push_back(*copy);
                }
            }
            const std::size_t indexCount = model.indices.size() - firstIndex;
            if (indexCount > 0) {
                std::uint32_t* triangles = model.indices.data() + firstIndex;
                meshopt_optimizeVertexCache(triangles, triangles, indexCount,
                                            model.vertices.size());
            }
            lod.parts.push_back({static_cast<std::uint32_t>(firstIndex),
                                 static_cast<std::uint32_t>(indexCount)});
        }
        model.lods.push_back(std::move(lod));
    }
}
