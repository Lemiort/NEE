#include "TextureCache.hpp"

#include <exception>
#include <expected>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>

#include "AsyncAssetLoader.hpp"
#include "ColorSpace.hpp"
#include "Texture.hpp"
#include "spdlog/spdlog.h"

std::shared_ptr<Texture2D> TextureCache::Load(const std::string& path,
                                              ColorSpace colorSpace) {
    auto texture = Find(path, colorSpace);
    if (texture != nullptr || path.empty()) {
        return texture;
    }
    auto image = DecodeImage(path, colorSpace);
    if (!image) {
        return nullptr;
    }
    texture = std::make_shared<Texture2D>(*std::move(image));
    textures_.emplace(Key{path, colorSpace}, texture);
    return texture;
}

void TextureCache::LoadAsync(AsyncAssetLoader& loader, const std::string& path,
                             ColorSpace colorSpace) {
    const auto key = std::make_shared<const Key>(path, colorSpace);
    if (path.empty() || textures_.contains(*key) || !loading_[*key].expired()) {
        return;
    }
    loading_[*key] = key;
    loader.Enqueue(
        path, [key] { return DecodeImage(key->first, key->second); },
        [this,
         key](std::expected<std::optional<DecodedImage>, std::exception_ptr>
                  image) {
            loading_.erase(*key);
            if (!image || !*image) {
                spdlog::warn("Texture '{}' is not available", key->first);
            } else if (!textures_.contains(*key)) {
                textures_.emplace(
                    *key, std::make_shared<Texture2D>(**std::move(image)));
            }
        });
}

std::shared_ptr<Texture2D> TextureCache::Find(const std::string& path,
                                              ColorSpace colorSpace) const {
    const auto found = textures_.find({path, colorSpace});
    return found != textures_.end() ? found->second : nullptr;
}

void TextureCache::ReleaseUnused() {
    std::erase_if(textures_, [](const auto& entry) {
        return entry.second.use_count() == 1;
    });
}
