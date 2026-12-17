#ifndef CUBESHADOWMAPFBO_H
#define CUBESHADOWMAPFBO_H

#include <array>

#include <glad/gl.h>

#include "LightShadowMatrices.hpp"

// A depth-only cube shadow map for a point light: six GL_DEPTH_COMPONENT24
// faces in one GL_TEXTURE_CUBE_MAP plus the framebuffer that owns them.
// Must be created, resized and destroyed while an OpenGL context is current.
class CubeShadowMapFBO {
public:
    // Six faces at four bytes a texel come to about 25 MB; matching the 2D
    // map's 4096 edge would cost about 400 MB.
    static constexpr GLsizei kDefaultResolution = 1024;

    // Face targets in the +X, -X, +Y, -Y, +Z, -Z order PointLightCubeMatrices
    // uses: face-matrix array index i belongs to kFaces[i].
    static constexpr std::array<GLenum, kCubeFaceCount> kFaces{
        GL_TEXTURE_CUBE_MAP_POSITIVE_X, GL_TEXTURE_CUBE_MAP_NEGATIVE_X,
        GL_TEXTURE_CUBE_MAP_POSITIVE_Y, GL_TEXTURE_CUBE_MAP_NEGATIVE_Y,
        GL_TEXTURE_CUBE_MAP_POSITIVE_Z, GL_TEXTURE_CUBE_MAP_NEGATIVE_Z};

    explicit CubeShadowMapFBO(GLsizei resolution = kDefaultResolution);
    ~CubeShadowMapFBO();
    CubeShadowMapFBO(const CubeShadowMapFBO&) = delete;
    CubeShadowMapFBO& operator=(const CubeShadowMapFBO&) = delete;
    CubeShadowMapFBO(CubeShadowMapFBO&&) = delete;
    CubeShadowMapFBO& operator=(CubeShadowMapFBO&&) = delete;

    [[nodiscard]] GLuint GetTexture() const;
    // The face edge in texels, so a face render sets its viewport to match.
    [[nodiscard]] GLsizei GetResolution() const { return m_resolution; }

    // Binds the framebuffer for drawing and attaches `face`'s depth; the six
    // faces share one attachment slot, so every face render rebinds it.
    void BindForWriting(GLenum face) const;

    void BindForReading(GLenum TextureUnit) const;

private:
    bool Resize(GLsizei resolution);

    GLuint m_fbo{0};
    GLuint m_cubeMap{0};
    GLsizei m_resolution{0};
};

#endif  // CUBESHADOWMAPFBO_H
