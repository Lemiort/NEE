#ifndef GBUFFER_H
#define GBUFFER_H

#include <glad/gl.h>

#include <array>

class GBuffer {
public:
    enum GBUFFER_TEXTURE_TYPE {
        // World position, RGBA32F.
        GBUFFER_TEXTURE_TYPE_POSITION,
        // Linear base color in .rgb (stored sRGB-encoded, SRGB8_ALPHA8) and
        // ambient occlusion in .a.
        GBUFFER_TEXTURE_TYPE_BASECOLOR,
        // World normal, RGBA16F.
        GBUFFER_TEXTURE_TYPE_NORMAL,
        // Metallic in .r, roughness in .g, RGBA8.
        GBUFFER_TEXTURE_TYPE_METALLIC_ROUGHNESS,
        // Pre-exposed emissive light, RGBA16F.
        GBUFFER_TEXTURE_TYPE_EMISSIVE,
        GBUFFER_NUM_TEXTURES
    };

    GBuffer(GLsizei windowWidth, GLsizei windowHeight);
    ~GBuffer();
    GBuffer(const GBuffer&) = delete;
    GBuffer& operator=(const GBuffer&) = delete;
    GBuffer(GBuffer&&) = delete;
    GBuffer& operator=(GBuffer&&) = delete;

    bool Resize(GLsizei windowWidth, GLsizei windowHeight);

    void StartFrame();
    void BindForGeomPass() const;
    static void BindForStencilPass();
    void BindForLightPass();
    void BindForFinalPass();
    // Starts the light accumulation target with the emissive color of the
    // geometry pass, so lights then add on top of what surfaces give off.
    void CopyEmissiveToLight() const;

    void BindForWriting() const;
    void BindForReading() const;
    static void SetReadBuffer(GBUFFER_TEXTURE_TYPE TextureType);

    void CheckTextures();

    GLuint GetTexture(unsigned num);

    // The frame's size in pixels: what a pass sampling the G-buffer's
    // textures needs for its viewport and step sizes.
    [[nodiscard]] GLsizei GetWidth() const { return m_width; }
    [[nodiscard]] GLsizei GetHeight() const { return m_height; }

    [[nodiscard]] GLuint GetDepthTexture() const;
    // The light accumulation target, in half floats so light can pass 1.
    [[nodiscard]] GLuint GetLightTexture() const;

private:
    GLuint m_fbo{};
    std::array<GLuint, GBUFFER_NUM_TEXTURES> m_textures{};
    GLuint m_depthTexture{};
    GLuint m_testTexture{};
    GLuint m_finalTexture{};
    GLsizei m_width{};
    GLsizei m_height{};
};
#endif  // GBUFFER_H
