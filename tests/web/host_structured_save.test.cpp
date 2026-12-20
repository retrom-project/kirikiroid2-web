// Exercise HostStructuredSave split-file save detection and thumbnail pairing.
#include <cassert>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#define __EMSCRIPTEN__
#define TJS_W(s) L##s
constexpr int TJS_BS_READ = 0;

namespace TJS {
using tjs_char = wchar_t;
struct ttstr {
    std::wstring value;
    ttstr() = default;
    ttstr(const wchar_t *s) : value(s ? s : L"") {}
    ttstr(const std::wstring &s) : value(s) {}
    bool IsEmpty() const { return value.empty(); }
    const wchar_t *c_str() const { return value.c_str(); }
    std::string AsStdString() const {
        std::string out;
        out.reserve(value.size());
        for(wchar_t c : value) out.push_back(static_cast<char>(c & 0xff));
        return out;
    }
};
inline const wchar_t *TJS_strchr(const wchar_t *s, wchar_t c) {
    return std::wcschr(s, c);
}
} // namespace TJS
using TJS::ttstr;
using TJS::TJS_strchr;

struct tTJSBinaryStream {
    std::vector<unsigned char> data;
    std::size_t pos = 0;
    virtual ~tTJSBinaryStream() = default;
    std::uint64_t GetSize() const { return data.size(); }
    std::size_t Read(void *dst, std::size_t len) {
        const std::size_t avail = pos < data.size() ? data.size() - pos : 0;
        const std::size_t take = len < avail ? len : avail;
        if(take) std::memcpy(dst, data.data() + pos, take);
        pos += take;
        return take;
    }
};

std::map<std::wstring, std::vector<unsigned char>> testFiles;

ttstr TVPNormalizeStorageName(const ttstr &name) { return name; }
tTJSBinaryStream *TVPCreateStream(const ttstr &name, int) {
    auto it = testFiles.find(name.value);
    if(it == testFiles.end()) throw 1;
    auto *stream = new tTJSBinaryStream();
    stream->data = it->second;
    return stream;
}

int testBeginCount = 0;
int testEndCount = 0;
int testDeferCount = 0;
int testImageCount = 0;
int lastImageW = 0, lastImageH = 0;
int tokenStorage = 42;

void *TVPBeginGameSaveObservation() noexcept {
    ++testBeginCount;
    return &tokenStorage;
}
void TVPEndGameSaveObservation(void *call, bool) noexcept {
    if(call) ++testEndCount;
}
void TVPDeferGameSaveObservation(void *call, bool) noexcept {
    if(call) ++testDeferCount;
}
void TVPPublishGameSaveImage(void *call, const unsigned char *, int w,
                             int h) noexcept {
    if(call) {
        ++testImageCount;
        lastImageW = w;
        lastImageH = h;
    }
}

#include "cpp/core/environ/web/HostStructuredSave.cpp"

std::vector<unsigned char> makeValidBmp24(int w, int h) {
    const std::uint32_t stride = ((std::uint32_t(w) * 24 + 31) / 32) * 4;
    const std::uint32_t pixels = stride * std::uint32_t(h);
    const std::uint32_t total = 54 + pixels;
    std::vector<unsigned char> bmp(total, 0);
    bmp[0] = 'B';
    bmp[1] = 'M';
    auto w32 = [&](std::size_t at, std::uint32_t v) {
        bmp[at] = v & 0xff;
        bmp[at + 1] = (v >> 8) & 0xff;
        bmp[at + 2] = (v >> 16) & 0xff;
        bmp[at + 3] = (v >> 24) & 0xff;
    };
    auto w16 = [&](std::size_t at, std::uint16_t v) {
        bmp[at] = v & 0xff;
        bmp[at + 1] = (v >> 8) & 0xff;
    };
    w32(2, total);
    w32(10, 54);
    w32(14, 40);
    w32(18, static_cast<std::uint32_t>(w));
    w32(22, static_cast<std::uint32_t>(h));
    w16(26, 1);
    w16(28, 24);
    w32(34, pixels);
    return bmp;
}

int main() {
    const unsigned char rgba[16] = {1, 2, 3, 255, 4, 5, 6, 255,
                                    7, 8, 9, 255, 10, 11, 12, 255};

    // 1. Standalone global.sav without a paired thumbnail never triggers a save.
    assert(TVPBeginStructuredSaveObservation(L"/savedata/global.sav", L"", true) == nullptr);
    assert(testBeginCount == 0);

    // 2. Split-file save: save1.bmp (Layer.saveLayerImage) + save1.sav (Array.save).
    TVPNoteSavedLayerImage(L"/savedata/save1.bmp", rgba, 2, 2);
    // Unrelated config file in same dir does not match save1.bmp.
    assert(TVPBeginStructuredSaveObservation(L"/savedata/global.sav", L"", true) == nullptr);
    assert(testBeginCount == 0);
    // Different directory does not match.
    assert(TVPBeginStructuredSaveObservation(L"/other/save1.sav", L"", true) == nullptr);
    assert(testBeginCount == 0);
    // Matching stem in same directory triggers save + publishes thumbnail!
    void *call = TVPBeginStructuredSaveObservation(L"/savedata/save1.sav", L"", true);
    assert(call == &tokenStorage);
    assert(testBeginCount == 1 && testImageCount == 1 && lastImageW == 2 && lastImageH == 2);
    // Consumed thumbnail does not re-trigger on subsequent writes.
    assert(TVPBeginStructuredSaveObservation(L"/savedata/save1.sav", L"", true) == nullptr);
    assert(testBeginCount == 1);

    // 3. Matching trailing slot digits (thumb_01.bmp + data_1.ksd).
    TVPNoteSavedLayerImage(L"/savedata/thumb_01.bmp", rgba, 2, 2);
    assert(TVPBeginStructuredSaveObservation(L"/savedata/data_2.ksd", L"", true) == nullptr);
    assert(TVPBeginStructuredSaveObservation(L"/savedata/data_1.ksd", L"", true) == &tokenStorage);
    assert(testBeginCount == 2 && testImageCount == 2);

    // 4. Image-backed saveStruct("o<offset>") still works & attaches cached thumbnail.
    const auto bmp = makeValidBmp24(2, 2);
    testFiles[L"/savedata/savedata001.bmp"] = bmp;
    TVPNoteSavedLayerImage(L"/savedata/savedata001.bmp", rgba, 2, 2);
    const std::wstring mode = L"o" + std::to_wstring(bmp.size());
    {
        tTVPStructuredSaveObservation obs(L"/savedata/savedata001.bmp", mode, true);
        assert(testBeginCount == 3 && testImageCount == 3);
        obs.complete();
        assert(testDeferCount == 1 && testEndCount == 0);
    }
    assert(testEndCount == 0);

    // 5. Uncompleted observation (exception path) settles immediately as failure.
    {
        tTVPStructuredSaveObservation obs(L"/savedata/savedata001.bmp", mode, true);
        assert(testBeginCount == 4);
    }
    assert(testEndCount == 1);
    return 0;
}
