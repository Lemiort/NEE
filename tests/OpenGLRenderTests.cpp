#include <GLFW/glfw3.h>
#include <glad/gl.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <glm/ext/matrix_clip_space.hpp>
#include <glm/ext/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>
#include <glm/gtc/type_ptr.hpp>
#include <glm/vector_relational.hpp>
#include <limits>
#include <memory>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <tuple>
#include <vector>

#include "Animation.hpp"
#include "AsyncAssetLoader.hpp"
#include "BakedClips.hpp"
#include "Billboard.hpp"
#include "BloomPass.hpp"
#include "ColorSpace.hpp"
#include "CubeShadowMapFBO.hpp"
#include "CubemapTexture.hpp"
#include "DebugRenderer.hpp"
#include "DeferredPipeline.hpp"
#include "ForwardPipeline.hpp"
#include "GBuffer.hpp"
#include "ImGuiOverlay.hpp"
#include "InstanceGroup.hpp"
#include "Light.hpp"
#include "LightShadowMatrices.hpp"
#include "Material.hpp"
#include "Mesh.hpp"
#include "MeshBatch.hpp"
#include "MeshInstanceRenderer.hpp"
#include "MeshLod.hpp"
#include "ModelLoader.hpp"
#include "ParticleSystem.hpp"
#include "Pbr.hpp"
#include "PhotometricUnits.hpp"
#include "PostProcess.hpp"
#include "RandomTexture.hpp"
#include "ScreenSpaceReflections.hpp"
#include "Screenshot.hpp"
#include "Shader.hpp"
#include "ShadowMapFBO.hpp"
#include "SkinPalette.hpp"
#include "Skybox.hpp"
#include "TextRenderer.hpp"
#include "Texture.hpp"
#include "VertexArray.hpp"
#include "imgui.h"
#include "stb_image.h"

// TEMPORARY DIAGNOSTIC (defined in DeferredPipeline.cpp, removed before
// commit).
namespace {
constexpr int kSize = 128;
using Image = std::vector<std::uint8_t>;

std::filesystem::path Asset(const std::string& path) {
    return std::filesystem::path(NEE_TEST_ASSET_ROOT) / path;
}

std::filesystem::path WriteTga(const std::string& name, int channels) {
    const auto directory = std::filesystem::path(NEE_TEST_ARTIFACT_ROOT);
    std::filesystem::create_directories(directory);
    const auto path = directory / name;
    constexpr int width = 3;
    constexpr int height = 2;
    std::vector<std::uint8_t> bytes(18 + width * height * channels, 0);
    bytes[2] = channels <= 2 ? 3 : 2;
    bytes[12] = width;
    bytes[14] = height;
    bytes[16] = static_cast<std::uint8_t>(channels * 8);
    bytes[17] = 0x20;
    for (std::size_t i = 18; i < bytes.size(); ++i) {
        bytes[i] = static_cast<std::uint8_t>((i * 17) % 251);
    }
    std::ofstream file(path, std::ios::binary);
    file.write(reinterpret_cast<const char*>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    return path;
}

std::shared_ptr<Shader> LoadShader(const std::string& vertex,
                                   const std::string& fragment,
                                   const std::string& geometry = {}) {
    auto shader = std::make_shared<Shader>();
    shader->AddShader(ReadShaderSource(Asset(vertex)), ShaderType::Vertex);
    if (!fragment.empty())
        shader->AddShader(ReadShaderSource(Asset(fragment)),
                          ShaderType::Fragment);
    if (!geometry.empty())
        shader->AddShader(ReadShaderSource(Asset(geometry)),
                          ShaderType::Geometry);
    shader->Link();
    return shader;
}

std::shared_ptr<Texture2D> SolidTexture(
    const std::array<std::uint8_t, 4>& color) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                 color.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return std::make_shared<Texture2D>(texture);
}

// The linear light, in 0-255 units, that a window pixel shows. The final pass
// encodes sRGB, and the expectations in these tests are in linear light.
float Linear8(std::uint8_t encoded) {
    return SrgbToLinear(static_cast<float>(encoded) / 255.0F) * 255.0F;
}

// A one-texel texture stored sRGB-encoded, like SolidTexture but in the
// GL_SRGB8_ALPHA8 format the loader uses for color images.
std::shared_ptr<Texture2D> SolidSrgbTexture(
    const std::array<std::uint8_t, 4>& color) {
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_SRGB8_ALPHA8, 1, 1, 0, GL_RGBA,
                 GL_UNSIGNED_BYTE, color.data());
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return std::make_shared<Texture2D>(texture);
}

class OpenGLRender : public testing::Test {
protected:
    void SetUp() override {
        glfwSetErrorCallback([](int code, const char* message) {
            ADD_FAILURE() << "GLFW " << code << ": " << message;
        });
        ASSERT_TRUE(glfwInit())
            << "A display is required; use xvfb-run on Linux.";
        glfwWindowHint(GLFW_VISIBLE, GLFW_FALSE);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 4);
        glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 6);
        glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);
        glfwWindowHint(GLFW_OPENGL_DEBUG_CONTEXT, GLFW_TRUE);
        glfwWindowHint(GLFW_SAMPLES, 0);
        window_ = glfwCreateWindow(kSize, kSize, "NEE rendering tests", nullptr,
                                   nullptr);
        ASSERT_NE(window_, nullptr);
        glfwMakeContextCurrent(window_);
        ASSERT_NE(gladLoadGL(glfwGetProcAddress), 0);
        ASSERT_TRUE(GLAD_GL_VERSION_4_6);
        GLint profile = 0;
        glGetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
        ASSERT_NE(profile & GL_CONTEXT_CORE_PROFILE_BIT, 0);
        glEnable(GL_DEBUG_OUTPUT);
        glEnable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        glDebugMessageCallback(
            [](GLenum, GLenum type, GLuint, GLenum, GLsizei,
               const GLchar* message, const void*) {
                if (type == GL_DEBUG_TYPE_ERROR ||
                    type == GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR)
                    ADD_FAILURE() << "OpenGL: " << message;
            },
            nullptr);
        // Fullscreen procedural draws still require a VAO in a core context.
        emptyVertexArray_ = std::make_unique<VertexArray>();
        emptyVertexArray_->Bind();
        glViewport(0, 0, kSize, kSize);
        glDisable(GL_DITHER);
        glDisable(GL_MULTISAMPLE);
        ASSERT_EQ(glGetError(), GL_NO_ERROR);
    }

    void TearDown() override {
        // Test-local resources are destroyed before the context.
        emptyVertexArray_.reset();
        if (window_ != nullptr) glfwDestroyWindow(window_);
        glfwTerminate();
    }

    [[nodiscard]] GLFWwindow& Window() const { return *window_; }

private:
    GLFWwindow* window_{};
    std::unique_ptr<VertexArray> emptyVertexArray_;
};

TEST_F(OpenGLRender, AssetLoadersReadRepositoryTexturesAndModels) {
    for (const auto* path : {"textures/checker.tga", "textures/normal_map.tga",
                             "textures/white.png",
                             "textures/monster_hellknight.png"}) {
        SCOPED_TRACE(path);
        Texture2D texture;
        ASSERT_TRUE(texture.Load(Asset(path).string(), ColorSpace::Linear));
        EXPECT_TRUE(glIsTexture(texture.GetTextureID()));
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
    }
    CubemapTexture cubemap(Asset("textures").string(), "sp3right.tga",
                           "sp3left.tga", "sp3top.tga", "sp3bot.tga",
                           "sp3front.tga", "sp3back.tga");
    ASSERT_TRUE(cubemap.Load());
    cubemap.Bind(GL_TEXTURE0);
    GLint previousCubemap = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP, &previousCubemap);
    ASSERT_TRUE(cubemap.Load());
    cubemap.Bind(GL_TEXTURE0);
    GLint replacementCubemap = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP, &replacementCubemap);
    EXPECT_NE(replacementCubemap, previousCubemap);
    EXPECT_FALSE(glIsTexture(static_cast<GLuint>(previousCubemap)));
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
    for (const auto* path : {"models/normal_geosphere.obj",
                             "models/normal_plane.obj", "models/teapot.obj"}) {
        SCOPED_TRACE(path);
        ModelData model;
        ASSERT_TRUE(LoadModel(Asset(path).string(), model));
        EXPECT_FALSE(model.vertices.empty());
        EXPECT_FALSE(model.indices.empty());
    }
}

TEST_F(OpenGLRender, TextureUploadsHandleAllChannelCountsAndReloadSafely) {
    const std::array formats{GL_R8, GL_RG8, GL_RGB8, GL_RGBA8};
    Texture2D texture;
    GLuint previousTexture = 0;
    for (int channels = 1; channels <= 4; ++channels) {
        SCOPED_TRACE(channels);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
        ASSERT_TRUE(texture.Load(
            WriteTga("channels-" + std::to_string(channels) + ".tga", channels)
                .string(),
            ColorSpace::Linear));
        if (previousTexture != 0) EXPECT_FALSE(glIsTexture(previousTexture));
        previousTexture = texture.GetTextureID();
        GLint internalFormat = 0;
        GLint unpackAlignment = 0;
        glGetTextureLevelParameteriv(texture.GetTextureID(), 0,
                                     GL_TEXTURE_INTERNAL_FORMAT,
                                     &internalFormat);
        glGetIntegerv(GL_UNPACK_ALIGNMENT, &unpackAlignment);
        EXPECT_EQ(internalFormat, formats.at(channels - 1));
        EXPECT_EQ(unpackAlignment, 8);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
    }

    const GLuint retainedTexture = texture.GetTextureID();
    EXPECT_FALSE(texture.Load(Asset("textures/missing-image.png").string(),
                              ColorSpace::Linear));
    EXPECT_EQ(texture.GetTextureID(), retainedTexture);
    EXPECT_TRUE(glIsTexture(retainedTexture));
}

TEST_F(OpenGLRender, SrgbTexturesUseSrgbStorage) {
    // sRGB images are stored GL_SRGB8_ALPHA8 whatever their channel count,
    // so sampling decodes them to linear light on the GPU.
    Texture2D texture;
    for (int channels = 1; channels <= 4; ++channels) {
        SCOPED_TRACE(channels);
        ASSERT_TRUE(texture.Load(
            WriteTga("srgb-channels-" + std::to_string(channels) + ".tga",
                     channels)
                .string(),
            ColorSpace::Srgb));
        GLint internalFormat = 0;
        glGetTextureLevelParameteriv(texture.GetTextureID(), 0,
                                     GL_TEXTURE_INTERNAL_FORMAT,
                                     &internalFormat);
        EXPECT_EQ(internalFormat, GL_SRGB8_ALPHA8);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
    }

    CubemapTexture cubemap(Asset("textures").string(), "sp3right.tga",
                           "sp3left.tga", "sp3top.tga", "sp3bot.tga",
                           "sp3front.tga", "sp3back.tga");
    ASSERT_TRUE(cubemap.Load());
    // CubemapTexture has no getter for its texture, so read the bound one.
    cubemap.Bind(GL_TEXTURE0);
    GLint boundCubemap = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP, &boundCubemap);
    GLint internalFormat = 0;
    glGetTextureLevelParameteriv(static_cast<GLuint>(boundCubemap), 0,
                                 GL_TEXTURE_INTERNAL_FORMAT, &internalFormat);
    EXPECT_EQ(internalFormat, GL_SRGB8_ALPHA8);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, DecodedImageUploadsMatchTheFusedLoad) {
    // The upload constructor and Load compose the same DecodeImage and the
    // same upload, so both must produce the same texture: the same pixels
    // at level 0, the same storage format and the same dimensions.
    struct Case {
        std::string path;
        ColorSpace colorSpace;
        GLint internalFormat;
    };
    const std::array cases{
        Case{Asset("textures/checker.tga").string(), ColorSpace::Srgb,
             GL_SRGB8_ALPHA8},
        Case{WriteTga("seam-srgb-3.tga", 3).string(), ColorSpace::Srgb,
             GL_SRGB8_ALPHA8},
        Case{WriteTga("seam-linear-1.tga", 1).string(), ColorSpace::Linear,
             GL_R8},
        Case{WriteTga("seam-linear-2.tga", 2).string(), ColorSpace::Linear,
             GL_RG8},
        Case{WriteTga("seam-linear-3.tga", 3).string(), ColorSpace::Linear,
             GL_RGB8},
        Case{WriteTga("seam-linear-4.tga", 4).string(), ColorSpace::Linear,
             GL_RGBA8},
    };
    for (const auto& testCase : cases) {
        SCOPED_TRACE(testCase.path);
        const auto decoded = DecodeImage(testCase.path, testCase.colorSpace);
        ASSERT_TRUE(decoded);
        EXPECT_EQ(decoded->colorSpace, testCase.colorSpace);
        EXPECT_GT(decoded->width, 0);
        EXPECT_GT(decoded->height, 0);
        const Texture2D fromDecoded(*decoded);
        Texture2D loaded;
        ASSERT_TRUE(loaded.Load(testCase.path, testCase.colorSpace));

        GLint decodedFormat = 0;
        GLint loadedFormat = 0;
        glGetTextureLevelParameteriv(fromDecoded.GetTextureID(), 0,
                                     GL_TEXTURE_INTERNAL_FORMAT,
                                     &decodedFormat);
        glGetTextureLevelParameteriv(loaded.GetTextureID(), 0,
                                     GL_TEXTURE_INTERNAL_FORMAT, &loadedFormat);
        EXPECT_EQ(decodedFormat, testCase.internalFormat);
        EXPECT_EQ(loadedFormat, testCase.internalFormat);
        EXPECT_EQ(fromDecoded.GetParameters(), loaded.GetParameters());

        const auto byteCount =
            static_cast<GLsizei>(4 * decoded->width * decoded->height);
        Image fromDecodedPixels(static_cast<std::size_t>(byteCount));
        Image loadedPixels(static_cast<std::size_t>(byteCount));
        glGetTextureImage(fromDecoded.GetTextureID(), 0, GL_RGBA,
                          GL_UNSIGNED_BYTE, byteCount,
                          fromDecodedPixels.data());
        glGetTextureImage(loaded.GetTextureID(), 0, GL_RGBA, GL_UNSIGNED_BYTE,
                          byteCount, loadedPixels.data());
        EXPECT_EQ(fromDecodedPixels, loadedPixels);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
    }
}

TEST_F(OpenGLRender, WorkerThreadDecodedTexturesMatchSynchronousLoads) {
    // stb's vertical-flip flag is process-global: concurrent decodes on
    // loader workers must not change a single uploaded pixel. Decode on the
    // workers, upload from the completion callbacks on this thread, and
    // compare with the fused synchronous load.
    const std::array cases{
        std::pair{Asset("textures/checker.tga").string(), ColorSpace::Srgb},
        std::pair{Asset("textures/normal_map.tga").string(),
                  ColorSpace::Linear},
        std::pair{WriteTga("async-seam-3.tga", 3).string(), ColorSpace::Srgb},
        std::pair{WriteTga("async-seam-4.tga", 4).string(),
                  ColorSpace::Linear},
    };
    AsyncAssetLoader loader;
    for (const auto& [path, colorSpace] : cases) {
        loader.Enqueue(
            std::filesystem::path(path).filename().string(),
            [path, colorSpace] {
                const auto decoded = DecodeImage(path, colorSpace);
                if (!decoded)
                    throw std::runtime_error("Failed to decode " + path);
                return std::move(*decoded);
            },
            [path, colorSpace](
                std::expected<DecodedImage, std::exception_ptr> result) {
                SCOPED_TRACE(path);
                ASSERT_TRUE(result.has_value());
                if (!result.has_value())
                    return;
                const Texture2D fromWorker(*result);
                Texture2D synchronous;
                ASSERT_TRUE(synchronous.Load(path, colorSpace));
                const auto byteCount = static_cast<GLsizei>(
                    4 * result->width * result->height);
                Image fromWorkerPixels(static_cast<std::size_t>(byteCount));
                Image synchronousPixels(static_cast<std::size_t>(byteCount));
                glGetTextureImage(fromWorker.GetTextureID(), 0, GL_RGBA,
                                  GL_UNSIGNED_BYTE, byteCount,
                                  fromWorkerPixels.data());
                glGetTextureImage(synchronous.GetTextureID(), 0, GL_RGBA,
                                  GL_UNSIGNED_BYTE, byteCount,
                                  synchronousPixels.data());
                EXPECT_EQ(fromWorkerPixels, synchronousPixels);
                EXPECT_EQ(glGetError(), GL_NO_ERROR);
            });
    }
    // Poll like the render loop would: the workers decode concurrently and
    // this thread delivers every completion.
    const auto total = loader.GetStatus().total;
    ASSERT_EQ(total, cases.size());
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (loader.GetStatus().done < total &&
           std::chrono::steady_clock::now() < deadline) {
        loader.Poll();
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    ASSERT_EQ(loader.GetStatus().done, total);
}

TEST_F(OpenGLRender, ProductionShaderProgramsLinkWithoutGlErrors) {
    // Shader linking must also work before any draw input has been bound.
    glBindVertexArray(0);
    const std::array pairs{
        std::pair{"vertexShader.vsh", "fragmentShader.fsh"},
        std::pair{"DSGeometryPass.vsh", "DSGeometryPass.fsh"},
        std::pair{"DSPointLight.vsh", "DSPointLight.fsh"},
        std::pair{"DSSpotLight.vsh", "DSSpotLight.fsh"},
        std::pair{"DSDirectionalLight.vsh", "DSDirectionalLight.fsh"},
        std::pair{"text2d.vsh", "text2d.fsh"},
        std::pair{"lightVS.vsh", "lightFS.fsh"},
        std::pair{"skybox.vsh", "skybox.fsh"},
        std::pair{"tonemap.vsh", "tonemap.fsh"},
        std::pair{"fullscreen.vsh", "bloom_downsample.fsh"},
        std::pair{"fullscreen.vsh", "bloom_upsample.fsh"},
        std::pair{"sky.vsh", "sky.fsh"}};
    for (const auto& [vertex, fragment] : pairs) {
        SCOPED_TRACE(vertex);
        const auto shader = LoadShader(std::string("shaders/") + vertex,
                                       std::string("shaders/") + fragment);
        GLint linked = GL_FALSE;
        glGetProgramiv(shader->GetShaderProgramId(), GL_LINK_STATUS, &linked);
        EXPECT_EQ(linked, GL_TRUE);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
    }
    const auto billboard =
        LoadShader("shaders/billboard.vsh", "shaders/billboard.fsh",
                   "shaders/billboard.gsh");
    const auto stencil = LoadShader("shaders/DSStencilPass.vsh", "");
    const auto particleUpdate = LoadShader("shaders/particle_update.vsh", "");
    const auto particles = LoadShader(
        "shaders/particle.vsh", "shaders/particle.fsh", "shaders/particle.gsh");
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

// Offscreen target avoids default framebuffer formats, MSAA, and window
// visibility.
class RenderTarget {
public:
    RenderTarget() {
        glGenFramebuffers(1, &framebuffer_);
        glBindFramebuffer(GL_FRAMEBUFFER, framebuffer_);
        glGenTextures(1, &color_);
        glBindTexture(GL_TEXTURE_2D, color_);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, kSize, kSize, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, color_, 0);
        glGenRenderbuffers(1, &depth_);
        glBindRenderbuffer(GL_RENDERBUFFER, depth_);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, kSize,
                              kSize);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT,
                                  GL_RENDERBUFFER, depth_);
        glDrawBuffer(GL_COLOR_ATTACHMENT0);
        glReadBuffer(GL_COLOR_ATTACHMENT0);
    }
    ~RenderTarget() {
        glDeleteFramebuffers(1, &framebuffer_);
        glDeleteTextures(1, &color_);
        glDeleteRenderbuffers(1, &depth_);
    }
    RenderTarget(const RenderTarget&) = delete;
    RenderTarget& operator=(const RenderTarget&) = delete;

    Image Read() const {
        Image image(kSize * kSize * 4);
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, kSize, kSize, GL_RGBA, GL_UNSIGNED_BYTE,
                     image.data());
        return image;
    }

private:
    GLuint framebuffer_{};
    GLuint color_{};
    GLuint depth_{};
};

void SaveImage(const std::string& name, const Image& image) {
    const auto directory = std::filesystem::path(NEE_TEST_ARTIFACT_ROOT);
    std::filesystem::create_directories(directory);
    std::ofstream file(directory / (name + ".ppm"), std::ios::binary);
    file << "P6\n" << kSize << ' ' << kSize << "\n255\n";
    for (int y = kSize - 1; y >= 0; --y)
        for (int x = 0; x < kSize; ++x)
            file.write(reinterpret_cast<const char*>(image.data() +
                                                     (y * kSize + x) * 4),
                       3);
}

TEST_F(OpenGLRender, DeferredSpotlightKeepsCameraPositionInWorldSpace) {
    constexpr auto fragment = R"(#version 460 core
        in vec3 fE;
        in vec3 fN;
        in vec3 Tangent;
        in vec2 UV;
        uniform float preserveAttributes;
        out vec4 color;
        void main() {
            vec3 attributes = fN + Tangent + vec3(UV, 0.0);
            color = vec4(fE / 10.0 + preserveAttributes * attributes, 1.0);
        })";
    auto shader = std::make_shared<Shader>();
    shader->AddShader(ReadShaderSource(Asset("shaders/DSSpotLight.vsh")),
                      ShaderType::Vertex);
    shader->AddShader(fragment, ShaderType::Fragment);
    shader->Link();
    auto material = std::make_shared<Material>(gsl_lite::not_null{shader});
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());

    RenderTarget target;
    ASSERT_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER),
              GL_FRAMEBUFFER_COMPLETE);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    shader->Use();
    const glm::mat4 projection =
        glm::orthoRH_NO(-2.0F, 2.0F, -2.0F, 2.0F, 0.1F, 10.0F);
    glUniformMatrix4fv(shader->GetUniformLocation("gVC"), 1, GL_FALSE,
                       glm::value_ptr(projection));
    glUniform3f(shader->GetUniformLocation("s_vCamPos"), 2.0F, 3.0F, 4.0F);
    glUniform1f(shader->GetUniformLocation("preserveAttributes"), 0.0F);
    mesh.Draw(Transform{.position = {0.0F, 0.0F, -2.0F}}, *material,
              MeshShaderBindings::FromShader(*shader));

    const Image image = target.Read();
    const std::size_t center =
        static_cast<std::size_t>((kSize / 2 * kSize + kSize / 2) * 4);
    EXPECT_NEAR(image.at(center), 51, 1);
    EXPECT_NEAR(image.at(center + 1), 77, 1);
    EXPECT_NEAR(image.at(center + 2), 102, 1);
    EXPECT_EQ(image.at(center + 3), 255);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, DirectionalLightFullscreenTriangleDrawsEachPixelOnce) {
    constexpr auto fragment = R"(#version 460 core
        out vec4 color;
        void main() {
            color = vec4(0.25, 0.0, 0.0, 1.0);
        })";
    auto shader = std::make_shared<Shader>();
    shader->AddShader(ReadShaderSource(Asset("shaders/DSDirectionalLight.vsh")),
                      ShaderType::Vertex);
    shader->AddShader(fragment, ShaderType::Fragment);
    shader->Link();

    RenderTarget target;
    ASSERT_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER),
              GL_FRAMEBUFFER_COMPLETE);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    shader->Use();
    glUniform3f(shader->GetUniformLocation("s_vCamPos"), 0.0F, 0.0F, 0.0F);
    glDrawArrays(GL_TRIANGLES, 0, 3);

    const Image image = target.Read();
    for (std::size_t index = 0; index < image.size(); index += 4) {
        EXPECT_NEAR(image[index], 64, 1);
        EXPECT_EQ(image[index + 1], 0);
        EXPECT_EQ(image[index + 2], 0);
        EXPECT_EQ(image[index + 3], 255);
    }
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, InstancedAndIndividualTransformsProduceMatchingImages) {
    // Both production vertex paths must produce the same geometry. The
    // diagnostic fragment consumes every geometry attribute without lighting
    // differences.
    constexpr auto fragment = R"(#version 460 core
        in vec3 fN;
        in vec3 Tangent;
        in vec2 UV;
        out vec4 color;
        void main() {
            color = vec4(vec3(0.15) + 0.2 * abs(normalize(fN)) +
                         0.2 * abs(normalize(Tangent)) + vec3(0.2 * UV, 0.0), 1.0);
        })";
    std::vector<Image> pipelineImages;
    for (const auto* vertex :
         {"shaders/vertexShader.vsh", "shaders/DSGeometryPass.vsh"}) {
        SCOPED_TRACE(vertex);
        auto shader = std::make_shared<Shader>();
        shader->AddShader(ReadShaderSource(Asset(vertex)), ShaderType::Vertex);
        shader->AddShader(fragment, ShaderType::Fragment);
        shader->Link();
        auto material = std::make_shared<Material>(gsl_lite::not_null{shader});
        Mesh mesh(gsl_lite::not_null{material},
                  Asset("models/cube2x2x2.obj").string());
        const auto bindings = MeshShaderBindings::FromShader(*shader);
        ASSERT_GE(bindings.instanceWorld, 0);
        ASSERT_GE(bindings.instanceRotation, 0);
        ASSERT_GE(bindings.instanced, 0);
        RenderQueue queue;
        queue.SubmitOpaqueMesh(
            mesh,
            Transform{.position = {-0.8F, -0.2F, -3.0F},
                      .rotationDegrees = {15.0F, 30.0F, 10.0F},
                      .scale = {0.35F, 0.45F, 0.3F}},
            material);
        queue.SubmitOpaqueMesh(
            mesh,
            Transform{.position = {0.8F, 0.3F, -4.0F},
                      .rotationDegrees = {-10.0F, -20.0F, 15.0F},
                      .scale = {0.4F, 0.3F, 0.45F}},
            material);
        RenderTarget target;
        ASSERT_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER),
                  GL_FRAMEBUFFER_COMPLETE);
        glEnable(GL_DEPTH_TEST);
        glDepthMask(GL_TRUE);
        glDisable(GL_BLEND);
        glDisable(GL_CULL_FACE);
        glClearColor(0, 0, 0, 1);
        shader->Use();
        const auto projection =
            glm::orthoRH_NO(-2.0F, 2.0F, -2.0F, 2.0F, 0.1F, 10.0F);
        glUniformMatrix4fv(shader->GetUniformLocation("gVC"), 1, GL_FALSE,
                           glm::value_ptr(projection));
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        for (const auto& command : queue.GetOpaqueMeshes())
            mesh.Draw(command.transform, *material, bindings);
        const Image individual = target.Read();
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        MeshInstanceRenderer renderer;
        const RenderStatistics drawn = renderer.Render(
            queue.GetOpaqueMeshes(), bindings,
            Frustum::FromViewProjection(projection), LodSettings{});
        EXPECT_EQ(drawn.meshesDrawn, 2U);
        EXPECT_EQ(drawn.drawCalls, 1U);
        const Image instanced = target.Read();
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        std::size_t coveredLeft = 0, coveredRight = 0;
        int largestDifference = 0;
        for (std::size_t pixel = 0; pixel < individual.size(); pixel += 4) {
            if (individual[pixel] + individual[pixel + 1] +
                    individual[pixel + 2] >
                0) {
                if ((pixel / 4) % kSize < kSize / 2)
                    ++coveredLeft;
                else
                    ++coveredRight;
            }
            for (std::size_t channel = 0; channel < 3; ++channel)
                largestDifference =
                    std::max(largestDifference,
                             std::abs(int(individual[pixel + channel]) -
                                      int(instanced[pixel + channel])));
        }
        EXPECT_GT(coveredLeft, 100U) << "Left instance must be visible.";
        EXPECT_GT(coveredRight, 100U) << "Right instance must be visible.";
        EXPECT_LE(largestDifference, 1);
        if (largestDifference > 1 || coveredLeft <= 100 ||
            coveredRight <= 100) {
            const auto name = std::filesystem::path(vertex).stem().string();
            SaveImage(name + "-individual", individual);
            SaveImage(name + "-instanced", instanced);
        }
        pipelineImages.push_back(instanced);
    }
    // Geometry consistency across the two production vertex shaders,
    // independent of the known differences between their lighting passes (#22,
    // #24, #26).
    int pipelineDifference = 0;
    for (std::size_t index = 0; index < pipelineImages[0].size(); ++index) {
        pipelineDifference = std::max(pipelineDifference,
                                      std::abs(int(pipelineImages[0][index]) -
                                               int(pipelineImages[1][index])));
    }
    EXPECT_LE(pipelineDifference, 1);
    if (pipelineDifference > 1) {
        SaveImage("forward-geometry", pipelineImages[0]);
        SaveImage("deferred-geometry", pipelineImages[1]);
    }
}

TEST_F(OpenGLRender, PassShaderPreservesPerInstanceSurfaceMaterials) {
    constexpr auto surfaceVertex = R"(#version 460 core
        in vec3 s_vPosition;
        void main() { gl_Position = vec4(s_vPosition, 1.0); })";
    constexpr auto surfaceFragment = R"(#version 460 core
        out vec4 color;
        void main() { color = vec4(1.0); })";
    auto surfaceShader = std::make_shared<Shader>();
    surfaceShader->AddShader(surfaceVertex, ShaderType::Vertex);
    surfaceShader->AddShader(surfaceFragment, ShaderType::Fragment);
    surfaceShader->Link();

    constexpr auto passFragment = R"(#version 460 core
        in vec3 fN;
        in vec3 Tangent;
        in vec2 UV;
        uniform float attributeWeight;
        uniform sampler2D colTexSampler;
        uniform sampler2D normTexSampler;
        uniform sampler2D metalRoughTexSampler;
        out vec4 color;
        void main() {
            vec3 surface = vec3(texture(colTexSampler, UV).r,
                                texture(normTexSampler, UV).g,
                                texture(metalRoughTexSampler, UV).b);
            color = vec4(surface + attributeWeight * (fN + Tangent), 1.0);
        })";
    auto passShader = std::make_shared<Shader>();
    passShader->AddShader(ReadShaderSource(Asset("shaders/DSGeometryPass.vsh")),
                          ShaderType::Vertex);
    passShader->AddShader(passFragment, ShaderType::Fragment);
    passShader->Link();

    auto leftMaterial =
        std::make_shared<Material>(gsl_lite::not_null{surfaceShader});
    auto rightMaterial =
        std::make_shared<Material>(gsl_lite::not_null{surfaceShader});
    const auto leftTexture = SolidTexture({51, 76, 102, 255});
    const auto rightTexture = SolidTexture({204, 178, 153, 255});
    for (const auto& [material, texture] :
         {std::pair{leftMaterial, leftTexture},
          std::pair{rightMaterial, rightTexture}}) {
        material->SetBaseColorTexture(texture);
        material->SetNormalTexture(texture);
        material->SetMetallicRoughnessTexture(texture);
    }

    Mesh mesh(gsl_lite::not_null{leftMaterial},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    for (const float y : {-0.5F, 0.5F}) {
        queue.SubmitOpaqueMesh(
            mesh,
            Transform{.position = {-0.8F, y, -3.0F}, .scale = glm::vec3(0.35F)},
            leftMaterial);
        queue.SubmitOpaqueMesh(
            mesh,
            Transform{.position = {0.8F, y, -3.0F}, .scale = glm::vec3(0.35F)},
            rightMaterial);
    }

    RenderTarget target;
    ASSERT_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER),
              GL_FRAMEBUFFER_COMPLETE);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    passShader->Use();
    const glm::mat4 projection =
        glm::orthoRH_NO(-2.0F, 2.0F, -2.0F, 2.0F, 0.1F, 10.0F);
    glUniformMatrix4fv(passShader->GetUniformLocation("gVC"), 1, GL_FALSE,
                       glm::value_ptr(projection));
    glUniform1f(passShader->GetUniformLocation("attributeWeight"), 0.0F);
    MeshInstanceRenderer renderer;
    renderer.Render(queue.GetOpaqueMeshes(),
                    MeshShaderBindings::FromShader(*passShader),
                    Frustum::FromViewProjection(projection), LodSettings{},
                    passShader.get());

    const Image image = target.Read();
    const auto pixel = [&image](int x, int y, int channel) {
        return image.at(
            static_cast<std::size_t>((y * kSize + x) * 4 + channel));
    };
    for (const int y : {48, 80}) {
        EXPECT_NEAR(pixel(38, y, 0), 51, 1);
        EXPECT_NEAR(pixel(38, y, 1), 76, 1);
        EXPECT_NEAR(pixel(38, y, 2), 102, 1);
        EXPECT_NEAR(pixel(90, y, 0), 204, 1);
        EXPECT_NEAR(pixel(90, y, 1), 178, 1);
        EXPECT_NEAR(pixel(90, y, 2), 153, 1);
    }
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, GBufferCreationAndResizeAreComplete) {
    GBuffer buffer(kSize, kSize);
    buffer.BindForWriting();
    EXPECT_EQ(glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER),
              GL_FRAMEBUFFER_COMPLETE);
    glBindTexture(GL_TEXTURE_2D, buffer.GetDepthTexture());
    GLint internalFormat = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT,
                             &internalFormat);
    EXPECT_EQ(internalFormat, GL_DEPTH32F_STENCIL8);
    glGetTextureLevelParameteriv(buffer.GetLightTexture(), 0,
                                 GL_TEXTURE_INTERNAL_FORMAT, &internalFormat);
    EXPECT_EQ(internalFormat, GL_RGBA16F);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
    ASSERT_TRUE(buffer.Resize(64, 64));
    buffer.BindForWriting();
    EXPECT_EQ(glCheckFramebufferStatus(GL_DRAW_FRAMEBUFFER),
              GL_FRAMEBUFFER_COMPLETE);
    glBindTexture(GL_TEXTURE_2D, buffer.GetDepthTexture());
    GLint width = 0;
    GLint height = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &width);
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &height);
    EXPECT_EQ(width, 64);
    EXPECT_EQ(height, 64);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

// The production deferred and forward pipelines at the test window's size.
struct Pipelines {
    std::shared_ptr<Shader> meshShader;
    std::shared_ptr<GBuffer> gBuffer;
    std::shared_ptr<PostProcess> postProcess;
    std::unique_ptr<DeferredPipeline> deferred;
    std::unique_ptr<ForwardPipeline> forward;
};

Pipelines MakePipelines(bool withScreenSpaceReflections = false) {
    const auto shader = [](const char* vertex, const char* fragment) {
        return LoadShader(std::string("shaders/") + vertex,
                          fragment[0] == '\0'
                              ? std::string()
                              : std::string("shaders/") + fragment);
    };
    const auto material = [](const std::shared_ptr<Shader>& program) {
        return gsl_lite::not_null{
            std::make_shared<Material>(gsl_lite::not_null{program})};
    };
    Pipelines pipelines;
    pipelines.meshShader = shader("vertexShader.vsh", "fragmentShader.fsh");
    pipelines.gBuffer = std::make_shared<GBuffer>(kSize, kSize);
    const auto stencil = shader("DSStencilPass.vsh", "");
    const auto point = shader("DSPointLight.vsh", "DSPointLight.fsh");
    const auto spot = shader("DSSpotLight.vsh", "DSSpotLight.fsh");
    const auto directional =
        shader("DSDirectionalLight.vsh", "DSDirectionalLight.fsh");
    const auto shadowDebug = shader("fullscreen.vsh", "shadowDebug.fsh");
    std::shared_ptr<Shader> ssrMarch;
    std::shared_ptr<Shader> ssrFold;
    if (withScreenSpaceReflections) {
        ssrMarch = shader("fullscreen.vsh", "DSScreenSpaceReflections.fsh");
        ssrFold = shader("fullscreen.vsh", "DSAddToLight.fsh");
    }
    pipelines.postProcess = std::make_shared<PostProcess>(PostProcessResources{
        .toneMapShader =
            gsl_lite::not_null{shader("tonemap.vsh", "tonemap.fsh")},
        .bloomDownsampleShader = gsl_lite::not_null{shader(
            "fullscreen.vsh", "bloom_downsample.fsh")},
        .bloomUpsampleShader =
            gsl_lite::not_null{shader("fullscreen.vsh", "bloom_upsample.fsh")},
        .skyShader = gsl_lite::not_null{shader("sky.vsh", "sky.fsh")},
    });
    pipelines.deferred =
        std::make_unique<DeferredPipeline>(DeferredPipelineResources{
            .gBuffer = gsl_lite::not_null{pipelines.gBuffer},
            .geometryShader = gsl_lite::not_null{shader("DSGeometryPass.vsh",
                                                        "DSGeometryPass.fsh")},
            .stencilShader = gsl_lite::not_null{stencil},
            .pointLightShader = gsl_lite::not_null{point},
            .spotLightShader = gsl_lite::not_null{spot},
            .directionalLightShader = gsl_lite::not_null{directional},
            .postProcess = gsl_lite::not_null{pipelines.postProcess},
            .stencilMaterial = material(stencil),
            .pointLightMaterial = material(point),
            .spotLightMaterial = material(spot),
            .directionalLightMaterial = material(directional),
            .shadowDebugShader = shadowDebug,
            .ssrMarchShader = ssrMarch,
            .ssrFoldShader = ssrFold});
    pipelines.forward = std::make_unique<ForwardPipeline>(
        gsl_lite::not_null{pipelines.meshShader});
    return pipelines;
}

// Renders one frame without lights and reads one window pixel back.
std::array<std::uint8_t, 4> RenderAndRead(Pipelines& pipelines,
                                          const RenderQueue& queue, int x,
                                          int y) {
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const SceneView view{.camera = camera, .queue = queue};
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT);
    pipelines.deferred->Render(view, *pipelines.forward);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glReadBuffer(GL_BACK);
    std::array<std::uint8_t, 4> rgba{};
    glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    return rgba;
}

TEST_F(OpenGLRender, DeferredPipelineAddsEmissiveLightWithoutLights) {
    // With no lights, a surface shows only the light it gives off itself:
    // the emissive cube keeps its color, the textured one shows its emissive
    // texture times its color, and the plain one stays black.
    Pipelines pipelines = MakePipelines();
    const auto& meshShader = pipelines.meshShader;
    DeferredPipeline& pipeline = *pipelines.deferred;
    ForwardPipeline& forward = *pipelines.forward;

    const auto glowing =
        std::make_shared<Material>(gsl_lite::not_null{meshShader});
    glowing->SetEmissiveColor({0.2F, 0.6F, 1.0F});
    EXPECT_EQ(glowing->GetEmissiveColor(), glm::vec3(0.2F, 0.6F, 1.0F));
    const auto plain =
        std::make_shared<Material>(gsl_lite::not_null{meshShader});
    EXPECT_EQ(plain->GetEmissiveColor(), glm::vec3(0.0F));
    const auto textured =
        std::make_shared<Material>(gsl_lite::not_null{meshShader});
    textured->SetEmissiveTexture(SolidTexture({255, 128, 0, 255}));
    textured->SetEmissiveColor({1.0F, 0.5F, 1.0F});
    Mesh mesh(gsl_lite::not_null{plain},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {-0.8F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        glowing);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.8F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        plain);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        textured);

    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const SceneView view{.camera = camera, .queue = queue};
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT);
    pipeline.Render(view, forward);
    ASSERT_EQ(glGetError(), GL_NO_ERROR);

    glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    glReadBuffer(GL_BACK);
    const auto pixel = [](int x, int y) {
        std::array<std::uint8_t, 4> rgba{};
        glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        return rgba;
    };
    // The cubes are centered in the middle and about 30 pixels either side.
    const auto lit = pixel(34, kSize / 2);
    EXPECT_NEAR(Linear8(lit[0]), 51, 1);
    EXPECT_NEAR(Linear8(lit[1]), 153, 1);
    EXPECT_NEAR(lit[2], 255, 1);
    const auto masked = pixel(kSize / 2, kSize / 2);
    EXPECT_NEAR(masked[0], 255, 1);
    EXPECT_NEAR(Linear8(masked[1]), 64, 1);
    EXPECT_EQ(masked[2], 0);
    const auto dark = pixel(94, kSize / 2);
    EXPECT_EQ(dark[0], 0);
    EXPECT_EQ(dark[1], 0);
    EXPECT_EQ(dark[2], 0);
    const auto background = pixel(kSize / 2, kSize - 4);
    EXPECT_EQ(background[0], 0);
    EXPECT_EQ(background[1], 0);
    EXPECT_EQ(background[2], 0);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, SrgbTexelShowsAsTheSameValue) {
    // An sRGB texel goes in as linear light and comes out encoded again, so a
    // texel of 128 shows as 128.
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetEmissiveTexture(SolidSrgbTexture({128, 128, 128, 255}));
    material->SetEmissiveColor({1.0F, 1.0F, 1.0F});
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        material);

    const auto pixel = RenderAndRead(pipelines, queue, kSize / 2, kSize / 2);
    EXPECT_NEAR(pixel[0], 128, 1);
    EXPECT_NEAR(pixel[1], 128, 1);
    EXPECT_NEAR(pixel[2], 128, 1);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, ForwardPipelineDrawsTheSameUnlitFrameAsDeferred) {
    // With no lights both pipelines show only emissive light, the sky and the
    // post-processing they share, so their frames should match.
    Pipelines pipelines = MakePipelines();
    const auto& meshShader = pipelines.meshShader;
    const auto glowing =
        std::make_shared<Material>(gsl_lite::not_null{meshShader});
    glowing->SetEmissiveColor({0.2F, 0.6F, 1.0F});
    const auto textured =
        std::make_shared<Material>(gsl_lite::not_null{meshShader});
    textured->SetEmissiveTexture(SolidTexture({255, 128, 0, 255}));
    textured->SetEmissiveColor({1.0F, 0.5F, 1.0F});
    Mesh mesh(gsl_lite::not_null{glowing},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {-0.8F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        glowing);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.8F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        textured);
    // The shared sky and tone mapping passes must run in both frames.
    pipelines.postProcess->SetSky({.enabled = true});
    pipelines.postProcess->SetToneMapping({.op = ToneMapOperator::Reinhard});

    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const SceneView view{.camera = camera, .queue = queue};
    const auto frame = [](const auto& render) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
        render();
        glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
        glReadBuffer(GL_BACK);
        Image image(kSize * kSize * 4);
        glReadPixels(0, 0, kSize, kSize, GL_RGBA, GL_UNSIGNED_BYTE,
                     image.data());
        return image;
    };
    const Image deferredFrame =
        frame([&] { pipelines.deferred->Render(view, *pipelines.forward); });
    ASSERT_EQ(glGetError(), GL_NO_ERROR);
    const Image forwardFrame = frame([&] {
        pipelines.forward->Render(view, *pipelines.gBuffer,
                                  *pipelines.postProcess);
    });
    ASSERT_EQ(glGetError(), GL_NO_ERROR);

    std::size_t differing = 0;
    for (std::size_t pixel = 0; pixel < deferredFrame.size(); pixel += 4) {
        for (int channel = 0; channel < 3; ++channel) {
            if (std::abs(static_cast<int>(deferredFrame.at(pixel + channel)) -
                         static_cast<int>(forwardFrame.at(pixel + channel))) >
                2) {
                ++differing;
                break;
            }
        }
    }
    EXPECT_EQ(differing, 0U);
    const auto red = [](const Image& image, int x, int y) {
        return image.at(static_cast<std::size_t>((y * kSize + x) * 4));
    };
    // The forward frame drew the left cube, and the sky covers the top of
    // the screen.
    EXPECT_GT(red(forwardFrame, 34, kSize / 2), 0);
    EXPECT_GT(red(forwardFrame, 0, kSize - 1), 0);
    EXPECT_EQ(pipelines.forward->GetStatistics().meshesDrawn, 2U);
}

// A geometry-pass shader for a material: it writes its `tint` uniform,
// darkened by the distance to the camera, as emissive light, which shows with
// no lights at all. `vertexSource` is its vertex stage.
std::shared_ptr<Shader> TintGeometryShader(const std::string& vertexSource) {
    auto shader = std::make_shared<Shader>();
    shader->AddShader(vertexSource, ShaderType::Vertex);
    shader->AddShader(R"(#version 460 core
in vec3 fN;
in vec2 UV;
in vec4 Position;
in vec3 Tangent;
uniform vec3 cameraPosition;
uniform vec4 tint;
layout(location = 0) out vec4 fColor0;
layout(location = 1) out vec4 fColor1;
layout(location = 2) out vec4 fColor2;
layout(location = 3) out vec4 fColor3;
layout(location = 4) out vec4 fColor4;
void main() {
    fColor0 = Position;
    fColor1 = vec4(0.0, 0.0, 0.0, 1.0);
    fColor2 = vec4(normalize(fN), 1.0);
    fColor3 = vec4(0.0, 1.0, 0.0, 1.0);
    float near = clamp(1.0 - distance(Position.xyz, cameraPosition) / 10.0, 0.0, 1.0);
    fColor4 = vec4(tint.rgb * near, 1.0);
})",
                      ShaderType::Fragment);
    shader->Link();
    return shader;
}

TEST_F(OpenGLRender, MaterialsDrawWithTheirOwnGeometryPassShader) {
    // A material that names its own geometry-pass shader is drawn with it,
    // as a mesh and as a batch, with the camera's position and the material's
    // vectors set; the rest of the queue keeps the pass's shader.
    Pipelines pipelines = MakePipelines();
    const auto own =
        TintGeometryShader(ReadShaderSource("shaders/DSGeometryPass.vsh"));
    const auto& meshShader = pipelines.meshShader;
    const auto custom =
        std::make_shared<Material>(gsl_lite::not_null{meshShader});
    custom->SetGeometryPassShader(own);
    custom->SetVector("tint", {0.0F, 1.0F, 0.5F, 1.0F});
    custom->SetVector("tint", {1.0F, 0.5F, 0.0F, 1.0F});  // replaces
    EXPECT_EQ(custom->GetGeometryPassShader(), own);
    const auto plain =
        std::make_shared<Material>(gsl_lite::not_null{meshShader});
    plain->SetEmissiveColor({0.0F, 0.0F, 1.0F});
    EXPECT_EQ(plain->GetGeometryPassShader(), nullptr);
    Mesh mesh(gsl_lite::not_null{plain},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {-0.8F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        custom);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.8F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        plain);
    const std::array batched{
        Transform{.position = {0.0F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)}};
    const MeshBatch batch(
        mesh, gsl_lite::not_null{std::shared_ptr<const Material>(custom)},
        batched);
    queue.SubmitOpaqueBatch(batch);

    // The cube's near face is 2.65 from the camera at the origin: the tint at
    // 1 - 0.265 of its strength.
    const auto left = RenderAndRead(pipelines, queue, 34, kSize / 2);
    EXPECT_NEAR(Linear8(left[0]), 187, 3);
    EXPECT_NEAR(Linear8(left[1]), 94, 3);
    EXPECT_EQ(left[2], 0);
    const auto middle = RenderAndRead(pipelines, queue, kSize / 2, kSize / 2);
    EXPECT_NEAR(Linear8(middle[0]), 187, 3);
    EXPECT_NEAR(Linear8(middle[1]), 94, 3);
    const auto right = RenderAndRead(pipelines, queue, 94, kSize / 2);
    EXPECT_EQ(right[0], 0);
    EXPECT_EQ(right[1], 0);
    EXPECT_EQ(right[2], 255);
    EXPECT_EQ(pipelines.deferred->GetStatistics().meshesDrawn, 2U);
    EXPECT_EQ(pipelines.deferred->GetStatistics().batchesDrawn, 1U);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, MaterialVectorsDoNotCarryOverBetweenMaterials) {
    // Two materials share a geometry-pass shader and only one sets its tint.
    // The other draws with the shader's default tint of 0, black, even in
    // the frame after the tinted one has set the shader's uniform.
    Pipelines pipelines = MakePipelines();
    const auto own =
        TintGeometryShader(ReadShaderSource("shaders/DSGeometryPass.vsh"));
    const auto& meshShader = pipelines.meshShader;
    const auto tinted =
        std::make_shared<Material>(gsl_lite::not_null{meshShader});
    tinted->SetGeometryPassShader(own);
    tinted->SetVector("tint", {1.0F, 0.5F, 0.0F, 1.0F});
    const auto untinted =
        std::make_shared<Material>(gsl_lite::not_null{meshShader});
    untinted->SetGeometryPassShader(own);
    Mesh mesh(gsl_lite::not_null{tinted},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {-0.8F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        tinted);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.8F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        untinted);

    const auto left = RenderAndRead(pipelines, queue, 34, kSize / 2);
    EXPECT_NEAR(Linear8(left[0]), 187, 3);
    const auto right = RenderAndRead(pipelines, queue, 94, kSize / 2);
    EXPECT_EQ(right[0], 0);
    EXPECT_EQ(right[1], 0);
    EXPECT_EQ(right[2], 0);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, BatchesTheirShaderCannotInstanceAreNotDrawn) {
    // A geometry-pass shader without instance inputs still draws meshes, one
    // call each, but cannot draw a batch, and doesn't count it as drawn.
    Pipelines pipelines = MakePipelines();
    const auto own = TintGeometryShader(R"(#version 460 core
uniform mat4 gWorld;
uniform mat4 gVC;
uniform mat4 mRotate;
in vec3 s_vPosition;
in vec4 s_vNormal;
in vec2 s_vUV;
in vec3 s_vTangent;
out vec3 Tangent;
out vec2 UV;
out vec3 fN;
out vec4 Position;
void main() {
    Position = gWorld * vec4(s_vPosition, 1.0);
    gl_Position = gVC * Position;
    fN = (mRotate * vec4(s_vNormal.xyz, 0.0)).xyz;
    UV = s_vUV;
    Tangent = normalize((gWorld * vec4(s_vTangent, 0.0)).xyz);
})");
    const auto custom =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    custom->SetGeometryPassShader(own);
    custom->SetVector("tint", {1.0F, 0.5F, 0.0F, 1.0F});
    Mesh mesh(gsl_lite::not_null{custom},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {-0.8F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        custom);
    const std::array batched{
        Transform{.position = {0.8F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)}};
    const MeshBatch batch(
        mesh, gsl_lite::not_null{std::shared_ptr<const Material>(custom)},
        batched);
    queue.SubmitOpaqueBatch(batch);

    const auto drawn = RenderAndRead(pipelines, queue, 34, kSize / 2);
    EXPECT_NEAR(Linear8(drawn[0]), 187, 3);
    const auto skipped = RenderAndRead(pipelines, queue, 94, kSize / 2);
    EXPECT_EQ(skipped[0], 0);
    const RenderStatistics& statistics = pipelines.deferred->GetStatistics();
    EXPECT_EQ(statistics.meshesDrawn, 1U);
    EXPECT_EQ(statistics.batchesDrawn, 0U);
    EXPECT_EQ(statistics.batchInstancesDrawn, 0U);
    EXPECT_EQ(statistics.drawCalls, 1U);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, GroupsTheirShaderCannotInstanceAreNotDrawn) {
    // A geometry-pass shader that poses meshes with skinning.glsl but has its
    // own matrices compiles, and draws none of a group's instances rather than
    // all of them at the origin.
    Pipelines pipelines = MakePipelines();
    const auto own =
        TintGeometryShader(ExpandShaderIncludes(R"(#version 460 core
uniform mat4 gWorld;
uniform mat4 gVC;
uniform mat4 mRotate;
in vec3 s_vPosition;
in vec4 s_vNormal;
in vec2 s_vUV;
in vec3 s_vTangent;
#include "skinning.glsl"
out vec3 Tangent;
out vec2 UV;
out vec3 fN;
out vec4 Position;
void main() {
    vec3 normal = s_vNormal.xyz;
    vec3 tangent = s_vTangent;
    SkinNormalAndTangent(normal, tangent);
    Position = gWorld * vec4(SkinPosition(s_vPosition), 1.0);
    gl_Position = gVC * Position;
    fN = (mRotate * vec4(normal, 0.0)).xyz;
    UV = s_vUV;
    Tangent = normalize((gWorld * vec4(tangent, 0.0)).xyz);
})",
                                                "shaders"));
    const auto custom =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    custom->SetGeometryPassShader(own);
    custom->SetVector("tint", {1.0F, 0.5F, 0.0F, 1.0F});
    const Mesh mesh(gsl_lite::not_null{custom},
                    Asset("models/cube2x2x2.obj").string());
    const std::vector<std::shared_ptr<const Material>> materials{custom};
    InstanceGroup group(mesh, materials);
    group.Update(std::array{
        GroupInstance{.position = {0.8F, 0.0F, -3.0F}, .scale = 0.35F}});
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {-0.8F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        custom);
    queue.SubmitInstances(group, 0.0F);

    const auto drawn = RenderAndRead(pipelines, queue, 34, kSize / 2);
    EXPECT_NEAR(Linear8(drawn[0]), 187, 3);
    EXPECT_EQ(pipelines.deferred->GetStatistics().drawCalls, 1U);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, GroupsAreCulledTogetherButCountedApart) {
    // Three groups of different sizes, the last of them empty, and the first
    // submitted twice: each keeps its own counts, and the one culled for two
    // draws does not count its instances twice.
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    const Mesh mesh(gsl_lite::not_null{material},
                    Asset("models/cube2x2x2.obj").string());
    const std::vector<std::shared_ptr<const Material>> materials{material};
    InstanceGroup first(mesh, materials);
    InstanceGroup second(mesh, materials);
    InstanceGroup empty(mesh, materials);
    const auto at = [](float x, float z) {
        return GroupInstance{.position = {x, 0.0F, z}, .scale = 0.35F};
    };
    // One of the second's three stands behind the camera.
    first.Update(std::array{at(-0.8F, -3.0F)});
    second.Update(std::array{at(0.8F, -3.0F), at(0.8F, -4.0F), at(0.0F, 9.0F)});
    empty.Update({});
    RenderQueue queue;
    queue.SubmitInstances(first, 0.0F);
    queue.SubmitInstances(second, 0.0F);
    queue.SubmitInstances(empty, 0.0F);
    queue.SubmitInstances(first, 0.0F);
    RenderAndRead(pipelines, queue, kSize / 2, kSize / 2);

    const auto visible = [](const InstanceGroup& group) {
        std::vector<std::uint32_t> counts(group.GetLevelCount() + 1);
        glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
        glGetNamedBufferSubData(
            group.GetVisibleBuffer(), 0,
            static_cast<GLsizeiptr>(counts.size() * sizeof(std::uint32_t)),
            counts.data());
        std::uint32_t sum = 0;
        for (const std::uint32_t count : counts) sum += count;
        return sum;
    };
    EXPECT_EQ(visible(first), 1U);
    EXPECT_EQ(visible(second), 2U);
    EXPECT_EQ(visible(empty), 0U);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, AverageColorReadsTexturesWithoutMipmaps) {
    const std::array<std::uint8_t, 8> pixels{255, 0, 0, 255, 255, 255, 0, 255};
    GLuint id = 0;
    glCreateTextures(GL_TEXTURE_2D, 1, &id);
    glTextureStorage2D(id, 1, GL_SRGB8_ALPHA8, 2, 1);
    glTextureSubImage2D(id, 0, 0, 0, 2, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                        pixels.data());
    const std::optional<glm::vec3> average = Texture2D(id).AverageColor();
    ASSERT_TRUE(average);
    EXPECT_NEAR(average->r, 1.0F, 1e-4F);
    EXPECT_NEAR(average->g, 0.5F, 1e-4F);
    EXPECT_NEAR(average->b, 0.0F, 1e-4F);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, LightAboveOneSurvivesUntilToneMapping) {
    // An emissive color of 2 is stored as 2. An EV correction of -1 stop
    // (factor 1/2) brings it back to full brightness instead of the half a
    // clamped target gives.
    Pipelines pipelines = MakePipelines();
    const auto bright =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    bright->SetEmissiveColor({2.0F, 1.0F, 0.0F});
    Mesh mesh(gsl_lite::not_null{bright},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        bright);

    EXPECT_EQ(pipelines.postProcess->GetToneMapping().op,
              ToneMapOperator::None);
    EXPECT_EQ(pipelines.postProcess->GetToneMapping().exposure, 0.0F);
    const auto clamped = RenderAndRead(pipelines, queue, kSize / 2, kSize / 2);
    EXPECT_EQ(clamped[0], 255);
    EXPECT_EQ(clamped[1], 255);
    EXPECT_EQ(clamped[2], 0);

    pipelines.postProcess->SetToneMapping(
        {.op = ToneMapOperator::None, .exposure = -1.0F});
    const auto exposed = RenderAndRead(pipelines, queue, kSize / 2, kSize / 2);
    EXPECT_EQ(exposed[0], 255);
    EXPECT_NEAR(Linear8(exposed[1]), 128, 1);
    EXPECT_EQ(exposed[2], 0);
}

TEST_F(OpenGLRender, ToneMappingOperatorsCompressLight) {
    // Light of 1: Reinhard gives 1 / (1 + 1), the ACES fit about 0.80.
    Pipelines pipelines = MakePipelines();
    const auto white =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    white->SetEmissiveColor(glm::vec3(1.0F));
    Mesh mesh(gsl_lite::not_null{white},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        white);

    pipelines.postProcess->SetToneMapping({.op = ToneMapOperator::Reinhard});
    const auto reinhard = RenderAndRead(pipelines, queue, kSize / 2, kSize / 2);
    EXPECT_NEAR(Linear8(reinhard[0]), 128, 1);
    pipelines.postProcess->SetToneMapping({.op = ToneMapOperator::Aces});
    const auto aces = RenderAndRead(pipelines, queue, kSize / 2, kSize / 2);
    EXPECT_NEAR(Linear8(aces[0]), 205, 1);
    // The background stays black whatever the operator.
    const auto background = RenderAndRead(pipelines, queue, 2, 2);
    EXPECT_EQ(background[0], 0);
}

TEST_F(OpenGLRender, SkyFillsOnlyWhatNoSurfaceCovers) {
    // A plain cube with no lights stays black in front of the sky; the sky
    // shows around it, and the background is black again once it is off.
    Pipelines pipelines = MakePipelines();
    const auto plain =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    Mesh mesh(gsl_lite::not_null{plain},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        plain);

    EXPECT_FALSE(pipelines.postProcess->GetSky().enabled);
    const glm::vec3 blue{0.2F, 0.4F, 0.6F};
    pipelines.postProcess->SetSky(
        {.enabled = true, .zenith = blue, .horizon = blue, .ground = blue});
    const auto cube = RenderAndRead(pipelines, queue, kSize / 2, kSize / 2);
    EXPECT_EQ(cube[0], 0);
    EXPECT_EQ(cube[1], 0);
    EXPECT_EQ(cube[2], 0);
    const auto sky = RenderAndRead(pipelines, queue, 4, kSize - 4);
    EXPECT_NEAR(Linear8(sky[0]), 51, 1);
    EXPECT_NEAR(Linear8(sky[1]), 102, 1);
    EXPECT_NEAR(Linear8(sky[2]), 153, 1);

    pipelines.postProcess->SetSky({});
    const auto off = RenderAndRead(pipelines, queue, 4, kSize - 4);
    EXPECT_EQ(off[0], 0);
    EXPECT_EQ(off[1], 0);
    EXPECT_EQ(off[2], 0);
}

TEST_F(OpenGLRender, SkyBlendsToTheZenithAndShowsTheSun) {
    // The camera looks along -Z with a 60 degree field of view: the top row
    // looks about 30 degrees up, the middle at the horizon, the bottom down.
    Pipelines pipelines = MakePipelines();
    const RenderQueue queue;
    // The sun 10 degrees up straight ahead, 4 degrees wide: about 19 pixels
    // above the middle of the screen.
    const float up = glm::tan(glm::radians(10.0F));
    pipelines.postProcess->SetSky({.enabled = true,
                                   .zenith = {0.0F, 0.0F, 1.0F},
                                   .horizon = {1.0F, 0.0F, 0.0F},
                                   .ground = {0.0F, 1.0F, 0.0F},
                                   .sun = {.direction = {0.0F, up, -1.0F},
                                           .illuminance = 4.0_lx,
                                           .radiusDegrees = 4.0F}});
    const auto top = RenderAndRead(pipelines, queue, 4, kSize - 1);
    EXPECT_GT(Linear8(top[2]), 128);
    EXPECT_GT(top[2], top[0]);
    const auto horizon = RenderAndRead(pipelines, queue, 4, kSize / 2);
    EXPECT_GT(Linear8(horizon[0]), 200);
    EXPECT_LT(Linear8(horizon[2]), 60);
    const auto below = RenderAndRead(pipelines, queue, 4, 4);
    EXPECT_EQ(below[0], 0);
    EXPECT_EQ(below[1], 255);
    EXPECT_EQ(below[2], 0);
    const auto sun =
        RenderAndRead(pipelines, queue, kSize / 2, (kSize / 2) + 19);
    EXPECT_EQ(sun[0], 255);
    EXPECT_EQ(sun[1], 255);
    EXPECT_EQ(sun[2], 255);
    // Beside the sun at the same height there is only sky.
    const auto beside = RenderAndRead(pipelines, queue, 8, (kSize / 2) + 19);
    EXPECT_LT(Linear8(beside[1]), 30);

    // Below the horizon the ground hides the sun.
    auto sky = pipelines.postProcess->GetSky();
    sky.sun.direction = {0.0F, -up, -1.0F};
    pipelines.postProcess->SetSky(sky);
    const auto hidden =
        RenderAndRead(pipelines, queue, kSize / 2, (kSize / 2) - 19);
    EXPECT_EQ(hidden[0], 0);
    EXPECT_EQ(hidden[1], 255);
    EXPECT_EQ(hidden[2], 0);
}

// Every pixel of the window after one frame without lights.
Image RenderAndReadAll(Pipelines& pipelines, const RenderQueue& queue) {
    RenderAndRead(pipelines, queue, 0, 0);
    Image image(kSize * kSize * 4);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, kSize, kSize, GL_RGBA, GL_UNSIGNED_BYTE, image.data());
    return image;
}

TEST_F(OpenGLRender, AtmosphereDrawsWhatSkyRadianceComputes) {
    // A sunset seen toward the sun, dim enough that no pixel clips: the
    // shader and the CPU model agree pixel for pixel.
    Pipelines pipelines = MakePipelines();
    const RenderQueue queue;
    SkySettings sky{.enabled = true, .model = SkyModel::Atmosphere};
    sky.ground = {0.05F, 0.05F, 0.05F};
    sky.sun = {.direction = {0.3F, 0.03F, -1.0F}, .illuminance = 4.0_lx};
    pipelines.postProcess->SetSky(sky);
    const Image image = RenderAndReadAll(pipelines, queue);
    SaveImage("sky-sunset", image);
    const float tangent = glm::tan(glm::radians(30.0F));
    for (const auto [x, y] :
         {std::pair{8, 8}, std::pair{20, 60}, std::pair{64, 66},
          std::pair{100, 70}, std::pair{120, 120}}) {
        SCOPED_TRACE(testing::Message() << x << ", " << y);
        const float ndcX =
            ((static_cast<float>(x) + 0.5F) / kSize * 2.0F) - 1.0F;
        const float ndcY =
            ((static_cast<float>(y) + 0.5F) / kSize * 2.0F) - 1.0F;
        const glm::vec3 expected = glm::clamp(
            SkyRadiance(sky, {ndcX * tangent, ndcY * tangent, -1.0F}) * 255.0F,
            0.0F, 255.0F);
        const std::uint8_t* pixel = image.data() + ((y * kSize + x) * 4);
        EXPECT_NEAR(Linear8(pixel[0]), expected.r, 3.0F);
        EXPECT_NEAR(Linear8(pixel[1]), expected.g, 3.0F);
        EXPECT_NEAR(Linear8(pixel[2]), expected.b, 3.0F);
    }
}

TEST_F(OpenGLRender, SkyRadianceChunkComputesWhatSkyRadianceComputes) {
    // shaders/skyRadiance.glsl must agree with its C++ twin, which the CPU
    // tests check against physics: render the chunk's radiance for a spread
    // of directions into a float target and compare each value. Stars,
    // clouds and the discs stay out of the chunk's entry function, so the
    // settings below leave the stars and the clouds off.
    constexpr auto kFragment = R"(#version 460 core
#include "skyRadiance.glsl"
uniform vec3 rayDirection;
out vec4 fColor;
void main()
{
    vec3 seen;
    bool belowHorizon;
    fColor = vec4(SkyRadiance(normalize(rayDirection), seen, belowHorizon),
                  1.0);
})";
    auto shader = std::make_shared<Shader>();
    shader->AddShader(ReadShaderSource(Asset("shaders/fullscreen.vsh")),
                      ShaderType::Vertex);
    shader->AddShader(ExpandShaderIncludes(kFragment, Asset("shaders")),
                      ShaderType::Fragment);
    shader->Link();

    // A single float texel holds one direction's radiance at full precision.
    GLuint framebuffer = 0;
    glCreateFramebuffers(1, &framebuffer);
    GLuint texture = 0;
    glCreateTextures(GL_TEXTURE_2D, 1, &texture);
    glTextureStorage2D(texture, 1, GL_RGBA32F, 1, 1);
    glNamedFramebufferTexture(framebuffer, GL_COLOR_ATTACHMENT0, texture, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    ASSERT_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER),
              GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, 1, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    VertexArray vao;
    vao.Bind();

    // The chunk's uniforms, sent as PostProcess::DrawSky sends them.
    const auto setSky = [&shader](const SkySettings& sky) {
        const auto location = [&shader](const char* name) {
            return shader->GetUniformLocation(name);
        };
        const auto vector = [&location](const char* name, const glm::vec3& v) {
            glUniform3fv(location(name), 1, glm::value_ptr(v));
        };
        const auto number = [&location](const char* name, float value) {
            glUniform1f(location(name), value);
        };
        const auto cosRadius = [](float degrees) {
            return glm::cos(glm::radians(degrees));
        };
        glUniform1i(location("model"),
                    sky.model == SkyModel::Atmosphere ? 1 : 0);
        vector("zenithColor", sky.zenith);
        vector("horizonColor", sky.horizon);
        vector("groundColor", sky.ground);
        vector("glowColor", sky.glowColor);
        number("glowExponent", sky.glowExponent);
        vector("sunDirection", sky.sun.direction);
        vector("sunColor", sky.sun.color * sky.sun.illuminance.Get());
        number("sunCosRadius", cosRadius(sky.sun.radiusDegrees));
        vector("moonDirection", sky.moon.direction);
        vector("moonColor", sky.moon.color * sky.moon.illuminance.Get());
        number("moonCosRadius", cosRadius(sky.moon.radiusDegrees));
        const SkyAtmosphere& air = sky.atmosphere;
        number("planetRadius", air.planetRadiusKm);
        number("atmosphereRadius", air.planetRadiusKm + air.thicknessKm);
        number("viewerAltitude", air.viewerAltitudeKm);
        vector("rayleighScattering", air.rayleighScattering);
        number("rayleighScaleHeight", air.rayleighScaleHeightKm);
        number("mieScattering", air.mieScattering);
        number("mieExtinction", air.mieExtinction);
        number("mieScaleHeight", air.mieScaleHeightKm);
        number("mieAnisotropy", air.mieAnisotropy);
        vector("ozoneAbsorption", air.ozoneAbsorption);
        number("ozoneAltitude", air.ozoneAltitudeKm);
        number("ozoneHalfWidth", air.ozoneHalfWidthKm);
        vector("horizonGlow", sky.horizonGlow);
        number("horizonGlowHeight", sky.horizonGlowHeight);
    };

    shader->Use();

    // Up, along the horizon, toward and away from the sun, down through the
    // ground, and slanted.
    const std::array<glm::vec3, 7> directions{
        glm::vec3(0.0F, 1.0F, 0.0F),
        glm::vec3(1.0F, 0.0F, 0.0F),
        glm::vec3(0.3F, 0.03F, -1.0F),
        glm::vec3(-0.3F, 0.5F, 1.0F),
        glm::vec3(0.3F, -0.2F, -1.0F),
        glm::vec3(0.0F, -1.0F, 0.0F),
        glm::vec3(-0.6F, 0.4F, 0.5F),
    };

    SkySettings sky{.enabled = true, .model = SkyModel::Atmosphere};
    sky.ground = {0.05F, 0.05F, 0.05F};
    sky.sun = {.direction = {0.3F, 0.03F, -1.0F}, .illuminance = 4.0_lx};
    sky.moon = {.direction = {-0.5F, 0.4F, 0.7F}, .illuminance = 0.2_lx};
    sky.horizonGlow = {0.02F, 0.01F, 0.005F};
    for (const auto model : {SkyModel::Atmosphere, SkyModel::Gradient}) {
        SCOPED_TRACE(model == SkyModel::Atmosphere ? "atmosphere"
                                                   : "gradient");
        sky.model = model;
        if (model == SkyModel::Gradient)
            sky.glowColor = {0.3F, 0.15F, 0.05F};
        setSky(sky);
        for (const auto& ray : directions) {
            SCOPED_TRACE(testing::Message() << ray.x << ", " << ray.y << ", "
                                            << ray.z);
            glUniform3fv(shader->GetUniformLocation("rayDirection"), 1,
                         glm::value_ptr(ray));
            glDrawArrays(GL_TRIANGLES, 0, 3);
            std::array<float, 4> rgba{};
            glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, rgba.data());
            const glm::vec3 expected = SkyRadiance(sky, ray);
            for (int c = 0; c < 3; ++c) {
                // GPU and CPU run the same arithmetic in a different order,
                // with different exp, pow and sqrt and with FMA contraction:
                // a thousandth of the value, plus a floor of a ten-thousandth
                // of a nit for the dark directions, stays far below what an
                // 8-bit target can show.
                EXPECT_NEAR(rgba[c], expected[c],
                            1e-4F + 1e-3F * std::max(0.0F, expected[c]));
            }
        }
    }
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, PbrShaderComputesWhatPbrReflectanceComputes) {
    // shaders/pbr.glsl must agree with its C++ twin, which the CPU tests
    // check against physics: render the BRDF of many surfaces and angles into
    // a float target and compare each value.
    constexpr auto kFragment = R"(#version 460 core
#include "pbr.glsl"
uniform vec3 baseColor;
uniform float metallic;
uniform float roughness;
uniform vec3 normal;
uniform vec3 toViewer;
uniform vec3 toLight;
out vec4 fColor;
void main()
{
    fColor = vec4(PbrReflectance(PbrSurface(baseColor, metallic, roughness),
                                 normal, toViewer, toLight), 1.0);
})";
    auto shader = std::make_shared<Shader>();
    shader->AddShader(ReadShaderSource(Asset("shaders/fullscreen.vsh")),
                      ShaderType::Vertex);
    shader->AddShader(ExpandShaderIncludes(kFragment, Asset("shaders")),
                      ShaderType::Fragment);
    shader->Link();

    // A single float texel holds the BRDF of one case at full precision.
    GLuint framebuffer = 0;
    glCreateFramebuffers(1, &framebuffer);
    GLuint texture = 0;
    glCreateTextures(GL_TEXTURE_2D, 1, &texture);
    glTextureStorage2D(texture, 1, GL_RGBA32F, 1, 1);
    glNamedFramebufferTexture(framebuffer, GL_COLOR_ATTACHMENT0, texture, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    ASSERT_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER),
              GL_FRAMEBUFFER_COMPLETE);
    glViewport(0, 0, 1, 1);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    VertexArray vao;
    vao.Bind();

    const glm::vec3 baseColor{0.8F, 0.5F, 0.2F};
    const glm::vec3 normal{0.0F, 0.0F, 1.0F};
    // A unit direction from polar and azimuth degrees.
    const auto direction = [](float polarDegrees, float azimuthDegrees) {
        const float polar = glm::radians(polarDegrees);
        const float azimuth = glm::radians(azimuthDegrees);
        return glm::vec3(std::sin(polar) * std::cos(azimuth),
                         std::sin(polar) * std::sin(azimuth), std::cos(polar));
    };
    // The viewer and the light of each case, each as polar and azimuth
    // degrees; the last light is below the surface.
    const std::array<std::pair<glm::vec2, glm::vec2>, 5> anglePairs{
        std::pair{glm::vec2{0.0F, 0.0F}, glm::vec2{0.0F, 0.0F}},
        std::pair{glm::vec2{30.0F, 0.0F}, glm::vec2{45.0F, 180.0F}},
        std::pair{glm::vec2{60.0F, 0.0F}, glm::vec2{20.0F, 90.0F}},
        std::pair{glm::vec2{80.0F, 0.0F}, glm::vec2{70.0F, 180.0F}},
        std::pair{glm::vec2{45.0F, 0.0F}, glm::vec2{100.0F, 0.0F}}};

    shader->Use();
    for (const float metallic : {0.0F, 1.0F}) {
        for (const float roughness : {0.2F, 0.5F, 1.0F}) {
            for (const auto& [viewerDegrees, lightDegrees] : anglePairs) {
                SCOPED_TRACE(testing::Message()
                             << "metallic " << metallic << ", roughness "
                             << roughness << ", viewer " << viewerDegrees.x
                             << ", " << viewerDegrees.y << ", light "
                             << lightDegrees.x << ", " << lightDegrees.y);
                const glm::vec3 viewer =
                    direction(viewerDegrees.x, viewerDegrees.y);
                const glm::vec3 light =
                    direction(lightDegrees.x, lightDegrees.y);
                glUniform3fv(shader->GetUniformLocation("baseColor"), 1,
                             glm::value_ptr(baseColor));
                glUniform1f(shader->GetUniformLocation("metallic"), metallic);
                glUniform1f(shader->GetUniformLocation("roughness"), roughness);
                glUniform3fv(shader->GetUniformLocation("normal"), 1,
                             glm::value_ptr(normal));
                glUniform3fv(shader->GetUniformLocation("toViewer"), 1,
                             glm::value_ptr(viewer));
                glUniform3fv(shader->GetUniformLocation("toLight"), 1,
                             glm::value_ptr(light));
                glDrawArrays(GL_TRIANGLES, 0, 3);
                std::array<float, 4> rgba{};
                glReadPixels(0, 0, 1, 1, GL_RGBA, GL_FLOAT, rgba.data());
                const glm::vec3 expected =
                    PbrReflectance(PbrSurface{.baseColor = baseColor,
                                              .metallic = metallic,
                                              .roughness = roughness},
                                   normal, viewer, light);
                for (int c = 0; c < 3; ++c) {
                    EXPECT_NEAR(rgba[c], expected[c],
                                1e-3F * std::max(1.0F, expected[c]));
                }
            }
        }
    }
    glDeleteFramebuffers(1, &framebuffer);
    glDeleteTextures(1, &texture);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, StarsShowOnlyInADarkClearSky) {
    Pipelines pipelines = MakePipelines();
    const RenderQueue queue;
    const auto bright = [](const Image& image) {
        int count = 0;
        for (std::size_t i = 0; i < image.size(); i += 4) {
            count += image[i] > 60 ? 1 : 0;
        }
        return count;
    };
    SkySettings sky{.enabled = true, .model = SkyModel::Atmosphere};
    sky.sun = {.direction = {0.0F, -0.5F, -1.0F}, .illuminance = 20.0_lx};
    sky.stars = 2.0F;
    pipelines.postProcess->SetSky(sky);
    EXPECT_GT(bright(RenderAndReadAll(pipelines, queue)), 0);
    sky.cloudColor = glm::vec3(0.0F);
    sky.cloudCover = 1.0F;
    pipelines.postProcess->SetSky(sky);
    EXPECT_EQ(bright(RenderAndReadAll(pipelines, queue)), 0);
    // By day the sky hides them.
    sky.cloudCover = 0.0F;
    sky.sun.direction = {0.0F, 1.0F, -0.2F};
    pipelines.postProcess->SetSky(sky);
    const Image withStars = RenderAndReadAll(pipelines, queue);
    sky.stars = 0.0F;
    pipelines.postProcess->SetSky(sky);
    EXPECT_EQ(withStars, RenderAndReadAll(pipelines, queue));
}

TEST_F(OpenGLRender, BloomSpillsBrightLightOnlyWhenEnabled) {
    // A small cube glowing at 4 lights black pixels around it only with
    // bloom; a cube glowing below the threshold spills nothing.
    Pipelines pipelines = MakePipelines();
    const auto material = [&pipelines](float glow) {
        auto result = std::make_shared<Material>(
            gsl_lite::not_null{pipelines.meshShader});
        result->SetEmissiveColor(glm::vec3(glow));
        return result;
    };
    const auto bright = material(4.0F);
    const auto dim = material(0.5F);
    Mesh mesh(gsl_lite::not_null{bright},
              Asset("models/cube2x2x2.obj").string());
    const auto queueOf = [&mesh](const std::shared_ptr<Material>& glow) {
        RenderQueue queue;
        queue.SubmitOpaqueMesh(mesh,
                               Transform{.position = {0.0F, 0.0F, -3.0F},
                                         .scale = glm::vec3(0.08F)},
                               glow);
        return queue;
    };
    const RenderQueue brightQueue = queueOf(bright);
    const RenderQueue dimQueue = queueOf(dim);
    constexpr int kNear = (kSize / 2) + 12;

    EXPECT_EQ(pipelines.postProcess->GetBloom().strength, 0.0F);
    EXPECT_EQ(RenderAndRead(pipelines, brightQueue, kNear, kSize / 2)[0], 0);
    pipelines.postProcess->SetBloom({.strength = 1.0F});
    const auto near = RenderAndRead(pipelines, brightQueue, kNear, kSize / 2);
    EXPECT_GT(near[0], 8);
    // The cube itself stays saturated.
    EXPECT_EQ(RenderAndRead(pipelines, brightQueue, kSize / 2, kSize / 2)[0],
              255);
    EXPECT_EQ(RenderAndRead(pipelines, dimQueue, kNear, kSize / 2)[0], 0);
    // The smallest levels spread a trace of light over the whole frame, but
    // far corners stay much darker than pixels near the cube.
    EXPECT_LT(RenderAndRead(pipelines, brightQueue, 2, 2)[0] * 4, near[0]);
}

TEST_F(OpenGLRender, BloomLevelsHalveDownToTwoTexels) {
    const auto shader = [](const char* fragment) {
        return gsl_lite::not_null{LoadShader(
            "shaders/fullscreen.vsh", std::string("shaders/") + fragment)};
    };
    BloomPass bloom(shader("bloom_downsample.fsh"),
                    shader("bloom_upsample.fsh"));
    const auto source = SolidTexture({255, 255, 255, 255});
    // 128 gives 64, 32, 16, 8, 4 and 2.
    EXPECT_NE(
        bloom.Render(source->GetTextureID(), kSize, kSize, {.strength = 1.0F}),
        0U);
    EXPECT_EQ(bloom.GetLevelCount(), 6U);
    // 40 x 12 stops at 5 x 3: one more halving would leave 1 texel.
    EXPECT_NE(bloom.Render(source->GetTextureID(), 40, 12, {.strength = 1.0F}),
              0U);
    EXPECT_EQ(bloom.GetLevelCount(), 2U);
    // Too small for any level.
    EXPECT_EQ(bloom.Render(source->GetTextureID(), 3, 3, {.strength = 1.0F}),
              0U);
    EXPECT_EQ(bloom.GetLevelCount(), 0U);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

std::unique_ptr<ParticleSystem> MakeParticles(std::size_t count) {
    return std::make_unique<ParticleSystem>(
        gsl_lite::not_null{LoadShader("shaders/particle_update.vsh", "")},
        gsl_lite::not_null{LoadShader("shaders/particle.vsh",
                                      "shaders/particle.fsh",
                                      "shaders/particle.gsh")},
        count);
}

bool InBox(const glm::vec3& point, const glm::vec3& minimum,
           const glm::vec3& maximum) {
    return glm::all(glm::greaterThanEqual(point, minimum - 1e-5F)) &&
           glm::all(glm::lessThanEqual(point, maximum + 1e-5F));
}

TEST_F(OpenGLRender, ParticlesAreBornInTheirBoxAndFall) {
    auto system = MakeParticles(256);
    const ParticleEmitter emitter{.boxMin = {-1.0F, 0.0F, -1.0F},
                                  .boxMax = {1.0F, 2.0F, 1.0F},
                                  .velocity = {0.0F, -2.0F, 0.0F},
                                  .lifetime = 10.0F};
    system->SetEmitter(emitter);
    // The first update places every particle at a random age.
    system->Update(0.0F);
    const auto born = system->ReadParticles();
    ASSERT_EQ(born.size(), 256U);
    std::size_t distinctX = 0;
    for (const auto& particle : born) {
        EXPECT_TRUE(InBox(particle.position, emitter.boxMin, emitter.boxMax));
        EXPECT_EQ(particle.velocity, emitter.velocity);
        EXPECT_GE(particle.age, 0.0F);
        EXPECT_LT(particle.age, emitter.lifetime);
        EXPECT_EQ(particle.births, 1.0F);
        if (particle.position.x != born.front().position.x) ++distinctX;
    }
    EXPECT_GT(distinctX, 200U) << "positions should be spread, not equal";

    system->Update(0.1F);
    const auto moved = system->ReadParticles();
    for (std::size_t index = 0; index < moved.size(); ++index) {
        if (moved[index].births != 1.0F) continue;  // reborn at its end
        EXPECT_NEAR(moved[index].position.y, born[index].position.y - 0.2F,
                    1e-5F);
        EXPECT_EQ(moved[index].position.x, born[index].position.x);
        EXPECT_NEAR(moved[index].age, born[index].age + 0.1F, 1e-5F);
    }
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, ParticlesAreRebornAndFollowAcceleration) {
    auto system = MakeParticles(128);
    const ParticleEmitter emitter{.boxMin = glm::vec3(0.0F),
                                  .boxMax = glm::vec3(1.0F),
                                  .velocity = {1.0F, 0.0F, 0.0F},
                                  .velocityJitter = {0.0F, 0.0F, 0.5F},
                                  .acceleration = {0.0F, -10.0F, 0.0F},
                                  .lifetime = 0.5F};
    system->SetEmitter(emitter);
    system->Update(0.0F);
    system->Update(0.1F);
    for (const auto& particle : system->ReadParticles()) {
        if (particle.births == 1.0F) {
            EXPECT_NEAR(particle.velocity.y, -1.0F, 1e-5F);
        }
    }
    // A whole lifetime later every particle has been born again, in the box,
    // with the emitter's velocity and some sideways jitter.
    system->Update(0.5F);
    std::size_t jittered = 0;
    for (const auto& particle : system->ReadParticles()) {
        EXPECT_GE(particle.births, 2.0F);
        EXPECT_LT(particle.age, emitter.lifetime);
        EXPECT_LE(std::abs(particle.velocity.z), 0.5F + 1e-5F);
        if (particle.velocity.z != 0.0F) ++jittered;
    }
    EXPECT_GT(jittered, 100U);
    // Reset seeds the particles again on the next update.
    system->Reset();
    system->Update(0.0F);
    for (const auto& particle : system->ReadParticles()) {
        EXPECT_EQ(particle.births, 1.0F);
    }
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, ParticlesDrawAsQuadsOrStreaks) {
    auto system = MakeParticles(4);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    RenderTarget target;
    ASSERT_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER),
              GL_FRAMEBUFFER_COMPLETE);
    const auto draw = [&] {
        glClearColor(0, 0, 0, 1);
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
        system->Render(camera);
        glDisable(GL_BLEND);
        glDepthMask(GL_TRUE);
        return target.Read();
    };
    const auto red = [](const Image& image, int x, int y) {
        return image.at(static_cast<std::size_t>((y * kSize + x) * 4));
    };
    // Nothing is drawn before the first update.
    system->SetEmitter({.boxMin = {0.0F, 0.0F, -3.0F},
                        .boxMax = {0.0F, 0.0F, -3.0F},
                        .velocity = {1.0F, 0.0F, 0.0F},
                        .lifetime = 100.0F});
    system->SetLook({.color = {1.0F, 0.0F, 0.0F}, .width = 0.5F});
    EXPECT_EQ(red(draw(), kSize / 2, kSize / 2), 0);

    system->Update(0.0F);
    const Image square = draw();
    EXPECT_EQ(red(square, kSize / 2, kSize / 2), 255);
    EXPECT_EQ(red(square, kSize / 2 - 20, kSize / 2), 0);
    // Stretched, the quad trails back along the velocity (to the left).
    system->SetLook(
        {.color = {1.0F, 0.0F, 0.0F}, .width = 0.5F, .stretch = 1.0F});
    const Image streak = draw();
    EXPECT_EQ(red(streak, kSize / 2 - 20, kSize / 2), 255);
    EXPECT_EQ(red(streak, kSize / 2 + 20, kSize / 2), 0);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, DeferredPipelineDrawsQueuedParticles) {
    Pipelines pipelines = MakePipelines();
    auto system = MakeParticles(4);
    system->SetEmitter({.boxMin = {0.0F, 0.0F, -3.0F},
                        .boxMax = {0.0F, 0.0F, -3.0F},
                        .lifetime = 100.0F});
    system->SetLook({.color = {0.0F, 2.0F, 0.0F}, .width = 0.4F});
    system->Update(0.0F);
    RenderQueue queue;
    queue.SubmitParticles(*system);
    ASSERT_EQ(queue.GetParticles().size(), 1U);
    const auto center = RenderAndRead(pipelines, queue, kSize / 2, kSize / 2);
    EXPECT_EQ(center[0], 0);
    EXPECT_EQ(center[1], 255);
    EXPECT_EQ(RenderAndRead(pipelines, queue, 2, 2)[1], 0);
    queue.Clear();
    EXPECT_TRUE(queue.GetParticles().empty());
}

// Reads an RGBA16F texture back as floats.
std::vector<float> ReadFloatTexture(GLuint texture, int width, int height) {
    std::vector<float> texels(static_cast<std::size_t>(width * height * 4));
    glGetTextureImage(texture, 0, GL_RGBA, GL_FLOAT,
                      static_cast<GLsizei>(texels.size() * sizeof(float)),
                      texels.data());
    return texels;
}

std::size_t CountNonFinite(const std::vector<float>& values) {
    return static_cast<std::size_t>(std::ranges::count_if(
        values, [](float value) { return !std::isfinite(value); }));
}

TEST_F(OpenGLRender, SwitchedOffLightsLeaveTransparentMeshesFinite) {
    // A spot light switched off by pointing it at itself has no direction.
    // The forward pass must pass over it to the next one that gives light,
    // not normalize the zero direction into NaN.
    Pipelines pipelines = MakePipelines();
    const auto glass =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    Mesh mesh(gsl_lite::not_null{glass},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    queue.SubmitTransparentMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -3.0F}, .scale = glm::vec3(0.5F)},
        glass, 0.5F);
    std::array<SpotLight, 2> spots{
        SpotLight(0.0F, 2.0F, -3.0F, 0.0F, 0.0F, 0.0F, 0.0F, 2.0F, -3.0F,
                  30.0F, 0.0_cd),
        SpotLight(0.0F, 0.0F, -3.0F, 1.0F, 1.0F, 1.0F, 0.0F, 2.0F, -3.0F,
                  30.0F, 1.0_cd)};
    std::array<DirectionalLight, 2> directionals{
        DirectionalLight(0.0F, 0.0F, 0.0F, 1.0F, 1.0F, 1.0F, 1.0_lx),
        DirectionalLight(0.0F, -1.0F, -1.0F, 0.0F, 0.0F, 0.0F, 0.0_lx)};
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const SceneView view{.camera = camera,
                         .directionalLights = directionals,
                         .spotLights = spots,
                         .queue = queue};
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    pipelines.deferred->Render(view, *pipelines.forward);
    ASSERT_EQ(glGetError(), GL_NO_ERROR);
    const auto light =
        ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize, kSize);
    EXPECT_EQ(CountNonFinite(light), 0U);
}

TEST_F(OpenGLRender, PointLightAtKnownDistanceShowsTheExpectedPreExposedValue) {
    // A white point light of known candela on the cube's face normal lights
    // the face at a known distance: the deferred shader's math, pre-exposed
    // by the camera, and its fall-off with the square of the distance.
    Pipelines pipelines = MakePipelines();
    // Known solids and factors stand in for the material — a white rough
    // dielectric, a flat normal map — so the expected value is derivable.
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    material->SetMetallic(0.0F);
    material->SetRoughness(0.8F);
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    // The 2x2x2 cube scaled to 0.35 at -3 has its front face at z = -2.65.
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -3.0F}, .scale = glm::vec3(0.35F)},
        material);

    Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    // An EV100 of 1 halves the light: the test fails if the shader forgets
    // the camera's pre-exposure.
    camera.SetExposure(Exposure(1.0F));

    // The middle pixel's view ray from the camera at the origin meets the
    // face (2.65 away, normal +Z) at this point; the flat normal map tilts
    // the stored normal by a few thousandths of a radian, nothing at this
    // tolerance.
    const float tangent = glm::tan(glm::radians(30.0F));
    const float ndc = ((kSize / 2.0F + 0.5F) / kSize) * 2.0F - 1.0F;
    const glm::vec3 surface = glm::vec3(ndc * tangent, ndc * tangent, -1.0F) *
                              2.65F;
    const glm::vec3 normal{0.0F, 0.0F, 1.0F};
    constexpr float kIntensity = 4.0F;  // candela, white
    constexpr float kExposureScale = 0.5F;  // 2^(-EV100) at EV100 1

    // What DSPointLight.fsh computes for the light at `lightPos`, mirrored on
    // the CPU: the BRDF of PbrReflectance, over the square of the distance,
    // through the smooth window at the light's radius.
    const auto expected = [&](const glm::vec3& lightPos) {
        const PointLight light(lightPos.x, lightPos.y, lightPos.z, 1.0F, 1.0F,
                               1.0F, LuminousIntensity(kIntensity));
        const glm::vec3 toLight = lightPos - surface;
        const float distanceSquared = glm::dot(toLight, toLight);
        const float distance = std::sqrt(distanceSquared);
        const glm::vec3 L = toLight / distance;
        // The camera is at the origin, so the view direction is -surface.
        const glm::vec3 E = glm::normalize(-surface);
        const float ratio = std::clamp(distance / light.GetRadius(), 0.0F, 1.0F);
        const float window = std::pow(1.0F - std::pow(ratio, 4.0F), 2.0F);
        const glm::vec3 reflectance = PbrReflectance(
            PbrSurface{.baseColor = glm::vec3(1.0F), .metallic = 0.0F,
                       .roughness = 0.8F},
            normal, E, L);
        return reflectance.r * kIntensity * window * kExposureScale /
               distanceSquared;
    };

    const auto renderCenter = [&](const glm::vec3& lightPos) {
        std::array<PointLight, 1> lights{PointLight(lightPos.x, lightPos.y,
                                                    lightPos.z, 1.0F, 1.0F,
                                                    1.0F, 4.0_cd)};
        const SceneView view{.camera = camera,
                             .pointLights = lights,
                             .queue = queue};
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
        pipelines.deferred->Render(view, *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize,
                                kSize);
    };
    const std::size_t center =
        (static_cast<std::size_t>(kSize / 2) * kSize + kSize / 2) * 4;
    const std::size_t corner = 4 * kSize + 4;  // off the cube, no light

    const glm::vec3 oneMetrePos{0.0F, 0.0F, -1.65F};  // a metre off the face
    const auto oneMetre = renderCenter(oneMetrePos);
    EXPECT_NEAR(oneMetre[center], expected(oneMetrePos), 0.02F);
    EXPECT_EQ(oneMetre[corner], 0.0F);

    // Twice the distance quarters the light: the inverse-square law.
    const glm::vec3 twoMetresPos{0.0F, 0.0F, -0.65F};  // two metres off
    const auto twoMetres = renderCenter(twoMetresPos);
    EXPECT_NEAR(twoMetres[center], expected(twoMetresPos), 0.01F);
    EXPECT_NEAR(twoMetres[center] / oneMetre[center], 0.25F, 0.005F);
}

TEST_F(OpenGLRender, ForwardAndDeferredLightASurfaceAlike) {
    // Point, spot and directional light on the same surfaces: forward and
    // deferred compute the same BRDF and the same shadow attenuation (the
    // sun casts in both), so the cube reads the same up to G-buffer
    // precision, which the tolerance covers.
    Pipelines pipelines = MakePipelines();
    for (const float metallic : {0.0F, 1.0F}) {
        SCOPED_TRACE(metallic);
        const auto material = std::make_shared<Material>(
            gsl_lite::not_null{pipelines.meshShader});
        material->SetBaseColorTexture(SolidSrgbTexture({200, 120, 60, 255}));
        material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
        material->SetMetallic(metallic);
        material->SetRoughness(0.6F);
        Mesh mesh(gsl_lite::not_null{material},
                  Asset("models/cube2x2x2.obj").string());
        RenderQueue queue;
        queue.SubmitOpaqueMesh(mesh,
                               Transform{.position = {0.0F, 0.0F, -3.0F},
                                         .scale = glm::vec3(0.35F)},
                               material);
        std::array<PointLight, 1> points{
            PointLight(0.3F, 0.2F, -1.65F, 1.0F, 0.9F, 0.8F, 4.0_cd)};
        std::array<SpotLight, 1> spots{SpotLight(0.0F, 0.0F, -2.65F, 0.6F,
                                                 0.8F, 1.0F, -0.4F, 0.3F,
                                                 -1.2F, 40.0F, 6.0_cd)};
        std::array<DirectionalLight, 1> directionals{
            DirectionalLight(0.2F, -0.3F, -1.0F, 1.0F, 1.0F, 1.0F, 2.0_lx)};
        const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
        const SceneView view{.camera = camera,
                             .directionalLights = directionals,
                             .pointLights = points,
                             .spotLights = spots,
                             .queue = queue};
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pipelines.deferred->Render(view, *pipelines.forward);
        ASSERT_EQ(glGetError(), GL_NO_ERROR);
        const auto deferred = ReadFloatTexture(
            pipelines.gBuffer->GetLightTexture(), kSize, kSize);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pipelines.forward->Render(view, *pipelines.gBuffer,
                                  *pipelines.postProcess);
        ASSERT_EQ(glGetError(), GL_NO_ERROR);
        const auto forward = ReadFloatTexture(
            pipelines.gBuffer->GetLightTexture(), kSize, kSize);
        for (const int offset : {-6, 0, 6}) {
            const std::size_t pixel =
                (static_cast<std::size_t>(kSize / 2 + offset) * kSize +
                 kSize / 2 - offset) *
                4;
            for (std::size_t channel = 0; channel < 3; ++channel) {
                const float reference = forward[pixel + channel];
                EXPECT_GT(reference, 0.0F);
                EXPECT_NEAR(deferred[pixel + channel], reference,
                            0.015F * reference + 1e-4F)
                    << "pixel offset " << offset << ", channel " << channel;
            }
        }
    }
}

TEST_F(OpenGLRender, NormalMapTiltsTowardTheTextureAxes) {
    // OpenGL normal maps: red tilts the normal toward +U and green toward +V,
    // also where the texture is mirrored, as on the right quad.
    const auto model =
        std::filesystem::path(NEE_TEST_ARTIFACT_ROOT) / "mirrored-quads.obj";
    std::filesystem::create_directories(model.parent_path());
    std::ofstream(model) << "v -1.2 -0.5 0\nv -0.2 -0.5 0\n"
                            "v -0.2 0.5 0\nv -1.2 0.5 0\n"
                            "v 0.2 -0.5 0\nv 1.2 -0.5 0\n"
                            "v 1.2 0.5 0\nv 0.2 0.5 0\n"
                            "vt 0 0\nvt 1 0\nvt 1 1\nvt 0 1\n"
                            "vn 0 0 1\n"
                            "f 1/1/1 2/2/1 3/3/1 4/4/1\n"
                            "f 5/2/1 6/1/1 7/4/1 8/3/1\n";
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetRoughness(1.0F);
    const Mesh mesh(gsl_lite::not_null{material}, model.string());
    RenderQueue queue;
    queue.SubmitOpaqueMesh(mesh, Transform{.position = {0.0F, 0.0F, -3.0F}},
                           material);

    // The light at the center of each quad, left then right, in the deferred
    // and then the forward pipeline.
    const auto render = [&](const glm::vec3& towardLight) {
        std::array<DirectionalLight, 1> sun{
            DirectionalLight(-towardLight.x, -towardLight.y, -towardLight.z,
                             1.0F, 1.0F, 1.0F, 3.0_lx)};
        const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
        const SceneView view{
            .camera = camera, .directionalLights = sun, .queue = queue};
        std::array<float, 4> light{};
        for (const bool forward : {false, true}) {
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
            if (forward)
                pipelines.forward->Render(view, *pipelines.gBuffer,
                                          *pipelines.postProcess);
            else
                pipelines.deferred->Render(view, *pipelines.forward);
            const auto pixels = ReadFloatTexture(
                pipelines.gBuffer->GetLightTexture(), kSize, kSize);
            const std::size_t row = kSize / 2 * kSize;
            light.at(forward ? 2 : 0) = pixels[(row + 38) * 4];
            light.at(forward ? 3 : 1) = pixels[(row + 90) * 4];
        }
        return light;
    };

    struct Tilt {
        const char* name;
        std::array<std::uint8_t, 4> texel;
        // Where the tilted normal points on the left and on the right quad.
        glm::vec3 left;
        glm::vec3 right;
    };
    for (const Tilt& tilt :
         {Tilt{"green", {128, 218, 218, 255}, {0, 1, 1}, {0, 1, 1}},
          Tilt{"red", {218, 128, 218, 255}, {1, 0, 1}, {-1, 0, 1}}}) {
        material->SetNormalTexture(SolidTexture(tilt.texel));
        const glm::vec3 away{-1.0F, -1.0F, 1.0F};
        const auto leftFacing = render(tilt.left);
        const auto leftAway = render(tilt.left * away);
        const auto rightFacing = render(tilt.right);
        const auto rightAway = render(tilt.right * away);
        for (const std::size_t pipeline : {0U, 2U}) {
            SCOPED_TRACE(std::string(tilt.name) +
                         (pipeline == 0 ? ", deferred" : ", forward"));
            EXPECT_GT(leftFacing.at(pipeline), 0.5F);
            EXPECT_LT(leftAway.at(pipeline), 0.05F);
            EXPECT_GT(rightFacing.at(pipeline + 1), 0.5F);
            EXPECT_LT(rightAway.at(pipeline + 1), 0.05F);
        }
    }
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, DirectionalShadowsDarkenWhatTheOccluderBlocks) {
    // The sun's depth map darkens exactly what the occluder blocks: with
    // shadows off the occluder leaves no trace, with them on the blocked
    // patch is strictly darker, and the open wall does not move.
    Pipelines pipelines = MakePipelines();
    // A white rough dielectric for both meshes, so every lit wall texel
    // reads the same value whatever its position on the face.
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    material->SetMetallic(0.0F);
    material->SetRoughness(0.8F);
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    // Wall front face at z = -8, x, y in [-10, 10]; the occluder (0.35
    // cube at (-1, 0, -6.5)) sits between sun and wall. The wall's view
    // depth 8 lands wholly inside cascade 2's slice [3.162, 17.783] and
    // clear of every fade band, so the sampled pair is (2, 2) and the
    // attenuation comes from cascade 2 alone; the occluder's own depth
    // 6.15..6.85 sits inside the same slice, so its light-facing faces
    // reach the map unclipped.
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -8.5F},
                  .scale = glm::vec3(10.0F, 10.0F, 0.5F)},
        material);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {-1.0F, 0.0F, -6.5F},
                  .scale = glm::vec3(0.35F)},
        material);
    RenderQueue queueWithoutOccluder;
    queueWithoutOccluder.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -8.5F},
                  .scale = glm::vec3(10.0F, 10.0F, 0.5F)},
        material);

    // Sun along (1, 0, -1) shifts the occluder's silhouette onto the wall
    // as a shadow over x [-0.2, 1.2], y [-0.35, 0.35]: pixel (68, 64)
    // (wall x near 0.33, seven texels inside) sits within it, pixel
    // (126, 64) (x near 4.5, clear of its right edge) without.
    DirectionalLight sun(1.0F, 0.0F, -1.0F, 1.0F, 1.0F, 1.0F, 4.0_lx);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const std::size_t blocked =
        (static_cast<std::size_t>(kSize / 2) * kSize + 68) * 4;
    const std::size_t open =
        (static_cast<std::size_t>(kSize / 2) * kSize + 126) * 4;

    const auto render = [&](const RenderQueue& scene, bool shadowsOn) {
        sun.SetShadowsEnabled(shadowsOn);
        const std::array<DirectionalLight, 1> directionals{sun};
        const SceneView view{.camera = camera,
                             .directionalLights = directionals,
                             .queue = scene};
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pipelines.deferred->Render(view, *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize,
                                kSize);
    };
    const auto shadowsOff = render(queue, false);
    const auto shadowsOn = render(queue, true);
    // What the pipeline drew before shadows existed: the same wall, no
    // occluder, no shadow pass.
    const auto preShadows = render(queueWithoutOccluder, false);

    // Shadows off: the sun reaches both patches, and occluder plus shadow
    // machinery leave the image exactly as it was — not vacuous.
    ASSERT_GT(shadowsOff[blocked], 0.1F);
    ASSERT_GT(shadowsOff[open], 0.1F);
    EXPECT_NEAR(shadowsOff[blocked], preShadows[blocked], 1e-4F);
    // Shadows on: the blocked patch is at least half as bright, the open
    // wall — far from the shadow's edge — untouched.
    EXPECT_LT(shadowsOn[blocked], 0.5F * shadowsOff[blocked]);
    EXPECT_NEAR(shadowsOn[open], shadowsOff[open], 0.01F);
}

TEST_F(OpenGLRender, DirectionalShadowShowsWhatTheCpuReferenceComputes) {
    // The darkening test's scene with absolute expectations. The wall's
    // view depth 8 sits wholly inside cascade 2's slice, clear of every
    // fade band, so both pixels sample the pair (2, 2) and cascade 2
    // alone attenuates them. The map resolves the pixels' 3x3 PCF wholly
    // - the blocked pixel's window lies under the occluder, the open
    // pixel's reads only the wall - so attenuation is exactly 0 or 1:
    // DSDirectionalLight.fsh reduces to PbrReflectance * color *
    // intensity * exposureScale * attenuation. The CPU reference mirrors
    // that: the cascade selection below (the same arithmetic as
    // shadow.glsl's helper; the scene keeps the wall out of every band,
    // so a depth-3.5 probe pins the band branch instead), the BRDF from
    // Pbr.hpp (pinned against pbr.glsl by its twin test), geometry from
    // each pixel's own view ray.
    Pipelines pipelines = MakePipelines();
    // A white rough dielectric for both meshes, so every lit wall texel
    // reads the same value whatever its position on the face.
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    material->SetMetallic(0.0F);
    material->SetRoughness(0.8F);
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    // Wall and occluder exactly as the darkening test places them: the
    // wall's front face at z = -8, the 0.35 cube between sun and wall at
    // view depths 6.15..6.85, both wholly inside cascade 2's slice.
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -8.5F},
                  .scale = glm::vec3(10.0F, 10.0F, 0.5F)},
        material);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {-1.0F, 0.0F, -6.5F},
                  .scale = glm::vec3(0.35F)},
        material);

    // Shadows on via the DirectionalLight default — no SetShadowsEnabled
    // call appears, pinning the default. The camera's default exposure
    // makes the shader's exposureScale exactly 1.
    DirectionalLight sun(1.0F, 0.0F, -1.0F, 1.0F, 1.0F, 1.0F, 4.0_lx);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const std::size_t blocked =
        (static_cast<std::size_t>(kSize / 2) * kSize + 68) * 4;
    const std::size_t open =
        (static_cast<std::size_t>(kSize / 2) * kSize + 126) * 4;

    // The cascade selection the shader performs, mirrored here with the
    // same arithmetic as shadow.glsl's ShadowCascadeSelection: the splits
    // are view depths running geometrically from the near to the far
    // plane, and a view depth inside a boundary's fade band - 15% of each
    // neighbouring cascade's span - samples the pair straddling it instead
    // of the depth's own cascade.
    const float wallViewDepth = 8.0F;  // the wall's front face, z = -8
    const std::array<float, kDirectionalShadowCascades + 1> splits =
        CascadeSplitDepths(camera.GetZNear(), camera.GetZFar());
    constexpr float kFadeFraction = 0.15F;  // shadow.glsl's default band
    const auto selectCascades = [&](float viewDepth, int* low, int* high,
                                    float* weight) {
        int home = 0;
        for (int i = 1; i < kDirectionalShadowCascades; ++i) {
            if (viewDepth >= splits[i])
                home = i;
        }
        for (int j = 1; j < kDirectionalShadowCascades; ++j) {
            const float lowSpan = splits[j] - splits[j - 1];
            const float highSpan = splits[j + 1] - splits[j];
            const float bandLow = splits[j] - kFadeFraction * lowSpan;
            const float bandHigh = splits[j] + kFadeFraction * highSpan;
            if (viewDepth >= bandLow && viewDepth <= bandHigh) {
                *low = j - 1;
                *high = j;
                *weight = (viewDepth - bandLow) / (bandHigh - bandLow);
                return;
            }
        }
        *low = home;
        *high = home;
        *weight = 0.0F;
    };
    // Both wall pixels: depth 8 lies past the second boundary's band
    // [2.77, 5.36] and short of the third's [15.59, 30.12], so the pair
    // is cascade 2 alone and the weight is unused.
    int lowCascade = 0;
    int highCascade = 0;
    float fadeWeight = 0.0F;
    selectCascades(wallViewDepth, &lowCascade, &highCascade, &fadeWeight);
    ASSERT_EQ(lowCascade, 2);
    ASSERT_EQ(highCascade, 2);
    ASSERT_EQ(fadeWeight, 0.0F);
    // CPU-only probe: the scene keeps the wall out of every band, so the
    // band branch is pinned here instead - depth 3.5 sits inside the band
    // around s_2 = 3.16, on the pair (1, 2) with the weight partway
    // toward cascade 2.
    int probeLow = 0;
    int probeHigh = 0;
    float probeWeight = 0.0F;
    selectCascades(3.5F, &probeLow, &probeHigh, &probeWeight);
    ASSERT_EQ(probeLow, 1);
    ASSERT_EQ(probeHigh, 2);
    ASSERT_NEAR(probeWeight, 0.2817F, 1e-3F);

    // Why both pixels are analytically exact. The sun along (1, 0, -1)
    // shifts the occluder's silhouette onto the wall over x [-0.2, 1.2].
    // Pixel (68, 64) (wall x near 0.32) sits some 0.5 m inside the left
    // edge; cascade 2's 3x3 PCF window - one texel wide - lies wholly
    // under the occluder, and every tap reads a depth some 1.6 m nearer
    // the sun than the wall, far beyond shadow.glsl's bias: pcf = 0,
    // attenuation 0. Pixel (126, 64) (x near 4.51) sits 3.3 m clear of
    // the right edge; all taps read the wall's own depth, pcf = 1,
    // attenuation 1. The open pixel's radiance mirrors the shader: the
    // view ray through the pixel's centre reaches z = -8 at scale 8; the
    // camera sits at the origin, so the view direction is -surface and
    // the light direction negates the sun's.
    const float tangent = glm::tan(glm::radians(30.0F));
    const auto ndcAt = [](float pixel) {
        return ((pixel + 0.5F) / kSize) * 2.0F - 1.0F;
    };
    const glm::vec3 openSurface =
        glm::vec3(ndcAt(126.0F) * tangent, ndcAt(64.0F) * tangent, -1.0F) *
        wallViewDepth;
    const glm::vec3 normal{0.0F, 0.0F, 1.0F};
    const glm::vec3 toViewer = glm::normalize(-openSurface);
    const glm::vec3 toLight = glm::normalize(-glm::vec3(1.0F, 0.0F, -1.0F));
    const float expectedOpen =
        PbrReflectance(PbrSurface{.baseColor = glm::vec3(1.0F),
                                  .metallic = 0.0F,
                                  .roughness = 0.8F},
                       normal, toViewer, toLight)
                               .r *
        4.0F;  // the white sun's lux, at exposure scale 1, unshadowed

    const std::array<DirectionalLight, 1> directionals{sun};
    const SceneView view{.camera = camera,
                         .directionalLights = directionals,
                         .queue = queue};
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    pipelines.deferred->Render(view, *pipelines.forward);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
    const auto light =
        ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize, kSize);

    // Not vacuous: the reference is not trivially dark.
    ASSERT_GT(expectedOpen, 0.1F);
    // Fully shadowed: nothing but the zero emissive blit remains in the
    // light target.
    EXPECT_NEAR(light[blocked], 0.0F, 1e-4F);
    // Fully lit: the BRDF over the sun, to half-float precision.
    EXPECT_NEAR(light[open], expectedOpen, 0.01F);
}

TEST_F(OpenGLRender, ShadowDebugViewColorsCascadesAndBlacksOutShadows) {
    // The shadow debug view draws the scene with pure lighting: every
    // fragment carries the colour of the cascade covering it, multiplied by
    // the sun's attenuation. The wall's view depth 8 sits wholly inside
    // cascade 2's slice, clear of every fade band, so the open wall pixel
    // carries cascade 2's blue and the occluder's shadow drives the
    // blocked pixel to black. The grayscale depth dump this replaced fails
    // both: its pixels keep r == g == b, and the wall region - outside
    // cascade 0's map - sits at the map's clear depth.
    Pipelines pipelines = MakePipelines();
    // Wall and occluder exactly as the CPU reference test places them: the
    // wall's front face at z = -8, the 0.35 cube between sun and wall, the
    // same camera and sun.
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    material->SetMetallic(0.0F);
    material->SetRoughness(0.8F);
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -8.5F},
                  .scale = glm::vec3(10.0F, 10.0F, 0.5F)},
        material);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {-1.0F, 0.0F, -6.5F},
                  .scale = glm::vec3(0.35F)},
        material);

    DirectionalLight sun(1.0F, 0.0F, -1.0F, 1.0F, 1.0F, 1.0F, 4.0_lx);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const std::array<DirectionalLight, 1> directionals{sun};
    const SceneView view{.camera = camera,
                         .directionalLights = directionals,
                         .queue = queue};
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT);
    pipelines.deferred->RenderShadowDebug(view);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);

    // The two wall pixels the CPU reference test pins: (68, 64) sits wholly
    // under the occluder's shadow, (126, 64) some 3.3 m clear of it.
    const auto pixel = [](int x, int y) {
        std::array<std::uint8_t, 4> rgba{};
        glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
        return rgba;
    };
    const auto blocked = pixel(68, 64);
    const auto open = pixel(126, 64);
    // Open wall: cascade 2's blue, unshadowed - red and green stay far
    // below blue.
    EXPECT_GT(open[2], 150);
    EXPECT_LT(open[0], 60);
    EXPECT_LT(open[1], 60);
    // Blocked wall: the shadow drives every channel to black.
    EXPECT_LT(blocked[0], 10);
    EXPECT_LT(blocked[1], 10);
    EXPECT_LT(blocked[2], 10);
}

TEST_F(OpenGLRender, DirectionalShadowReachesPastTheOldFitRadiusClamp) {
    // The v1 single-map path clamped its orthographic box to
    // kShadowFitRadius (50 m) around the camera, so geometry beyond it fell
    // off the map and cast no shadow. The cascades fit each slice of the
    // camera frustum with no world-radius clamp, so distance stops costing
    // shadows: this scene puts the occluder well past the old clamp in
    // light space and checks its shadow still darkens the wall.
    Pipelines pipelines = MakePipelines();
    // A white rough dielectric for both meshes, so every lit wall texel
    // reads the same value whatever its position on the face.
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    material->SetMetallic(0.0F);
    material->SetRoughness(0.8F);
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    // Wall front face at z = -85 (view depth 85), x, y in [-30, 30]; the
    // occluder (6 m cube at (-5, 0, -80)) sits between sun and wall, its
    // whole body past the old 50 m clamp.
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -85.5F},
                  .scale = glm::vec3(30.0F, 30.0F, 0.5F)},
        material);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {-5.0F, 0.0F, -80.0F},
                  .scale = glm::vec3(3.0F)},
        material);

    // The occluder's light-space position, in the sun's view basis, pins
    // the premise: its x runs ~60 m off the camera's axis (and its depth
    // ~53 m along the aim), both past kShadowFitRadius, so the old clamped
    // box would have dropped it. Asserted so the test cannot silently
    // regress to a near occluder.
    const glm::vec3 aim = glm::normalize(glm::vec3(1.0F, 0.0F, -1.0F));
    const glm::vec3 lightRight =
        glm::normalize(glm::cross(aim, glm::vec3(0.0F, 1.0F, 0.0F)));
    const glm::vec3 occluderCenter{-5.0F, 0.0F, -80.0F};
    ASSERT_GT(std::abs(glm::dot(occluderCenter, lightRight)),
              kShadowFitRadius);

    // Sun along (1, 0, -1) shifts the occluder's silhouette onto the wall
    // as a shadow over x [-6, 6], y [-3, 3]: pixel (66, 64) (wall x near
    // 1.9) sits within it, pixel (90, 64) (x near 20.3, clear of its right
    // edge) without. The wall's view depth 85 lands wholly in cascade 3,
    // whose box covers the slice with no clamp.
    DirectionalLight sun(1.0F, 0.0F, -1.0F, 1.0F, 1.0F, 1.0F, 4.0_lx);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const std::size_t blocked =
        (static_cast<std::size_t>(kSize / 2) * kSize + 66) * 4;
    const std::size_t open =
        (static_cast<std::size_t>(kSize / 2) * kSize + 90) * 4;

    const auto render = [&](const RenderQueue& scene, bool shadowsOn) {
        sun.SetShadowsEnabled(shadowsOn);
        const std::array<DirectionalLight, 1> directionals{sun};
        const SceneView view{.camera = camera,
                             .directionalLights = directionals,
                             .queue = scene};
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pipelines.deferred->Render(view, *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize,
                                kSize);
    };
    const auto shadowsOff = render(queue, false);
    const auto shadowsOn = render(queue, true);

    // Shadows off: the sun reaches both patches, so the blocked pixel is
    // lit - not vacuous. Shadows on: the distant occluder's shadow darkens
    // the blocked patch, while the open wall - far from the shadow's edge -
    // does not move.
    ASSERT_GT(shadowsOff[blocked], 0.1F);
    ASSERT_GT(shadowsOff[open], 0.1F);
    EXPECT_LT(shadowsOn[blocked], 0.5F * shadowsOff[blocked]);
    EXPECT_NEAR(shadowsOn[open], shadowsOff[open], 0.01F);
}

TEST_F(OpenGLRender, SpotShadowsDarkenWhatTheOccluderBlocks) {
    // Mirroring the directional test: the spot's depth map darkens
    // exactly what the occluder blocks. Spot shadows ship off, so the
    // test turns them on; the off render shows the machinery leaving the
    // image untouched.
    Pipelines pipelines = MakePipelines();
    // A white rough dielectric for both meshes, so every lit wall texel
    // reads the same value whatever its position on the face.
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    material->SetMetallic(0.0F);
    material->SetRoughness(0.8F);
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    // Wall front face at z = -3.5, x, y in [-3, 3]; the occluder (0.35
    // cube at (0, 0, -2.5)) sits between lamp and wall.
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -4.0F},
                  .scale = glm::vec3(3.0F, 3.0F, 0.5F)},
        material);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -2.5F},
                  .scale = glm::vec3(0.35F)},
        material);
    RenderQueue queueWithoutOccluder;
    queueWithoutOccluder.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -4.0F},
                  .scale = glm::vec3(3.0F, 3.0F, 0.5F)},
        material);

    // The lamp at (-1.5, 0, -1) aims (1.5, 0, -2.5) at a 55-degree cutoff;
    // its rays shift the occluder's silhouette onto the wall to x in
    // [0.05, 2.5]: pixel (90, 64) (wall x near 0.84) sits deep inside the
    // shadow, pixel (40, 64) (x = -0.74) some 0.8 m clear of its left
    // edge. SpotLight moves but does not copy, so each render builds its
    // own.
    const auto makeLamp = [](bool shadowsOn) {
        SpotLight lamp(0.0F, 0.0F, -3.5F, 1.0F, 1.0F, 1.0F, -1.5F, 0.0F,
                       -1.0F, 55.0F, 30.0_cd);
        lamp.SetShadowsEnabled(shadowsOn);
        return lamp;
    };
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const std::size_t blocked =
        (static_cast<std::size_t>(kSize / 2) * kSize + 90) * 4;
    const std::size_t open =
        (static_cast<std::size_t>(kSize / 2) * kSize + 40) * 4;

    const auto render = [&](const RenderQueue& scene, bool shadowsOn) {
        const std::array<SpotLight, 1> spots{makeLamp(shadowsOn)};
        const SceneView view{.camera = camera,
                             .spotLights = spots,
                             .queue = scene};
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pipelines.deferred->Render(view, *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize,
                                kSize);
    };
    const auto shadowsOff = render(queue, false);
    const auto shadowsOn = render(queue, true);
    // What the pipeline drew before shadows existed: the same wall, no
    // occluder, no shadow pass.
    const auto preShadows = render(queueWithoutOccluder, false);

    // Shadows off: the lamp reaches both patches, and occluder plus shadow
    // machinery leave the image exactly as it was — not vacuous.
    ASSERT_GT(shadowsOff[blocked], 0.1F);
    ASSERT_GT(shadowsOff[open], 0.1F);
    EXPECT_NEAR(shadowsOff[blocked], preShadows[blocked], 1e-4F);
    // Shadows on: the blocked patch is at least half as bright, the open
    // wall — far from the shadow's edge — untouched.
    EXPECT_LT(shadowsOn[blocked], 0.5F * shadowsOff[blocked]);
    EXPECT_NEAR(shadowsOn[open], shadowsOff[open], 0.01F);
}

TEST_F(OpenGLRender, PointShadowsDarkenWhatTheOccluderBlocks) {
    // Mirroring the spot test: the point's cube depth map darkens exactly
    // what the occluder blocks. Point shadows ship off, so the test turns
    // them on; the off render shows the machinery leaving the image
    // untouched.
    Pipelines pipelines = MakePipelines();
    // A white rough dielectric for both meshes, so every lit wall texel
    // reads the same value whatever its position on the face.
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    material->SetMetallic(0.0F);
    material->SetRoughness(0.8F);
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    // Wall front face at z = -2.75, x, y in [-3, 3]; the occluder (0.35
    // cube at (0, 0, -2.2)) sits between lamp and wall.
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -3.25F},
                  .scale = glm::vec3(3.0F, 3.0F, 0.5F)},
        material);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -2.2F},
                  .scale = glm::vec3(0.35F)},
        material);
    RenderQueue queueWithoutOccluder;
    queueWithoutOccluder.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -3.25F},
                  .scale = glm::vec3(3.0F, 3.0F, 0.5F)},
        material);

    // The lamp at (-1.5, 0, -1), 12 cd, reaches about 84 m: the wall,
    // 1.8 to 3.1 m away, sits well inside the cube map's depth range. Its
    // rays shift the occluder's silhouette onto the wall to x in
    // [-0.2, 2.31]: pixel (105, 64) (wall x near 1.02) sits 1.2 m inside
    // the shadow, pixel (23, 64) (x = -1.02) 0.82 m clear of its left
    // edge. The occluded ray meets the occluder 1.5 m from the lamp and
    // the wall 3.1 m out: their cube-map depths differ by about 0.017,
    // ten times the bias. PointLight moves but does not copy, so each
    // render builds its own.
    const auto makeLamp = [](bool shadowsOn) {
        PointLight lamp(-1.5F, 0.0F, -1.0F, 1.0F, 1.0F, 1.0F, 12.0_cd);
        lamp.SetShadowsEnabled(shadowsOn);
        return lamp;
    };
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const std::size_t blocked =
        (static_cast<std::size_t>(kSize / 2) * kSize + 105) * 4;
    const std::size_t open =
        (static_cast<std::size_t>(kSize / 2) * kSize + 23) * 4;

    const auto render = [&](const RenderQueue& scene, bool shadowsOn) {
        const std::array<PointLight, 1> points{makeLamp(shadowsOn)};
        const SceneView view{.camera = camera,
                             .pointLights = points,
                             .queue = scene};
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pipelines.deferred->Render(view, *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize,
                                kSize);
    };
    const auto shadowsOff = render(queue, false);
    const auto shadowsOn = render(queue, true);
    // What the pipeline drew before shadows existed: the same wall, no
    // occluder, no shadow pass.
    const auto preShadows = render(queueWithoutOccluder, false);

    // Shadows off: the lamp reaches both patches, and occluder plus shadow
    // machinery leave the image exactly as it was — not vacuous.
    ASSERT_GT(shadowsOff[blocked], 0.1F);
    ASSERT_GT(shadowsOff[open], 0.1F);
    EXPECT_NEAR(shadowsOff[blocked], preShadows[blocked], 1e-4F);
    // Shadows on: the blocked patch is at least half as bright, the open
    // wall — far from the shadow's edge — untouched.
    EXPECT_LT(shadowsOn[blocked], 0.5F * shadowsOff[blocked]);
    EXPECT_NEAR(shadowsOn[open], shadowsOff[open], 0.01F);
}

TEST_F(OpenGLRender, ForwardShadowsDarkenWhatTheOccluderBlocks) {
    // The standalone forward pipeline's shadow array darkens exactly what
    // the occluder blocks, mirroring the deferred directional test: the
    // same wall scene through ForwardPipeline::Render, which owns its
    // shadow maps and refreshes the array from them.
    Pipelines pipelines = MakePipelines();
    // A white rough dielectric for both meshes, so every lit wall texel
    // reads the same value whatever its position on the face.
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    material->SetMetallic(0.0F);
    material->SetRoughness(0.8F);
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    // Wall front face at z = -8, x, y in [-10, 10]; the occluder (0.35
    // cube at (-1, 0, -6.5)) sits between sun and wall. The wall's view
    // depth 8 lands wholly inside cascade 2's slice [3.162, 17.783] and
    // clear of every fade band, so the sampled pair is (2, 2) and the
    // attenuation comes from cascade 2 alone.
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -8.5F},
                  .scale = glm::vec3(10.0F, 10.0F, 0.5F)},
        material);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {-1.0F, 0.0F, -6.5F},
                   .scale = glm::vec3(0.35F)},
        material);
    RenderQueue queueWithoutOccluder;
    queueWithoutOccluder.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -8.5F},
                  .scale = glm::vec3(10.0F, 10.0F, 0.5F)},
        material);

    // Sun along (1, 0, -1) shifts the occluder's silhouette onto the wall
    // exactly as in the deferred test: shadow over x [-0.2, 1.2],
    // y [-0.35, 0.35]. Pixel (68, 64) (wall x near 0.33, seven texels
    // inside) sits within it, pixel (126, 64) (x near 4.5, clear of its
    // right edge) without.
    DirectionalLight sun(1.0F, 0.0F, -1.0F, 1.0F, 1.0F, 1.0F, 4.0_lx);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const std::size_t blocked =
        (static_cast<std::size_t>(kSize / 2) * kSize + 68) * 4;
    const std::size_t open =
        (static_cast<std::size_t>(kSize / 2) * kSize + 126) * 4;

    const auto render = [&](const RenderQueue& scene, bool shadowsOn) {
        sun.SetShadowsEnabled(shadowsOn);
        const std::array<DirectionalLight, 1> directionals{sun};
        const SceneView view{.camera = camera,
                             .directionalLights = directionals,
                             .queue = scene};
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pipelines.forward->Render(view, *pipelines.gBuffer,
                                  *pipelines.postProcess);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize,
                                kSize);
    };
    const auto shadowsOff = render(queue, false);
    const auto shadowsOn = render(queue, true);
    // What the pipeline drew before shadows existed: the same wall, no
    // occluder, no shadow pass.
    const auto preShadows = render(queueWithoutOccluder, false);

    // Shadows off: the sun reaches both patches, and occluder plus shadow
    // machinery leave the image exactly as it was — not vacuous.
    ASSERT_GT(shadowsOff[blocked], 0.1F);
    ASSERT_GT(shadowsOff[open], 0.1F);
    EXPECT_NEAR(shadowsOff[blocked], preShadows[blocked], 1e-4F);
    // Shadows on: the blocked patch is at least half as bright, the open
    // wall — far from the shadow's edge — untouched.
    EXPECT_LT(shadowsOn[blocked], 0.5F * shadowsOff[blocked]);
    EXPECT_NEAR(shadowsOn[open], shadowsOff[open], 0.01F);
}

TEST_F(OpenGLRender, ForwardShadowsSurviveEveryMaterialTextureUnit) {
    // A material filling every texture unit the frame binds — the fixed
    // maps, every custom unit, the emissive map — while the sun casts
    // through the forward shadow array on unit 3. Material::Use()
    // rebinds them all per draw; the array's binding must survive, and so
    // must the material's maps.
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    // White base colour, flat normal, default metallic-roughness mask, a
    // green shadow mask on unit 3 (the shader reads that unit as its
    // 2D-array sampler, never this 2D binding), white occlusion.
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    material->SetShadowTexture(SolidTexture({0, 255, 0, 255}));
    material->SetOcclusionTexture(SolidTexture({255, 255, 255, 255}));
    material->SetMetallic(0.0F);
    material->SetRoughness(0.8F);
    // Every custom unit filled, plus a red emissive map under a white
    // factor: the emissive term adds red only.
    const auto custom = SolidTexture({255, 0, 255, 255});
    const GLuint emissiveUnit = material->GetEmissiveTextureUnit();
    for (GLuint unit = Material::kFirstCustomTextureUnit; unit < emissiveUnit;
         ++unit) {
        material->SetTexture(custom, unit);
    }
    material->SetEmissiveTexture(SolidTexture({255, 0, 0, 255}));
    material->SetEmissiveColor(glm::vec3(1.0F));
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    // The wall and the occluder, as in the directional shadow tests: the
    // wall's view depth 8 sits wholly inside cascade 2's slice, clear of
    // every fade band, so the blocked pixel's attenuation comes from
    // cascade 2 alone.
    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.0F, -8.5F},
                  .scale = glm::vec3(10.0F, 10.0F, 0.5F)},
        material);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {-1.0F, 0.0F, -6.5F},
                   .scale = glm::vec3(0.35F)},
        material);

    DirectionalLight sun(1.0F, 0.0F, -1.0F, 1.0F, 1.0F, 1.0F, 4.0_lx);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const std::size_t blocked =
        (static_cast<std::size_t>(kSize / 2) * kSize + 68) * 4;
    const std::size_t open =
        (static_cast<std::size_t>(kSize / 2) * kSize + 126) * 4;

    const auto render = [&](bool shadowsOn) {
        sun.SetShadowsEnabled(shadowsOn);
        const std::array<DirectionalLight, 1> directionals{sun};
        const SceneView view{.camera = camera,
                             .directionalLights = directionals,
                             .queue = queue};
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pipelines.forward->Render(view, *pipelines.gBuffer,
                                  *pipelines.postProcess);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize,
                                kSize);
    };
    const auto shadowsOff = render(false);
    const auto shadowsOn = render(true);

    // The sun reaches both wall patches: the checks below are not
    // vacuous.
    ASSERT_GT(shadowsOff[blocked], 0.1F);
    ASSERT_GT(shadowsOff[open], 0.1F);
    // The material's maps survive: the white base colour lights the wall
    // evenly (the green mask tints nothing), the red emissive adds red.
    EXPECT_NEAR(shadowsOff[open + 1], shadowsOff[open + 2], 1e-3F);
    EXPECT_GT(shadowsOff[open], shadowsOff[open + 1] + 0.05F);
    EXPECT_GT(shadowsOff[open], shadowsOff[open + 2] + 0.05F);
    // The array survived every per-draw rebinding: the blocked patch
    // darkens, the open wall does not move. The checks read green — the
    // emissive red would only dilute a red ratio.
    EXPECT_LT(shadowsOn[blocked + 1], 0.5F * shadowsOff[blocked + 1]);
    EXPECT_NEAR(shadowsOn[open + 1], shadowsOff[open + 1], 0.01F);
}

TEST_F(OpenGLRender, ForwardAndDeferredAgreeWithEveryShadowKind) {
    // The parity test's scene with every light's shadows on: the forward
    // array's spot and point-face layers must attenuate exactly what the
    // deferred passes' own maps do — both paths share ShadowPass's maps
    // and matrices.
    Pipelines pipelines = MakePipelines();
    for (const float metallic : {0.0F, 1.0F}) {
        SCOPED_TRACE(metallic);
        const auto material = std::make_shared<Material>(
            gsl_lite::not_null{pipelines.meshShader});
        material->SetBaseColorTexture(SolidSrgbTexture({200, 120, 60, 255}));
        material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
        material->SetMetallic(metallic);
        material->SetRoughness(0.6F);
        Mesh mesh(gsl_lite::not_null{material},
                  Asset("models/cube2x2x2.obj").string());
        RenderQueue queue;
        queue.SubmitOpaqueMesh(mesh,
                               Transform{.position = {0.0F, 0.0F, -3.0F},
                                         .scale = glm::vec3(0.35F)},
                               material);
        // Spot and point shadows ship off; the test turns them on. The
        // lights move but do not copy, so each render builds its own.
        const auto makePoint = [] {
            PointLight point(0.3F, 0.2F, -1.65F, 1.0F, 0.9F, 0.8F, 4.0_cd);
            point.SetShadowsEnabled(true);
            return point;
        };
        const auto makeSpot = [] {
            SpotLight spot(0.0F, 0.0F, -2.65F, 0.6F, 0.8F, 1.0F, -0.4F, 0.3F,
                           -1.2F, 40.0F, 6.0_cd);
            spot.SetShadowsEnabled(true);
            return spot;
        };
        std::array<PointLight, 1> points{makePoint()};
        std::array<SpotLight, 1> spots{makeSpot()};
        std::array<DirectionalLight, 1> directionals{
            DirectionalLight(0.2F, -0.3F, -1.0F, 1.0F, 1.0F, 1.0F, 2.0_lx)};
        const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
        const SceneView view{.camera = camera,
                             .directionalLights = directionals,
                             .pointLights = points,
                             .spotLights = spots,
                             .queue = queue};
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pipelines.deferred->Render(view, *pipelines.forward);
        ASSERT_EQ(glGetError(), GL_NO_ERROR);
        const auto deferred = ReadFloatTexture(
            pipelines.gBuffer->GetLightTexture(), kSize, kSize);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pipelines.forward->Render(view, *pipelines.gBuffer,
                                  *pipelines.postProcess);
        ASSERT_EQ(glGetError(), GL_NO_ERROR);
        const auto forward = ReadFloatTexture(
            pipelines.gBuffer->GetLightTexture(), kSize, kSize);
        for (const int offset : {-6, 0, 6}) {
            const std::size_t pixel =
                (static_cast<std::size_t>(kSize / 2 + offset) * kSize +
                 kSize / 2 - offset) *
                4;
            for (std::size_t channel = 0; channel < 3; ++channel) {
                const float reference = forward[pixel + channel];
                EXPECT_GT(reference, 0.0F);
                EXPECT_NEAR(deferred[pixel + channel], reference,
                            0.015F * reference + 1e-4F)
                    << "pixel offset " << offset << ", channel " << channel;
            }
        }
    }
}

TEST_F(OpenGLRender, ShadowResolutionChangesBetweenFrames) {
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    material->SetMetallic(0.0F);
    material->SetRoughness(0.8F);
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    // The wall, occluder and lamp of PointShadowsDarkenWhatTheOccluderBlocks,
    // with a spot light beside the lamp.
    RenderQueue queue;
    queue.SubmitOpaqueMesh(mesh,
                           Transform{.position = {0.0F, 0.0F, -3.25F},
                                     .scale = glm::vec3(3.0F, 3.0F, 0.5F)},
                           material);
    queue.SubmitOpaqueMesh(mesh,
                           Transform{.position = {0.0F, 0.0F, -2.2F},
                                     .scale = glm::vec3(0.35F)},
                           material);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    // The light on a wall pixel behind the occluder, as {deferred, forward}.
    const auto blockedLight = [&](bool pointOn, bool spotOn, bool shadowsOn) {
        std::array<PointLight, 1> points{
            PointLight(-1.5F, 0.0F, -1.0F, 1.0F, 1.0F, 1.0F,
                       LuminousIntensity(pointOn ? 12.0F : 0.0F))};
        std::array<SpotLight, 1> spots{
            SpotLight(1.02F, 0.0F, -2.75F, 1.0F, 1.0F, 1.0F, -1.5F, 0.0F,
                      -1.0F, 40.0F,
                      LuminousIntensity(spotOn ? 12.0F : 0.0F))};
        points[0].SetShadowsEnabled(shadowsOn);
        spots[0].SetShadowsEnabled(shadowsOn);
        const SceneView view{.camera = camera,
                             .pointLights = points,
                             .spotLights = spots,
                             .queue = queue};
        const auto read = [&] {
            EXPECT_EQ(glGetError(), GL_NO_ERROR);
            return ReadFloatTexture(pipelines.gBuffer->GetLightTexture(),
                                    kSize,
                                    kSize)[(kSize / 2 * kSize + 105) * 4];
        };
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pipelines.deferred->Render(view, *pipelines.forward);
        const float deferred = read();
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        pipelines.forward->Render(view, *pipelines.gBuffer,
                                  *pipelines.postProcess);
        return std::array{deferred, read()};
    };

    const auto unshadowedPoint = blockedLight(true, false, false);
    const auto unshadowedSpot = blockedLight(false, true, false);
    for (const float light : {unshadowedPoint[0], unshadowedPoint[1],
                              unshadowedSpot[0], unshadowedSpot[1]})
        ASSERT_GT(light, 0.01F);
    // The third asks for cube faces larger than the 2D maps.
    for (const ShadowSettings& shadows :
         {ShadowSettings{}, ShadowSettings{.pointResolution = 256},
          ShadowSettings{.resolution = 512, .pointResolution = 1024},
          ShadowSettings{.resolution = 2048, .pointResolution = 512}}) {
        SCOPED_TRACE(shadows.resolution);
        pipelines.deferred->SetShadows(shadows);
        pipelines.forward->SetShadows(shadows);
        // Nothing may still use the maps the change dropped.
        blockedLight(true, true, false);
        const auto point = blockedLight(true, false, true);
        const auto spot = blockedLight(false, true, true);
        for (std::size_t pipeline = 0; pipeline < 2; ++pipeline) {
            SCOPED_TRACE(pipeline == 0 ? "deferred" : "forward");
            EXPECT_LT(point[pipeline], 0.5F * unshadowedPoint[pipeline]);
            EXPECT_LT(spot[pipeline], 0.5F * unshadowedSpot[pipeline]);
        }
    }
}

TEST_F(OpenGLRender, SunlitSkyStaysFiniteInTheHalfFloatTarget) {
    // The demo's daylight sky: the atmosphere lit by a 100,000 lx sun, the
    // camera pre-exposing at EV100 14. Every texel of the half-float light
    // target — the scattered air and the sun's own disc — stays finite.
    Pipelines pipelines = MakePipelines();
    const RenderQueue queue;
    SkySettings sky{.enabled = true, .model = SkyModel::Atmosphere};
    // The sun 26.6 degrees up straight ahead, its disc in view.
    sky.sun = {.direction = {0.0F, 0.5F, -1.0F},
               .illuminance = 100000.0_lx,
               .radiusDegrees = 4.0F};
    pipelines.postProcess->SetSky(sky);
    Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    camera.SetExposure(Exposure(14.0F));  // the demo's daylight exposure
    const SceneView view{.camera = camera, .queue = queue};
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT);
    pipelines.deferred->Render(view, *pipelines.forward);
    ASSERT_EQ(glGetError(), GL_NO_ERROR);
    const auto light =
        ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize, kSize);
    // The sky drew something, and nothing overflowed the target: unpre-exposed,
    // the disc's 100,000 would not fit a half float.
    EXPECT_EQ(CountNonFinite(light), 0U);
    EXPECT_GT(*std::ranges::max_element(light), 0.0F);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, BloomIgnoresNonFiniteLight) {
    // One NaN and one infinite texel must not spread over the bloom levels.
    constexpr int kSide = 64;
    std::vector<float> texels(static_cast<std::size_t>(kSide * kSide * 4),
                              0.0F);
    const auto set = [&texels](int x, int y, float value) {
        for (int channel = 0; channel < 3; ++channel) {
            texels[static_cast<std::size_t>((y * kSide + x) * 4 + channel)] =
                value;
        }
    };
    set(10, 10, std::numeric_limits<float>::quiet_NaN());
    set(40, 40, std::numeric_limits<float>::infinity());
    set(20, 50, 8.0F);  // finite light, which should still bloom
    GLuint source = 0;
    glCreateTextures(GL_TEXTURE_2D, 1, &source);
    glTextureStorage2D(source, 1, GL_RGBA16F, kSide, kSide);
    glTextureSubImage2D(source, 0, 0, 0, kSide, kSide, GL_RGBA, GL_FLOAT,
                        texels.data());
    glTextureParameteri(source, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTextureParameteri(source, GL_TEXTURE_MAG_FILTER, GL_LINEAR);

    const auto shader = [](const char* fragment) {
        return gsl_lite::not_null{LoadShader(
            "shaders/fullscreen.vsh", std::string("shaders/") + fragment)};
    };
    BloomPass bloom(shader("bloom_downsample.fsh"),
                    shader("bloom_upsample.fsh"));
    const GLuint result =
        bloom.Render(source, kSide, kSide, {.strength = 1.0F});
    ASSERT_NE(result, 0U);
    const auto bloomed = ReadFloatTexture(result, kSide / 2, kSide / 2);
    EXPECT_EQ(CountNonFinite(bloomed), 0U);
    EXPECT_GT(*std::ranges::max_element(bloomed), 0.0F);
    glDeleteTextures(1, &source);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, MeshBoundsHoldTheModel) {
    const auto shader =
        LoadShader("shaders/DSGeometryPass.vsh", "shaders/DSGeometryPass.fsh");
    auto material = std::make_shared<Material>(gsl_lite::not_null{shader});
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    EXPECT_EQ(mesh.GetBounds().min, glm::vec3(-1.0F));
    EXPECT_EQ(mesh.GetBounds().max, glm::vec3(1.0F));
}

TEST_F(OpenGLRender, MeshBuiltFromModelDataRendersLikeThePathConstructor) {
    // The path constructor lifts LoadModelData out and hands the imported
    // data to the ModelData constructor, so both must build the same mesh:
    // the same bounds, the same counts and the same image. The diagnostic
    // fragment consumes every geometry attribute, so any difference in the
    // uploaded buffers shows up as a pixel difference.
    constexpr auto fragment = R"(#version 460 core
        in vec3 fN;
        in vec3 Tangent;
        in vec2 UV;
        out vec4 color;
        void main() {
            color = vec4(vec3(0.15) + 0.2 * abs(normalize(fN)) +
                         0.2 * abs(normalize(Tangent)) + vec3(0.2 * UV, 0.0),
                         1.0);
        })";
    auto shader = std::make_shared<Shader>();
    shader->AddShader(ReadShaderSource(Asset("shaders/vertexShader.vsh")),
                      ShaderType::Vertex);
    shader->AddShader(fragment, ShaderType::Fragment);
    shader->Link();
    auto material = std::make_shared<Material>(gsl_lite::not_null{shader});
    const auto path = Asset("models/cube2x2x2.obj").string();
    const Mesh fromPath(gsl_lite::not_null{material}, path);
    const Mesh fromData(gsl_lite::not_null{material}, LoadModelData(path));

    EXPECT_EQ(fromData.GetNumVerts(), fromPath.GetNumVerts());
    EXPECT_EQ(fromData.GetNumFaces(), fromPath.GetNumFaces());
    EXPECT_EQ(fromData.GetBounds().min, fromPath.GetBounds().min);
    EXPECT_EQ(fromData.GetBounds().max, fromPath.GetBounds().max);

    RenderTarget target;
    ASSERT_EQ(glCheckFramebufferStatus(GL_FRAMEBUFFER),
              GL_FRAMEBUFFER_COMPLETE);
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    glClearColor(0, 0, 0, 1);
    shader->Use();
    const auto projection =
        glm::orthoRH_NO(-2.0F, 2.0F, -2.0F, 2.0F, 0.1F, 10.0F);
    glUniformMatrix4fv(shader->GetUniformLocation("gVC"), 1, GL_FALSE,
                       glm::value_ptr(projection));
    const auto bindings = MeshShaderBindings::FromShader(*shader);
    const Transform transform{.position = {0.0F, 0.0F, -2.0F}};

    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    fromPath.Draw(transform, *material, bindings);
    const Image pathImage = target.Read();
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    fromData.Draw(transform, *material, bindings);
    const Image dataImage = target.Read();
    EXPECT_EQ(glGetError(), GL_NO_ERROR);

    std::size_t covered = 0;
    int largestDifference = 0;
    for (std::size_t pixel = 0; pixel < pathImage.size(); pixel += 4) {
        if (pathImage[pixel] + pathImage[pixel + 1] + pathImage[pixel + 2] >
            0)
            ++covered;
        for (std::size_t channel = 0; channel < 3; ++channel)
            largestDifference =
                std::max(largestDifference,
                         std::abs(int(pathImage[pixel + channel]) -
                                  int(dataImage[pixel + channel])));
    }
    EXPECT_GT(covered, 100U) << "The cube must be visible.";
    EXPECT_LE(largestDifference, 1);
    if (largestDifference > 1 || covered <= 100) {
        SaveImage("mesh-path-constructor", pathImage);
        SaveImage("mesh-model-data-constructor", dataImage);
    }
}

TEST_F(OpenGLRender, MeshBatchDrawsLikeTheSameInstancesOneByOne) {
    // Lit by an emissive color only, so only geometry decides the image.
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetEmissiveColor({0.3F, 0.7F, 0.9F});
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    const std::array transforms{
        Transform{.position = {-0.8F, -0.2F, -3.0F},
                  .rotationDegrees = {15.0F, 30.0F, 10.0F},
                  .scale = {0.35F, 0.45F, 0.3F}},
        Transform{.position = {0.8F, 0.3F, -4.0F},
                  .rotationDegrees = {-10.0F, -20.0F, 15.0F},
                  .scale = {0.4F, 0.3F, 0.45F}},
        Transform{.position = {0.0F, -0.6F, -3.5F}, .scale = glm::vec3(0.25F)}};
    const MeshBatch batch(mesh, gsl_lite::not_null{material}, transforms);
    EXPECT_EQ(batch.GetCount(), transforms.size());
    EXPECT_FALSE(batch.GetBounds().IsEmpty());

    const auto image = [&](const RenderQueue& queue) {
        std::vector<std::uint8_t> pixels;
        for (int y = 0; y < kSize; y += 4)
            for (int x = 0; x < kSize; x += 4)
                pixels.push_back(RenderAndRead(pipelines, queue, x, y)[1]);
        return pixels;
    };
    RenderQueue individual;
    for (const Transform& transform : transforms)
        individual.SubmitOpaqueMesh(mesh, transform, material);
    RenderQueue batched;
    batched.SubmitOpaqueBatch(batch);
    const auto expected = image(individual);
    const auto actual = image(batched);
    ASSERT_EQ(expected.size(), actual.size());
    std::size_t covered = 0;
    for (std::size_t index = 0; index < expected.size(); ++index) {
        EXPECT_NEAR(expected[index], actual[index], 1) << "sample " << index;
        covered += actual[index] > 0 ? 1 : 0;
    }
    EXPECT_GT(covered, 10U);
    EXPECT_EQ(pipelines.deferred->GetStatistics().batchesDrawn, 1U);
    EXPECT_EQ(pipelines.deferred->GetStatistics().batchInstancesDrawn, 3U);
    EXPECT_EQ(pipelines.deferred->GetStatistics().drawCalls, 1U);
}

TEST_F(OpenGLRender, WorkerBuiltMeshBatchMatchesTheDirectOne) {
    const Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    const Mesh mesh(gsl_lite::not_null{material},
                    Asset("models/cube2x2x2.obj").string());
    const std::array transforms{
        Transform{.position = {-0.8F, -0.2F, -3.0F},
                  .rotationDegrees = {15.0F, 30.0F, 10.0F},
                  .scale = {0.35F, 0.45F, 0.3F}},
        Transform{.position = {0.8F, 0.3F, -4.0F}, .scale = glm::vec3(0.4F)}};
    MeshBatchData data;
    std::thread([&data, &transforms, bounds = mesh.GetBounds()] {
        data = BuildMeshBatchData(bounds, transforms);
    }).join();

    const auto uploaded = [&](const auto& source) {
        const MeshBatch batch(mesh, gsl_lite::not_null{material}, source);
        EXPECT_EQ(batch.GetCount(), transforms.size());
        GLint buffer = 0;
        const auto bindings =
            MeshShaderBindings::FromShader(*pipelines.meshShader);
        EXPECT_TRUE(batch.Draw(bindings));
        glGetVertexAttribiv(static_cast<GLuint>(bindings.instanceWorld),
                            GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING, &buffer);
        std::vector<float> contents(transforms.size() *
                                    sizeof(MeshBatchData::Instance) /
                                    sizeof(float));
        glGetNamedBufferSubData(
            static_cast<GLuint>(buffer), 0,
            static_cast<GLsizeiptr>(contents.size() * sizeof(float)),
            contents.data());
        return std::tuple{contents, batch.GetBounds().min,
                          batch.GetBounds().max};
    };
    EXPECT_EQ(uploaded(data), uploaded(transforms));
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

// The mesh with its vertices moved by the joints on the CPU.
ModelData BakePose(const ModelData& model,
                   const std::vector<glm::mat4>& joints) {
    ModelData baked{.vertices = model.vertices, .indices = model.indices};
    for (std::size_t index = 0; index < baked.vertices.size(); ++index) {
        const VertexSkin& skin = model.skin[index];
        glm::mat4 matrix{0.0F};
        for (std::size_t slot = 0; slot < skin.joints.size(); ++slot)
            matrix += skin.weights[slot] * joints[skin.joints[slot]];
        ModelVertex& vertex = baked.vertices[index];
        const glm::vec3 position =
            matrix * glm::vec4(glm::make_vec3(vertex.position.data()), 1.0F);
        const glm::vec3 normal =
            glm::normalize(glm::transpose(glm::inverse(glm::mat3(matrix))) *
                           glm::make_vec3(vertex.normal.data()));
        const glm::vec3 tangent =
            glm::mat3(matrix) * glm::make_vec3(vertex.tangent.data());
        vertex.position = {position.x, position.y, position.z};
        vertex.normal = {normal.x, normal.y, normal.z};
        vertex.tangent = {tangent.x, tangent.y, tangent.z, vertex.tangent[3]};
    }
    return baked;
}

// Two metres of cube bound to one joint.
ModelData OneJointCube() {
    ModelData cube =
        LoadModelData(Asset("models/cube2x2x2.obj").string());
    cube.skin.assign(cube.vertices.size(),
                     VertexSkin{.weights = {1.0F, 0.0F, 0.0F, 0.0F}});
    return cube;
}

TEST_F(OpenGLRender, SkinnedMeshLightsAndCastsShadowsLikeItsBakedPose) {
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    SkinnedModelData mannequin =
        LoadSkinnedModelData(Asset("models/Mannequin.glb").string());
    AnimationSet& animations = mannequin.animations;
    const Skeleton& skeleton = animations.skeleton;
    animations.clips = LoadAnimationClipData(
        Asset("models/MannequinClips.glb").string(), skeleton);
    Pose pose = SampleClip(
        skeleton,
        animations.clips.at(animations.FindClip("Jog_Fwd_Loop").value()), 0.3F);
    // An uneven scale tells apart normals moved like positions.
    pose.front().scale = {1.0F, 1.4F, 0.7F};
    const auto joints = ComputeJointMatrices(skeleton, pose);
    const Mesh bakedMesh(gsl_lite::not_null{material},
                         BakePose(mannequin.mesh, joints));
    const Mesh skinnedMesh(gsl_lite::not_null{material},
                           std::move(mannequin.mesh));
    const Mesh wall(gsl_lite::not_null{material},
                    Asset("models/cube2x2x2.obj").string());
    SkinPalette palette;
    palette.Update(skinnedMesh, joints);

    const Transform transform{.position = {0.3F, -1.1F, -3.0F},
                              .rotationDegrees = {0.0F, 60.0F, 0.0F}};
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const std::array<DirectionalLight, 1> suns{
        DirectionalLight(-0.6F, -0.2F, -1.0F, 1.0F, 1.0F, 1.0F, 4.0_lx)};
    const auto render = [&](const Mesh* mesh, SkinRef skin, bool forward) {
        RenderQueue queue;
        queue.SubmitOpaqueMesh(wall,
                               Transform{.position = {0.0F, 0.0F, -5.5F},
                                         .scale = {10.0F, 10.0F, 0.5F}},
                               material);
        if (mesh != nullptr)
            queue.SubmitOpaqueMesh(*mesh, transform, material, skin);
        const SceneView view{
            .camera = camera, .directionalLights = suns, .queue = queue};
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (forward)
            pipelines.forward->Render(view, *pipelines.gBuffer,
                                      *pipelines.postProcess);
        else
            pipelines.deferred->Render(view, *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize,
                                kSize);
    };
    const auto differingPixels = [](const std::vector<float>& left,
                                    const std::vector<float>& right) {
        std::size_t count = 0;
        for (std::size_t pixel = 0; pixel < left.size(); pixel += 4)
            count += std::abs(left[pixel] - right[pixel]) > 0.02F ? 1 : 0;
        return count;
    };
    for (const bool forward : {false, true}) {
        SCOPED_TRACE(forward ? "forward" : "deferred");
        const auto baked = render(&bakedMesh, {}, forward);
        const auto skinned = render(&skinnedMesh, palette, forward);
        // The mannequin and its shadow cover a good part of the frame, and the
        // pose changes a good part of that.
        EXPECT_GT(differingPixels(baked, render(nullptr, {}, forward)), 1000U);
        EXPECT_GT(differingPixels(baked, render(&skinnedMesh, {}, forward)),
                  300U);
        // Rounding may move a few pixels on the outlines.
        EXPECT_LE(differingPixels(baked, skinned), 20U);
    }
}

TEST_F(OpenGLRender, SkinnedMeshesAreCulledWhereTheirPoseIs) {
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetEmissiveColor({0.3F, 0.7F, 0.9F});
    const Mesh mesh(gsl_lite::not_null{material}, OneJointCube());
    const auto palette = [&mesh](const glm::vec3& offset) {
        SkinPalette moved;
        moved.Update(mesh, std::array{glm::translate(glm::mat4(1.0F), offset)});
        return moved;
    };
    const SkinPalette away = palette({50.0F, 0.0F, 0.0F});
    const SkinPalette back = palette({-50.0F, 0.0F, 0.0F});
    EXPECT_EQ(away.GetBounds().min, glm::vec3(49.0F, -1.0F, -1.0F));

    RenderQueue queue;
    queue.SubmitOpaqueMesh(mesh, Transform{.position = {0.0F, 0.0F, -5.0F}},
                           material, away);
    EXPECT_EQ(RenderAndRead(pipelines, queue, kSize / 2, kSize / 2)[1], 0);
    EXPECT_EQ(pipelines.deferred->GetStatistics().meshesCulled, 1U);

    queue.Clear();
    queue.SubmitOpaqueMesh(mesh, Transform{.position = {50.0F, 0.0F, -5.0F}},
                           material, back);
    EXPECT_GT(RenderAndRead(pipelines, queue, kSize / 2, kSize / 2)[1], 0);
    EXPECT_EQ(pipelines.deferred->GetStatistics().meshesDrawn, 1U);
}

TEST_F(OpenGLRender, CharactersSharingAMeshKeepTheirOwnPoses) {
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetEmissiveColor({0.3F, 0.7F, 0.9F});
    const Mesh mesh(gsl_lite::not_null{material}, OneJointCube());
    SkinPalette left;
    left.Update(mesh, std::array{glm::translate(glm::mat4(1.0F),
                                                glm::vec3(-3.0F, 0.0F, 0.0F))});
    SkinPalette right;
    right.Update(mesh, std::array{glm::translate(glm::mat4(1.0F),
                                                 glm::vec3(3.0F, 0.0F, 0.0F))});
    RenderQueue queue;
    const Transform transform{.position = {0.0F, 0.0F, -8.0F}};
    queue.SubmitOpaqueMesh(mesh, transform, material, left);
    queue.SubmitOpaqueMesh(mesh, transform, material, right);
    // x = 3 m, 8 m away under a 60 degree view, is 42 pixels off the center.
    EXPECT_GT(RenderAndRead(pipelines, queue, kSize / 2 - 42, kSize / 2)[1], 0);
    EXPECT_GT(RenderAndRead(pipelines, queue, kSize / 2 + 42, kSize / 2)[1], 0);
    EXPECT_EQ(RenderAndRead(pipelines, queue, kSize / 2, kSize / 2)[1], 0);
    EXPECT_EQ(pipelines.deferred->GetStatistics().drawCalls, 2U);
}

// Two squares facing the camera, a part each: the left one around x = -1, the
// right one around x = 1.
ModelData TwoPartModel() {
    ModelData model;
    for (const float x : {-1.0F, 1.0F}) {
        const auto first = static_cast<std::uint32_t>(model.vertices.size());
        for (const auto& corner :
             {std::array{-0.5F, -0.5F}, std::array{0.5F, -0.5F},
              std::array{0.5F, 0.5F}, std::array{-0.5F, 0.5F}}) {
            ModelVertex vertex;
            vertex.position = {x + corner[0], corner[1], 0.0F};
            vertex.normal = {0.0F, 0.0F, 1.0F};
            model.vertices.push_back(vertex);
        }
        model.parts.push_back(
            {.firstIndex = static_cast<std::uint32_t>(model.indices.size()),
             .indexCount = 6});
        for (const std::uint32_t corner : {0U, 1U, 2U, 0U, 2U, 3U})
            model.indices.push_back(first + corner);
    }
    return model;
}

TEST_F(OpenGLRender, EachPartOfAMeshDrawsInItsOwnMaterial) {
    Pipelines pipelines = MakePipelines();
    const auto glowing = [&pipelines](const glm::vec3& color) {
        auto material = std::make_shared<Material>(
            gsl_lite::not_null{pipelines.meshShader});
        material->SetEmissiveColor(color);
        return material;
    };
    const auto red = glowing({1.0F, 0.0F, 0.0F});
    const auto green = glowing({0.0F, 1.0F, 0.0F});
    ModelData still = TwoPartModel();
    ModelData skinned = still;
    skinned.skin.assign(skinned.vertices.size(),
                        VertexSkin{.weights = {1.0F, 0.0F, 0.0F, 0.0F}});
    const Mesh stillMesh(gsl_lite::not_null{red}, std::move(still));
    const Mesh skinnedMesh(gsl_lite::not_null{red}, std::move(skinned));
    SkinPalette palette;
    palette.Update(skinnedMesh, std::array{glm::mat4(1.0F)});
    // x = 1 m, 4 m away under a 60 degree view, is 28 pixels off the center.
    constexpr int kLeft = kSize / 2 - 28;
    constexpr int kRight = kSize / 2 + 28;
    const Transform transform{.position = {0.0F, 0.0F, -4.0F}};
    const Transform behindIt{.position = {0.0F, 0.0F, -4.5F}};
    using Materials = std::array<std::shared_ptr<const Material>, 2>;

    for (const bool isSkinned : {false, true}) {
        SCOPED_TRACE(isSkinned ? "skinned" : "static");
        const Mesh& mesh = isSkinned ? skinnedMesh : stillMesh;
        const SkinRef skin = isSkinned ? SkinRef{palette} : std::nullopt;
        RenderQueue queue;
        queue.SubmitOpaqueMesh(mesh, transform, Materials{red, green}, skin);
        // A second one, so that static parts are drawn instanced.
        queue.SubmitOpaqueMesh(mesh, behindIt, Materials{red, green}, skin);
        const auto left = RenderAndRead(pipelines, queue, kLeft, kSize / 2);
        EXPECT_GT(left[0], 0);
        EXPECT_EQ(left[1], 0);
        const auto right = RenderAndRead(pipelines, queue, kRight, kSize / 2);
        EXPECT_EQ(right[0], 0);
        EXPECT_GT(right[1], 0);
        EXPECT_EQ(pipelines.deferred->GetStatistics().drawCalls,
                  isSkinned ? 4U : 2U);
        const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
        const auto lightAt = [&](const std::vector<float>& light, int x) {
            const auto pixel =
                static_cast<std::size_t>(kSize / 2 * kSize + x) * 4;
            return glm::make_vec3(&light.at(pixel));
        };
        pipelines.forward->Render({.camera = camera, .queue = queue},
                                  *pipelines.gBuffer, *pipelines.postProcess);
        const auto light = ReadFloatTexture(
            pipelines.gBuffer->GetLightTexture(), kSize, kSize);
        EXPECT_GT(lightAt(light, kLeft).r, 0.0F);
        EXPECT_EQ(lightAt(light, kLeft).g, 0.0F);
        EXPECT_EQ(lightAt(light, kRight).r, 0.0F);
        EXPECT_GT(lightAt(light, kRight).g, 0.0F);

        // One material on every part still tells the parts apart.
        queue.Clear();
        queue.SubmitOpaqueMesh(mesh, transform, Materials{red, red}, skin);
        EXPECT_GT(RenderAndRead(pipelines, queue, kLeft, kSize / 2)[0], 0);
        EXPECT_GT(RenderAndRead(pipelines, queue, kRight, kSize / 2)[0], 0);

        queue.Clear();
        queue.SubmitOpaqueMesh(mesh, transform, Materials{nullptr, green},
                               skin);
        EXPECT_EQ(RenderAndRead(pipelines, queue, kLeft, kSize / 2)[0], 0);
        EXPECT_GT(RenderAndRead(pipelines, queue, kRight, kSize / 2)[1], 0);
    }

    RenderQueue queue;
    EXPECT_THROW(queue.SubmitOpaqueMesh(
                     stillMesh, transform,
                     std::span<const std::shared_ptr<const Material>>{}),
                 std::invalid_argument);
    ModelData broken = TwoPartModel();
    broken.parts.back().indexCount += 3;
    EXPECT_THROW(Mesh(gsl_lite::not_null{red}, broken), std::invalid_argument);
}

TEST_F(OpenGLRender, DepthCommandsFollowTheSubmittedParts) {
    const auto shader =
        LoadShader("shaders/vertexShader.vsh", "shaders/fragmentShader.fsh");
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{shader});
    const Mesh mesh(gsl_lite::not_null{material}, TwoPartModel());
    const Transform transform{.position = {0.0F, 0.0F, -4.0F}};
    using Materials = std::array<std::shared_ptr<const Material>, 2>;
    RenderQueue queue;
    queue.SubmitOpaqueMesh(mesh, transform, Materials{material, material});
    // Every part has a material: the whole mesh casts shadows in one
    // command, and the command carries no material of its own.
    ASSERT_EQ(queue.GetOpaqueMeshes().size(), 2U);
    ASSERT_EQ(queue.GetDepthMeshes().size(), 1U);
    EXPECT_EQ(queue.GetDepthMeshes()[0].material, nullptr);
    EXPECT_EQ(queue.GetDepthMeshes()[0].part, std::nullopt);

    queue.Clear();
    queue.SubmitOpaqueMesh(mesh, transform, Materials{nullptr, material});
    // Only the part with a material remains, in both lists.
    EXPECT_EQ(queue.GetOpaqueMeshes().size(), 1U);
    EXPECT_EQ(queue.GetDepthMeshes().size(), 1U);
    EXPECT_EQ(queue.GetDepthMeshes()[0].part, 1U);
    EXPECT_EQ(queue.GetDepthMeshes()[0].material, nullptr);
}

// The mannequin with its levels built; it simplifies well at every ratio.
ModelData LodTestModel() {
    ModelData data = LoadModelData(Asset("models/Mannequin.glb").string());
    BuildLods(data);
    return data;
}

// Puts the mesh's centre on the view axis, its nearest corner `gap` metres
// from the camera at the origin.
Transform FacingCamera(const Bounds& bounds, float gap) {
    const glm::vec3 center = (bounds.min + bounds.max) * 0.5F;
    const float halfDepth = (bounds.max.z - bounds.min.z) * 0.5F;
    return {.position = {-center.x, -center.y, -gap - halfDepth - center.z}};
}

TEST_F(OpenGLRender, AFarMeshDrawsFewerTrianglesThanANearOne) {
    ModelData data = LodTestModel();
    ASSERT_FALSE(data.lods.empty());
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    const Mesh mesh(gsl_lite::not_null{material}, std::move(data));
    const std::size_t full = mesh.GetNumFaces();
    ASSERT_LT(mesh.GetNumFaces(1), full);
    const Bounds bounds = mesh.GetBounds();
    // Just past the near plane, where even the first level would show.
    const Transform nearTransform = FacingCamera(bounds, 0.12F);
    const Transform farTransform = FacingCamera(bounds, 10.0F);

    const auto trianglesDrawn = [&](const Transform& transform,
                                    float lodPixelError) {
        RenderQueue queue;
        queue.SubmitOpaqueMesh(mesh, transform, material);
        const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
        pipelines.deferred->Render(
            {.camera = camera, .queue = queue, .lodPixelError = lodPixelError},
            *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return pipelines.deferred->GetStatistics().trianglesDrawn;
    };

    EXPECT_EQ(trianglesDrawn(nearTransform, 1.0F), full);
    EXPECT_LT(trianglesDrawn(farTransform, 1.0F), full);
    // Switched off, both draw the full mesh.
    EXPECT_EQ(trianglesDrawn(nearTransform, 0.0F), full);
    EXPECT_EQ(trianglesDrawn(farTransform, 0.0F), full);
}

TEST_F(OpenGLRender, MeshesAtDifferentLevelsAreNotMerged) {
    ModelData data = LodTestModel();
    ASSERT_FALSE(data.lods.empty());
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    const Mesh mesh(gsl_lite::not_null{material}, std::move(data));
    const Bounds bounds = mesh.GetBounds();
    RenderQueue queue;
    queue.SubmitOpaqueMesh(mesh, FacingCamera(bounds, 0.5F), material);
    queue.SubmitOpaqueMesh(mesh, FacingCamera(bounds, 10.0F), material);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT);
    pipelines.deferred->Render({.camera = camera, .queue = queue},
                               *pipelines.forward);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
    // The near one keeps the full mesh, the far one a simpler level, so the
    // two do not share a draw.
    EXPECT_EQ(pipelines.deferred->GetStatistics().drawCalls, 2U);
}

// A small low-poly sphere around the origin, for the benchmark.
ModelData SmallSphere() {
    constexpr float kPi = 3.14159265F;
    constexpr int kSegments = 8;
    constexpr int kRings = 6;
    ModelData model;
    for (int ring = 0; ring <= kRings; ++ring) {
        const float phi = kPi * ring / kRings;
        for (int segment = 0; segment <= kSegments; ++segment) {
            const float theta = 2.0F * kPi * segment / kSegments;
            ModelVertex vertex;
            vertex.position = {std::sin(phi) * std::cos(theta), std::cos(phi),
                               std::sin(phi) * std::sin(theta)};
            vertex.normal = vertex.position;
            model.vertices.push_back(vertex);
        }
    }
    for (int ring = 0; ring < kRings; ++ring) {
        for (int segment = 0; segment < kSegments; ++segment) {
            const auto first =
                static_cast<std::uint32_t>(ring * (kSegments + 1) + segment);
            const auto next = static_cast<std::uint32_t>(first + kSegments + 1);
            model.indices.insert(
                model.indices.end(),
                {first, first + 1, next, first + 1, next + 1, next});
        }
    }
    return model;
}

// A deterministic value in [0, 1) per sphere, so every run places them alike.
float SphereHash(std::size_t index, float salt) {
    const float value =
        std::sin(static_cast<float>(index) * 12.9898F + salt) * 43758.5453F;
    return value - std::floor(value);
}

TEST_F(OpenGLRender, DISABLED_BenchmarkStaticMeshes) {
    // Submits and renders small spheres in nine materials, with and without
    // sun shadows, and prints the median CPU time over 30 frames. Submitting
    // is included; the GPU idles before every timed frame, so the time is
    // the CPU's own work. Run with --gtest_also_run_disabled_tests.
    Pipelines pipelines = MakePipelines();
    std::vector<std::shared_ptr<Material>> materials;
    for (int index = 0; index < 9; ++index) {
        auto material = std::make_shared<Material>(
            gsl_lite::not_null{pipelines.meshShader});
        material->SetBaseColor(glm::vec4(0.2F + 0.25F * (index % 3),
                                         0.2F + 0.25F * ((index / 3) % 3),
                                         0.2F + 0.25F * (index / 9), 1.0F));
        materials.push_back(std::move(material));
    }
    const Mesh sphere(gsl_lite::not_null{materials.front()}, SmallSphere());
    // Every sphere lies inside the camera's view volume, so culling keeps
    // the same share whatever the drawing costs.
    std::vector<Transform> transforms;
    const auto fillTransforms = [&](std::size_t count) {
        transforms.resize(count);
        for (std::size_t index = 0; index < count; ++index) {
            transforms[index] = Transform{
                .position = {-15.0F + 30.0F * SphereHash(index, 1.3F),
                             -15.0F + 30.0F * SphereHash(index, 7.9F),
                             -50.0F + 20.0F * SphereHash(index, 3.1F)},
                .rotationDegrees = {360.0F * SphereHash(index, 5.2F),
                                    360.0F * SphereHash(index, 2.7F),
                                    360.0F * SphereHash(index, 8.4F)},
                .scale = glm::vec3(0.1F + 0.15F * SphereHash(index, 4.6F))};
        }
    };
    DirectionalLight sun(1.0F, 0.0F, -1.0F, 1.0F, 1.0F, 1.0F, 4.0_lx);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    RenderQueue queue;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    constexpr int kFrames = 30;
    for (const std::size_t count : {1000U, 10000U, 100000U}) {
        fillTransforms(count);
        for (const bool shadows : {false, true}) {
            sun.SetShadowsEnabled(shadows);
            const std::array<DirectionalLight, 1> directionals{sun};
            const SceneView view{.camera = camera,
                                 .directionalLights = directionals,
                                 .queue = queue};
            std::vector<double> milliseconds;
            milliseconds.reserve(kFrames);
            for (int frame = 0; frame < kFrames; ++frame) {
                glFinish();
                const auto start = std::chrono::steady_clock::now();
                queue.Clear();
                for (std::size_t index = 0; index < count; ++index) {
                    queue.SubmitOpaqueMesh(sphere, transforms[index],
                                           materials[index % 9]);
                }
                pipelines.deferred->Render(view, *pipelines.forward);
                const auto stop = std::chrono::steady_clock::now();
                milliseconds.push_back(
                    std::chrono::duration<double, std::milli>(stop - start)
                        .count());
            }
            glFinish();
            std::ranges::sort(milliseconds);
            std::printf(
                "%7u spheres with shadows %d: median %.2f ms over %d frames\n",
                static_cast<unsigned>(count), shadows ? 1 : 0,
                milliseconds[kFrames / 2], kFrames);
        }
    }
}

// The mannequin with the demo's clips, as the baked tests and benchmark
// load it.
SkinnedModelData BakedTestMannequin() {
    SkinnedModelData mannequin =
        LoadSkinnedModelData(Asset("models/Mannequin.glb").string());
    AnimationSet& animations = mannequin.animations;
    animations.clips = LoadAnimationClipData(
        Asset("models/MannequinClips.glb").string(), animations.skeleton);
    EXPECT_FALSE(animations.clips.empty());
    return mannequin;
}

// The time of frame `frame` of `clip`, as BakeAnimationSet samples it.
float FrameSeconds(const AnimationClip& clip, std::size_t frame) {
    const std::size_t frames = std::max<std::size_t>(
        1, static_cast<std::size_t>(std::ceil(clip.durationSeconds * 30.0F)));
    return static_cast<float>(frame % frames) * clip.durationSeconds /
           static_cast<float>(frames);
}

TEST_F(OpenGLRender, BakedClipsMatchTheClipSamplesAndWrapAround) {
    SkinnedModelData mannequin = BakedTestMannequin();
    const AnimationSet& animations = mannequin.animations;
    const Skeleton& skeleton = animations.skeleton;
    const std::size_t jointCount = skeleton.joints.size();
    ASSERT_GT(jointCount, 0U);

    std::vector<BakedClip> baked;
    const std::vector<glm::mat4> matrices = BakeAnimationSet(animations, baked);
    ASSERT_EQ(baked.size(), animations.clips.size());

    std::size_t framesSoFar = 0;
    for (std::size_t clip = 0; clip < baked.size(); ++clip) {
        SCOPED_TRACE(animations.clips[clip].name);
        const AnimationClip& source = animations.clips[clip];
        const BakedClip& info = baked[clip];
        EXPECT_EQ(info.firstFrame, framesSoFar);
        EXPECT_EQ(
            info.frameCount,
            std::max<std::size_t>(1, static_cast<std::size_t>(std::ceil(
                                         source.durationSeconds * 30.0F))));
        EXPECT_EQ(info.durationSeconds, source.durationSeconds);
        framesSoFar += info.frameCount;
        for (const std::size_t frame :
             {std::size_t{0}, info.frameCount / 2, info.frameCount - 1}) {
            const std::vector<glm::mat4> expected = ComputeJointMatrices(
                skeleton,
                SampleClip(skeleton, source, FrameSeconds(source, frame)));
            const std::size_t first = (info.firstFrame + frame) * jointCount;
            ASSERT_LE(first + expected.size(), matrices.size());
            for (std::size_t joint = 0; joint < expected.size(); ++joint)
                EXPECT_EQ(matrices[first + joint], expected[joint]);
        }
    }
    EXPECT_EQ(matrices.size(), framesSoFar * jointCount);

    // Time wraps around at the end of a clip, and the last frame blends
    // into the first. The times sit mid-frame, far from a frame's edge, so
    // the frame the time falls in cannot shift on rounding.
    const auto shader =
        LoadShader("shaders/vertexShader.vsh", "shaders/fragmentShader.fsh");
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{shader});
    const Mesh mesh(gsl_lite::not_null{material}, std::move(mannequin.mesh));
    const BakedClips clips(animations, mesh);
    ASSERT_EQ(clips.GetClipCount(), baked.size());
    const std::size_t last = baked.size() - 1;
    ASSERT_GT(baked[last].durationSeconds, 0.0F);
    const std::size_t middle = baked[last].frameCount / 2;
    const float midSeconds = FrameSeconds(animations.clips[last], middle) +
                             0.5F * baked[last].durationSeconds /
                                 static_cast<float>(baked[last].frameCount);
    const InstancePose start = clips.SamplePose(last, midSeconds);
    EXPECT_EQ(start.firstJoint, (baked[last].firstFrame + middle) * jointCount);
    EXPECT_NEAR(start.blend, 0.5F, 1e-4F);
    const InstancePose wrapped =
        clips.SamplePose(last, baked[last].durationSeconds + midSeconds);
    EXPECT_EQ(wrapped.firstJoint, start.firstJoint);
    EXPECT_EQ(wrapped.secondJoint, start.secondJoint);
    EXPECT_NEAR(wrapped.blend, start.blend, 1e-4F);
    const InstancePose twice =
        clips.SamplePose(last, 2.0F * baked[last].durationSeconds + midSeconds);
    EXPECT_EQ(twice.firstJoint, start.firstJoint);
    const float endOfClip =
        (static_cast<float>(baked[last].frameCount) - 0.5F) *
        baked[last].durationSeconds /
        static_cast<float>(baked[last].frameCount);
    const InstancePose nearEnd = clips.SamplePose(last, endOfClip);
    EXPECT_EQ(nearEnd.secondJoint, baked[last].firstFrame * jointCount);
    EXPECT_NEAR(nearEnd.blend, 0.5F, 1e-4F);
    // A hair before the start is the end, not the frame past it.
    const InstancePose before = clips.SamplePose(last, -1e-7F);
    EXPECT_EQ(
        before.firstJoint,
        (baked[last].firstFrame + baked[last].frameCount - 1) * jointCount);
}

TEST_F(OpenGLRender, BakedCharactersDrawLikeTheSameSkinPalettes) {
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    SkinnedModelData mannequin = BakedTestMannequin();
    const AnimationSet& animations = mannequin.animations;
    ASSERT_GE(animations.clips.size(), 2U);
    const Skeleton& skeleton = animations.skeleton;

    // Exact frame times, so a baked pose is the clip's sample at that time.
    const float leftSeconds = FrameSeconds(animations.clips[0], 3);
    const float rightSeconds = FrameSeconds(animations.clips[1], 5);

    const Mesh mesh(gsl_lite::not_null{material}, std::move(mannequin.mesh));
    const BakedClips clips(animations, mesh);
    const auto jointsAt = [&](std::size_t clip, float seconds) {
        return ComputeJointMatrices(
            skeleton, SampleClip(skeleton, animations.clips[clip], seconds));
    };
    SkinPalette left;
    left.Update(mesh, jointsAt(0, leftSeconds));
    SkinPalette right;
    right.Update(mesh, jointsAt(1, rightSeconds));

    const Transform leftTransform{.position = {-0.6F, -1.1F, -2.5F},
                                  .rotationDegrees = {0.0F, 60.0F, 0.0F}};
    const Transform rightTransform{.position = {0.6F, -1.1F, -2.5F},
                                   .rotationDegrees = {0.0F, -60.0F, 0.0F}};
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const std::array<DirectionalLight, 1> suns{
        DirectionalLight(-0.6F, -0.2F, -1.0F, 1.0F, 1.0F, 1.0F, 4.0_lx)};
    const auto render = [&](const RenderQueue& queue, bool forward) {
        const SceneView view{
            .camera = camera, .directionalLights = suns, .queue = queue};
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (forward)
            pipelines.forward->Render(view, *pipelines.gBuffer,
                                      *pipelines.postProcess);
        else
            pipelines.deferred->Render(view, *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize,
                                kSize);
    };

    RenderQueue bakedQueue;
    bakedQueue.SubmitOpaqueMesh(mesh, leftTransform, material,
                                BakedPose{clips, 0, leftSeconds});
    bakedQueue.SubmitOpaqueMesh(mesh, rightTransform, material,
                                BakedPose{clips, 1, rightSeconds});
    RenderQueue paletteQueue;
    paletteQueue.SubmitOpaqueMesh(mesh, leftTransform, material, left);
    paletteQueue.SubmitOpaqueMesh(mesh, rightTransform, material, right);

    for (const bool forward : {false, true}) {
        SCOPED_TRACE(forward ? "forward" : "deferred");
        const auto bakedImage = render(bakedQueue, forward);
        const std::size_t bakedCalls =
            forward ? pipelines.forward->GetStatistics().drawCalls
                    : pipelines.deferred->GetStatistics().drawCalls;
        const auto paletteImage = render(paletteQueue, forward);
        const std::size_t paletteCalls =
            forward ? pipelines.forward->GetStatistics().drawCalls
                    : pipelines.deferred->GetStatistics().drawCalls;
        // The two characters share one draw with baked clips, whatever
        // clips they play, and draw one by one with palettes.
        EXPECT_EQ(bakedCalls, 1U);
        EXPECT_EQ(paletteCalls, 2U);
        // Rounding may move a few pixels on the outlines.
        std::size_t differing = 0;
        for (std::size_t pixel = 0; pixel < bakedImage.size(); pixel += 4)
            differing +=
                std::abs(bakedImage[pixel] - paletteImage[pixel]) > 0.02F ? 1
                                                                          : 0;
        EXPECT_LE(differing, 20U);
    }
}

TEST_F(OpenGLRender, ATousandMannequinsInOneMaterialDrawOneCallPerLevel) {
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetEmissiveColor({0.3F, 0.7F, 0.9F});
    SkinnedModelData mannequin = BakedTestMannequin();
    const AnimationSet& animations = mannequin.animations;
    ModelData model = std::move(mannequin.mesh);
    BuildLods(model);
    const Mesh mesh(gsl_lite::not_null{material}, std::move(model));
    ASSERT_GT(mesh.GetNumLods(), 0U);
    const BakedClips clips(animations, mesh);

    const auto render = [&](const RenderQueue& queue) {
        const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
        pipelines.deferred->Render({.camera = camera, .queue = queue},
                                   *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
    };
    const auto fill = [&](RenderQueue& queue, const Transform& transform,
                          std::size_t count) {
        for (std::size_t index = 0; index < count; ++index) {
            const std::size_t clip = index % animations.clips.size();
            queue.SubmitOpaqueMesh(
                mesh, transform, material,
                BakedPose{clips, clip,
                          animations.clips[clip].durationSeconds *
                              SphereHash(index, 6.3F)});
        }
    };

    // One thousand characters in one material and in all the clips: one
    // draw call at their level, and the mannequin shows.
    const Bounds bounds = mesh.GetBounds();
    // Close enough that every clip's bounds call for the full mesh.
    const Transform nearTransform = FacingCamera(bounds, 0.12F);
    RenderQueue near;
    fill(near, nearTransform, 1000);
    render(near);
    EXPECT_EQ(pipelines.deferred->GetStatistics().drawCalls, 1U);
    EXPECT_GT(RenderAndRead(pipelines, near, kSize / 2, kSize / 2)[1], 0);

    // The far characters draw a simpler level, so near and far take one
    // draw call each.
    RenderQueue mixed;
    fill(mixed, nearTransform, 500);
    fill(mixed, FacingCamera(bounds, 10.0F), 500);
    render(mixed);
    EXPECT_EQ(pipelines.deferred->GetStatistics().drawCalls, 2U);
}

TEST_F(OpenGLRender, DISABLED_BenchmarkSkinnedMeshes) {
    // Submits and renders mannequins in all the clips with different times,
    // with and without sun shadows, and prints the median CPU time over 30
    // frames. Submitting is included; the GPU idles before every timed
    // frame, so the time is the CPU's own work. Run with
    // --gtest_also_run_disabled_tests.
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    SkinnedModelData mannequin = BakedTestMannequin();
    const AnimationSet& animations = mannequin.animations;
    ModelData model = std::move(mannequin.mesh);
    BuildLods(model);
    const Mesh mesh(gsl_lite::not_null{material}, std::move(model));
    const BakedClips clips(animations, mesh);

    // Every mannequin lies inside the camera's view volume, so culling
    // keeps the same share whatever the drawing costs.
    std::vector<Transform> transforms;
    const auto fillTransforms = [&](std::size_t count) {
        transforms.resize(count);
        for (std::size_t index = 0; index < count; ++index) {
            transforms[index] = Transform{
                .position = {-15.0F + 30.0F * SphereHash(index, 1.3F),
                             -15.0F + 30.0F * SphereHash(index, 7.9F),
                             -50.0F + 20.0F * SphereHash(index, 3.1F)},
                .rotationDegrees = {0.0F, 360.0F * SphereHash(index, 5.2F),
                                    0.0F}};
        }
    };
    DirectionalLight sun(1.0F, 0.0F, -1.0F, 1.0F, 1.0F, 1.0F, 4.0_lx);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    RenderQueue queue;
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    constexpr int kFrames = 30;
    for (const std::size_t count : {1000U, 10000U}) {
        fillTransforms(count);
        for (const bool shadows : {false, true}) {
            sun.SetShadowsEnabled(shadows);
            const std::array<DirectionalLight, 1> directionals{sun};
            const SceneView view{.camera = camera,
                                 .directionalLights = directionals,
                                 .queue = queue};
            std::vector<double> milliseconds;
            milliseconds.reserve(kFrames);
            for (int frame = 0; frame < kFrames; ++frame) {
                glFinish();
                const auto start = std::chrono::steady_clock::now();
                queue.Clear();
                for (std::size_t index = 0; index < count; ++index) {
                    const std::size_t clip = index % animations.clips.size();
                    queue.SubmitOpaqueMesh(
                        mesh, transforms[index], material,
                        BakedPose{clips, clip,
                                  animations.clips[clip].durationSeconds *
                                      SphereHash(index, 6.3F)});
                }
                pipelines.deferred->Render(view, *pipelines.forward);
                const auto stop = std::chrono::steady_clock::now();
                milliseconds.push_back(
                    std::chrono::duration<double, std::milli>(stop - start)
                        .count());
            }
            glFinish();
            std::ranges::sort(milliseconds);
            std::printf(
                "%7u mannequins with shadows %d: median %.2f ms over %d "
                "frames\n",
                static_cast<unsigned>(count), shadows ? 1 : 0,
                milliseconds[kFrames / 2], kFrames);
        }
    }
}

// The group instance rotation for Transform's Z * Y * X Euler angles: the
// quaternion product of the three axis rotations, quantised as the group
// stores it.
std::array<std::int16_t, 4> GroupRotation(const glm::vec3& rotationDegrees) {
    const glm::quat q = glm::angleAxis(glm::radians(rotationDegrees.z),
                                       glm::vec3(0.0F, 0.0F, 1.0F)) *
                        glm::angleAxis(glm::radians(rotationDegrees.y),
                                       glm::vec3(0.0F, 1.0F, 0.0F)) *
                        glm::angleAxis(glm::radians(rotationDegrees.x),
                                       glm::vec3(1.0F, 0.0F, 0.0F));
    const auto quantise = [](float component) {
        return static_cast<std::int16_t>(std::lround(component * 32767.0F));
    };
    return {quantise(q.x), quantise(q.y), quantise(q.z), quantise(q.w)};
}

// Half a frame of `clip`, so a time lands between two frames.
float HalfFrame(const AnimationClip& clip) {
    const std::size_t frames = std::max<std::size_t>(
        1, static_cast<std::size_t>(std::ceil(clip.durationSeconds * 30.0F)));
    return 0.5F * clip.durationSeconds / static_cast<float>(frames);
}

TEST_F(OpenGLRender, GroupsDrawLikeTheirInstancesSubmittedOneByOne) {
    // Cubes and mannequins as instance groups must draw the same image as
    // the same instances submitted one by one, in both pipelines and in
    // the shadows. The meshes have no levels, so the group's sphere and
    // the CPU's box culling cannot land on different levels. The group's
    // rotations are quantised to int16, so a few outline pixels may move.
    Pipelines pipelines = MakePipelines();
    auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    const std::shared_ptr<const Material> constMaterial = material;
    const Mesh cube(gsl_lite::not_null{material},
                    Asset("models/cube2x2x2.obj").string());
    const Mesh wall(gsl_lite::not_null{material},
                    Asset("models/cube2x2x2.obj").string());
    SkinnedModelData mannequin = BakedTestMannequin();
    const AnimationSet& animations = mannequin.animations;
    ASSERT_GE(animations.clips.size(), 2U);
    const Mesh skinned(gsl_lite::not_null{material}, std::move(mannequin.mesh));
    const BakedClips clips(animations, skinned);
    // One material per part, however many the meshes have.
    const std::vector<std::shared_ptr<const Material>> cubeMaterials(
        cube.GetParts().size(), constMaterial);
    const std::vector<std::shared_ptr<const Material>> mannequinMaterials(
        skinned.GetParts().size(), constMaterial);

    const std::array<Transform, 3> cubeTransforms{
        Transform{.position = {-0.9F, -0.2F, -3.0F},
                  .rotationDegrees = {15.0F, 30.0F, 10.0F},
                  .scale = glm::vec3(0.35F)},
        Transform{.position = {0.8F, 0.3F, -4.0F},
                  .rotationDegrees = {-10.0F, -20.0F, 15.0F},
                  .scale = glm::vec3(0.4F)},
        Transform{.position = {0.0F, -0.6F, -3.5F}, .scale = glm::vec3(0.25F)}};
    std::vector<GroupInstance> cubeInstances;
    for (const Transform& transform : cubeTransforms) {
        cubeInstances.push_back(
            {.position = transform.position,
             .scale = transform.scale.x,
             .rotation = GroupRotation(transform.rotationDegrees),
             .clip = 0,
             .startSeconds = 0.0F});
    }

    // One character blends between frames, one sits on a frame; the group
    // plays them with the frame's time worked into its seconds.
    const float groupSeconds = 1.25F;
    const float leftSeconds =
        FrameSeconds(animations.clips[0], 3) + HalfFrame(animations.clips[0]);
    const float rightSeconds = FrameSeconds(animations.clips[1], 5);
    const Transform leftTransform{.position = {-0.6F, -1.1F, -2.5F},
                                  .rotationDegrees = {0.0F, 60.0F, 0.0F}};
    const Transform rightTransform{.position = {0.6F, -1.1F, -2.5F},
                                   .rotationDegrees = {0.0F, -60.0F, 0.0F}};
    const std::vector<GroupInstance> mannequinInstances{
        GroupInstance{.position = leftTransform.position,
                      .scale = 1.0F,
                      .rotation = GroupRotation(leftTransform.rotationDegrees),
                      .clip = 0,
                      .startSeconds = leftSeconds - groupSeconds},
        GroupInstance{.position = rightTransform.position,
                      .scale = 1.0F,
                      .rotation = GroupRotation(rightTransform.rotationDegrees),
                      .clip = 1,
                      .startSeconds = rightSeconds - groupSeconds}};

    InstanceGroup cubeGroup(cube, cubeMaterials);
    cubeGroup.Update(cubeInstances);
    InstanceGroup mannequinGroup(skinned, mannequinMaterials, clips);
    mannequinGroup.Update(mannequinInstances);

    const Transform wallTransform{.position = {0.0F, 0.0F, -5.5F},
                                  .scale = {10.0F, 10.0F, 0.5F}};
    RenderQueue individual;
    individual.SubmitOpaqueMesh(wall, wallTransform, material);
    for (const Transform& transform : cubeTransforms) {
        individual.SubmitOpaqueMesh(cube, transform, material);
    }
    individual.SubmitOpaqueMesh(skinned, leftTransform, material,
                                BakedPose{clips, 0, leftSeconds});
    individual.SubmitOpaqueMesh(skinned, rightTransform, material,
                                BakedPose{clips, 1, rightSeconds});
    RenderQueue grouped;
    grouped.SubmitOpaqueMesh(wall, wallTransform, material);
    grouped.SubmitInstances(cubeGroup, 0.0F);
    grouped.SubmitInstances(mannequinGroup, groupSeconds);
    RenderQueue empty;
    empty.SubmitOpaqueMesh(wall, wallTransform, material);

    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const std::array<DirectionalLight, 1> suns{
        DirectionalLight(-0.6F, -0.2F, -1.0F, 1.0F, 1.0F, 1.0F, 4.0_lx)};
    const auto render = [&](const RenderQueue& queue, bool forward) {
        const SceneView view{
            .camera = camera, .directionalLights = suns, .queue = queue};
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        if (forward)
            pipelines.forward->Render(view, *pipelines.gBuffer,
                                      *pipelines.postProcess);
        else
            pipelines.deferred->Render(view, *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize,
                                kSize);
    };
    const auto differing = [](const std::vector<float>& left,
                              const std::vector<float>& right) {
        std::size_t count = 0;
        for (std::size_t pixel = 0; pixel < left.size(); pixel += 4)
            count += std::abs(left[pixel] - right[pixel]) > 0.02F ? 1 : 0;
        return count;
    };
    for (const bool forward : {false, true}) {
        SCOPED_TRACE(forward ? "forward" : "deferred");
        const auto groupImage = render(grouped, forward);
        const auto individualImage = render(individual, forward);
        EXPECT_LE(differing(groupImage, individualImage), 30U);
        // The groups show: without them the frame changes a good deal.
        EXPECT_GT(differing(groupImage, render(empty, forward)), 500U);
    }
}

TEST_F(OpenGLRender, GroupCullingCountsEachVisibleInstanceOnce) {
    // The mannequin with its levels, so instances land on different
    // levels. The test reads the counts back, which a frame may not: the
    // three behind the camera are not counted, and the five in front are,
    // each at exactly one level.
    ModelData data = LodTestModel();
    Pipelines pipelines = MakePipelines();
    auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetEmissiveColor({0.3F, 0.7F, 0.9F});
    const Mesh mesh(gsl_lite::not_null{material}, std::move(data));
    ASSERT_GT(mesh.GetNumLods(), 0U);
    const std::vector<std::shared_ptr<const Material>> groupMaterials(
        mesh.GetParts().size(), std::shared_ptr<const Material>(material));
    InstanceGroup group(mesh, groupMaterials);

    const Bounds bounds = mesh.GetBounds();
    const float centerY = (bounds.min.y + bounds.max.y) * 0.5F;
    const std::array<glm::vec3, 8> positions{
        glm::vec3{-1.2F, centerY, -4.0F}, glm::vec3{-0.4F, centerY, -4.0F},
        glm::vec3{0.4F, centerY, -4.0F},  glm::vec3{1.2F, centerY, -4.0F},
        glm::vec3{0.0F, centerY, -25.0F}, glm::vec3{-1.0F, centerY, 5.0F},
        glm::vec3{0.0F, centerY, 5.0F},   glm::vec3{1.0F, centerY, 5.0F}};
    std::vector<GroupInstance> instances;
    for (const glm::vec3& position : positions) {
        instances.push_back({.position = position,
                             .scale = 0.5F,
                             .rotation = {0, 0, 0, 32767},
                             .clip = 0,
                             .startSeconds = 0.0F});
    }
    group.Update(instances);

    RenderQueue queue;
    queue.SubmitInstances(group, 0.0F);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT);
    pipelines.deferred->Render({.camera = camera, .queue = queue},
                               *pipelines.forward);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);

    const std::size_t levelCount = group.GetLevelCount();
    const std::size_t count = instances.size();
    std::vector<std::uint32_t> visible((levelCount + 1) * (count + 1));
    glGetNamedBufferSubData(
        group.GetVisibleBuffer(), 0,
        static_cast<GLsizeiptr>(visible.size() * sizeof(std::uint32_t)),
        visible.data());

    std::size_t total = 0;
    std::vector<bool> seen(count, false);
    std::size_t duplicates = 0, behind = 0, invalid = 0;
    for (std::size_t level = 0; level < levelCount; ++level) {
        const std::uint32_t listed = visible[level];
        EXPECT_LE(listed, static_cast<std::uint32_t>(count));
        total += listed;
        for (std::size_t slot = 0; slot < std::min<std::size_t>(listed, count);
             ++slot) {
            const std::uint32_t index =
                visible[levelCount + 1 + level * count + slot];
            if (index >= count) {
                ++invalid;
                continue;
            }
            if (seen[index]) ++duplicates;
            seen[index] = true;
            if (index >= 5) ++behind;
        }
    }
    EXPECT_EQ(invalid, 0U);
    EXPECT_EQ(duplicates, 0U);
    EXPECT_EQ(behind, 0U);
    EXPECT_EQ(total, 5U);
    // None of them is small enough to draw as a dot.
    EXPECT_EQ(visible[levelCount], 0U);
    for (std::size_t index = 0; index < 5; ++index) {
        EXPECT_TRUE(seen[index]);
    }
}

TEST_F(OpenGLRender, EmptyGroupsAndGroupsWithMoreThan256InstancesWork) {
    // An empty group draws and counts nothing; a group with more
    // instances than the culling shader's 256-thread workgroup holds
    // counts every instance it puts in front of the camera.
    Pipelines pipelines = MakePipelines();
    auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetEmissiveColor({0.3F, 0.7F, 0.9F});
    const std::shared_ptr<const Material> constMaterial = material;
    const Mesh cube(gsl_lite::not_null{material},
                    Asset("models/cube2x2x2.obj").string());
    const std::vector<std::shared_ptr<const Material>> groupMaterials(
        cube.GetParts().size(), constMaterial);
    InstanceGroup group(cube, groupMaterials);

    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    const auto render = [&](const RenderQueue& queue) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
        pipelines.deferred->Render({.camera = camera, .queue = queue},
                                   *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
    };
    const auto readCounts = [&group]() {
        std::vector<std::uint32_t> visible((group.GetLevelCount() + 1) *
                                           (group.GetInstanceCount() + 1));
        glGetNamedBufferSubData(
            group.GetVisibleBuffer(), 0,
            static_cast<GLsizeiptr>(visible.size() * sizeof(std::uint32_t)),
            visible.data());
        return visible;
    };

    RenderQueue queue;
    group.Update({});
    queue.SubmitInstances(group, 0.0F);
    render(queue);
    for (const std::uint32_t count : readCounts()) {
        EXPECT_EQ(count, 0U);
    }

    constexpr std::size_t kCount = 1000;
    std::vector<GroupInstance> instances(kCount);
    for (std::size_t index = 0; index < kCount; ++index) {
        // In front of the camera, clear of the view volume's edges at
        // their depth, however the sphere straddles them, and high enough
        // to stay above the dots' threshold, so every one is counted.
        const float depth = -2.0F - 16.0F * SphereHash(index, 3.1F);
        const float spread = 0.4F * -depth;
        instances[index] = {
            .position = {spread * (2.0F * SphereHash(index, 1.3F) - 1.0F),
                         spread * (2.0F * SphereHash(index, 7.9F) - 1.0F),
                         depth},
            .scale = 0.5F,
            .rotation = {0, 0, 0, 32767},
            .clip = 0,
            .startSeconds = 0.0F};
    }
    group.Update(instances);
    queue.Clear();
    queue.SubmitInstances(group, 0.0F);
    render(queue);

    const std::vector<std::uint32_t> visible = readCounts();
    const std::size_t levelCount = group.GetLevelCount();
    std::size_t total = 0;
    std::vector<bool> seen(kCount, false);
    std::size_t duplicates = 0, invalid = 0;
    for (std::size_t level = 0; level < levelCount; ++level) {
        const std::uint32_t listed =
            std::min(visible[level], static_cast<std::uint32_t>(kCount));
        total += visible[level];
        for (std::size_t slot = 0; slot < listed; ++slot) {
            const std::uint32_t index =
                visible[levelCount + 1 + level * kCount + slot];
            if (index >= kCount) {
                ++invalid;
                continue;
            }
            if (seen[index]) ++duplicates;
            seen[index] = true;
        }
    }
    EXPECT_EQ(invalid, 0U);
    EXPECT_EQ(duplicates, 0U);
    EXPECT_EQ(total, kCount);
}

// Reads the geometry pass's base colour target back: the meshes write their
// texture's colour and the dots its average, both sRGB-encoded on
// the way in, so they compare directly.
std::vector<std::uint8_t> ReadBaseColour(Pipelines& pipelines) {
    std::vector<std::uint8_t> pixels(kSize * kSize * 4);
    glGetTextureImage(
        pipelines.gBuffer->GetTexture(GBuffer::GBUFFER_TEXTURE_TYPE_BASECOLOR),
        0, GL_RGBA, GL_UNSIGNED_BYTE, static_cast<GLsizei>(pixels.size()),
        pixels.data());
    return pixels;
}

// The pixels the geometry pass covered with something, and the sum of their
// encoded base colours.
struct BaseColourCoverage {
    std::size_t pixels{};
    std::array<double, 3> colourSum{0.0, 0.0, 0.0};
};

BaseColourCoverage MeasureBaseColour(const std::vector<std::uint8_t>& pixels) {
    BaseColourCoverage coverage;
    for (std::size_t pixel = 0; pixel < pixels.size(); pixel += 4) {
        if (pixels[pixel] + pixels[pixel + 1] + pixels[pixel + 2] > 24) {
            ++coverage.pixels;
            for (int channel = 0; channel < 3; ++channel)
                coverage.colourSum[channel] += pixels[pixel + channel];
        }
    }
    return coverage;
}

// The distance at which the group's bounds cover `height` pixels: the
// culling shader measures an instance's height the same way, the bounds'
// vertical extent scaled and divided by the distance to the sphere's
// nearest point.
float DepthForHeight(float radius, float boundsHeight, float pixelsPerUnit,
                     float height) {
    return radius + boundsHeight * pixelsPerUnit / height;
}

// The culling shader's keep share: below one pixel wide, a dot is kept
// when its hash lands under the share that fits. Mirrors IntegerHash and
// the keep test in shaders/cullInstances.csh.
bool DotKept(std::size_t index, float width) {
    if (width >= 1.0F) return true;
    std::uint32_t state =
        static_cast<std::uint32_t>(index) * 747796405u + 2891336453u;
    std::uint32_t word =
        ((state >> ((state >> 28u) + 4u)) ^ state) * 277802213u;
    word = (word >> 22u) ^ word;
    return static_cast<double>(word) / 4294967296.0 <
           static_cast<double>(width) * static_cast<double>(width);
}

TEST_F(OpenGLRender, FarGroupsCoverAboutAsManyPixelsAsTheirSimplestMesh) {
    // A group far away draws its instances as dots; the same instances
    // submitted one by one draw their simplest mesh at that distance. The
    // dots must cover about as many pixels, in about the same colour, or
    // the edge between meshes and dots shows.
    ModelData data = LodTestModel();
    ASSERT_FALSE(data.lods.empty());
    Pipelines pipelines = MakePipelines();
    auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({200, 120, 80, 255}));
    const std::shared_ptr<const Material> constMaterial = material;
    const Mesh mesh(gsl_lite::not_null{material}, std::move(data));
    const std::vector<std::shared_ptr<const Material>> groupMaterials(
        mesh.GetParts().size(), constMaterial);
    InstanceGroup group(mesh, groupMaterials);

    const Camera camera(kSize, kSize, 60.0F, 0.1F, 200.0F);
    const float pixelsPerUnit =
        0.5F * camera.GetHeight() * camera.GetProjectionMatrix()[1][1];
    // Three pixels high: in the dots' region.
    const float radius = group.GetSphereRadius();
    const float boundsHeight = group.GetBoundsHeight();
    const float depth =
        DepthForHeight(radius, boundsHeight, pixelsPerUnit, 3.0F);
    const float height = boundsHeight * pixelsPerUnit / (depth - radius);
    ASSERT_LT(height, 4.0F);

    // An 8x8 grid, spaced so nothing overlaps on screen.
    std::vector<GroupInstance> instances;
    std::vector<Transform> transforms;
    for (int row = 0; row < 8; ++row) {
        for (int column = 0; column < 8; ++column) {
            const Transform transform{
                .position = {(column - 3.5F) * 2.0F - group.GetSphereCenter().x,
                             (row - 3.5F) * 2.0F - group.GetSphereCenter().y,
                             -depth - group.GetSphereCenter().z},
                .scale = glm::vec3(1.0F)};
            transforms.push_back(transform);
            instances.push_back({.position = transform.position,
                                 .scale = 1.0F,
                                 .rotation = {0, 0, 0, 32767},
                                 .clip = 0,
                                 .startSeconds = 0.0F});
        }
    }
    group.Update(instances);

    RenderQueue grouped;
    grouped.SubmitInstances(group, 0.0F);
    RenderQueue individual;
    for (const Transform& transform : transforms) {
        individual.SubmitOpaqueMesh(mesh, transform, constMaterial);
    }
    const auto render = [&](const RenderQueue& queue) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        pipelines.deferred->Render({.camera = camera, .queue = queue},
                                   *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return MeasureBaseColour(ReadBaseColour(pipelines));
    };
    const BaseColourCoverage dots = render(grouped);
    const BaseColourCoverage meshes = render(individual);

    const double ratio =
        static_cast<double>(dots.pixels) / static_cast<double>(meshes.pixels);
    std::printf("dots cover %zu px, simplest meshes %zu px (ratio %.2f)\n",
                dots.pixels, meshes.pixels, ratio);
    // Loose bounds: the dots are sub-pixel here and rasterising them is
    // coarse, but their coverage should stay on the order of the meshes'
    // silhouettes.
    EXPECT_GT(dots.pixels, 0U);
    EXPECT_GT(meshes.pixels, 0U);
    EXPECT_GE(ratio, 0.25);
    EXPECT_LE(ratio, 4.0);
    // The dots' colour is the texture's colour, which is what the meshes
    // show.
    for (int channel = 0; channel < 3; ++channel) {
        EXPECT_NEAR(
            dots.colourSum[channel] / static_cast<double>(dots.pixels),
            meshes.colourSum[channel] / static_cast<double>(meshes.pixels),
            12.0);
    }
}

TEST_F(OpenGLRender, DotsTakeTheMaterialsOfTheMeshsParts) {
    // A cube, half of it metal and half glowing: each dot is one or the
    // other, never a mix, and about as many are of each kind.
    Pipelines pipelines = MakePipelines();
    ModelData data = LoadModelData(Asset("models/cube2x2x2.obj").string());
    const auto half = static_cast<std::uint32_t>(data.indices.size() / 2);
    data.parts = {{.firstIndex = 0, .indexCount = half},
                  {.firstIndex = half, .indexCount = half}};
    auto metal =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    metal->SetMetallic(1.0F);
    auto glowing =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    glowing->SetEmissiveColor({0.0F, 2.0F, 0.0F});
    const Mesh mesh(gsl_lite::not_null{metal}, std::move(data));
    const std::vector<std::shared_ptr<const Material>> materials{metal,
                                                                 glowing};
    InstanceGroup group(mesh, materials);

    // Far enough to be dots. The instances keep the default rotation.
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 2000.0F);
    const float pixelsPerUnit =
        0.5F * camera.GetHeight() * camera.GetProjectionMatrix()[1][1];
    const float depth = DepthForHeight(
        group.GetSphereRadius(), group.GetBoundsHeight(), pixelsPerUnit, 3.0F);
    ASSERT_LT(kDotWidthFactor * 3.0F, 1.0F);
    std::vector<GroupInstance> instances;
    std::size_t expected = 0;
    for (int row = 0; row < 16; ++row) {
        for (int column = 0; column < 16; ++column) {
            expected += DotKept(instances.size(), kDotWidthFactor * 3.0F);
            instances.push_back({.position = {(column - 7.5F) * 3.0F,
                                              (row - 7.5F) * 3.0F, -depth},
                                 .scale = 1.0F});
        }
    }
    group.Update(instances);
    RenderQueue queue;
    queue.SubmitInstances(group, 0.0F);
    pipelines.deferred->Render({.camera = camera, .queue = queue},
                               *pipelines.forward);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);

    const auto read = [&pipelines](GBuffer::GBUFFER_TEXTURE_TYPE type) {
        std::vector<glm::vec4> pixels(kSize * kSize);
        glGetTextureImage(
            pipelines.gBuffer->GetTexture(type), 0, GL_RGBA, GL_FLOAT,
            static_cast<GLsizei>(pixels.size() * sizeof(glm::vec4)),
            pixels.data());
        return pixels;
    };
    const auto metalness =
        read(GBuffer::GBUFFER_TEXTURE_TYPE_METALLIC_ROUGHNESS);
    const auto emission = read(GBuffer::GBUFFER_TEXTURE_TYPE_EMISSIVE);
    std::size_t metals = 0;
    std::size_t glows = 0;
    for (std::size_t pixel = 0; pixel < metalness.size(); ++pixel) {
        const bool isMetal = metalness[pixel].r > 0.0F;
        const bool isGlowing = emission[pixel].g > 0.0F;
        EXPECT_FALSE(isMetal && isGlowing);
        metals += isMetal;
        glows += isGlowing;
        if (isMetal) EXPECT_FLOAT_EQ(metalness[pixel].r, 1.0F);
        if (isGlowing) EXPECT_FLOAT_EQ(emission[pixel].g, 2.0F);
    }
    std::printf("%zu metal and %zu glowing dots of %zu\n", metals, glows,
                expected);
    EXPECT_GT(expected, 0U);
    EXPECT_GT(metals, expected / 4);
    EXPECT_GT(glows, expected / 4);
}

TEST_F(OpenGLRender, GroupsWithSeveralShadersDrawTheirDotsOnce) {
    // Half of the cube's faces in the pass's shader and half in the material's
    // own: both draw, in one call each, and the dots only once.
    Pipelines pipelines = MakePipelines();
    ModelData data = LoadModelData(Asset("models/cube2x2x2.obj").string());
    const auto half = static_cast<std::uint32_t>(data.indices.size() / 2);
    data.parts = {{.firstIndex = 0, .indexCount = half},
                  {.firstIndex = half, .indexCount = half}};
    const auto plain =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    plain->SetEmissiveColor({0.0F, 1.0F, 0.0F});
    const auto custom =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    custom->SetGeometryPassShader(
        TintGeometryShader(ReadShaderSource("shaders/DSGeometryPass.vsh")));
    custom->SetVector("tint", {1.0F, 0.0F, 0.0F, 1.0F});
    const Mesh mesh(gsl_lite::not_null{plain}, std::move(data));
    const std::vector<std::shared_ptr<const Material>> materials{plain, custom};
    InstanceGroup group(mesh, materials);
    // Turned so that each side of the cube faces the camera once.
    constexpr std::int16_t kQuarter = 23170;
    const std::array<std::array<std::int16_t, 4>, 6> rotations{
        {{0, 0, 0, 32767},
         {0, 32767, 0, 0},
         {0, kQuarter, 0, kQuarter},
         {0, -kQuarter, 0, kQuarter},
         {kQuarter, 0, 0, kQuarter},
         {-kQuarter, 0, 0, kQuarter}}};
    std::vector<GroupInstance> instances;
    for (std::size_t i = 0; i < rotations.size(); ++i) {
        instances.push_back(
            {.position = {static_cast<float>(i % 3) - 1.0F,
                          static_cast<float>(i / 3) - 0.5F, -4.0F},
             .scale = 0.3F,
             .rotation = rotations[i]});
    }
    group.Update(instances);
    RenderQueue queue;
    queue.SubmitInstances(group, 0.0F);
    const Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    pipelines.deferred->Render({.camera = camera, .queue = queue},
                               *pipelines.forward);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
    // One for each part and one for the dots.
    EXPECT_EQ(pipelines.deferred->GetStatistics().drawCalls, 3U);

    std::vector<glm::vec4> emission(kSize * kSize);
    glGetTextureImage(
        pipelines.gBuffer->GetTexture(GBuffer::GBUFFER_TEXTURE_TYPE_EMISSIVE),
        0, GL_RGBA, GL_FLOAT,
        static_cast<GLsizei>(emission.size() * sizeof(glm::vec4)),
        emission.data());
    EXPECT_TRUE(std::ranges::any_of(
        emission, [](const glm::vec4& pixel) { return pixel.r > 0.1F; }));
    EXPECT_TRUE(std::ranges::any_of(
        emission, [](const glm::vec4& pixel) { return pixel.g > 0.1F; }));
}

TEST_F(OpenGLRender, GroupInstancesDrawEitherAsMeshOrAsDot) {
    // Instances too small for a mesh go to the dots' list and no mesh
    // level; instances large enough go to a mesh level and not to the
    // dots. A still camera keeps the same image from frame to frame, so
    // nothing flickers at the threshold.
    ModelData data = LodTestModel();
    ASSERT_FALSE(data.lods.empty());
    Pipelines pipelines = MakePipelines();
    auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    const Mesh mesh(gsl_lite::not_null{material}, std::move(data));
    const std::vector<std::shared_ptr<const Material>> groupMaterials(
        mesh.GetParts().size(), std::shared_ptr<const Material>(material));
    InstanceGroup group(mesh, groupMaterials);

    const Camera camera(kSize, kSize, 60.0F, 0.1F, 200.0F);
    const float pixelsPerUnit =
        0.5F * camera.GetHeight() * camera.GetProjectionMatrix()[1][1];
    const float radius = group.GetSphereRadius();
    const float boundsHeight = group.GetBoundsHeight();
    // Two far instances three and a half pixels high — dots, kept or
    // dropped by the keep share; two near ones forty, meshes.
    constexpr float kFarHeight = 3.5F;
    const float farDepth =
        DepthForHeight(radius, boundsHeight, pixelsPerUnit, kFarHeight);
    const float nearDepth =
        DepthForHeight(radius, boundsHeight, pixelsPerUnit, 40.0F);
    const std::array<glm::vec3, 4> positions{
        glm::vec3{-1.5F, 0.0F, -nearDepth}, glm::vec3{1.5F, 0.0F, -nearDepth},
        glm::vec3{-3.0F, 0.0F, -farDepth}, glm::vec3{3.0F, 0.0F, -farDepth}};
    std::vector<GroupInstance> instances;
    for (const glm::vec3& position : positions) {
        instances.push_back({.position = position - group.GetSphereCenter(),
                             .scale = 1.0F,
                             .rotation = {0, 0, 0, 32767},
                             .clip = 0,
                             .startSeconds = 0.0F});
    }
    group.Update(instances);

    RenderQueue queue;
    queue.SubmitInstances(group, 0.0F);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
    // The geometry pass inherits the culling state: a fresh context starts
    // with it off and the pipeline turns it on, so the first frame draws
    // back faces too. A warm-up frame puts the comparison below in the
    // steady state.
    pipelines.deferred->Render({.camera = camera, .queue = queue},
                               *pipelines.forward);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);

    // Which list each instance went to: -1 for none, a level for a mesh,
    // levelCount for the dots.
    const std::size_t levelCount = group.GetLevelCount();
    const std::size_t count = instances.size();
    std::vector<std::uint32_t> visible((levelCount + 1) * (count + 1));
    glGetNamedBufferSubData(
        group.GetVisibleBuffer(), 0,
        static_cast<GLsizeiptr>(visible.size() * sizeof(std::uint32_t)),
        visible.data());
    std::vector<int> where(count, -1);
    std::size_t duplicates = 0, invalid = 0;
    for (std::size_t list = 0; list <= levelCount; ++list) {
        const std::uint32_t listed =
            std::min(visible[list], static_cast<std::uint32_t>(count));
        for (std::size_t slot = 0; slot < listed; ++slot) {
            const std::uint32_t index =
                visible[(levelCount + 1) + list * count + slot];
            if (index >= count) {
                ++invalid;
                continue;
            }
            if (where[index] >= 0) ++duplicates;
            where[index] = static_cast<int>(list);
        }
    }
    EXPECT_EQ(invalid, 0U);
    EXPECT_EQ(duplicates, 0U);
    // The two near ones draw as meshes; the two far ones are dots when the
    // keep share keeps them, and drawn as nothing at all when it does not.
    for (std::size_t index = 0; index < 2; ++index) {
        EXPECT_GE(where[index], 0);
        EXPECT_LT(where[index], static_cast<int>(levelCount));
    }
    const auto heightAt = [&](const glm::vec3& position) {
        const float distance =
            std::max(0.0F, glm::length(position - camera.GetPos()) - radius);
        return boundsHeight * pixelsPerUnit / distance;
    };
    for (std::size_t index = 2; index < 4; ++index) {
        const float width = kDotWidthFactor * heightAt(positions[index]);
        if (DotKept(index, width)) {
            EXPECT_EQ(where[index], static_cast<int>(levelCount));
        } else {
            EXPECT_EQ(where[index], -1);
        }
    }

    // A still camera: the same frame twice, byte for byte.
    const auto render = [&]() {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        pipelines.deferred->Render({.camera = camera, .queue = queue},
                                   *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return ReadBaseColour(pipelines);
    };
    const std::vector<std::uint8_t> first = render();
    const std::vector<std::uint8_t> second = render();
    std::size_t differing = 0;
    for (std::size_t index = 0; index < first.size(); ++index)
        differing += first[index] != second[index] ? 1 : 0;
    EXPECT_EQ(differing, 0U);
}

TEST_F(OpenGLRender, DotScreenshotsShowTheMeshDotEdge) {
    // Saves the frames a human checks for a visible line where the dots
    // begin: a crowd above the threshold (meshes), one below (dots), and
    // one crossing it. It also prints the coverage per instance across the
    // threshold, where a mis-sized dot would show as a step; the numbers
    // are for reading, not asserting, as rasterising small points is
    // coarse.
    ModelData data = LodTestModel();
    ASSERT_FALSE(data.lods.empty());
    Pipelines pipelines = MakePipelines();
    auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetBaseColorTexture(SolidSrgbTexture({200, 120, 80, 255}));
    const Mesh mesh(gsl_lite::not_null{material}, std::move(data));
    const std::vector<std::shared_ptr<const Material>> groupMaterials(
        mesh.GetParts().size(), std::shared_ptr<const Material>(material));
    InstanceGroup group(mesh, groupMaterials);

    const Camera camera(kSize, kSize, 60.0F, 0.1F, 200.0F);
    const float pixelsPerUnit =
        0.5F * camera.GetHeight() * camera.GetProjectionMatrix()[1][1];
    const float radius = group.GetSphereRadius();
    const float boundsHeight = group.GetBoundsHeight();
    const glm::vec3 centre = group.GetSphereCenter();
    const std::array<DirectionalLight, 1> suns{
        DirectionalLight(0.4F, -1.0F, -0.3F, 1.0F, 1.0F, 1.0F, 4.0_lx)};

    // A crowd of `rows` x `columns` instances, one row per height in
    // `heights`, rendered and measured.
    const auto renderRows = [&](const std::vector<float>& heights,
                                int columns) {
        std::vector<GroupInstance> instances;
        for (std::size_t row = 0; row < heights.size(); ++row) {
            const float depth = DepthForHeight(radius, boundsHeight,
                                               pixelsPerUnit, heights[row]);
            for (int column = 0; column < columns; ++column) {
                instances.push_back(
                    {.position =
                         {(column - (columns - 1) * 0.5F) * 2.5F - centre.x,
                          (static_cast<float>(row) -
                           (static_cast<float>(heights.size()) - 1.0F) * 0.5F) *
                                  2.5F -
                              centre.y,
                          -depth - centre.z},
                     .scale = 1.0F,
                     .rotation = {0, 0, 0, 32767},
                     .clip = 0,
                     .startSeconds = 0.0F});
            }
        }
        group.Update(instances);
        RenderQueue queue;
        queue.SubmitInstances(group, 0.0F);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        pipelines.deferred->Render(
            {.camera = camera, .directionalLights = suns, .queue = queue},
            *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return MeasureBaseColour(ReadBaseColour(pipelines));
    };

    // The coverage per instance across the threshold, where a mis-sized
    // dot would show as a step.
    for (const float height : {8.0F, 6.0F, 5.0F, 4.5F, 4.2F, 3.9F, 3.6F, 3.2F,
                               2.8F, 2.4F, 2.0F, 1.7F}) {
        const std::vector<float> heights(6, height);
        const BaseColourCoverage coverage = renderRows(heights, 6);
        std::printf(
            "%.1f px: %.2f px covered per instance\n", height,
            static_cast<double>(coverage.pixels) / (heights.size() * 6));
    }

    // The screenshots: save the window after each render.
    const std::filesystem::path directory =
        std::filesystem::path(NEE_TEST_ARTIFACT_ROOT) / "dots";
    std::filesystem::create_directories(directory);
    glReadBuffer(GL_BACK);
    const auto save = [&](const std::string& name) {
        const auto path = directory / (name + ".png");
        EXPECT_TRUE(SaveScreenshot(path, kSize, kSize));
        EXPECT_GT(std::filesystem::file_size(path), 0U);
    };
    const std::vector<float> above(6, 8.0F);
    renderRows(above, 6);
    save("meshes");
    const std::vector<float> below(6, 2.4F);
    renderRows(below, 6);
    save("dots");
    renderRows({6.0F, 5.0F, 4.2F, 3.8F, 3.0F, 2.2F, 1.7F}, 6);
    save("threshold");
}

TEST_F(OpenGLRender, DISABLED_BenchmarkInstanceGroups) {
    // Submits 100,000, 1,000,000 and 10,000,000 mannequins as one instance
    // group in one material and renders them at 1080p from the ground and
    // from above, with sun shadows, timing the GPU with GL_TIMESTAMP
    // queries: the median GPU time per frame over 30 frames and the FPS it
    // means. The ten million are seen from above only, from high enough
    // for the instances to be dots — the view the dots carry. Shadows off
    // gives the frame without the shadow pass, whose difference is the
    // pass's own. Run with --gtest_also_run_disabled_tests.
    Pipelines pipelines = MakePipelines();
    ASSERT_TRUE(pipelines.gBuffer->Resize(1920, 1080));
    auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    const std::shared_ptr<const Material> constMaterial = material;
    SkinnedModelData mannequin = BakedTestMannequin();
    const AnimationSet& animations = mannequin.animations;
    ModelData model = std::move(mannequin.mesh);
    BuildLods(model);
    const Mesh mesh(gsl_lite::not_null{material}, std::move(model));
    const Mesh ground(gsl_lite::not_null{material},
                      Asset("models/cube2x2x2.obj").string());
    const BakedClips clips(animations, mesh);
    const std::vector<std::shared_ptr<const Material>> groupMaterials(
        mesh.GetParts().size(), constMaterial);
    InstanceGroup group(mesh, groupMaterials, clips);

    constexpr int kWidth = 1920;
    constexpr int kHeight = 1080;
    glViewport(0, 0, kWidth, kHeight);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    DirectionalLight sun(0.4F, -1.0F, -0.3F, 1.0F, 1.0F, 1.0F, 4.0_lx);
    RenderQueue queue;
    GLuint queries[2]{};
    glGenQueries(2, queries);
    ASSERT_NE(queries[0], 0U);
    ASSERT_NE(queries[1], 0U);

    constexpr int kFrames = 30;
    for (const std::size_t count : {100000U, 1000000U, 10000000U}) {
        // A square packed as tightly as a real crowd gets, each playing a
        // clip at a different time.
        constexpr float kPeoplePerSquareMeter = 5.0F;
        const float side =
            std::sqrt(static_cast<float>(count) / kPeoplePerSquareMeter);
        const Transform groundTransform{.position = {0.0F, -0.5F, -side / 2.0F},
                                        .scale = {side, 0.5F, side}};
        // SphereHash has too few distinct values to place this many apart.
        std::mt19937 random(1);
        std::uniform_real_distribution<float> along(-side, 0.0F);
        std::vector<GroupInstance> instances(count);
        for (std::size_t index = 0; index < count; ++index) {
            const std::size_t clip = index % animations.clips.size();
            instances[index] = {
                .position = {along(random) + side / 2.0F, 0.0F, along(random)},
                .scale = 1.0F,
                .rotation = GroupRotation(
                    glm::vec3(0.0F, 360.0F * SphereHash(index, 5.2F), 0.0F)),
                .clip = static_cast<std::uint32_t>(clip),
                .startSeconds = animations.clips[clip].durationSeconds *
                                SphereHash(index, 6.3F)};
        }
        try {
            group.Update(instances);
        } catch (const std::length_error& error) {
            // The group's buffers would not fit the shader storage limits.
            std::printf("%7u instances exceed the shader storage limits: %s\n",
                        static_cast<unsigned>(count), error.what());
            continue;
        }
        for (const bool fromAbove : {false, true}) {
            // The ten million are seen from above only.
            if (count >= 10000000U && !fromAbove) continue;
            const Camera camera(kWidth, kHeight, 60.0F, 0.1F, 2.0F * side,
                                fromAbove ? glm::vec3(0.0F, side, -side / 2.0F)
                                          : glm::vec3(0.0F, 1.7F, 2.0F),
                                fromAbove ? glm::vec3(0.0F, -1.0F, 0.0F)
                                          : glm::vec3(0.0F, 0.0F, -1.0F),
                                fromAbove ? glm::vec3(0.0F, 0.0F, -1.0F)
                                          : glm::vec3(0.0F, 1.0F, 0.0F));
            for (const bool shadows : {true, false}) {
                sun.SetShadowsEnabled(shadows);
                const std::array<DirectionalLight, 1> directionals{sun};
                const SceneView view{.camera = camera,
                                     .directionalLights = directionals,
                                     .queue = queue};
                std::vector<double> milliseconds;
                milliseconds.reserve(kFrames);
                for (int frame = 0; frame < kFrames; ++frame) {
                    glFinish();
                    glQueryCounter(queries[0], GL_TIMESTAMP);
                    queue.Clear();
                    queue.SubmitOpaqueMesh(ground, groundTransform, material);
                    queue.SubmitInstances(group, 0.0F);
                    pipelines.deferred->Render(view, *pipelines.forward);
                    glQueryCounter(queries[1], GL_TIMESTAMP);
                    glFinish();
                    std::uint64_t start = 0;
                    std::uint64_t end = 0;
                    glGetQueryObjectui64v(queries[0], GL_QUERY_RESULT, &start);
                    glGetQueryObjectui64v(queries[1], GL_QUERY_RESULT, &end);
                    // Timestamps are in nanoseconds.
                    milliseconds.push_back(static_cast<double>(end - start) /
                                           1.0e6);
                }
                std::ranges::sort(milliseconds);
                const double median = milliseconds[kFrames / 2];
                std::printf(
                    "%7u mannequins seen %s with shadows %d: median GPU "
                    "%.2f ms over %d frames (%.1f FPS)\n",
                    static_cast<unsigned>(count),
                    fromAbove ? "above" : "ground", shadows ? 1 : 0, median,
                    kFrames, 1000.0 / median);
            }
        }
    }
    glDeleteQueries(2, queries);
}

TEST_F(OpenGLRender, SkinsThatDoNotFitTheirMeshAreRejected) {
    const auto shader =
        LoadShader("shaders/DSGeometryPass.vsh", "shaders/DSGeometryPass.fsh");
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{shader});
    ModelData cube = OneJointCube();
    const Mesh mesh(gsl_lite::not_null{material}, cube);
    SkinPalette palette;
    EXPECT_THROW(palette.Update(mesh, {}), std::invalid_argument);
    cube.skin.pop_back();
    EXPECT_THROW(Mesh(gsl_lite::not_null{material}, cube),
                 std::invalid_argument);
}

TEST_F(OpenGLRender, DeferredPipelineSkipsWhatTheCameraCannotSee) {
    Pipelines pipelines = MakePipelines();
    const auto material =
        std::make_shared<Material>(gsl_lite::not_null{pipelines.meshShader});
    material->SetEmissiveColor(glm::vec3(1.0F));
    Mesh mesh(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    const std::array ahead{
        Transform{.position = {0.0F, 0.0F, -3.0F}, .scale = glm::vec3(0.3F)}};
    const std::array behind{
        Transform{.position = {0.0F, 0.0F, 3.0F}, .scale = glm::vec3(0.3F)},
        Transform{.position = {1.0F, 0.0F, 4.0F}, .scale = glm::vec3(0.3F)}};
    const MeshBatch visible(mesh, gsl_lite::not_null{material}, ahead);
    const MeshBatch hidden(mesh, gsl_lite::not_null{material}, behind);
    RenderQueue queue;
    queue.SubmitOpaqueBatch(visible);
    queue.SubmitOpaqueBatch(hidden);
    queue.SubmitOpaqueMesh(mesh, behind[0], material);
    queue.SubmitOpaqueMesh(
        mesh,
        Transform{.position = {0.0F, 0.6F, -3.0F}, .scale = glm::vec3(0.2F)},
        material);
    const auto center = RenderAndRead(pipelines, queue, kSize / 2, kSize / 2);
    EXPECT_EQ(center[0], 255);
    const RenderStatistics& statistics = pipelines.deferred->GetStatistics();
    EXPECT_EQ(statistics.batchesDrawn, 1U);
    EXPECT_EQ(statistics.batchesCulled, 1U);
    EXPECT_EQ(statistics.batchInstancesDrawn, 1U);
    EXPECT_EQ(statistics.meshesDrawn, 1U);
    EXPECT_EQ(statistics.meshesCulled, 1U);
}

TEST_F(OpenGLRender, NamedResourceSetupPreservesExistingBindings) {
    const auto sentinel = SolidTexture({255, 0, 0, 255});
    glActiveTexture(GL_TEXTURE3);
    sentinel->Bind(GL_TEXTURE3);
    RenderTarget target;
    GLint textureBinding = 0;
    GLint drawBinding = 0;
    GLint readBinding = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &textureBinding);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &drawBinding);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &readBinding);

    Texture2D texture;
    ASSERT_TRUE(texture.Load(Asset("textures/checker.tga").string(),
                             ColorSpace::Linear));
    EXPECT_FALSE(texture.GetParameters().empty());
    GBuffer gbuffer(kSize, kSize);
    ShadowMapFBO shadow(kSize);
    ASSERT_TRUE(gbuffer.Resize(64, 32));
    ASSERT_TRUE(shadow.Resize(64));
    RandomTexture random;
    ASSERT_TRUE(random.InitRandomTexture(32));
    ASSERT_TRUE(random.InitRandomTexture(16));

    GLint actual = 0;
    glGetIntegerv(GL_ACTIVE_TEXTURE, &actual);
    EXPECT_EQ(actual, GL_TEXTURE3);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &actual);
    EXPECT_EQ(actual, textureBinding);
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &actual);
    EXPECT_EQ(actual, drawBinding);
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &actual);
    EXPECT_EQ(actual, readBinding);
    GLint immutable = 0;
    glGetTextureParameteriv(texture.GetTextureID(), GL_TEXTURE_IMMUTABLE_FORMAT,
                            &immutable);
    EXPECT_EQ(immutable, GL_TRUE);
    glGetTextureParameteriv(texture.GetTextureID(), GL_TEXTURE_IMMUTABLE_LEVELS,
                            &actual);
    EXPECT_GT(actual, 1);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, ShadowMapIsDepthOnlyAndComplete) {
    ShadowMapFBO shadow(kSize);
    ASSERT_GT(shadow.GetTexture(), 0U);
    shadow.BindForWriting();
    glViewport(0, 0, kSize, kSize);
    // A depth-only map clears and renders without a color attachment; an
    // incomplete framebuffer would raise an error the debug callback fails on.
    glClear(GL_DEPTH_BUFFER_BIT);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);

    // The map samples as a plain 2D depth texture bound to the requested unit.
    glActiveTexture(GL_TEXTURE0);
    shadow.BindForReading(GL_TEXTURE0);
    GLint bound = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &bound);
    EXPECT_EQ(static_cast<GLuint>(bound), shadow.GetTexture());
    GLint format = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT,
                             &format);
    EXPECT_EQ(format, static_cast<GLint>(GL_DEPTH_COMPONENT24));
    EXPECT_FALSE(shadow.CheckShadowTexture().empty());
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, PointCubeShadowMapIsDepthOnlyAndComplete) {
    // The default edge is the cube's own, half the 2D maps': the test
    // checks the map as it ships, not a resized one.
    CubeShadowMapFBO shadow;
    ASSERT_GT(shadow.GetTexture(), 0U);
    EXPECT_EQ(shadow.GetResolution(), CubeShadowMapFBO::kDefaultResolution);

    // Every face binds and clears: one framebuffer stays complete as the
    // depth attachment is re-pointed at each face; the depth-only cube
    // needs no color attachment.
    for (const GLenum face : CubeShadowMapFBO::kFaces) {
        SCOPED_TRACE(face);
        shadow.BindForWriting(face);
        GLint bound = 0;
        glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &bound);
        EXPECT_EQ(glCheckNamedFramebufferStatus(static_cast<GLuint>(bound),
                                                GL_FRAMEBUFFER),
                  GL_FRAMEBUFFER_COMPLETE);
        glClear(GL_DEPTH_BUFFER_BIT);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
    }

    // The map samples as a cube depth texture bound to the requested unit.
    glActiveTexture(GL_TEXTURE0);
    shadow.BindForReading(GL_TEXTURE0);
    GLint bound = 0;
    glGetIntegerv(GL_TEXTURE_BINDING_CUBE_MAP, &bound);
    EXPECT_EQ(static_cast<GLuint>(bound), shadow.GetTexture());
    // The format is queried through one face target: a cube map target
    // itself cannot specify or query cube map images, only its six faces.
    GLint format = 0;
    glGetTexLevelParameteriv(GL_TEXTURE_CUBE_MAP_POSITIVE_X, 0,
                             GL_TEXTURE_INTERNAL_FORMAT, &format);
    EXPECT_EQ(format, static_cast<GLint>(GL_DEPTH_COMPONENT24));
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}

TEST_F(OpenGLRender, RenderersOwnTheirVertexInputInCoreProfile) {
    RenderTarget target;
    Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    const auto billboardShader =
        LoadShader("shaders/billboard.vsh", "shaders/billboard.fsh",
                   "shaders/billboard.gsh");
    Billboard billboard(gsl_lite::not_null{billboardShader},
                        Asset("textures/white.png").string());
    billboard.SetPos({0, 0, -3});
    glBindVertexArray(0);
    billboard.Draw(camera, {0, 0, -3});
    EXPECT_EQ(glGetError(), GL_NO_ERROR);

    const auto debugShader =
        LoadShader("shaders/lightVS.vsh", "shaders/lightFS.fsh");
    DebugRenderer debug(gsl_lite::not_null{debugShader});
    const std::array lines{DebugLineRenderCommand{
        .start = {-1, 0, -2}, .end = {1, 0, -2}, .color = {1, 0, 0}}};
    glBindVertexArray(0);
    debug.Render(lines, camera);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);

    const auto textShader =
        LoadShader("shaders/text2d.vsh", "shaders/text2d.fsh");
    TextRenderer text(gsl_lite::not_null{textShader});
    auto font = std::make_shared<Font2d>();
    ASSERT_TRUE(font->Load(Asset("fonts/MagistralIC_UTF-8.fnt").string()));
    ASSERT_TRUE(text.RegisterFont(*font));
    FontLine2d line;
    line.SetFont(font);
    line.SetText("OpenGL 4.6");
    line.SetFontSize(24);
    glBindVertexArray(0);
    text.Render(line, camera);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);

    const auto skyboxShader =
        LoadShader("shaders/skybox.vsh", "shaders/skybox.fsh");
    SkyBox skybox(gsl_lite::not_null{skyboxShader}, Asset("textures").string(),
                  "sp3right.tga", "sp3left.tga", "sp3top.tga", "sp3bot.tga",
                  "sp3front.tga", "sp3back.tga");
    glBindVertexArray(0);
    skybox.Draw(camera);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}
}  // namespace

TEST_F(OpenGLRender, SaveScreenshotWritesTopDownImages) {
    // Top half red, bottom half blue, so a missing row flip is visible.
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glEnable(GL_SCISSOR_TEST);
    glScissor(0, kSize / 2, kSize, kSize / 2);
    glClearColor(1.0F, 0.0F, 0.0F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT);
    glScissor(0, 0, kSize, kSize / 2);
    glClearColor(0.0F, 0.0F, 1.0F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_SCISSOR_TEST);
    glReadBuffer(GL_BACK);

    const std::filesystem::path directory =
        std::filesystem::path(NEE_TEST_ARTIFACT_ROOT) / "screenshots";
    std::filesystem::remove_all(directory);
    const auto pngPath = directory / "nested" / "shot.png";
    ASSERT_TRUE(SaveScreenshot(pngPath, kSize, kSize));
    ASSERT_TRUE(SaveScreenshot(directory / "shot.JPG", kSize, kSize));
    EXPECT_GT(std::filesystem::file_size(directory / "shot.JPG"), 0U);

    int width = 0;
    int height = 0;
    int channels = 0;
    const std::string pngName = pngPath.string();
    stbi_set_flip_vertically_on_load(0);
    unsigned char* image =
        stbi_load(pngName.c_str(), &width, &height, &channels, 3);
    ASSERT_NE(image, nullptr);
    EXPECT_EQ(width, kSize);
    EXPECT_EQ(height, kSize);
    const auto pixel = [&](int x, int y) {
        const unsigned char* p = image + ((y * width) + x) * 3;
        return std::array<int, 3>{p[0], p[1], p[2]};
    };
    EXPECT_EQ(pixel(kSize / 2, 2), (std::array<int, 3>{255, 0, 0}));
    EXPECT_EQ(pixel(kSize / 2, kSize - 3), (std::array<int, 3>{0, 0, 255}));
    stbi_image_free(image);

    GLint alignment = 0;
    glGetIntegerv(GL_PACK_ALIGNMENT, &alignment);
    EXPECT_EQ(alignment, 4);
    EXPECT_FALSE(SaveScreenshot(directory / "shot.bmp", kSize, kSize));
    EXPECT_FALSE(SaveScreenshot(directory / "empty.png", 0, kSize));

    const auto stamped = TimestampedScreenshotPath("shots", ".png");
    ASSERT_TRUE(stamped);
    EXPECT_EQ(stamped->parent_path(), std::filesystem::path("shots"));
    EXPECT_TRUE(stamped->filename().string().starts_with("Screenshot "));
    EXPECT_EQ(stamped->extension(), ".png");
}

TEST_F(OpenGLRender, ImGuiOverlayDrawsOnTopAndRestoresState) {
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glClearColor(1.0F, 0.0F, 0.0F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT);
    glDisable(GL_BLEND);
    glDisable(GL_SCISSOR_TEST);
    GLint programBefore = -1;
    glGetIntegerv(GL_CURRENT_PROGRAM, &programBefore);

    ImGuiOverlay overlay(Window());
    EXPECT_THROW(ImGuiOverlay second(Window()), std::logic_error);
    // The first frame builds the font atlas; draw on the second.
    for (int frame = 0; frame < 2; ++frame) {
        glClear(GL_COLOR_BUFFER_BIT);
        overlay.BeginFrame();
        ImGui::SetNextWindowPos({8.0F, 8.0F});
        ImGui::SetNextWindowSize({112.0F, 112.0F});
        ImGui::Begin("Overlay test");
        ImGui::TextUnformatted("hello");
        ImGui::End();
        overlay.Render();
    }
    ASSERT_EQ(glGetError(), GL_NO_ERROR);

    // ImGui's dark window background now covers the middle of the red clear.
    std::array<std::uint8_t, 4> pixel{};
    glReadBuffer(GL_BACK);
    glReadPixels(kSize / 2, kSize / 2, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                 pixel.data());
    EXPECT_LT(pixel[0], 128) << "window background not drawn";

    EXPECT_FALSE(glIsEnabled(GL_BLEND));
    EXPECT_FALSE(glIsEnabled(GL_SCISSOR_TEST));
    GLint programAfter = -1;
    glGetIntegerv(GL_CURRENT_PROGRAM, &programAfter);
    EXPECT_EQ(programAfter, programBefore);
    EXPECT_FALSE(overlay.WantsKeyboard());
}

namespace {
// The deferred geometry pass driven by hand, as DeferredPipeline::Render
// does before its light passes: the G-buffer filled from the queue and the
// emissive blitted into the light accumulation target. No lights and no
// post-processing, so the light target holds the emissive alone until the
// reflections pass folds onto it.
void FillGBufferForReflections(GBuffer& gBuffer, Shader& geometryShader,
                               const Camera& camera, RenderQueue& queue) {
    gBuffer.BindForGeomPass();
    glEnable(GL_FRAMEBUFFER_SRGB);
    glDepthMask(GL_TRUE);
    glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glEnable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);
    const glm::mat4 viewProjection = camera.GetViewProjectionMatrix();
    geometryShader.Use();
    glUniformMatrix4fv(geometryShader.GetUniformLocation("gVC"), 1, GL_FALSE,
                       glm::value_ptr(viewProjection));
    glUniform3fv(geometryShader.GetUniformLocation("cameraPosition"), 1,
                 glm::value_ptr(camera.GetPos()));
    // The geometry shader pre-exposes the emissive term by the camera.
    glUniform1f(geometryShader.GetUniformLocation("exposureScale"),
                std::pow(2.0F, -camera.GetExposure().ev100));
    MeshInstanceRenderer renderer;
    renderer.Render(queue.GetOpaqueMeshes(),
                    MeshShaderBindings::FromShader(geometryShader),
                    Frustum::FromViewProjection(viewProjection), LodSettings{},
                    &geometryShader);
    glDisable(GL_FRAMEBUFFER_SRGB);
    glDepthMask(GL_FALSE);
    glDisable(GL_DEPTH_TEST);
    gBuffer.CopyEmissiveToLight();
}

// The camera ray through pixel (x, y) of the test window, in view space:
// the camera sits at the origin looking down -Z with a square viewport.
glm::vec3 CameraRay(int x, int y) {
    const float tangent = glm::tan(glm::radians(30.0F));
    const float ndcX = ((x + 0.5F) / kSize) * 2.0F - 1.0F;
    const float ndcY = ((y + 0.5F) / kSize) * 2.0F - 1.0F;
    return glm::vec3(ndcX * tangent, ndcY * tangent, -1.0F);
}

// White metal, so a reflection keeps its colour at any angle.
std::shared_ptr<Material> MirrorMaterial(
    const std::shared_ptr<Shader>& geometryShader) {
    auto material =
        std::make_shared<Material>(gsl_lite::not_null{geometryShader});
    material->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    material->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    material->SetOcclusionTexture(SolidTexture({255, 255, 255, 255}));
    material->SetMetallic(1.0F);
    material->SetRoughness(0.2F);
    return material;
}

void RenderReflections(GBuffer& gBuffer, const Camera& camera,
                       const ScreenSpaceReflectionSettings& settings,
                       const SkySettings& sky) {
    ScreenSpaceReflections ssr(
        gsl_lite::not_null{LoadShader("shaders/fullscreen.vsh",
                                      "shaders/DSScreenSpaceReflections.fsh")},
        gsl_lite::not_null{LoadShader("shaders/fullscreen.vsh",
                                      "shaders/DSAddToLight.fsh")});
    ssr.SetSky(sky);
    ssr.Render(gBuffer, camera, kSize, kSize, settings);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);
}
}  // namespace

TEST_F(OpenGLRender, MirrorFloorReflectsPanelIntoTheLightTarget) {
    // A mirror-smooth metallic floor under an emissive panel: the pixel
    // whose reflection ray meets the panel takes the panel's colour,
    // pre-exposed, folded into the light target. The same pixel before the
    // pass shows nothing — the floor gives no light of its own — and the
    // panel's hue, not the floor's black, is what lands there.
    GBuffer gBuffer(kSize, kSize);
    auto geometryShader = LoadShader("shaders/DSGeometryPass.vsh",
                                     "shaders/DSGeometryPass.fsh");
    auto marchShader = LoadShader("shaders/fullscreen.vsh",
                                  "shaders/DSScreenSpaceReflections.fsh");
    auto foldShader = LoadShader("shaders/fullscreen.vsh",
                                 "shaders/DSAddToLight.fsh");

    // A full-metal white floor with a flat normal map: its F0 is the base
    // colour, white, so the Fresnel reflectance is 1 at any angle and the
    // stored normal is exact.
    const auto floorMaterial = std::make_shared<Material>(
        gsl_lite::not_null{geometryShader});
    floorMaterial->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    floorMaterial->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    floorMaterial->SetOcclusionTexture(SolidTexture({255, 255, 255, 255}));
    floorMaterial->SetMetallic(1.0F);
    floorMaterial->SetRoughness(0.2F);  // below the band's start: full weight
    Mesh floorMesh(gsl_lite::not_null{floorMaterial},
                   Asset("models/cube2x2x2.obj").string());

    const auto panelMaterial = std::make_shared<Material>(
        gsl_lite::not_null{geometryShader});
    panelMaterial->SetEmissiveTexture(SolidTexture({255, 255, 255, 255}));
    panelMaterial->SetEmissiveColor({0.25F, 0.5F, 1.0F});
    Mesh panelMesh(gsl_lite::not_null{panelMaterial},
                   Asset("models/cube2x2x2.obj").string());

    RenderQueue queue;
    // The floor's top face sits at y = -1 (the 2x2x2 cube scaled 4 at
    // y = -5); the panel hangs at z = -4, its front face at z = -3.9.
    queue.SubmitOpaqueMesh(
        floorMesh,
        Transform{.position = {0.0F, -5.0F, -4.0F}, .scale = glm::vec3(4.0F)},
        floorMaterial);
    queue.SubmitOpaqueMesh(
        panelMesh,
        Transform{.position = {0.0F, 0.8F, -4.0F},
                  .scale = glm::vec3(1.0F, 0.8F, 0.1F)},
        panelMaterial);

    Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    // An EV100 of 1 halves the light: the test fails if the pass forgets
    // the camera's pre-exposure.
    camera.SetExposure(Exposure(1.0F));

    FillGBufferForReflections(gBuffer, *geometryShader, camera, queue);
    // The pixel whose reflection ray meets the panel: the camera ray
    // through it meets the floor (y = -1) at z ≈ -1.83, and reflecting
    // about the floor's up normal sends it to the panel's front face.
    const std::size_t pixel = (static_cast<std::size_t>(3) * kSize + 64) * 4;
    const auto before =
        ReadFloatTexture(gBuffer.GetLightTexture(), kSize, kSize);
    EXPECT_NEAR(before[pixel], 0.0F, 1e-3F);

    ScreenSpaceReflections ssr(gsl_lite::not_null{marchShader},
                               gsl_lite::not_null{foldShader});
    ScreenSpaceReflectionSettings settings{.enabled = true,
                                           .stepScale = 4.0F};
    ssr.Render(gBuffer, camera, kSize, kSize, settings);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);

    const auto after =
        ReadFloatTexture(gBuffer.GetLightTexture(), kSize, kSize);
    // The panel's colour, pre-exposed: the reflectance is 1 and the hit is
    // near, central and unoccluded, so every fade carries full weight.
    EXPECT_NEAR(after[pixel], 0.125F, 0.02F);
    EXPECT_NEAR(after[pixel + 1], 0.25F, 0.02F);
    EXPECT_NEAR(after[pixel + 2], 0.5F, 0.02F);
    EXPECT_GT(after[pixel + 2], 3.0F * after[pixel]);
}

TEST_F(OpenGLRender, MirrorFloorReflectsAFaceMetAtASharpAngle) {
    GBuffer gBuffer(kSize, kSize);
    auto geometryShader = LoadShader("shaders/DSGeometryPass.vsh",
                                     "shaders/DSGeometryPass.fsh");
    const auto floorMaterial = MirrorMaterial(geometryShader);
    Mesh floorMesh(gsl_lite::not_null{floorMaterial},
                   Asset("models/cube2x2x2.obj").string());
    const auto wallMaterial = std::make_shared<Material>(
        gsl_lite::not_null{geometryShader});
    wallMaterial->SetEmissiveTexture(SolidTexture({255, 255, 255, 255}));
    wallMaterial->SetEmissiveColor({0.25F, 0.5F, 1.0F});
    Mesh wallMesh(gsl_lite::not_null{wallMaterial},
                  Asset("models/cube2x2x2.obj").string());

    // A floor at y = -1 and, standing on it, a wall running away from the
    // camera: its face spans y in [-1, 2] and z in [-8, -2].
    constexpr float kFaceX = 0.8F;
    RenderQueue queue;
    queue.SubmitOpaqueMesh(floorMesh,
                           Transform{.position = {0.0F, -11.0F, -4.0F},
                                     .scale = glm::vec3(10.0F)},
                           floorMaterial);
    queue.SubmitOpaqueMesh(wallMesh,
                           Transform{.position = {kFaceX + 0.1F, 0.5F, -5.0F},
                                     .scale = glm::vec3(0.1F, 1.5F, 3.0F)},
                           wallMaterial);
    Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    FillGBufferForReflections(gBuffer, *geometryShader, camera, queue);
    const ScreenSpaceReflectionSettings settings{.enabled = true,
                                                 .maxSteps = 128,
                                                 .thickness = 0.015F,
                                                 .stepScale = 2.0F};
    RenderReflections(gBuffer, camera, settings, SkySettings{});

    const auto texels =
        ReadFloatTexture(gBuffer.GetLightTexture(), kSize, kSize);
    const auto positions =
        ReadFloatTexture(gBuffer.GetTexture(0), kSize, kSize);
    const auto normals = ReadFloatTexture(gBuffer.GetTexture(2), kSize, kSize);
    int checked = 0;
    for (std::size_t pixel = 0; pixel < texels.size(); pixel += 4) {
        const glm::vec3 position = glm::make_vec3(&positions[pixel]);
        const glm::vec3 normal = glm::make_vec3(&normals[pixel]);
        if (normal.y < 0.9F || position.x > kFaceX - 0.05F)
            continue;
        const glm::vec3 direction = ReflectionDirection(-position, normal);
        if (direction.x <= 0.0F || direction.x >= 0.2F)
            continue;
        const glm::vec3 hit =
            position + direction * ((kFaceX - position.x) / direction.x);
        const bool insideFace =
            hit.y > -0.8F && hit.y < 1.7F && hit.z > -7.5F && hit.z < -2.5F;
        const auto hitUv =
            ReprojectToScreen(camera.GetViewProjectionMatrix(), hit);
        if (!insideFace || !hitUv || ScreenEdgeFade(*hitUv, 0.8F) < 1.0F)
            continue;
        ++checked;
        EXPECT_NEAR(texels[pixel], 0.25F, 0.02F) << "pixel " << pixel / 4;
        EXPECT_NEAR(texels[pixel + 2], 1.0F, 0.02F) << "pixel " << pixel / 4;
    }
    EXPECT_GT(checked, 50);
}

TEST_F(OpenGLRender, MirrorFloorReflectsAPanelUpToItsEdge) {
    GBuffer gBuffer(kSize, kSize);
    auto geometryShader = LoadShader("shaders/DSGeometryPass.vsh",
                                     "shaders/DSGeometryPass.fsh");
    const auto floorMaterial = MirrorMaterial(geometryShader);
    Mesh floorMesh(gsl_lite::not_null{floorMaterial},
                   Asset("models/cube2x2x2.obj").string());
    const auto panelMaterial = std::make_shared<Material>(
        gsl_lite::not_null{geometryShader});
    panelMaterial->SetEmissiveTexture(SolidTexture({255, 255, 255, 255}));
    panelMaterial->SetEmissiveColor({0.0F, 1.0F, 0.0F});
    panelMaterial->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    Mesh panelMesh(gsl_lite::not_null{panelMaterial},
                   Asset("models/cube2x2x2.obj").string());

    // A panel standing on the floor at y = -1, its front face at z = -4.
    constexpr float kFrontZ = -4.0F;
    constexpr float kTopY = 0.2F;
    RenderQueue queue;
    queue.SubmitOpaqueMesh(floorMesh,
                           Transform{.position = {0.0F, -11.0F, -4.0F},
                                     .scale = glm::vec3(10.0F)},
                           floorMaterial);
    queue.SubmitOpaqueMesh(
        panelMesh,
        Transform{.position = {0.0F, kTopY - 1.0F, kFrontZ - 0.1F},
                  .scale = {1.0F, 1.0F, 0.1F}},
        panelMaterial);
    Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    FillGBufferForReflections(gBuffer, *geometryShader, camera, queue);
    RenderReflections(gBuffer, camera,
                      ScreenSpaceReflectionSettings{.enabled = true,
                                                    .maxSteps = 128,
                                                    .thickness = 0.015F,
                                                    .stepScale = 12.0F},
                      SkySettings{});

    const auto texels =
        ReadFloatTexture(gBuffer.GetLightTexture(), kSize, kSize);
    const auto positions =
        ReadFloatTexture(gBuffer.GetTexture(0), kSize, kSize);
    int belowEdge = 0;
    int aboveEdge = 0;
    for (std::size_t pixel = 0; pixel < texels.size(); pixel += 4) {
        const glm::vec3 position = glm::make_vec3(&positions[pixel]);
        if (std::abs(position.y + 1.0F) > 0.01F || position.z < kFrontZ)
            continue;
        const glm::vec3 direction =
            ReflectionDirection(-position, glm::vec3(0.0F, 1.0F, 0.0F));
        const glm::vec3 hit =
            position + direction * ((kFrontZ - position.z) / direction.z);
        if (std::abs(hit.x) > 0.9F || std::abs(hit.y - kTopY) > 0.3F ||
            std::abs(hit.y - kTopY) < 0.03F)
            continue;
        const bool onPanel = hit.y < kTopY;
        ++(onPanel ? belowEdge : aboveEdge);
        EXPECT_NEAR(texels[pixel + 1], onPanel ? 1.0F : 0.0F, 0.02F)
            << "pixel " << pixel / 4 << " hit y " << hit.y;
    }
    EXPECT_GT(belowEdge, 100);
    EXPECT_GT(aboveEdge, 50);
}

TEST_F(OpenGLRender, MirrorFloorReflectsASphereWithoutStripes) {
    GBuffer gBuffer(kSize, kSize);
    auto geometryShader = LoadShader("shaders/DSGeometryPass.vsh",
                                     "shaders/DSGeometryPass.fsh");
    const auto floorMaterial = MirrorMaterial(geometryShader);
    Mesh floorMesh(gsl_lite::not_null{floorMaterial},
                   Asset("models/cube2x2x2.obj").string());
    const auto glowMaterial = std::make_shared<Material>(
        gsl_lite::not_null{geometryShader});
    glowMaterial->SetEmissiveTexture(SolidTexture({255, 255, 255, 255}));
    glowMaterial->SetEmissiveColor({0.0F, 1.0F, 0.0F});
    Mesh sphereMesh(gsl_lite::not_null{glowMaterial},
                    Asset("models/normal_geosphere.obj").string());

    constexpr glm::vec3 kCentre{0.0F, 1.1F, -6.0F};
    constexpr float kRadius = 2.0F;
    RenderQueue queue;
    queue.SubmitOpaqueMesh(floorMesh,
                           Transform{.position = {0.0F, -11.0F, -4.0F},
                                     .scale = glm::vec3(10.0F)},
                           floorMaterial);
    queue.SubmitOpaqueMesh(
        sphereMesh,
        Transform{.position = kCentre, .scale = glm::vec3(kRadius)},
        glowMaterial);
    Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    FillGBufferForReflections(gBuffer, *geometryShader, camera, queue);
    RenderReflections(gBuffer, camera,
                      ScreenSpaceReflectionSettings{.enabled = true,
                                                    .maxSteps = 128,
                                                    .thickness = 0.015F,
                                                    .stepScale = 12.0F},
                      SkySettings{});

    const auto texels =
        ReadFloatTexture(gBuffer.GetLightTexture(), kSize, kSize);
    const auto positions =
        ReadFloatTexture(gBuffer.GetTexture(0), kSize, kSize);
    const auto normals = ReadFloatTexture(gBuffer.GetTexture(2), kSize, kSize);
    int checked = 0;
    for (std::size_t pixel = 0; pixel < texels.size(); pixel += 4) {
        const glm::vec3 position = glm::make_vec3(&positions[pixel]);
        const glm::vec3 normal = glm::make_vec3(&normals[pixel]);
        if (normal.y < 0.9F || position.y > -0.9F)
            continue;
        const glm::vec3 direction = ReflectionDirection(-position, normal);
        const float along = glm::dot(kCentre - position, direction);
        const float miss =
            glm::distance(position + direction * along, kCentre);
        if (along <= 0.0F || miss > 1.05F * kRadius) {
            EXPECT_LT(texels[pixel + 1], 0.02F) << "pixel " << pixel / 4;
            continue;
        }
        // Single pixels near the outline may miss, depending on the rasterizer.
        if (miss > 0.85F * kRadius)
            continue;
        const glm::vec3 hit =
            position + direction *
                           (along - std::sqrt(kRadius * kRadius - miss * miss));
        // Only what the camera sees of the sphere can be reflected.
        const float facing = glm::dot(glm::normalize(hit - kCentre),
                                      glm::normalize(-hit));
        if (facing < 0.3F)
            continue;
        ++checked;
        EXPECT_NEAR(texels[pixel + 1], 1.0F, 0.02F)
            << "pixel " << pixel / 4;
    }
    EXPECT_GT(checked, 500);
}

TEST_F(OpenGLRender, TouchingMirrorSpheresReflectTheSkyBetweenThem) {
    GBuffer gBuffer(kSize, kSize);
    auto geometryShader = LoadShader("shaders/DSGeometryPass.vsh",
                                     "shaders/DSGeometryPass.fsh");
    const auto material = MirrorMaterial(geometryShader);
    Mesh sphereMesh(gsl_lite::not_null{material},
                    Asset("models/normal_geosphere.obj").string());
    constexpr float kRadius = 0.05F;
    std::vector<glm::vec3> centres;
    RenderQueue queue;
    for (int row = -4; row <= 4; ++row) {
        for (int column = -4; column <= 4; ++column) {
            centres.emplace_back(0.1F * row, -0.03F, 0.1F * column);
            queue.SubmitOpaqueMesh(sphereMesh,
                                   Transform{.position = centres.back(),
                                             .scale = glm::vec3(kRadius)},
                                   material);
        }
    }
    Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    FillGBufferForReflections(gBuffer, *geometryShader, camera, queue);
    SkySettings sky{.enabled = true};
    sky.zenith = {0.1F, 0.3F, 0.9F};
    sky.horizon = {0.9F, 0.6F, 0.2F};
    sky.ground = {0.05F, 0.05F, 0.05F};
    RenderReflections(gBuffer, camera,
                      ScreenSpaceReflectionSettings{.enabled = true,
                                                    .maxSteps = 128,
                                                    .thickness = 0.015F,
                                                    .stepScale = 0.5F},
                      sky);

    const auto texels =
        ReadFloatTexture(gBuffer.GetLightTexture(), kSize, kSize);
    const auto positions =
        ReadFloatTexture(gBuffer.GetTexture(0), kSize, kSize);
    const auto normals = ReadFloatTexture(gBuffer.GetTexture(2), kSize, kSize);
    int checked = 0;
    for (std::size_t pixel = 0; pixel < texels.size(); pixel += 4) {
        const glm::vec3 position = glm::make_vec3(&positions[pixel]);
        const glm::vec3 normal = glm::make_vec3(&normals[pixel]);
        if (glm::length(normal) < 0.5F)
            continue;
        const glm::vec3 direction = ReflectionDirection(-position, normal);
        // The mesh is faceted, so a near miss may be a real hit.
        const bool seesSky = std::ranges::none_of(
            centres, [&](const glm::vec3& centre) {
                const float along = glm::dot(centre - position, direction);
                return along > 0.0F &&
                       glm::distance(position + direction * along, centre) <
                           1.1F * kRadius;
            });
        if (!seesSky)
            continue;
        ++checked;
        const glm::vec3 expected = SkyRadiance(sky, direction);
        for (int c = 0; c < 3; ++c) {
            EXPECT_NEAR(texels[pixel + c], expected[c], 0.03F)
                << "pixel " << pixel / 4;
        }
    }
    EXPECT_GT(checked, 500);
}

TEST_F(OpenGLRender, MirrorSeenInAMirrorReflectsTheSky) {
    GBuffer gBuffer(kSize, kSize);
    auto geometryShader = LoadShader("shaders/DSGeometryPass.vsh",
                                     "shaders/DSGeometryPass.fsh");
    const auto material = MirrorMaterial(geometryShader);
    Mesh cube(gsl_lite::not_null{material},
              Asset("models/cube2x2x2.obj").string());
    // A mirror floor at y = -1 in front of a mirror wall facing the camera.
    RenderQueue queue;
    queue.SubmitOpaqueMesh(cube,
                           Transform{.position = {0.0F, -11.0F, -4.0F},
                                     .scale = glm::vec3(10.0F)},
                           material);
    queue.SubmitOpaqueMesh(cube,
                           Transform{.position = {0.0F, 1.0F, -4.0F},
                                     .scale = {4.0F, 2.0F, 0.1F}},
                           material);
    Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    camera.SetExposure(Exposure(1.0F));
    FillGBufferForReflections(gBuffer, *geometryShader, camera, queue);
    SkySettings sky{.enabled = true};
    sky.zenith = {0.1F, 0.3F, 0.9F};
    sky.horizon = {0.9F, 0.6F, 0.2F};
    sky.ground = {0.05F, 0.05F, 0.05F};
    // Both bounces rise equally; the glow around the sun tells them apart.
    sky.sun.direction = glm::normalize(glm::vec3(0.0F, 0.5F, 1.0F));
    sky.glowColor = {0.5F, 0.0F, 0.0F};
    RenderReflections(gBuffer, camera,
                      ScreenSpaceReflectionSettings{.enabled = true,
                                                    .maxSteps = 128,
                                                    .thickness = 0.015F,
                                                    .stepScale = 2.0F},
                      sky);

    constexpr int kX = kSize / 2;
    constexpr int kY = 20;
    const glm::vec3 ray = CameraRay(kX, kY);
    const glm::vec3 offFloor =
        ReflectionDirection(-ray, glm::vec3(0.0F, 1.0F, 0.0F));
    const glm::vec3 offWall =
        ReflectionDirection(-offFloor, glm::vec3(0.0F, 0.0F, 1.0F));
    const glm::vec3 expected = SkyRadiance(sky, offWall) * 0.5F;
    ASSERT_GT(glm::distance(expected, SkyRadiance(sky, offFloor) * 0.5F),
              0.05F);
    const auto texels =
        ReadFloatTexture(gBuffer.GetLightTexture(), kSize, kSize);
    for (int c = 0; c < 3; ++c)
        EXPECT_NEAR(texels[(kY * kSize + kX) * 4 + c], expected[c], 0.02F);
}

TEST_F(OpenGLRender, RoughFloorReflectsNothing) {
    // The same scene with the floor's roughness above the band's end: the
    // roughness gate discards the march, so the pixel that the mirror floor
    // fed with the panel's colour stays black. The panel pixel still shows
    // the panel — the pass ran and folded nothing onto the light target.
    GBuffer gBuffer(kSize, kSize);
    auto geometryShader = LoadShader("shaders/DSGeometryPass.vsh",
                                     "shaders/DSGeometryPass.fsh");
    auto marchShader = LoadShader("shaders/fullscreen.vsh",
                                  "shaders/DSScreenSpaceReflections.fsh");
    auto foldShader = LoadShader("shaders/fullscreen.vsh",
                                 "shaders/DSAddToLight.fsh");

    const auto floorMaterial = std::make_shared<Material>(
        gsl_lite::not_null{geometryShader});
    floorMaterial->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    floorMaterial->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    floorMaterial->SetOcclusionTexture(SolidTexture({255, 255, 255, 255}));
    floorMaterial->SetMetallic(1.0F);
    floorMaterial->SetRoughness(0.8F);  // above the band's end: no weight
    Mesh floorMesh(gsl_lite::not_null{floorMaterial},
                   Asset("models/cube2x2x2.obj").string());

    const auto panelMaterial = std::make_shared<Material>(
        gsl_lite::not_null{geometryShader});
    panelMaterial->SetEmissiveTexture(SolidTexture({255, 255, 255, 255}));
    panelMaterial->SetEmissiveColor({0.25F, 0.5F, 1.0F});
    Mesh panelMesh(gsl_lite::not_null{panelMaterial},
                   Asset("models/cube2x2x2.obj").string());

    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        floorMesh,
        Transform{.position = {0.0F, -5.0F, -4.0F}, .scale = glm::vec3(4.0F)},
        floorMaterial);
    queue.SubmitOpaqueMesh(
        panelMesh,
        Transform{.position = {0.0F, 0.8F, -4.0F},
                  .scale = glm::vec3(1.0F, 0.8F, 0.1F)},
        panelMaterial);

    Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    camera.SetExposure(Exposure(1.0F));

    FillGBufferForReflections(gBuffer, *geometryShader, camera, queue);

    ScreenSpaceReflections ssr(gsl_lite::not_null{marchShader},
                               gsl_lite::not_null{foldShader});
    ScreenSpaceReflectionSettings settings{.enabled = true,
                                           .stepScale = 4.0F};
    ssr.Render(gBuffer, camera, kSize, kSize, settings);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);

    const auto texels =
        ReadFloatTexture(gBuffer.GetLightTexture(), kSize, kSize);
    const std::size_t floorPixel =
        (static_cast<std::size_t>(3) * kSize + 64) * 4;
    // The mirror floor fed this pixel with the panel's colour; the rough
    // one must leave it at the floor's own emissive, black.
    EXPECT_NEAR(texels[floorPixel], 0.0F, 1e-3F);
    EXPECT_NEAR(texels[floorPixel + 1], 0.0F, 1e-3F);
    EXPECT_NEAR(texels[floorPixel + 2], 0.0F, 1e-3F);
    // The panel's own pixel keeps its pre-exposed colour: the pass ran.
    const std::size_t panelPixel = (static_cast<std::size_t>(80) * kSize + 64) * 4;
    EXPECT_NEAR(texels[panelPixel], 0.125F, 0.02F);
    EXPECT_NEAR(texels[panelPixel + 1], 0.25F, 0.02F);
    EXPECT_NEAR(texels[panelPixel + 2], 0.5F, 0.02F);
}

TEST_F(OpenGLRender, MissedMarchFallsBackToTheSky) {
    // A floor alone, smooth enough to reflect: where the march finds
    // nothing it takes the sky, and the reflection is the CPU twin's
    // colour — the gradient's, pre-exposed by the camera — times the
    // surface's reflectance, which the full-metal white floor makes 1.
    GBuffer gBuffer(kSize, kSize);
    auto geometryShader = LoadShader("shaders/DSGeometryPass.vsh",
                                     "shaders/DSGeometryPass.fsh");
    auto marchShader = LoadShader("shaders/fullscreen.vsh",
                                  "shaders/DSScreenSpaceReflections.fsh");
    auto foldShader = LoadShader("shaders/fullscreen.vsh",
                                 "shaders/DSAddToLight.fsh");

    const auto floorMaterial = std::make_shared<Material>(
        gsl_lite::not_null{geometryShader});
    floorMaterial->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    floorMaterial->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    floorMaterial->SetOcclusionTexture(SolidTexture({255, 255, 255, 255}));
    floorMaterial->SetMetallic(1.0F);
    floorMaterial->SetRoughness(0.2F);
    Mesh floorMesh(gsl_lite::not_null{floorMaterial},
                   Asset("models/cube2x2x2.obj").string());

    RenderQueue queue;
    queue.SubmitOpaqueMesh(
        floorMesh,
        Transform{.position = {0.0F, -5.0F, -4.0F}, .scale = glm::vec3(4.0F)},
        floorMaterial);

    Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    camera.SetExposure(Exposure(1.0F));

    FillGBufferForReflections(gBuffer, *geometryShader, camera, queue);

    // A gradient sky with the colours far enough apart that a wrong model
    // or a missing pre-exposure cannot pass.
    SkySettings sky{.enabled = true};
    sky.zenith = {0.1F, 0.3F, 0.9F};
    sky.horizon = {0.9F, 0.6F, 0.2F};
    sky.ground = {0.05F, 0.05F, 0.05F};

    ScreenSpaceReflections ssr(gsl_lite::not_null{marchShader},
                               gsl_lite::not_null{foldShader});
    ssr.SetSky(sky);
    ScreenSpaceReflectionSettings settings{.enabled = true,
                                           .stepScale = 4.0F};
    ssr.Render(gBuffer, camera, kSize, kSize, settings);
    EXPECT_EQ(glGetError(), GL_NO_ERROR);

    // The pixel whose reflection ray flies off over the floor's far end:
    // the camera ray through it meets the floor (y = -1) at z ≈ -4.03,
    // well inside the floor, and the reflected ray leaves the screen's
    // geometry behind and runs out of march steps.
    const glm::vec3 ray = CameraRay(64, 36);
    const glm::vec3 surface = ray * (-1.0F / ray.y);
    const glm::vec3 direction =
        ReflectionDirection(-surface, glm::vec3(0.0F, 1.0F, 0.0F));
    const glm::vec3 expected = SkyRadiance(sky, direction) * 0.5F;

    const std::size_t pixel = (static_cast<std::size_t>(36) * kSize + 64) * 4;
    const auto texels =
        ReadFloatTexture(gBuffer.GetLightTexture(), kSize, kSize);
    for (int c = 0; c < 3; ++c) {
        // The half-float scratch and the additive fold round the value
        // twice; a thousandth of the value plus a hundredth of a nit
        // covers that and the CPU/GPU sky difference the sky-chunk test
        // measures, and stays far below what a wrong branch or a missing
        // pre-exposure would be off by.
        EXPECT_NEAR(texels[pixel + c], expected[c],
                    0.01F + 0.01F * expected[c]);
    }
    EXPECT_GT(texels[pixel], 0.05F);
}

TEST_F(OpenGLRender, DeferredPipelineFoldsScreenSpaceReflectionsOnlyWhenWired) {
    // The wiring's three faces, one scene: a mirror-smooth metallic floor
    // under an emissive panel, driven through the whole deferred pipeline.
    // The floor's pixel whose reflection ray meets the panel takes the
    // panel's pre-exposed colour once the pipeline both holds the pass's
    // shaders and is given enabled settings; it stays the floor's own
    // black when either is missing, and the frame is untouched when the
    // settings disable the pass.
    Pipelines bare = MakePipelines();
    const auto floorMaterial = std::make_shared<Material>(
        gsl_lite::not_null{bare.meshShader});
    // A full-metal white floor with a flat normal map: its F0 is the base
    // colour, white, so the Fresnel reflectance is 1 at any angle and the
    // stored normal is exact.
    floorMaterial->SetBaseColorTexture(SolidSrgbTexture({255, 255, 255, 255}));
    floorMaterial->SetNormalTexture(SolidTexture({128, 128, 255, 255}));
    floorMaterial->SetOcclusionTexture(SolidTexture({255, 255, 255, 255}));
    floorMaterial->SetMetallic(1.0F);
    floorMaterial->SetRoughness(0.2F);  // below the band's start: full weight
    Mesh floorMesh(gsl_lite::not_null{floorMaterial},
                   Asset("models/cube2x2x2.obj").string());

    const auto panelMaterial = std::make_shared<Material>(
        gsl_lite::not_null{bare.meshShader});
    panelMaterial->SetEmissiveTexture(SolidTexture({255, 255, 255, 255}));
    panelMaterial->SetEmissiveColor({0.25F, 0.5F, 1.0F});
    Mesh panelMesh(gsl_lite::not_null{panelMaterial},
                   Asset("models/cube2x2x2.obj").string());

    RenderQueue queue;
    // The floor's top face sits at y = -1 (the 2x2x2 cube scaled 4 at
    // y = -5); the panel hangs at z = -4, its front face at z = -3.9.
    queue.SubmitOpaqueMesh(
        floorMesh,
        Transform{.position = {0.0F, -5.0F, -4.0F}, .scale = glm::vec3(4.0F)},
        floorMaterial);
    queue.SubmitOpaqueMesh(
        panelMesh,
        Transform{.position = {0.0F, 0.8F, -4.0F},
                  .scale = glm::vec3(1.0F, 0.8F, 0.1F)},
        panelMaterial);

    Camera camera(kSize, kSize, 60.0F, 0.1F, 100.0F);
    // An EV100 of 1 halves the light: the emissive and the fold both
    // pre-expose by the camera, and the expected colour below carries it.
    camera.SetExposure(Exposure(1.0F));
    const SceneView view{.camera = camera, .queue = queue};
    // The pixel whose reflection ray meets the panel: the camera ray
    // through it meets the floor (y = -1) at z ≈ -1.83, and reflecting
    // about the floor's up normal sends it to the panel's front face.
    const std::size_t floorPixel =
        (static_cast<std::size_t>(3) * kSize + 64) * 4;
    const auto render = [&](Pipelines& pipelines) {
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
        glClearColor(0.0F, 0.0F, 0.0F, 1.0F);
        glClear(GL_COLOR_BUFFER_BIT);
        pipelines.deferred->Render(view, *pipelines.forward);
        EXPECT_EQ(glGetError(), GL_NO_ERROR);
        return ReadFloatTexture(pipelines.gBuffer->GetLightTexture(), kSize,
                                kSize);
    };

    // The settings ask for reflections, but the pipeline was built without
    // either shader: there is no pass to fold, and the floor's pixel keeps
    // its own black.
    bare.deferred->SetScreenSpaceReflections(
        ScreenSpaceReflectionSettings{.enabled = true, .stepScale = 4.0F});
    const auto unwired = render(bare);
    EXPECT_NEAR(unwired[floorPixel], 0.0F, 1e-3F);

    // The shaders are there but the settings disable the pass: the frame
    // is the one without any reflections, texel for texel.
    Pipelines muted = MakePipelines(/*withScreenSpaceReflections=*/true);
    muted.deferred->SetScreenSpaceReflections(
        ScreenSpaceReflectionSettings{.enabled = false});
    EXPECT_EQ(render(muted), unwired);

    // Both wired: the pixel takes the panel's colour, pre-exposed — the
    // reflectance is 1 and the hit is near, central and unoccluded, so
    // every fade carries full weight.
    Pipelines wired = MakePipelines(/*withScreenSpaceReflections=*/true);
    wired.deferred->SetScreenSpaceReflections(
        ScreenSpaceReflectionSettings{.enabled = true, .stepScale = 4.0F});
    const auto folded = render(wired);
    EXPECT_NEAR(folded[floorPixel], 0.125F, 0.02F);
    EXPECT_NEAR(folded[floorPixel + 1], 0.25F, 0.02F);
    EXPECT_NEAR(folded[floorPixel + 2], 0.5F, 0.02F);
    EXPECT_GT(folded[floorPixel + 2], 3.0F * folded[floorPixel]);
}
