#include "CubeShadowMapFBO.hpp"

#include <glad/gl.h>

#include <stdexcept>

#include "spdlog/spdlog.h"

CubeShadowMapFBO::CubeShadowMapFBO(GLsizei resolution) {
    if (!Resize(resolution)) {
        glDeleteFramebuffers(1, &m_fbo);
        glDeleteTextures(1, &m_cubeMap);
        throw std::runtime_error(
            "Unable to create cube shadow-map framebuffer");
    }
}

CubeShadowMapFBO::~CubeShadowMapFBO() {
    if (m_fbo != 0) {
        glDeleteFramebuffers(1, &m_fbo);
    }
    if (m_cubeMap != 0) {
        glDeleteTextures(1, &m_cubeMap);
    }
}

bool CubeShadowMapFBO::Resize(GLsizei resolution) {
    if (resolution <= 0) {
        spdlog::error("Cube shadow-map dimensions must be positive");
        return false;
    }
    glDeleteFramebuffers(1, &m_fbo);
    glDeleteTextures(1, &m_cubeMap);
    m_fbo = 0;
    m_cubeMap = 0;
    m_resolution = resolution;
    glCreateTextures(GL_TEXTURE_CUBE_MAP, 1, &m_cubeMap);
    // One glTextureStorage2D call allocates all six faces.
    glTextureStorage2D(m_cubeMap, 1, GL_DEPTH_COMPONENT24, resolution,
                       resolution);
    // NEAREST + clamp to edge, mirroring ShadowMapFBO.
    glTextureParameteri(m_cubeMap, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTextureParameteri(m_cubeMap, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTextureParameteri(m_cubeMap, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTextureParameteri(m_cubeMap, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    glCreateFramebuffers(1, &m_fbo);
    // The +X face starts attached; each face render rebinds the slot via
    // BindForWriting. A face is named through glFramebufferTexture2D's
    // textarget - its level parameter takes a mipmap level, not a face.
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT,
                           kFaces.front(), m_cubeMap, 0);

    // check FBO status
    GLenum const status =
        glCheckNamedFramebufferStatus(m_fbo, GL_DRAW_FRAMEBUFFER);
    switch (status) {
        case GL_FRAMEBUFFER_COMPLETE:
            spdlog::info("Cube shadow-map framebuffer complete.");
            return true;

        case GL_FRAMEBUFFER_INCOMPLETE_ATTACHMENT:
            spdlog::error(
                "Cube shadow-map framebuffer incomplete: Attachment is NOT "
                "complete.");
            return false;

        case GL_FRAMEBUFFER_INCOMPLETE_MISSING_ATTACHMENT:
            spdlog::error(
                "Cube shadow-map framebuffer incomplete: No image is attached "
                "to FBO.");
            return false;

        case GL_FRAMEBUFFER_INCOMPLETE_DRAW_BUFFER:
            spdlog::error("Cube shadow-map framebuffer incomplete: Draw "
                          "buffer.");
            return false;

        case GL_FRAMEBUFFER_INCOMPLETE_READ_BUFFER:
            spdlog::error("Cube shadow-map framebuffer incomplete: Read "
                          "buffer.");
            return false;

        case GL_FRAMEBUFFER_UNSUPPORTED:
            spdlog::error(
                "Cube shadow-map framebuffer incomplete: Unsupported by FBO "
                "implementation.");
            return false;

        default:
            spdlog::error("Cube shadow-map framebuffer incomplete: Unknown "
                          "error.");
            return false;
    }
}

void CubeShadowMapFBO::BindForWriting(GLenum face) const {
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    // The six faces share one attachment slot: each render rebinds it.
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, face,
                           m_cubeMap, 0);
}

GLuint CubeShadowMapFBO::GetTexture() const { return m_cubeMap; }

void CubeShadowMapFBO::BindForReading(GLenum TextureUnit) const {
    glBindTextureUnit(TextureUnit - GL_TEXTURE0, m_cubeMap);
}
