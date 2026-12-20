#include "tjsCommHead.h"
#include "HostResourceOverlay.h"
#include "StorageIntf.h"
#include "SysInitIntf.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>
#include <emscripten.h>

// Explicit Web boundary: native DLL patch loaders cannot run in this VM.
// The Host supplies only paths from its validated, immutable project index.
EM_JS(int, krkr2_web_overlay_file_count, (), {
    return Array.isArray(Module['_resourceOverlayFiles']) ? Module['_resourceOverlayFiles'].length : 0;
});
EM_JS(char *, krkr2_web_overlay_file_field, (int index, int relative), {
    var file = Module['_resourceOverlayFiles'][index];
    var value = relative ? file.relativePath : file.path;
    var size = lengthBytesUTF8(value) + 1;
    var result = _malloc(size);
    stringToUTF8(value, result, size);
    return result;
});

extern "C" EMSCRIPTEN_KEEPALIVE int krkr2_host_resource_overlay_abi() { return 1; }

namespace {
std::string resourceKey(ttstr name) {
    tTVPArchive::NormalizeInArchiveStorageName(name);
    return name.AsStdString();
}
std::string basename(const std::string &name) {
    return name.substr(name.find_last_of('/') + 1);
}
ttstr overlayStorageName(const std::string &path) {
    if(!path.empty() && path[0] == '/')
        return TVPNormalizeStorageName(ttstr(TJS_W("file://.")) + ttstr(path));
    return TVPNormalizeStorageName(ttstr(path));
}
struct ReleaseArchive {
    void operator()(tTVPArchive *archive) const { if(archive) archive->Release(); }
};
struct ResourceOverlay {
    bool built = false;
    bool building = false;
    std::map<std::string, std::string> exact;
    std::map<std::string, std::string> unique_names;

    void build() {
        const int count = krkr2_web_overlay_file_count();
        if(count < 0 || count > 10000) throw std::runtime_error("Resource overlay file limit");
        std::vector<std::pair<std::string, std::string>> files;
        for(int i = 0; i < count; ++i) {
            std::unique_ptr<char, decltype(&std::free)> path(krkr2_web_overlay_file_field(i, 0), &std::free);
            std::unique_ptr<char, decltype(&std::free)> relative(krkr2_web_overlay_file_field(i, 1), &std::free);
            files.emplace_back(relative.get(), path.get());
        }
        std::sort(files.begin(), files.end());
        std::map<std::string, std::string> entries;
        std::map<std::string, std::string> archiveNames;
        for(const auto &[relative, path] : files) {
            const auto key = resourceKey(ttstr(relative));
            if(key.size() < 4 || key.substr(key.size() - 4) != ".xp3") continue;
            const ttstr normalized = overlayStorageName(path);
            std::unique_ptr<tTVPArchive, ReleaseArchive> archive(TVPOpenArchive(normalized, true));
            if(!archive) throw std::runtime_error("Resource overlay archive unavailable");
            for(tjs_uint i = 0; i < archive->GetCount(); ++i) {
                if(entries.size() >= 100000) throw std::runtime_error("Resource overlay entry limit");
                const auto member = archive->GetName(i);
                const auto memberKey = resourceKey(member);
                const auto memberPath = (normalized + TJS_W(">") + member).AsStdString();
                entries[memberKey] = memberPath;
            }
        }
        for(const auto &[key, path] : entries) {
            const auto name = basename(key);
            const auto [it, inserted] = archiveNames.emplace(name, path);
            if(!inserted) it->second.clear(); // Ambiguous archive basenames cannot select a resource.
        }
        // Loose files override archive members; whole base archives stay intact.
        std::map<std::string, std::string> looseNames;
        for(const auto &[relative, path] : files) {
            const auto key = resourceKey(ttstr(relative));
            if(key.size() >= 4 && key.substr(key.size() - 4) == ".xp3") continue;
            const auto loosePath = overlayStorageName(path).AsStdString();
            entries[key] = loosePath;
            const auto name = basename(key);
            const auto [it, inserted] = looseNames.emplace(name, loosePath);
            if(!inserted) it->second.clear(); // Ambiguous loose basenames cannot select a resource.
        }
        // A unique loose-file basename overrides any colliding archive-member basename.
        std::map<std::string, std::string> names = std::move(archiveNames);
        for(const auto &[name, path] : looseNames) {
            names[name] = path;
        }
        exact.swap(entries);
        unique_names.swap(names);
        built = true;
    }
};
}

ttstr TVPWebFindResourceOverlay(const ttstr &name) {
    static ResourceOverlay overlay;
    if(overlay.building || TVPProjectDir.IsEmpty()) return {};
    if(!overlay.built) {
        overlay.building = true;
        try { overlay.build(); }
        catch(...) { overlay.building = false; throw; }
        overlay.building = false;
    }
    if(overlay.exact.empty()) return {};
    auto relative = TVPNormalizeStorageName(name).AsStdString();
    if(!TVPDataPath.IsEmpty()) {
        const auto dataPath = TVPDataPath.AsStdString();
        if(relative.compare(0, dataPath.size(), dataPath) == 0) return {};
    }
    const auto delimiter = relative.find('>');
    if(delimiter != std::string::npos) relative.erase(0, delimiter + 1);
    else if(relative.compare(0, 6, "arc://") == 0) {
        const auto slash = relative.find('/', 6);
        if(slash == std::string::npos) return {};
        relative.erase(0, slash + 1);
    } else {
        const auto root = TVPGetAppPath().AsStdString();
        if(root.empty() || relative.compare(0, root.size(), root) != 0) return {};
        relative.erase(0, root.size());
    }
    if(relative.empty() || relative.back() == '/') return {};
    const auto key = resourceKey(ttstr(relative));
    if(key.empty() || key.back() == '/') return {};
    auto exact = overlay.exact.find(key);
    if(exact != overlay.exact.end()) return ttstr(exact->second);
    auto unique = overlay.unique_names.find(basename(key));
    return unique != overlay.unique_names.end() ? ttstr(unique->second) : ttstr();
}
