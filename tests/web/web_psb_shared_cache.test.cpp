#include "cpp/plugins/motionplayer/WebPsbSharedCache.h"

#include <cassert>
#include <cstddef>
#include <iostream>
#include <memory>
#include <string>

namespace {

    struct FakeOwner {
        std::string label;
        int *destructions = nullptr;

        FakeOwner(std::string name, int *counter)
            : label(std::move(name)), destructions(counter) {}
        ~FakeOwner() {
            if(destructions) {
                ++(*destructions);
            }
        }
    };

    struct FakeTexture {
        std::string name;
        int refCount = 0;
        int *destructions = nullptr;

        FakeTexture(std::string n, int *counter)
            : name(std::move(n)), destructions(counter) {}
        ~FakeTexture() {
            if(destructions) {
                ++(*destructions);
            }
        }
        void AddRef() { ++refCount; }
        void Release() {
            if(--refCount == 0) {
                delete this;
            }
        }
    };

    struct FakeTextureEntry {
        FakeTexture *texture = nullptr;

        FakeTextureEntry() = default;
        ~FakeTextureEntry() {
            if(texture) {
                texture->Release();
            }
        }
        FakeTextureEntry(const FakeTextureEntry &) = delete;
        FakeTextureEntry &operator=(const FakeTextureEntry &) = delete;
        FakeTextureEntry(FakeTextureEntry &&other) noexcept
            : texture(other.texture) {
            other.texture = nullptr;
        }
        FakeTextureEntry &operator=(FakeTextureEntry &&other) noexcept {
            if(this != &other) {
                if(texture) {
                    texture->Release();
                }
                texture = other.texture;
                other.texture = nullptr;
            }
            return *this;
        }

        void setTexture(FakeTexture *value) {
            if(value == texture) {
                return;
            }
            if(texture) {
                texture->Release();
            }
            texture = value;
            if(value) {
                value->AddRef();
            }
        }
    };

    using TestCache = motion::detail::WebPsbSharedCache<
        std::string, std::shared_ptr<FakeOwner>, FakeTextureEntry>;

    void testHitAndMruEviction() {
        int ownerDestructions = 0;
        int texDestructions = 0;
        TestCache cache(100, 4);

        auto o1 = std::make_shared<FakeOwner>("shigure", &ownerDestructions);
        auto o2 = std::make_shared<FakeOwner>("azuki", &ownerDestructions);
        auto o3 = std::make_shared<FakeOwner>("coconut", &ownerDestructions);
        const void *id1 = o1.get();
        const void *id2 = o2.get();
        const void *id3 = o3.get();

        cache.insert("shigure.psb", id1, o1, 2, 45);
        cache.insert("azuki.psb", id2, o2, 2, 45);
        assert(cache.entryCount() == 2);
        assert(cache.totalBytes() == 90);

        // Attach static texture to o1 and verify reuse + refcounting.
        int rm1 = 1;
        int rm2 = 2;
        auto *tex1 = new FakeTexture("atlas_shigure", &texDestructions);
        tex1->AddRef();
        cache.storeTexture(id1, &rm1, "src/body", tex1);
        tex1->Release(); // cache is now sole owner (refCount == 1)
        assert(texDestructions == 0);
        assert(cache.findTexture<FakeTexture *>(id1, &rm1, "src/body") == tex1);
        // RenderManager mismatch must never return stale GL textures.
        assert(cache.findTexture<FakeTexture *>(id1, &rm2, "src/body") == nullptr);

        // Touch o1 so o2 becomes the LRU entry.
        std::shared_ptr<FakeOwner> hit;
        int spec = 0;
        assert(cache.findByKey("shigure.psb", hit, spec));
        assert(hit.get() == id1);
        assert(spec == 2);
        hit.reset();

        // Drop external refs so cache eviction triggers destruction.
        o1.reset();
        o2.reset();

        // Inserting 45 bytes into a 100-byte cache holding 90 bytes must evict
        // LRU entry o2 ("azuki.psb"), preserving MRU entry o1 ("shigure.psb").
        cache.insert("coconut.psb", id3, o3, 1, 45);
        o3.reset();
        assert(cache.entryCount() == 2);
        assert(cache.totalBytes() == 90);
        assert(ownerDestructions == 1);
        assert(!cache.findByKey("azuki.psb", hit, spec));
        assert(cache.findByKey("shigure.psb", hit, spec));
        assert(hit.get() == id1);
        assert(spec == 2);
        hit.reset();
        assert(cache.findTexture<FakeTexture *>(id1, &rm1, "src/body") == tex1);

        // Replacing renderManager for an owner clears stale textures.
        auto *tex2 = new FakeTexture("atlas_shigure_rm2", &texDestructions);
        tex2->AddRef();
        cache.storeTexture(id1, &rm2, "src/body", tex2);
        tex2->Release();
        assert(texDestructions == 1);
        assert(cache.findTexture<FakeTexture *>(id1, &rm1, "src/body") == nullptr);
        assert(cache.findTexture<FakeTexture *>(id1, &rm2, "src/body") == tex2);

        // Clear releases remaining textures and owners cleanly.
        cache.clear();
        assert(cache.entryCount() == 0);
        assert(cache.totalBytes() == 0);
        assert(texDestructions == 2);
        assert(ownerDestructions == 3);
    }

    void testOversizeAndEntryLimitAndEvictKey() {
        int ownerDestructions = 0;
        TestCache cache(100, 2);

        auto big = std::make_shared<FakeOwner>("huge", &ownerDestructions);
        cache.insert("huge.psb", big.get(), big, 2, 101);
        assert(cache.entryCount() == 0);
        assert(cache.totalBytes() == 0);
        big.reset();
        assert(ownerDestructions == 1);

        auto a = std::make_shared<FakeOwner>("a", &ownerDestructions);
        auto b = std::make_shared<FakeOwner>("b", &ownerDestructions);
        auto c = std::make_shared<FakeOwner>("c", &ownerDestructions);
        cache.insert("a.psb", a.get(), a, 2, 10);
        cache.insert("b.psb", b.get(), b, 2, 10);
        cache.insert("c.psb", c.get(), c, 2, 10);
        a.reset();
        b.reset();
        c.reset();

        // maxEntries = 2 evicted a.psb even though total bytes < 100.
        assert(cache.entryCount() == 2);
        assert(cache.totalBytes() == 20);
        assert(ownerDestructions == 2);

        // Explicit key eviction removes b.psb (e.g. file unlinked).
        cache.evictKey("b.psb");
        assert(cache.entryCount() == 1);
        assert(cache.totalBytes() == 10);
        assert(ownerDestructions == 3);
    }

} // namespace

int main() {
    testHitAndMruEviction();
    testOversizeAndEntryLimitAndEvictKey();
    std::cout << "WebPsbSharedCache tests passed\n";
    return 0;
}
