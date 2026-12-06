#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <list>
#include <unordered_map>
#include <utility>

namespace motion::detail {

    // Bounded process-wide LRU cache for immutable decoded E-mote PSB files
    // and their static GPU atlas textures (Web builds).
    //
    // Why this exists: D3DEmotePlayer::load() and EmoteObject::clone_guess()
    // construct a fresh ResourceManager with an empty module map on every
    // character transition/clone/re-entry. Without a bounded shared cache,
    // each 22-44 MiB character PSB is re-read from VLFS/HTTP, re-decrypted,
    // and re-uploaded to WebGL repeatedly during scene switches.
    template <typename Key, typename FileHandle, typename TextureEntry,
              typename KeyHash = std::hash<Key>,
              typename KeyEqual = std::equal_to<Key>>
    class WebPsbSharedCache final {
    public:
        static constexpr std::size_t kDefaultMaxBytes = 192u * 1024u * 1024u;
        static constexpr std::size_t kDefaultMaxEntries = 8u;

        explicit WebPsbSharedCache(
            std::size_t maxBytes = kDefaultMaxBytes,
            std::size_t maxEntries = kDefaultMaxEntries) noexcept
            : maxBytes_(maxBytes), maxEntries_(maxEntries) {}

        ~WebPsbSharedCache() { clear(); }

        WebPsbSharedCache(const WebPsbSharedCache &) = delete;
        WebPsbSharedCache &operator=(const WebPsbSharedCache &) = delete;

        bool findByKey(const Key &key, FileHandle &outFile, int &outSpec) {
            const auto it = byKey_.find(key);
            if(it == byKey_.end()) {
                return false;
            }
            const auto entryIt = it->second;
            touch(entryIt);
            outFile = entryIt->file;
            outSpec = entryIt->spec;
            return true;
        }

        void insert(const Key &key, const void *ownerId,
                    const FileHandle &file, int spec, std::size_t byteSize) {
            if(ownerId == nullptr || spec == 0 || maxEntries_ == 0 ||
               byteSize > maxBytes_) {
                return;
            }

            if(const auto existing = byKey_.find(key);
               existing != byKey_.end()) {
                eraseEntry(existing->second);
            }
            if(const auto existingOwner = byOwner_.find(ownerId);
               existingOwner != byOwner_.end()) {
                eraseEntry(existingOwner->second);
            }

            while(!lru_.empty() &&
                  (lru_.size() >= maxEntries_ ||
                   totalBytes_ + byteSize > maxBytes_)) {
                eraseEntry(std::prev(lru_.end()));
            }

            lru_.emplace_front(key, ownerId, file, spec, byteSize);
            const auto inserted = lru_.begin();
            byKey_.emplace(inserted->key, inserted);
            byOwner_.emplace(inserted->ownerId, inserted);
            totalBytes_ += byteSize;
        }

        void evictKey(const Key &key) {
            const auto it = byKey_.find(key);
            if(it != byKey_.end()) {
                eraseEntry(it->second);
            }
        }

        template <typename TexturePtr>
        TexturePtr findTexture(const void *ownerId,
                               const void *renderManager,
                               const Key &groupKey) {
            if(ownerId == nullptr || renderManager == nullptr) {
                return nullptr;
            }
            const auto it = byOwner_.find(ownerId);
            if(it == byOwner_.end()) {
                return nullptr;
            }
            auto &entry = *it->second;
            if(entry.renderManager != renderManager) {
                return nullptr;
            }
            const auto texIt = entry.winTextures.find(groupKey);
            if(texIt == entry.winTextures.end()) {
                return nullptr;
            }
            touch(it->second);
            return texIt->second.texture;
        }

        template <typename TexturePtr>
        void storeTexture(const void *ownerId, const void *renderManager,
                          const Key &groupKey, TexturePtr texture) {
            if(ownerId == nullptr || renderManager == nullptr ||
               texture == nullptr) {
                return;
            }
            const auto it = byOwner_.find(ownerId);
            if(it == byOwner_.end()) {
                return;
            }
            auto &entry = *it->second;
            if(entry.renderManager != renderManager) {
                entry.winTextures.clear();
                entry.renderManager = renderManager;
            }
            entry.winTextures[groupKey].setTexture(texture);
            touch(it->second);
        }

        void clear() noexcept {
            byKey_.clear();
            byOwner_.clear();
            for(auto &entry : lru_) {
                entry.winTextures.clear();
            }
            lru_.clear();
            totalBytes_ = 0;
        }

        [[nodiscard]] std::size_t totalBytes() const noexcept {
            return totalBytes_;
        }
        [[nodiscard]] std::size_t entryCount() const noexcept {
            return lru_.size();
        }

    private:
        using TextureMap =
            std::unordered_map<Key, TextureEntry, KeyHash, KeyEqual>;

        struct Entry {
            Entry(Key k, const void *o, FileHandle f, int s, std::size_t b)
                : key(std::move(k)),
                  ownerId(o),
                  file(std::move(f)),
                  spec(s),
                  byteSize(b) {}

            // Member declaration order ensures winTextures releases GPU
            // textures before file releases the underlying PSBRawOwner.
            Key key;
            const void *ownerId = nullptr;
            FileHandle file;
            int spec = 0;
            std::size_t byteSize = 0;
            const void *renderManager = nullptr;
            TextureMap winTextures;
        };

        using EntryList = std::list<Entry>;
        using EntryIter = typename EntryList::iterator;

        void touch(EntryIter it) noexcept {
            if(it != lru_.begin()) {
                lru_.splice(lru_.begin(), lru_, it);
            }
        }

        void eraseEntry(EntryIter it) noexcept {
            byKey_.erase(it->key);
            byOwner_.erase(it->ownerId);
            totalBytes_ -= it->byteSize;
            it->winTextures.clear();
            lru_.erase(it);
        }

        std::size_t maxBytes_;
        std::size_t maxEntries_;
        std::size_t totalBytes_ = 0;
        EntryList lru_;
        std::unordered_map<Key, EntryIter, KeyHash, KeyEqual> byKey_;
        std::unordered_map<const void *, EntryIter> byOwner_;
    };

} // namespace motion::detail
