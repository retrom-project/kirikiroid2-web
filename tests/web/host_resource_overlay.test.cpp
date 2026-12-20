#include <cassert>
#include <cstdlib>
#include <cstring>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#define __EMSCRIPTEN__ 1
#define EMSCRIPTEN_KEEPALIVE
#define TJS_W(x) x

using tjs_uint = unsigned int;

class ttstr {
    std::string value_;

public:
    ttstr() = default;
    ttstr(const char *s) : value_(s ? s : "") {}
    explicit ttstr(std::string s) : value_(std::move(s)) {}
    const std::string &AsStdString() const { return value_; }
    bool IsEmpty() const { return value_.empty(); }
    ttstr operator+(const ttstr &rhs) const { return ttstr(value_ + rhs.value_); }
    bool operator==(const ttstr &rhs) const { return value_ == rhs.value_; }
};

namespace TJS {
using ::ttstr;
}

struct tTVPArchive {
    virtual ~tTVPArchive() = default;
    virtual tjs_uint GetCount() = 0;
    virtual ttstr GetName(tjs_uint idx) = 0;
    virtual void Release() { delete this; }
    static void NormalizeInArchiveStorageName(ttstr &name) {
        std::string s = name.AsStdString();
        for(char &c : s) {
            if(c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
            else if(c == '\\') c = '/';
        }
        while(!s.empty() && s[0] == '/') s.erase(0, 1);
        name = ttstr(std::move(s));
    }
};

namespace {
struct MockArchive final : tTVPArchive {
    std::vector<std::string> members;
    explicit MockArchive(std::vector<std::string> m) : members(std::move(m)) {}
    tjs_uint GetCount() override { return static_cast<tjs_uint>(members.size()); }
    ttstr GetName(tjs_uint idx) override { return ttstr(members[idx]); }
};

std::string gCurrentMedia = "file";
std::string gAppPath = "file://./";
int gAppPathCalls = 0;
std::vector<std::pair<std::string, std::string>> gOverlayFiles;
std::map<std::string, std::vector<std::string>> gArchives;
std::vector<std::string> gOpenedArchives;
}

ttstr TVPProjectDir;
ttstr TVPDataPath;

ttstr TVPGetAppPath() {
    ++gAppPathCalls;
    return ttstr(gAppPath);
}

ttstr TVPNormalizeStorageName(const ttstr &name) {
    const std::string s = name.AsStdString();
    if(s.find("://") != std::string::npos) return name;
    if(!s.empty() && s[0] == '/') return ttstr(gCurrentMedia + "://." + s);
    return ttstr(gCurrentMedia + "://./" + s);
}

tTVPArchive *TVPOpenArchive(const ttstr &name, bool) {
    gOpenedArchives.push_back(name.AsStdString());
    auto it = gArchives.find(name.AsStdString());
    if(it == gArchives.end()) return nullptr;
    return new MockArchive(it->second);
}

#define EM_JS(ret, name, params, body) static ret name params;

// Provide host implementations for the two EM_JS functions declared in HostResourceOverlay.cpp.
static int krkr2_web_overlay_file_count() {
    return static_cast<int>(gOverlayFiles.size());
}

static char *krkr2_web_overlay_file_field(int index, int relative) {
    const auto &entry = gOverlayFiles.at(static_cast<size_t>(index));
    const std::string &v = relative ? entry.second : entry.first;
    char *out = static_cast<char *>(std::malloc(v.size() + 1));
    std::memcpy(out, v.c_str(), v.size() + 1);
    return out;
}

// Suppress duplicate definitions of EM_JS macros inside HostResourceOverlay.cpp by
// redirecting the two included header names via stub headers in the test directory.
#include "cpp/core/environ/web/HostResourceOverlay.cpp"

int main() {
    gOverlayFiles = {
        {"/unencrypted.xp3", "0/00.xp3"},
        {"/patch2.xp3", "patch2.xp3"},
        {"/patch3.xp3", "patch3.xp3"},
        {"/loose/override.tjs", "override.tjs"},
        {"/loose/patch/000_01a.ks", "patch/000_01a.ks"},
        {"/loose/p1/loose_dup.ks", "p1/loose_dup.ks"},
        {"/loose/p2/loose_dup.ks", "p2/loose_dup.ks"},
    };
    gArchives["file://./unencrypted.xp3"] = {
        "uitexts.toml",
        "appconfig.tjs",
        "e01_4.ks.scn",
        "a/dup.png",
        "b/dup.png",
        "scenario/000_01a.ks",
    };
    gArchives["file://./patch2.xp3"] = {
        "Storages.tjs",
        "Config.tjs",
        "override.tjs",
    };
    gArchives["file://./patch3.xp3"] = {
        "Config.tjs",
        "title.ini",
    };

    // 1. Before TVPProjectDir is initialized (e.g. TVPCheckArchive), overlay
    //    must return empty and must not touch TVPGetAppPath().
    assert(TVPWebFindResourceOverlay(ttstr("file://./data.xp3")).IsEmpty());
    assert(gAppPathCalls == 0);
    assert(gOpenedArchives.empty());

    // 2. Simulate RHx4 project startup where current media switched to arc://
    //    before the first overlay query. Overlay archive paths must still open
    //    via file://. rather than arc://.
    TVPProjectDir = ttstr("file://./data.xp3>");
    TVPDataPath = ttstr("file://./savedata/");
    gCurrentMedia = "arc";

    assert(TVPWebFindResourceOverlay(ttstr("uitexts.toml")) ==
           ttstr("file://./unencrypted.xp3>uitexts.toml"));
    assert(gOpenedArchives.size() == 1 &&
           gOpenedArchives[0] == "file://./unencrypted.xp3");

    // 3. RHx4 arc:// resolution (default domain, nested path -> unique basename,
    //    numbered domain, directory guard, missing resource, ambiguous basename).
    assert(TVPWebFindResourceOverlay(ttstr("arc://./system/appconfig.tjs")) ==
           ttstr("file://./unencrypted.xp3>appconfig.tjs"));
    assert(TVPWebFindResourceOverlay(ttstr("arc://1/scn/e01_4.ks.scn")) ==
           ttstr("file://./unencrypted.xp3>e01_4.ks.scn"));
    assert(TVPWebFindResourceOverlay(ttstr("arc://./override.tjs")) ==
           ttstr("file://./loose/override.tjs"));
    assert(TVPWebFindResourceOverlay(ttstr("arc://./")).IsEmpty());
    assert(TVPWebFindResourceOverlay(ttstr("arc://./missing.tjs")).IsEmpty());
    assert(TVPWebFindResourceOverlay(ttstr("arc://./c/dup.png")).IsEmpty());
    assert(TVPWebFindResourceOverlay(ttstr("arc://./a/dup.png")) ==
           ttstr("file://./unencrypted.xp3>a/dup.png"));

    // 4. User save data under TVPDataPath must never be shadowed by overlays.
    assert(TVPWebFindResourceOverlay(ttstr("file://./savedata/uitexts.toml")).IsEmpty());
    assert(TVPWebFindResourceOverlay(ttstr("file://./savedata/override.tjs")).IsEmpty());

    // 5. Ordinary file:// and archive> paths remain resolved.
    assert(TVPWebFindResourceOverlay(ttstr("file://./data.xp3>system/appconfig.tjs")) ==
           ttstr("file://./unencrypted.xp3>appconfig.tjs"));
    gCurrentMedia = "file";
    assert(TVPWebFindResourceOverlay(ttstr("uitexts.toml")) ==
           ttstr("file://./unencrypted.xp3>uitexts.toml"));
    // 6. Unique loose-file basename overrides colliding archive-member basename
    //    (e.g. MoleBox patch/000_01a.ks over data.xp3>scenario/000_01a.ks),
    //    while ambiguous loose basenames stay cleared.
    assert(TVPWebFindResourceOverlay(ttstr("000_01a.ks")) ==
           ttstr("file://./loose/patch/000_01a.ks"));
    assert(TVPWebFindResourceOverlay(ttstr("loose_dup.ks")).IsEmpty());
    assert(TVPWebFindResourceOverlay(ttstr("p1/loose_dup.ks")) ==
           ttstr("file://./loose/p1/loose_dup.ks"));
    // 7. Numbered KAG patch archives (patch2.xp3, patch3.xp3, ...) stay
    //    deferred until Initialize.tjs probes patch2.xp3, so early bootstrap
    //    scripts like Storages.tjs are not prematurely shadowed.
    assert(TVPWebFindResourceOverlay(ttstr("file://./data.xp3>main/Storages.tjs")).IsEmpty());
    assert(TVPWebFindResourceOverlay(ttstr("title.ini")).IsEmpty());
    assert(gOpenedArchives.size() == 1);
    assert(TVPWebFindResourceOverlay(ttstr("file://./patch2.xp3")).IsEmpty());
    assert(gOpenedArchives.size() == 3);
    assert(gOpenedArchives[1] == "file://./patch2.xp3");
    assert(gOpenedArchives[2] == "file://./patch3.xp3");
    assert(TVPWebFindResourceOverlay(ttstr("Config.tjs")) ==
           ttstr("file://./patch3.xp3>Config.tjs"));
    assert(TVPWebFindResourceOverlay(ttstr("title.ini")) ==
           ttstr("file://./patch3.xp3>title.ini"));
    // Loose files still outrank activated numbered patch archives.
    assert(TVPWebFindResourceOverlay(ttstr("override.tjs")) ==
           ttstr("file://./loose/override.tjs"));
    assert(krkr2_host_resource_overlay_abi() == 1);
    return 0;
}
