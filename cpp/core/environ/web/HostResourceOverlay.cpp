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
bool parseDeferredPatchArchiveNumber(const std::string &key, int &number) {
    // Standard KAG3/KAGEX Initialize.tjs mounts numbered patch archives
    // (patch2.xp3, patch3.xp3, ...) only AFTER running early bootstrap scripts
    // such as Storages.tjs. Defer indexing their members until the engine
    // probes the archive itself, matching native Windows EVB/autoPath timing.
    if(key.find('/') != std::string::npos) return false;
    if(key.size() <= 9 || key.compare(0, 5, "patch") != 0 ||
       key.compare(key.size() - 4, 4, ".xp3") != 0)
        return false;
    int value = 0;
    for(size_t i = 5; i + 4 < key.size(); ++i) {
        const char c = key[i];
        if(c < '0' || c > '9') return false;
        if(value > 100000) return false;
        value = value * 10 + (c - '0');
    }
    if(value < 2) return false;
    number = value;
    return true;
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
    std::map<std::string, std::string> archive_entries;
    std::map<std::string, std::string> loose_entries;
    std::map<std::string, std::string> loose_names;
    std::map<int, std::string> deferred_archives;
    std::map<std::string, std::string> exact;
    std::map<std::string, std::string> unique_names;

    void indexArchive(const std::string &normalizedPath) {
        const ttstr normalized(normalizedPath);
        std::unique_ptr<tTVPArchive, ReleaseArchive> archive(TVPOpenArchive(normalized, true));
        if(!archive) throw std::runtime_error("Resource overlay archive unavailable");
        for(tjs_uint i = 0; i < archive->GetCount(); ++i) {
            if(archive_entries.size() + loose_entries.size() >= 100000)
                throw std::runtime_error("Resource overlay entry limit");
            const auto member = archive->GetName(i);
            const auto memberKey = resourceKey(member);
            const auto memberPath = (normalized + TJS_W(">") + member).AsStdString();
            archive_entries[memberKey] = memberPath;
        }
    }

    void rebuildLookup() {
        std::map<std::string, std::string> entries = archive_entries;
        std::map<std::string, std::string> names;
        for(const auto &[key, path] : archive_entries) {
            const auto name = basename(key);
            const auto [it, inserted] = names.emplace(name, path);
            if(!inserted) it->second.clear(); // Ambiguous archive basenames cannot select a resource.
        }
        // Loose files override archive members; whole base archives stay intact.
        for(const auto &[key, path] : loose_entries) {
            entries[key] = path;
        }
        // A unique loose-file basename overrides any colliding archive-member basename.
        for(const auto &[name, path] : loose_names) {
            names[name] = path;
        }
        exact.swap(entries);
        unique_names.swap(names);
    }

    void activateDeferredFrom(int startNumber) {
        bool activated = false;
        for(int n = startNumber; ; ++n) {
            auto it = deferred_archives.find(n);
            if(it == deferred_archives.end()) break;
            const std::string archivePath = it->second;
            deferred_archives.erase(it);
            indexArchive(archivePath);
            activated = true;
        }
        if(activated) rebuildLookup();
    }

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
        for(const auto &[relative, path] : files) {
            const auto key = resourceKey(ttstr(relative));
            if(key.size() < 4 || key.substr(key.size() - 4) != ".xp3") continue;
            const std::string normalized = overlayStorageName(path).AsStdString();
            int patchNumber = 0;
            if(parseDeferredPatchArchiveNumber(key, patchNumber)) {
                deferred_archives[patchNumber] = normalized;
                continue;
            }
            indexArchive(normalized);
        }
        for(const auto &[relative, path] : files) {
            const auto key = resourceKey(ttstr(relative));
            if(key.size() >= 4 && key.substr(key.size() - 4) == ".xp3") continue;
            const auto loosePath = overlayStorageName(path).AsStdString();
            loose_entries[key] = loosePath;
            const auto name = basename(key);
            const auto [it, inserted] = loose_names.emplace(name, loosePath);
            if(!inserted) it->second.clear(); // Ambiguous loose basenames cannot select a resource.
        }
        rebuildLookup();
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
    if(overlay.exact.empty() && overlay.deferred_archives.empty()) return {};
    auto relative = TVPNormalizeStorageName(name).AsStdString();
    if(!TVPDataPath.IsEmpty()) {
        const auto dataPath = TVPDataPath.AsStdString();
        if(relative.compare(0, dataPath.size(), dataPath) == 0) return {};
    }
    const auto delimiter = relative.find('>');
    const bool inArchive = delimiter != std::string::npos;
    if(inArchive) relative.erase(0, delimiter + 1);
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
    if(!inArchive && !overlay.deferred_archives.empty()) {
        int patchNumber = 0;
        if(parseDeferredPatchArchiveNumber(key, patchNumber) &&
           overlay.deferred_archives.find(patchNumber) != overlay.deferred_archives.end()) {
            overlay.building = true;
            try { overlay.activateDeferredFrom(patchNumber); }
            catch(...) { overlay.building = false; throw; }
            overlay.building = false;
            return {};
        }
    }
    auto exact = overlay.exact.find(key);
    if(exact != overlay.exact.end()) return ttstr(exact->second);
    auto unique = overlay.unique_names.find(basename(key));
    return unique != overlay.unique_names.end() ? ttstr(unique->second) : ttstr();
}
