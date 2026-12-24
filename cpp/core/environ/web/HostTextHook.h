#ifndef TVP_HOST_TEXT_HOOK_H
#define TVP_HOST_TEXT_HOOK_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>

namespace TVPWebTextHook {

constexpr std::size_t kMaxPayloadBytes = 64u * 1024u * 1024u;
constexpr std::uint32_t kMaxSectionEntries = 2000000u;
constexpr std::uint32_t kMaxStringBytes = 1048576u;
constexpr std::uint32_t kFormatVersion = 1u;
constexpr std::uint32_t kFlagFontPriority = 1u << 0;

class TextHookTable {
public:
    bool Load(const std::uint8_t *data, std::size_t size);
    void Clear();

    [[nodiscard]] bool IsActive() const noexcept { return active_; }
    [[nodiscard]] bool FontPriority() const noexcept {
        return active_ && font_priority_;
    }
    [[nodiscard]] bool HasTextMappings() const noexcept {
        return active_ && (!speakers_.empty() || !by_text_.empty());
    }

    [[nodiscard]] std::size_t SpeakerCount() const noexcept {
        return speakers_.size();
    }
    [[nodiscard]] std::size_t ByIdCount() const noexcept {
        return by_id_.size();
    }
    [[nodiscard]] std::size_t ByTextCount() const noexcept {
        return by_text_.size();
    }

    bool ResolveText(std::string_view utf8, std::string &out) const;
    bool ResolveSpeaker(std::string_view utf8, std::string &out) const;
    bool ResolveById(std::string_view id, std::string &out) const;

    // Rewrites a KAG (.ks / .scn.ks) scenario script in UTF-8.
    // Returns true if any line was modified; always populates `out`.
    // Records produced translations in translated_outputs_ so DrawText does
    // not double-translate strings already produced by the .ks hook.
    bool RewriteKagScenario(std::string_view utf8_content, std::string &out);

    // Translates a multi-character DrawText string in UTF-8.
    // Skips 1-codepoint strings (KAG [ch] emissions) and strings already
    // recorded in translated_outputs_.
    bool ResolveDrawText(std::string_view utf8, std::string &out);

    [[nodiscard]] bool IsTranslatedOutput(std::string_view utf8) const;

private:
    bool active_ = false;
    bool font_priority_ = false;
    std::unordered_map<std::string, std::string> speakers_;
    std::unordered_map<std::string, std::string> by_id_;
    std::unordered_map<std::string, std::string> by_text_;
    std::unordered_set<std::string> translated_outputs_;

    bool ResolveTextCore(std::string_view utf8, std::string &out) const;
    bool ResolveSpeakerCore(std::string_view utf8, std::string &out) const;
    void InsertTranslatedOutput(std::string_view utf8);
    void RecordTranslatedOutput(std::string_view utf8);
    void RecordTranslatedSpeaker(std::string_view utf8);
    bool RewriteAtCommandLine(std::string_view line, std::string &out);
    bool RewriteSpeakerLine(std::string_view line, std::string &out);
    bool RewriteDialogueLine(std::string_view line, std::string &out,
                             bool &in_iscript, bool &in_macro);
};

// Portable UTF-8 <-> UTF-16 helpers (handles BMP + supplementary surrogate pairs).
std::string Utf16ToUtf8(const char16_t *data, std::size_t length);
std::u16string Utf8ToUtf16(std::string_view utf8);

// Path helpers for KAG script detection (.ks case-insensitive) and save skip.
bool IsKagScenarioPath(std::string_view path);
bool IsUnderDataPath(std::string_view normalized_path,
                     std::string_view data_path);

} // namespace TVPWebTextHook

#ifdef __EMSCRIPTEN__
#include "tjsString.h"
namespace TJS {
class iTJSTextReadStream;
}

TJS::iTJSTextReadStream *TVPWebWrapTextReadStream(
    const TJS::ttstr &name, TJS::iTJSTextReadStream *stream);
void TVPWebTranslateDrawText(TJS::ttstr &text);
bool TVPWebTextHookFontPriority();
#endif

#endif
