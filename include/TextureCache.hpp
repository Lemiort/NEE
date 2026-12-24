#ifndef TEXTURE_CACHE_HPP_INCLUDED
#define TEXTURE_CACHE_HPP_INCLUDED

#include <map>
#include <memory>
#include <string>
#include <utility>

#include "ColorSpace.hpp"
#include "Texture.hpp"

class AsyncAssetLoader;

// Loads each image once per color space and shares the texture between
// everything that asks for it. Paths are compared as written, and an empty one
// stands for no texture. Used from the thread that owns the GL context, which
// must still be current when the cache is destroyed.
class TextureCache {
public:
    // Null when the image cannot be loaded; the failure is logged.
    std::shared_ptr<Texture2D> Load(const std::string& path,
                                    ColorSpace colorSpace);
    // Decodes on a worker of `loader`, whose Poll then uploads the texture for
    // Find to return. Does nothing for a texture that is loaded or on its way.
    // The cache must outlive the loader. After AsyncAssetLoader::Cancel a
    // texture can be requested again, once a decode that was already running
    // has ended.
    void LoadAsync(AsyncAssetLoader& loader, const std::string& path,
                   ColorSpace colorSpace);
    // Null for a texture that is not loaded.
    [[nodiscard]] std::shared_ptr<Texture2D> Find(const std::string& path,
                                                  ColorSpace colorSpace) const;
    // Deletes the textures nothing outside the cache holds.
    void ReleaseUnused();

private:
    using Key = std::pair<std::string, ColorSpace>;
    std::map<Key, std::shared_ptr<Texture2D>> textures_;
    // Owned by the loader's tasks, so they expire when it is cancelled.
    std::map<Key, std::weak_ptr<const Key>> loading_;
};

#endif  // TEXTURE_CACHE_HPP_INCLUDED
