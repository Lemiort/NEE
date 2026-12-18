#ifndef BILLBOARD_H
#define BILLBOARD_H
#include <glad/gl.h>

#include <glm/ext/vector_float3.hpp>
#include <gsl-lite/gsl-lite.hpp>
#include <memory>
#include <string>

#include "Camera.hpp"
#include "RenderableObject.hpp"
#include "Shader.hpp"
#include "Texture.hpp"
#include "VertexArray.hpp"
class Billboard : public RenderableObject {
public:
    explicit Billboard(const std::string& textureFilename);
    Billboard(gsl_lite::not_null<std::shared_ptr<Shader>> shader,
              const std::string& textureFilename);
    // Builds from an already-decoded color map: the path constructor with its
    // decode step lifted out, so an async load can decode on a worker thread
    // and construct here on the render thread. DecodedImage carries no
    // filename, so its failures cannot name the file the way the path
    // constructor's do.
    Billboard(gsl_lite::not_null<std::shared_ptr<Shader>> shader,
              DecodedImage texture);
    ~Billboard() override;
    Billboard(Billboard&&) noexcept = default;
    Billboard& operator=(Billboard&&) noexcept = default;
    void Render(const Camera& cam) override;
    void Draw(const Camera& camera, const glm::vec3& position) const;
    void SetPos(glm::vec3 Pos);

private:
    // The shader locations, sampler binding and vertex buffer setup both
    // texture constructors share once the color map exists.
    void InitGL();

    VertexArray vertexArray_;
    glm::vec3 Pos;
    Texture2D colorMap;
    GLint colSamplerID{};
    GLint positionID{};
    GLint camViewID{}, camPosID{};
};

#endif  // BILLBOARD_H
