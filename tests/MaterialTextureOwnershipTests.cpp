#include <glad/gl.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <thread>
#include <utility>
#include <vector>

#include "AsyncAssetLoader.hpp"
#include "Material.hpp"
#include "Shader.hpp"
#include "Texture.hpp"
#include "TextureCache.hpp"

// Isolate texture ownership from shader compilation and a window-system
// context. Material and Texture use their production implementations and mocked
// GL calls.
Shader::Shader(MaterialUse materialUse) : materialUse_(materialUse) {}
Shader::~Shader() = default;
void Shader::Use() {}
void Shader::Link() {}
GLint Shader::GetUniformLocation(std::string_view) const { return 0; }
void Shader::SetMaterialVectors(
    std::span<const std::pair<std::string, glm::vec4>>) {}

namespace {
std::vector<GLuint> deletedTextures;
std::vector<std::pair<GLenum, GLuint>> textureBindings;
GLuint nextTexture = 1;

void GLAD_API_PTR DeleteTextures(GLsizei count, const GLuint* textures) {
    for (GLsizei i = 0; i < count; ++i) {
        if (textures[i] != 0) deletedTextures.push_back(textures[i]);
    }
}

class MaterialTextureOwnership : public testing::Test {
protected:
    void SetUp() override {
        deletedTextures.clear();
        textureBindings.clear();
        nextTexture = 1;
        glad_glDeleteTextures = DeleteTextures;
        glad_glBindTextures = [](GLuint first, GLsizei count,
                                 const GLuint* textures) {
            for (GLsizei i = 0; i < count; ++i)
                textureBindings.emplace_back(GL_TEXTURE0 + first + i,
                                             textures[i]);
        };
        glad_glGetIntegerv = [](GLenum parameter, GLint* value) {
            *value = parameter == GL_UNPACK_ALIGNMENT ? 4 : 16;
        };
        glad_glPixelStorei = [](GLenum, GLint) {};
        glad_glGetUniformLocation = [](GLuint, const GLchar*) -> GLint {
            return 0;
        };
        glad_glProgramUniform1i = [](GLuint, GLint, GLint) {};
        glad_glProgramUniform1f = [](GLuint, GLint, GLfloat) {};
        glad_glProgramUniform3f = [](GLuint, GLint, GLfloat, GLfloat, GLfloat) {
        };
        glad_glCreateTextures = [](GLenum, GLsizei count, GLuint* textures) {
            for (GLsizei i = 0; i < count; ++i) textures[i] = nextTexture++;
        };
        glad_glTextureStorage2D = [](GLuint, GLsizei, GLenum, GLsizei,
                                     GLsizei) {};
        glad_glTextureSubImage2D = [](GLuint, GLint, GLint, GLint, GLsizei,
                                      GLsizei, GLenum, GLenum, const void*) {};
        glad_glGenerateTextureMipmap = [](GLuint) {};
        glad_glTextureParameteri = [](GLuint, GLenum, GLint) {};
    }

    static bool WasDeleted(GLuint texture) {
        return std::ranges::find(deletedTextures, texture) !=
               deletedTextures.end();
    }
};

TEST_F(MaterialTextureOwnership, DestructionPreservesBorrowedAttachments) {
    constexpr GLuint positionTexture = 10001;
    constexpr GLuint normalTexture = 10002;
    {
        Material material(gsl_lite::not_null{std::make_shared<Shader>()});
        material.SetTexture(positionTexture, 5);
        material.SetTexture(normalTexture, 6);
        material.Use();
        EXPECT_NE(std::ranges::find(
                      textureBindings,
                      std::pair<GLenum, GLuint>{GL_TEXTURE5, positionTexture}),
                  textureBindings.end());
        EXPECT_NE(std::ranges::find(
                      textureBindings,
                      std::pair<GLenum, GLuint>{GL_TEXTURE6, normalTexture}),
                  textureBindings.end());
    }
    EXPECT_FALSE(WasDeleted(positionTexture));
    EXPECT_FALSE(WasDeleted(normalTexture));
}

TEST_F(MaterialTextureOwnership, AShaderWithoutMaterialsBindsNoTextures) {
    Material material(gsl_lite::not_null{std::make_shared<Shader>()});
    material.SetTexture(10001, 5);
    Shader depthOnly(MaterialUse::None);
    material.UseWithShader(depthOnly, 1.0F);
    EXPECT_TRUE(textureBindings.empty());
    Shader full;
    material.UseWithShader(full, 1.0F);
    EXPECT_FALSE(textureBindings.empty());
}

TEST_F(MaterialTextureOwnership, RebindingPreservesOldAndNewAttachments) {
    constexpr GLuint oldTexture = 10001;
    constexpr GLuint newTexture = 10002;
    {
        Material material(gsl_lite::not_null{std::make_shared<Shader>()});
        material.SetTexture(oldTexture, 5);
        material.Use();
        material.SetTexture(newTexture, 5);
        material.Use();
    }
    EXPECT_FALSE(WasDeleted(oldTexture));
    EXPECT_FALSE(WasDeleted(newTexture));
}

TEST_F(MaterialTextureOwnership, EmissiveTextureTakesTheLastUnit) {
    // The mock reports 16 texture units, so the emissive map binds to unit 15
    // and custom textures may no longer use it.
    constexpr GLuint emissiveTexture = 10001;
    constexpr GLuint customTexture = 10002;
    Material material(gsl_lite::not_null{std::make_shared<Shader>()});
    EXPECT_EQ(material.GetEmissiveTextureUnit(), 15U);
    material.SetEmissiveTexture(std::make_shared<Texture2D>(emissiveTexture));
    EXPECT_THROW(material.SetTexture(customTexture, 15), std::out_of_range);
    material.Use();
    EXPECT_NE(std::ranges::find(
                  textureBindings,
                  std::pair<GLenum, GLuint>{GL_TEXTURE15, emissiveTexture}),
              textureBindings.end());
    EXPECT_EQ(std::ranges::find(
                  textureBindings,
                  std::pair<GLenum, GLuint>{GL_TEXTURE15, customTexture}),
              textureBindings.end());
}

TEST_F(MaterialTextureOwnership, BorrowedSharedTextureRemainsOwnedByCaller) {
    constexpr GLuint textureId = 10001;
    auto texture = std::make_shared<Texture2D>(textureId);
    {
        Material material(gsl_lite::not_null{std::make_shared<Shader>()});
        material.SetTexture(texture, 5);
        material.Use();
    }
    EXPECT_FALSE(WasDeleted(textureId));
    texture.reset();
    EXPECT_EQ(std::ranges::count(deletedTextures, textureId), 1);
}

TEST_F(MaterialTextureOwnership, DefaultTexturesLoadOnceWhileAMaterialLives) {
    constexpr GLuint replacement = 10001;
    const auto shader = std::make_shared<Shader>();
    GLuint loadedOnce = 0;
    {
        Material first(gsl_lite::not_null{shader});
        loadedOnce = nextTexture;
        const auto texture = std::make_shared<Texture2D>(replacement);
        first.SetBaseColorTexture(texture);
        first.SetNormalTexture(texture);
        first.SetMetallicRoughnessTexture(texture);
        first.SetOcclusionTexture(texture);
        first.SetShadowTexture(texture);
        first.SetEmissiveTexture(texture);
        const Material second(gsl_lite::not_null{shader});
        EXPECT_EQ(nextTexture, loadedOnce);
    }
    for (GLuint texture = 1; texture < loadedOnce; ++texture) {
        EXPECT_EQ(std::ranges::count(deletedTextures, texture), 1);
    }
    const Material afterwards(gsl_lite::not_null{shader});
    EXPECT_GT(nextTexture, loadedOnce);
}

TEST_F(MaterialTextureOwnership, OcclusionTextureTakesUnitFour) {
    // Unit 4 belongs to the occlusion map: custom textures may not use it.
    constexpr GLuint occlusionTexture = 10001;
    constexpr GLuint customTexture = 10002;
    Material material(gsl_lite::not_null{std::make_shared<Shader>()});
    material.SetOcclusionTexture(std::make_shared<Texture2D>(occlusionTexture));
    EXPECT_THROW(material.SetTexture(customTexture, 4), std::out_of_range);
    EXPECT_THROW(
        material.SetTexture(std::make_shared<Texture2D>(customTexture), 0),
        std::out_of_range);
    material.Use();
    EXPECT_NE(std::ranges::find(
                  textureBindings,
                  std::pair<GLenum, GLuint>{GL_TEXTURE4, occlusionTexture}),
              textureBindings.end());
    EXPECT_EQ(std::ranges::find(
                  textureBindings,
                  std::pair<GLenum, GLuint>{GL_TEXTURE4, customTexture}),
              textureBindings.end());
}

constexpr auto kImage = "textures/white.png";

// Delivers what the loader was asked for, or gives up after a while.
void FinishLoading(AsyncAssetLoader& loader) {
    using namespace std::chrono_literals;
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    const auto isDone = [&loader] {
        const auto status = loader.GetStatus();
        return status.done == status.total;
    };
    while (!isDone() && std::chrono::steady_clock::now() < deadline) {
        loader.Poll();
        std::this_thread::sleep_for(1ms);
    }
    ASSERT_TRUE(isDone());
}

TEST_F(MaterialTextureOwnership, CacheSharesATexturePerPathAndColorSpace) {
    TextureCache cache;
    EXPECT_EQ(cache.Find(kImage, ColorSpace::Srgb), nullptr);
    const auto color = cache.Load(kImage, ColorSpace::Srgb);
    ASSERT_NE(color, nullptr);
    EXPECT_EQ(cache.Load(kImage, ColorSpace::Srgb), color);
    EXPECT_EQ(cache.Find(kImage, ColorSpace::Srgb), color);

    const auto data = cache.Load(kImage, ColorSpace::Linear);
    ASSERT_NE(data, nullptr);
    EXPECT_NE(data, color);

    EXPECT_EQ(cache.Load("textures/missing.png", ColorSpace::Srgb), nullptr);
    EXPECT_EQ(cache.Load("", ColorSpace::Srgb), nullptr);
}

TEST_F(MaterialTextureOwnership, CacheReleasesOnlyUnusedTextures) {
    TextureCache cache;
    const auto used = cache.Load(kImage, ColorSpace::Srgb);
    const GLuint unused =
        cache.Load(kImage, ColorSpace::Linear)->GetTextureID();
    EXPECT_FALSE(WasDeleted(unused));

    cache.ReleaseUnused();
    EXPECT_TRUE(WasDeleted(unused));
    EXPECT_EQ(cache.Find(kImage, ColorSpace::Linear), nullptr);
    EXPECT_FALSE(WasDeleted(used->GetTextureID()));
    EXPECT_EQ(cache.Find(kImage, ColorSpace::Srgb), used);
}

TEST_F(MaterialTextureOwnership, CacheLoadsInTheBackgroundOnce) {
    TextureCache cache;
    AsyncAssetLoader loader;
    cache.LoadAsync(loader, kImage, ColorSpace::Srgb);
    cache.LoadAsync(loader, kImage, ColorSpace::Srgb);
    cache.LoadAsync(loader, "", ColorSpace::Srgb);
    EXPECT_EQ(loader.GetStatus().total, 1U);
    // Loaded directly in the meantime, the texture stays the shared one.
    const auto texture = cache.Load(kImage, ColorSpace::Srgb);
    FinishLoading(loader);
    EXPECT_EQ(cache.Find(kImage, ColorSpace::Srgb), texture);

    cache.LoadAsync(loader, kImage, ColorSpace::Srgb);
    EXPECT_EQ(loader.GetStatus().total, 1U);
    cache.LoadAsync(loader, kImage, ColorSpace::Linear);
    cache.LoadAsync(loader, "textures/missing.png", ColorSpace::Srgb);
    FinishLoading(loader);
    EXPECT_NE(cache.Find(kImage, ColorSpace::Linear), nullptr);
    EXPECT_EQ(cache.Find("textures/missing.png", ColorSpace::Srgb), nullptr);
}

TEST_F(MaterialTextureOwnership, CacheLoadsAgainAfterACancel) {
    using namespace std::chrono_literals;
    TextureCache cache;
    AsyncAssetLoader loader;
    cache.LoadAsync(loader, kImage, ColorSpace::Srgb);
    loader.Cancel();
    const auto deadline = std::chrono::steady_clock::now() + 5s;
    // Asked again until a decode that was already running has ended.
    while (loader.GetStatus().total == 0 &&
           std::chrono::steady_clock::now() < deadline) {
        cache.LoadAsync(loader, kImage, ColorSpace::Srgb);
        std::this_thread::sleep_for(1ms);
    }
    FinishLoading(loader);
    EXPECT_NE(cache.Find(kImage, ColorSpace::Srgb), nullptr);
}
}  // namespace
