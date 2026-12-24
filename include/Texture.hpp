#ifndef TEXTURE_H_INCLUDED
#define TEXTURE_H_INCLUDED
#include <glad/gl.h>

#include <array>
#include <cstdint>
#include <glm/ext/vector_float3.hpp>
#include <optional>
#include <string>
#include <vector>

#include "ColorSpace.hpp"

/**
 * A decoded image with no GL state: the pixels, their dimensions and the
 * colour space they were decoded for. Decoding is pure CPU, so a
 * DecodedImage can be produced on a worker thread and uploaded later on
 * the thread that owns the context.
 */
struct DecodedImage {
    // Pixels in upload order, bottom-left first: decoding flips vertically
    // like every texture upload in the engine. sRGB decodes always carry
    // four channels per pixel, whatever the file stored.
    std::vector<std::uint8_t> pixels;
    int width{};
    int height{};
    // The channel count the file stored, as stb_image reports it.
    int channels{};
    ColorSpace colorSpace{ColorSpace::Linear};
};

/**
 * Decode an image file with stb_image only — no GL calls — the decode step
 * loadTexture has always performed: flipped vertically, sRGB files expanded
 * to four channels, Linear files kept as stored. Sets the process-global
 * stb flip flag on every call; concurrent decodes writing the same value
 * is benign.
 * @param path Path to the image file.
 * @param colorSpace How the image values are encoded.
 * @return The decoded image, or nothing when the file cannot be decoded or
 * its Linear channel count has no upload format; the failure is logged.
 */
std::optional<DecodedImage> DecodeImage(const std::string& path,
                                        ColorSpace colorSpace);

/**
 * Load an image file using stb_image and create an OpenGL 2D texture.
 * Composes the pure-CPU DecodeImage with the GL upload on the calling
 * thread. Srgb images are stored as GL_SRGB8_ALPHA8 so sampling returns
 * linear values; Linear images are stored in a sized format matching their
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
    // Uploads a decoded image on the calling thread. The payload comes from
    // DecodeImage, which validates the channel count for the colour space.
    explicit Texture2D(DecodedImage image);

    Texture2D() = default;

    ~Texture2D() override;
    Texture2D(Texture2D&&) noexcept = default;
    Texture2D& operator=(Texture2D&&) noexcept = default;
    virtual bool Load(const std::string& path, ColorSpace colorSpace);
    // The average colour of the texture's smallest mip level, decoded for
    // how the texture is stored: sRGB textures come back as linear light.
    // Null when the texture has no pixels to read or a format it cannot
    // decode.
    [[nodiscard]] std::optional<glm::vec3> AverageColor() const;
};

#endif  // TEXTURE_H_INCLUDED
