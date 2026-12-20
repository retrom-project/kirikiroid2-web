#include "tjsCommHead.h"
#include "HostStructuredSave.h"
#include "StorageIntf.h"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace {
std::uint32_t little32(const unsigned char *p) {
    return p[0] | (std::uint32_t(p[1]) << 8) |
           (std::uint32_t(p[2]) << 16) | (std::uint32_t(p[3]) << 24);
}
unsigned little16(const unsigned char *p) { return p[0] | (unsigned(p[1]) << 8); }

struct ParsedSavePath {
    std::string full_path;
    std::string dir;
    std::string stem;
    std::string ext;
};

struct SavedLayerImageRecord {
    ParsedSavePath path;
    int width = 0;
    int height = 0;
    std::vector<unsigned char> rgba;
    std::chrono::steady_clock::time_point saved_at{};
};

constexpr std::size_t kMaxRecentLayerImages = 4;
constexpr auto kSplitSaveWindow = std::chrono::seconds(5);

std::vector<SavedLayerImageRecord> &recentLayerImages() {
    static std::vector<SavedLayerImageRecord> records;
    return records;
}

bool parseSavePath(const ttstr &name, ParsedSavePath &out) {
    if(name.IsEmpty()) return false;
    std::string normalized = TVPNormalizeStorageName(name).AsStdString();
    if(normalized.empty()) return false;
    for(char &c : normalized) {
        if(c == '\\') c = '/';
        else if(c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    if(normalized.find('>') != std::string::npos ||
       normalized.compare(0, 6, "arc://") == 0) {
        return false;
    }
    const std::size_t slash = normalized.rfind('/');
    const std::string base =
        slash == std::string::npos ? normalized : normalized.substr(slash + 1);
    if(base.empty()) return false;
    const std::size_t dot = base.rfind('.');
    out.full_path = std::move(normalized);
    out.dir = slash == std::string::npos ? std::string() : out.full_path.substr(0, slash + 1);
    out.stem = dot == std::string::npos ? base : base.substr(0, dot);
    out.ext = dot == std::string::npos ? std::string() : base.substr(dot);
    return !out.stem.empty();
}

bool isImageExtension(const std::string &ext) {
    return ext == ".bmp" || ext == ".png" || ext == ".jpg" || ext == ".jpeg" ||
           ext == ".tlg" || ext == ".tlg5" || ext == ".tlg6" ||
           ext == ".webp" || ext == ".dds";
}

std::string trailingSlotDigits(const std::string &stem) {
    std::size_t end = stem.size();
    std::size_t start = end;
    while(start > 0 && stem[start - 1] >= '0' && stem[start - 1] <= '9') {
        --start;
    }
    if(start == end) return {};
    while(start + 1 < end && stem[start] == '0') {
        ++start;
    }
    return stem.substr(start, end - start);
}

bool matchesSplitSavePair(const ParsedSavePath &imagePath,
                          const ParsedSavePath &dataPath) {
    if(imagePath.dir != dataPath.dir ||
       imagePath.full_path == dataPath.full_path ||
       isImageExtension(dataPath.ext)) {
        return false;
    }
    if(imagePath.stem == dataPath.stem) return true;
    const std::string imgSlot = trailingSlotDigits(imagePath.stem);
    if(imgSlot.empty()) return false;
    return imgSlot == trailingSlotDigits(dataPath.stem);
}

void pruneExpiredLayerImages(std::chrono::steady_clock::time_point now) {
    auto &records = recentLayerImages();
    records.erase(
        std::remove_if(records.begin(), records.end(),
                       [now](const SavedLayerImageRecord &r) {
                           return now - r.saved_at > kSplitSaveWindow;
                       }),
        records.end());
}
} // namespace

bool TVPIsImageBackedStructuredSave(const ttstr &name, const ttstr &mode) noexcept {
    // A positive native `o` offset appends structured data after a thumbnail.
    // Settings-only saveStruct calls have no such complete image prefix.
    try {
        const auto *offset_mode = TJS_strchr(mode.c_str(), TJS_W('o'));
        if(name.IsEmpty() || !offset_mode ||
           TJS_strchr(offset_mode + 1, TJS_W('o'))) return false;
        std::uint64_t offset = 0;
        const auto *digit = offset_mode + 1;
        if(*digit < TJS_W('0') || *digit > TJS_W('9')) return false;
        while(*digit >= TJS_W('0') && *digit <= TJS_W('9')) {
            offset = offset * 10 + (*digit++ - TJS_W('0'));
            if(offset > UINT32_MAX) return false;
        }
        if(offset < 54) return false;
        std::unique_ptr<tTJSBinaryStream> stream(TVPCreateStream(name, TJS_BS_READ));
        unsigned char header[54];
        if(stream->GetSize() != offset || stream->Read(header, sizeof(header)) != sizeof(header) ||
           header[0] != 'B' || header[1] != 'M' || little32(header + 2) != offset ||
           little32(header + 6) != 0 || little32(header + 10) != 54 ||
           little32(header + 14) != 40 || little16(header + 26) != 1 ||
           little32(header + 30) != 0) return false;
        const auto width = static_cast<std::int32_t>(little32(header + 18));
        const auto height = static_cast<std::int32_t>(little32(header + 22));
        const auto bits = little16(header + 28);
        if(width <= 0 || height == 0 || (bits != 24 && bits != 32)) return false;
        const std::uint64_t rows = height < 0 ? -std::int64_t(height) : height;
        const std::uint64_t stride = ((std::uint64_t(width) * bits + 31) / 32) * 4;
        const std::uint64_t pixels = rows * stride;
        const auto image_size = little32(header + 34);
        return pixels + 54 == offset && (image_size == 0 || image_size == pixels);
    } catch(...) {
        // Observation cannot change the original native write or exception.
        return false;
    }
}

void TVPNoteSavedLayerImage(const ttstr &name, const unsigned char *rgba,
                            int width, int height) noexcept {
    try {
        ParsedSavePath parsed;
        if(!parseSavePath(name, parsed)) return;
        const auto now = std::chrono::steady_clock::now();
        pruneExpiredLayerImages(now);

        SavedLayerImageRecord record;
        record.path = std::move(parsed);
        record.saved_at = now;
        if(rgba && width > 0 && height > 0 && width <= 8192 && height <= 8192) {
            record.width = width;
            record.height = height;
            const std::size_t bytes =
                static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4;
            record.rgba.assign(rgba, rgba + bytes);
        }

        auto &records = recentLayerImages();
        records.erase(
            std::remove_if(records.begin(), records.end(),
                           [&](const SavedLayerImageRecord &r) {
                               return r.path.full_path == record.path.full_path;
                           }),
            records.end());
        if(records.size() >= kMaxRecentLayerImages) {
            records.erase(records.begin());
        }
        records.push_back(std::move(record));
    } catch(...) {
        // Observation cannot change the original native write or exception.
    }
}

void *TVPBeginStructuredSaveObservation(const ttstr &name, const ttstr &mode,
                                        bool string_name) noexcept {
    if(!string_name || name.IsEmpty()) return nullptr;
    try {
        const auto now = std::chrono::steady_clock::now();
        pruneExpiredLayerImages(now);

        ParsedSavePath current;
        const bool hasPath = parseSavePath(name, current);
        auto &records = recentLayerImages();

        if(TVPIsImageBackedStructuredSave(name, mode)) {
            void *call = TVPBeginGameSaveObservation();
            if(call && hasPath) {
                for(auto it = records.rbegin(); it != records.rend(); ++it) {
                    if(it->path.full_path == current.full_path) {
                        if(!it->rgba.empty()) {
                            TVPPublishGameSaveImage(call, it->rgba.data(),
                                                    it->width, it->height);
                        }
                        records.erase(std::next(it).base());
                        break;
                    }
                }
            }
            return call;
        }

        if(!hasPath) return nullptr;
        for(auto it = records.rbegin(); it != records.rend(); ++it) {
            if(matchesSplitSavePair(it->path, current)) {
                void *call = TVPBeginGameSaveObservation();
                if(call && !it->rgba.empty()) {
                    TVPPublishGameSaveImage(call, it->rgba.data(),
                                            it->width, it->height);
                }
                records.erase(std::next(it).base());
                return call;
            }
        }
        return nullptr;
    } catch(...) {
        return nullptr;
    }
}
