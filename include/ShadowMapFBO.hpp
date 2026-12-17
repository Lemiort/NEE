#ifndef SHADOWMAPFBO_H
#define SHADOWMAPFBO_H

#include <glad/gl.h>

#include <string>

// A depth-only shadow map: a GL_DEPTH_COMPONENT24 texture plus the
// framebuffer that owns it. Must be created, resized and destroyed while an
// OpenGL context is current.
class ShadowMapFBO {
public:
    // A 4096 map is about 64 MB (four bytes a texel).
    static constexpr GLsizei kDefaultResolution = 4096;

    explicit ShadowMapFBO(GLsizei resolution = kDefaultResolution);
    virtual ~ShadowMapFBO();
    ShadowMapFBO(const ShadowMapFBO&) = delete;
    ShadowMapFBO& operator=(const ShadowMapFBO&) = delete;
    ShadowMapFBO(ShadowMapFBO&&) = delete;
    ShadowMapFBO& operator=(ShadowMapFBO&&) = delete;

    // Rebuilds at `resolution` texels square; false on invalid size or an
    // incomplete framebuffer.
    bool Resize(GLsizei resolution);

    [[nodiscard]] GLuint GetTexture() const;

    void BindForWriting() const;

    void BindForReading(GLenum TextureUnit) const;

    [[nodiscard]] std::string CheckShadowTexture() const;

private:
    GLuint m_fbo{0};
    GLuint m_shadowMap{0};
};

#endif  // SHADOWMAPFBO_H
