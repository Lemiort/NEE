#include "ShadowMapFBO.hpp"

#include <glad/gl.h>

#include <stdexcept>
#include <string>

#include "Texture.hpp"
#include "spdlog/spdlog.h"

ShadowMapFBO::ShadowMapFBO(GLsizei resolution) {
    if (!Resize(resolution)) {
        glDeleteFramebuffers(1, &m_fbo);
        glDeleteTextures(1, &m_shadowMap);
        throw std::runtime_error("Unable to create shadow-map framebuffer");
    }
}

ShadowMapFBO::~ShadowMapFBO() {
    if (m_fbo != 0) {
        glDeleteFramebuffers(1, &m_fbo);
    }
    if (m_shadowMap != 0) {
        glDeleteTextures(1, &m_shadowMap);
    }
}

bool ShadowMapFBO::Resize(GLsizei resolution) {
    if (resolution <= 0) {
        spdlog::error("Shadow-map dimensions must be positive");
        return false;
    }
    glDeleteFramebuffers(1, &m_fbo);
    glDeleteTextures(1, &m_shadowMap);
    m_fbo = 0;
    m_shadowMap = 0;
    glCreateTextures(GL_TEXTURE_2D, 1, &m_shadowMap);
    glTextureStorage2D(m_shadowMap, 1, GL_DEPTH_COMPONENT24, resolution,
                       resolution);
    // NEAREST + clamp to edge: the lookup compares single texels, and
    // clamping keeps out-of-map lookups from wrapping around.
    glTextureParameteri(m_shadowMap, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTextureParameteri(m_shadowMap, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTextureParameteri(m_shadowMap, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(m_shadowMap, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glCreateFramebuffers(1, &m_fbo);
    glNamedFramebufferTexture(m_fbo, GL_DEPTH_ATTACHMENT, m_shadowMap, 0);

    // check FBO status
    GLenum const status =
        glCheckNamedFramebufferStatus(m_fbo, GL_DRAW_FRAMEBUFFER);
    switch (status) {
        case GL_FRAMEBUFFER_COMPLETE:
            spdlog::info("Framebuffer complete.");
            return true;

        case GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT:
            spdlog::error(
                "Framebuffer incomplete: Attachment is NOT complete.");
            return false;

        case GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT:
            spdlog::error(
                "Framebuffer incomplete: No image is attached to FBO.");
            return false;

        case GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER:
            spdlog::error("Framebuffer incomplete: Draw buffer.");
            return false;

        case GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER:
            spdlog::error("Framebuffer incomplete: Read buffer.");
            return false;

        case GL_FRAMEBUFFER_UNSUPPORTED:
            spdlog::error(
                "Framebuffer incomplete: Unsupported by FBO implementation.");
            return false;

        default:
            spdlog::error("Framebuffer incomplete: Unknown error.");
            return false;
    }
}

void ShadowMapFBO::BindForWriting() const {
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
}

GLuint ShadowMapFBO::GetTexture() const { return m_shadowMap; }

std::string ShadowMapFBO::CheckShadowTexture() const {
    // Create a temporary object on the stack – no dynamic allocation needed
    const Texture2D tempTexture(m_shadowMap, false);
    return tempTexture.GetParameters();
}

void ShadowMapFBO::BindForReading(GLenum TextureUnit) const {
    glBindTextureUnit(TextureUnit - GL_TEXTURE0, m_shadowMap);
}
