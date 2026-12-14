#ifndef TEXTURE_H_INCLUDED
#define TEXTURE_H_INCLUDED
#include <glad/gl.h>

#include <array>
#include <string>

#include "ColorSpace.hpp"

/**
 * Load an image file using stb_image and create an OpenGL 2D texture.
 * Srgb images are stored as GL_SRGB8_ALPHA8 so sampling returns linear
 * values; Linear images are stored in a sized format matching their
 * channel count.
 * @param path Path to the image file.
 * @param colorSpace How the image values are encoded.
 * @return GLuint texture ID or 0 on failure.
 */
GLuint loadTexture(const std::string& path, ColorSpace colorSpace);
/**
 * Load a cubemap from six image files.
 * The order of the paths must match the enum values in `types[]`:
 *  POSITIVE_X, NEGATIVE_X, POSITIVE_Y, NEGATIVE_Y, POSITIVE_Z, NEGATIVE_Z
 * Srgb images are stored as GL_SRGB8_ALPHA8 so sampling returns linear
 * values; Linear images are stored as GL_RGBA8.
 */
GLuint loadCubeMap(const std::array<std::string, 6>& faces,
                   ColorSpace colorSpace);

class Texture {
protected:
    GLuint texBufferID{};
    bool del;
    static std::string ConvertInternalFormatToString(GLenum format);

public:
    [[nodiscard]] GLuint GetTextureID() const;
    explicit Texture(bool _del = true);
    virtual ~Texture();
    Texture(const Texture&) = delete;
    Texture& operator=(const Texture&) = delete;
    Texture(Texture&& other) noexcept;
    Texture& operator=(Texture&& other) noexcept;
    std::string GetParameters() const;
    virtual void Bind(GLenum TextureUnit) const;
};

class Texture2D : public Texture {
protected:
public:
    explicit Texture2D(GLuint texBufferID, bool _del = true);

    Texture2D() = default;

    ~Texture2D() override;
    Texture2D(Texture2D&&) noexcept = default;
    Texture2D& operator=(Texture2D&&) noexcept = default;
    virtual bool Load(const std::string& path, ColorSpace colorSpace);
};

#endif  // TEXTURE_H_INCLUDED
