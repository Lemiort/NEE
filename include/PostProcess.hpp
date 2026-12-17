#ifndef POST_PROCESS_HPP_INCLUDED
#define POST_PROCESS_HPP_INCLUDED

#include <glad/gl.h>

#include <gsl-lite/gsl-lite.hpp>
#include <memory>

#include "BloomPass.hpp"
#include "Camera.hpp"
#include "Shader.hpp"
#include "Sky.hpp"
#include "SkyLighting.hpp"
#include "VertexArray.hpp"

// How the HDR light of a frame becomes screen colors: scaled by 2^`exposure`,
// then compressed by the operator. None only clamps to 1, which with an
// exposure correction of 0 is how frames looked before HDR.
enum class ToneMapOperator { None, Reinhard, Aces };

struct ToneMapping {
    ToneMapOperator op{ToneMapOperator::None};
    // The exposure correction in stops, on top of the camera's exposure: the
    // frame's light is scaled by 2^exposure before tone mapping. 0 leaves the
    // camera's exposure as the pipelines pre-exposed it.
    float exposure{0.0F};
};

struct PostProcessResources {
    // shaders/tonemap.vsh and shaders/tonemap.fsh.
    gsl_lite::not_null<std::shared_ptr<Shader>> toneMapShader;
    // shaders/fullscreen.vsh with shaders/bloom_downsample.fsh, and with
    // shaders/bloom_upsample.fsh.
    gsl_lite::not_null<std::shared_ptr<Shader>> bloomDownsampleShader;
    gsl_lite::not_null<std::shared_ptr<Shader>> bloomUpsampleShader;
    // shaders/sky.vsh and shaders/sky.fsh.
    gsl_lite::not_null<std::shared_ptr<Shader>> skyShader;
};

// The passes that turn a pipeline's HDR light target into the frame: the
// procedural sky behind the scene, then bloom and tone mapping into the
// window. Pipelines share one, so its settings apply to whichever renders.
class PostProcess {
public:
    explicit PostProcess(PostProcessResources resources);
    PostProcess(const PostProcess&) = delete;
    PostProcess& operator=(const PostProcess&) = delete;
    PostProcess(PostProcess&&) = delete;
    PostProcess& operator=(PostProcess&&) = delete;

    void SetToneMapping(const ToneMapping& toneMapping) {
        toneMapping_ = toneMapping;
    }
    [[nodiscard]] const ToneMapping& GetToneMapping() const noexcept {
        return toneMapping_;
    }
    // Bloom is off (strength 0) until set.
    void SetBloom(const BloomSettings& bloom) { bloom_ = bloom; }
    [[nodiscard]] const BloomSettings& GetBloom() const noexcept {
        return bloom_;
    }
    // The sky is off (a black background) until set; see SkySettings.
    // Setting it also works out the ambient light it gives the scene, which
    // takes a few milliseconds: set it when it changes, not every frame.
    void SetSky(const SkySettings& sky);
    [[nodiscard]] const SkySettings& GetSky() const noexcept { return sky_; }
    // The light from all around that the pipelines add to every surface:
    // the sky's while it is on, otherwise light of `luminance` nits from
    // every direction (0, none, by default).
    void SetAmbientLuminance(const glm::vec3& luminance);
    [[nodiscard]] const SkyIrradiance& GetAmbient() const noexcept {
        return ambient_;
    }

    // Draws the sky into the bound light target wherever the depth buffer is
    // still at the far plane. Does nothing while the sky is off.
    void DrawSky(const Camera& camera);

    // Bloom and tone mapping of `lightTexture` into the window's
    // framebuffer, pixel for pixel.
    void Present(GLuint lightTexture, const Camera& camera);

private:
    gsl_lite::not_null<std::shared_ptr<Shader>> toneMapShader_;
    gsl_lite::not_null<std::shared_ptr<Shader>> skyShader_;
    void UpdateAmbient();

    SkySettings sky_;
    glm::vec3 ambientLuminance_{0.0F};
    SkyIrradiance ambient_;
    ToneMapping toneMapping_;
    BloomSettings bloom_;
    BloomPass bloomPass_;
    VertexArray fullscreenVertexArray_;
};

#endif  // POST_PROCESS_HPP_INCLUDED