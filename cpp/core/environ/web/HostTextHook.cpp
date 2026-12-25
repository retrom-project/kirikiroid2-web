#ifdef __EMSCRIPTEN__
#include "tjsCommHead.h"
#endif
#include "HostTextHook.h"

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#ifdef __EMSCRIPTEN__
#include "StorageIntf.h"
#include "SysInitIntf.h"
#include "tjs.h"
#include <emscripten.h>
#include <mutex>
#endif

namespace TVPWebTextHook {

namespace {

constexpr char kMagic[8] = {'R', 'T', 'X', 'T', 'T', 'H', 'K', '1'};
constexpr std::string_view kFullwidthSpace = "\xE3\x80\x80";
constexpr std::string_view kLeftBracket = "\xE3\x80\x90";  // 【
constexpr std::string_view kRightBracket = "\xE3\x80\x91"; // 】

inline std::uint32_t ReadU32LE(const std::uint8_t *p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8u) |
           (static_cast<std::uint32_t>(p[2]) << 16u) |
           (static_cast<std::uint32_t>(p[3]) << 24u);
}

inline char AsciiLower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

inline bool IsAsciiSpaceOrTab(char c) noexcept {
    return c == ' ' || c == '\t';
}

inline bool IsAsciiWhitespace(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline bool StartsWith(std::string_view sv, std::string_view prefix) noexcept {
    return sv.size() >= prefix.size() &&
           sv.compare(0, prefix.size(), prefix) == 0;
}

inline bool EndsWith(std::string_view sv, std::string_view suffix) noexcept {
    return sv.size() >= suffix.size() &&
           sv.compare(sv.size() - suffix.size(), suffix.size(), suffix) == 0;
}

bool HasMoreThanOneCodePoint(std::string_view utf8) noexcept {
    std::size_t count = 0;
    for(unsigned char b : utf8) {
        if((b & 0xC0u) != 0x80u) {
            ++count;
            if(count > 1) return true;
        }
    }
    return false;
}

void SplitTrimWhitespace(std::string_view sv, std::string_view &prefix,
                         std::string_view &core,
                         std::string_view &suffix) noexcept {
    std::size_t start = 0;
    while(start < sv.size()) {
        if(IsAsciiWhitespace(sv[start])) {
            ++start;
        } else if(sv.size() - start >= kFullwidthSpace.size() &&
                  sv.compare(start, kFullwidthSpace.size(), kFullwidthSpace) ==
                      0) {
            start += kFullwidthSpace.size();
        } else {
            break;
        }
    }
    std::size_t end = sv.size();
    while(end > start) {
        if(IsAsciiWhitespace(sv[end - 1])) {
            --end;
        } else if(end - start >= kFullwidthSpace.size() &&
                  sv.compare(end - kFullwidthSpace.size(),
                             kFullwidthSpace.size(), kFullwidthSpace) == 0) {
            end -= kFullwidthSpace.size();
        } else {
            break;
        }
    }
    prefix = sv.substr(0, start);
    core = sv.substr(start, end - start);
    suffix = sv.substr(end);
}

bool UnwrapLenticularBrackets(std::string_view sv,
                              std::string_view &inner) noexcept {
    if(sv.size() <= kLeftBracket.size() + kRightBracket.size()) return false;
    if(!StartsWith(sv, kLeftBracket) || !EndsWith(sv, kRightBracket)) {
        return false;
    }
    const std::string_view candidate = sv.substr(
        kLeftBracket.size(),
        sv.size() - kLeftBracket.size() - kRightBracket.size());
    if(candidate.empty() || candidate.find(kRightBracket) != std::string_view::npos) {
        return false;
    }
    inner = candidate;
    return true;
}

std::string WrapLenticularIfNeeded(std::string_view sv) {
    std::string_view existing_inner;
    if(UnwrapLenticularBrackets(sv, existing_inner)) {
        return std::string(sv);
    }
    std::string wrapped;
    wrapped.reserve(kLeftBracket.size() + sv.size() + kRightBracket.size());
    wrapped.append(kLeftBracket);
    wrapped.append(sv);
    wrapped.append(kRightBracket);
    return wrapped;
}

bool FindInMap(const std::unordered_map<std::string, std::string> &table,
               std::string_view key, std::string &out) {
    if(table.empty() || key.empty()) return false;
    auto it = table.find(std::string(key));
    if(it == table.end() || it->second.empty()) return false;
    out = it->second;
    return true;
}

struct KagSegment {
    bool is_tag = false;
    std::size_t start = 0;
    std::size_t len = 0;
};

std::vector<KagSegment> TokenizeKagLine(std::string_view line) {
    std::vector<KagSegment> segments;
    std::size_t i = 0;
    std::size_t plain_start = 0;
    while(i < line.size()) {
        if(line[i] == '[') {
            if(i + 1 < line.size() && line[i + 1] == '[') {
                // Escaped literal '[' in KAG dialogue text.
                i += 2;
                continue;
            }
            std::size_t j = i + 1;
            char quote = 0;
            bool found_close = false;
            while(j < line.size()) {
                const char c = line[j];
                if(quote != 0) {
                    if(c == '`' && j + 1 < line.size()) {
                        j += 2;
                        continue;
                    }
                    if(c == quote) {
                        quote = 0;
                    }
                } else {
                    if(c == '"' || c == '\'') {
                        quote = c;
                    } else if(c == ']') {
                        found_close = true;
                        ++j;
                        break;
                    }
                }
                ++j;
            }
            if(found_close) {
                if(i > plain_start) {
                    segments.push_back({false, plain_start, i - plain_start});
                }
                segments.push_back({true, i, j - i});
                i = j;
                plain_start = j;
                continue;
            }
            ++i;
            continue;
        }
        ++i;
    }
    if(plain_start < line.size()) {
        segments.push_back({false, plain_start, line.size() - plain_start});
    }
    return segments;
}

bool ExtractBracketTagInfo(std::string_view tag, std::string &lower_name,
                           bool &has_no_attrs) {
    if(tag.size() < 3 || tag.front() != '[' || tag.back() != ']') return false;
    std::size_t pos = 1;
    const std::size_t end = tag.size() - 1;
    while(pos < end && IsAsciiSpaceOrTab(tag[pos])) ++pos;
    const std::size_t name_start = pos;
    while(pos < end && !IsAsciiSpaceOrTab(tag[pos])) ++pos;
    if(pos == name_start) return false;
    lower_name.clear();
    lower_name.reserve(pos - name_start);
    for(std::size_t i = name_start; i < pos; ++i) {
        lower_name.push_back(AsciiLower(tag[i]));
    }
    while(pos < end && IsAsciiSpaceOrTab(tag[pos])) ++pos;
    has_no_attrs = (pos == end);
    return true;
}

bool IsTrailingControlTag(std::string_view tag) {
    std::string name;
    bool has_no_attrs = false;
    if(!ExtractBracketTagInfo(tag, name, has_no_attrs) || !has_no_attrs) {
        return false;
    }
    return name == "l" || name == "p" || name == "r" || name == "lr" ||
           name == "er" || name == "cm";
}

bool IsEndScriptLine(std::string_view trimmed_left) {
    if(trimmed_left.empty()) return false;
    if(trimmed_left[0] == '@') {
        std::size_t pos = 1;
        while(pos < trimmed_left.size() && IsAsciiSpaceOrTab(trimmed_left[pos])) {
            ++pos;
        }
        const std::size_t name_start = pos;
        while(pos < trimmed_left.size() && !IsAsciiSpaceOrTab(trimmed_left[pos])) {
            ++pos;
        }
        if(pos - name_start != 9) return false;
        std::string cmd;
        cmd.reserve(9);
        for(std::size_t i = name_start; i < pos; ++i) {
            cmd.push_back(AsciiLower(trimmed_left[i]));
        }
        return cmd == "endscript";
    }
    if(trimmed_left[0] == '[') {
        const std::size_t close = trimmed_left.find(']');
        if(close == std::string_view::npos) return false;
        std::string name;
        bool has_no_attrs = false;
        if(!ExtractBracketTagInfo(trimmed_left.substr(0, close + 1), name,
                                  has_no_attrs) ||
           !has_no_attrs || name != "endscript") {
            return false;
        }
        // Allow optional trailing KAG line continuation '\' or spaces/tabs.
        std::size_t rest = close + 1;
        if(rest < trimmed_left.size() && trimmed_left[rest] == '\\') ++rest;
        while(rest < trimmed_left.size() && IsAsciiSpaceOrTab(trimmed_left[rest])) {
            ++rest;
        }
        return rest == trimmed_left.size();
    }
    return false;
}

std::string ParseAtCommandName(std::string_view after_at,
                               std::size_t &next_pos) {
    std::size_t pos = 0;
    while(pos < after_at.size() && IsAsciiSpaceOrTab(after_at[pos])) ++pos;
    const std::size_t start = pos;
    while(pos < after_at.size() && !IsAsciiSpaceOrTab(after_at[pos])) ++pos;
    std::string cmd;
    cmd.reserve(pos - start);
    for(std::size_t i = start; i < pos; ++i) {
        cmd.push_back(AsciiLower(after_at[i]));
    }
    next_pos = pos;
    return cmd;
}

std::string UnescapeKagAttrValue(std::string_view raw) {
    std::string out;
    out.reserve(raw.size());
    for(std::size_t i = 0; i < raw.size(); ++i) {
        if(raw[i] == '`' && i + 1 < raw.size()) {
            ++i;
            out.push_back(raw[i]);
        } else {
            out.push_back(raw[i]);
        }
    }
    return out;
}

std::string EscapeKagQuotedValue(std::string_view val, char quote) {
    std::string out;
    out.reserve(val.size() + 4);
    for(std::size_t i = 0; i < val.size(); ++i) {
        const char c = val[i];
        if((i == 0 && (c == '&' || c == '%')) || c == '`' || c == quote) {
            out.push_back('`');
        }
        out.push_back(c);
    }
    return out;
}

bool NeedsQuotesInKagAttr(std::string_view val) noexcept {
    if(val.empty()) return true;
    if(val[0] == '&' || val[0] == '%') return true;
    for(char c : val) {
        if(IsAsciiWhitespace(c) || c == '"' || c == '\'' || c == '`' ||
           c == '[' || c == ']') {
            return true;
        }
    }
    return false;
}

bool IsWhitespaceOnly(std::string_view sv) noexcept {
    std::string_view prefix, core, suffix;
    SplitTrimWhitespace(sv, prefix, core, suffix);
    return core.empty();
}

} // namespace

void TextHookTable::Clear() {
    active_ = false;
    font_priority_ = false;
    speakers_.clear();
    by_id_.clear();
    by_text_.clear();
    translated_outputs_.clear();
}

bool TextHookTable::Load(const std::uint8_t *data, std::size_t size) {
    Clear();
    if(!data || size < 16u || size > kMaxPayloadBytes) return false;
    if(std::memcmp(data, kMagic, sizeof(kMagic)) != 0) return false;

    const std::uint32_t version = ReadU32LE(data + 8);
    const std::uint32_t flags = ReadU32LE(data + 12);
    if(version != kFormatVersion) return false;

    std::size_t offset = 16u;
    std::unordered_map<std::string, std::string> speakers;
    std::unordered_map<std::string, std::string> by_id;
    std::unordered_map<std::string, std::string> by_text;

    auto readSection =
        [&](std::unordered_map<std::string, std::string> &target) -> bool {
        if(size - offset < 4u) return false;
        const std::uint32_t count = ReadU32LE(data + offset);
        offset += 4u;
        if(count > kMaxSectionEntries) return false;
        if(static_cast<std::size_t>(count) > (size - offset) / 8u) {
            return false;
        }
        target.reserve(count);
        for(std::uint32_t i = 0; i < count; ++i) {
            if(size - offset < 4u) return false;
            const std::uint32_t key_len = ReadU32LE(data + offset);
            offset += 4u;
            if(key_len > kMaxStringBytes || size - offset < key_len) {
                return false;
            }
            std::string key(reinterpret_cast<const char *>(data + offset),
                            key_len);
            offset += key_len;

            if(size - offset < 4u) return false;
            const std::uint32_t val_len = ReadU32LE(data + offset);
            offset += 4u;
            if(val_len > kMaxStringBytes || size - offset < val_len) {
                return false;
            }
            std::string val(reinterpret_cast<const char *>(data + offset),
                            val_len);
            offset += val_len;

            if(!key.empty()) {
                target[std::move(key)] = std::move(val);
            }
        }
        return true;
    };

    if(!readSection(speakers) || !readSection(by_id) ||
       !readSection(by_text)) {
        Clear();
        return false;
    }
    if(offset != size) {
        Clear();
        return false;
    }

    speakers_.swap(speakers);
    by_id_.swap(by_id);
    by_text_.swap(by_text);
    font_priority_ = (flags & kFlagFontPriority) != 0u;
    active_ = font_priority_ || !speakers_.empty() || !by_id_.empty() ||
              !by_text_.empty();
    return true;
}

bool TextHookTable::ResolveById(std::string_view id, std::string &out) const {
    if(!active_ || id.empty()) return false;
    return FindInMap(by_id_, id, out);
}

bool TextHookTable::ResolveTextCore(std::string_view utf8,
                                    std::string &out) const {
    if(utf8.empty()) return false;
    if(FindInMap(by_text_, utf8, out)) return true;
    if(FindInMap(speakers_, utf8, out)) return true;

    std::string_view inner;
    if(UnwrapLenticularBrackets(utf8, inner)) {
        std::string translated;
        if(FindInMap(speakers_, inner, translated) ||
           FindInMap(by_text_, inner, translated)) {
            out = WrapLenticularIfNeeded(translated);
            return true;
        }
    } else if(!speakers_.empty()) {
        std::string wrapped;
        wrapped.reserve(kLeftBracket.size() + utf8.size() +
                        kRightBracket.size());
        wrapped.append(kLeftBracket);
        wrapped.append(utf8);
        wrapped.append(kRightBracket);
        std::string translated;
        if(FindInMap(speakers_, wrapped, translated)) {
            std::string_view unwrapped;
            out = UnwrapLenticularBrackets(translated, unwrapped)
                      ? std::string(unwrapped)
                      : std::move(translated);
            return true;
        }
    }
    return false;
}

bool TextHookTable::ResolveSpeakerCore(std::string_view utf8,
                                       std::string &out) const {
    if(utf8.empty()) return false;
    if(FindInMap(speakers_, utf8, out)) return true;
    if(FindInMap(by_text_, utf8, out)) return true;

    std::string_view inner;
    if(UnwrapLenticularBrackets(utf8, inner)) {
        std::string translated;
        if(FindInMap(speakers_, inner, translated) ||
           FindInMap(by_text_, inner, translated)) {
            out = WrapLenticularIfNeeded(translated);
            return true;
        }
    } else if(!speakers_.empty()) {
        std::string wrapped;
        wrapped.reserve(kLeftBracket.size() + utf8.size() +
                        kRightBracket.size());
        wrapped.append(kLeftBracket);
        wrapped.append(utf8);
        wrapped.append(kRightBracket);
        std::string translated;
        if(FindInMap(speakers_, wrapped, translated)) {
            std::string_view unwrapped;
            out = UnwrapLenticularBrackets(translated, unwrapped)
                      ? std::string(unwrapped)
                      : std::move(translated);
            return true;
        }
    }
    return false;
}

bool TextHookTable::ResolveText(std::string_view utf8, std::string &out) const {
    if(!HasTextMappings() || utf8.empty()) return false;
    if(ResolveTextCore(utf8, out)) return true;

    std::string_view prefix, core, suffix;
    SplitTrimWhitespace(utf8, prefix, core, suffix);
    if(core.empty() || core.size() == utf8.size()) return false;

    std::string translated;
    if(!ResolveTextCore(core, translated)) return false;
    out.clear();
    out.reserve(prefix.size() + translated.size() + suffix.size());
    out.append(prefix);
    out.append(translated);
    out.append(suffix);
    return true;
}

bool TextHookTable::ResolveSpeaker(std::string_view utf8,
                                   std::string &out) const {
    if(!HasTextMappings() || utf8.empty()) return false;
    if(ResolveSpeakerCore(utf8, out)) return true;

    std::string_view prefix, core, suffix;
    SplitTrimWhitespace(utf8, prefix, core, suffix);
    if(core.empty() || core.size() == utf8.size()) return false;

    std::string translated;
    if(!ResolveSpeakerCore(core, translated)) return false;
    out.clear();
    out.reserve(prefix.size() + translated.size() + suffix.size());
    out.append(prefix);
    out.append(translated);
    out.append(suffix);
    return true;
}

void TextHookTable::InsertTranslatedOutput(std::string_view utf8) {
    if(utf8.empty() || !HasMoreThanOneCodePoint(utf8)) return;
    translated_outputs_.emplace(utf8);
}

void TextHookTable::RecordTranslatedOutput(std::string_view utf8) {
    if(utf8.empty()) return;
    InsertTranslatedOutput(utf8);

    std::string_view prefix, core, suffix;
    SplitTrimWhitespace(utf8, prefix, core, suffix);
    if(!core.empty() && core.size() != utf8.size()) {
        InsertTranslatedOutput(core);
    }

    std::string_view inner;
    if(UnwrapLenticularBrackets(core, inner)) {
        InsertTranslatedOutput(inner);
    }

    if(utf8.find('[') != std::string_view::npos) {
        const auto segments = TokenizeKagLine(utf8);
        std::string plain_concat;
        bool has_tag = false;
        for(const auto &seg : segments) {
            if(seg.is_tag) {
                has_tag = true;
                continue;
            }
            const std::string_view run = utf8.substr(seg.start, seg.len);
            InsertTranslatedOutput(run);
            std::string_view rpre, rcore, rsuf;
            SplitTrimWhitespace(run, rpre, rcore, rsuf);
            if(!rcore.empty() && rcore.size() != run.size()) {
                InsertTranslatedOutput(rcore);
            }
            plain_concat.append(run);
        }
        if(has_tag && !plain_concat.empty()) {
            InsertTranslatedOutput(plain_concat);
            std::string_view ppre, pcore, psuf;
            SplitTrimWhitespace(plain_concat, ppre, pcore, psuf);
            if(!pcore.empty() && pcore.size() != plain_concat.size()) {
                InsertTranslatedOutput(pcore);
            }
        }
    }
}

void TextHookTable::RecordTranslatedSpeaker(std::string_view utf8) {
    if(utf8.empty()) return;
    RecordTranslatedOutput(utf8);
    std::string_view prefix, core, suffix;
    SplitTrimWhitespace(utf8, prefix, core, suffix);
    if(!core.empty()) {
        InsertTranslatedOutput(WrapLenticularIfNeeded(core));
    }
}

bool TextHookTable::IsTranslatedOutput(std::string_view utf8) const {
    if(translated_outputs_.empty() || utf8.empty()) return false;
    if(translated_outputs_.find(std::string(utf8)) !=
       translated_outputs_.end()) {
        return true;
    }
    std::string_view prefix, core, suffix;
    SplitTrimWhitespace(utf8, prefix, core, suffix);
    if(!core.empty() && core.size() != utf8.size() &&
       translated_outputs_.find(std::string(core)) !=
           translated_outputs_.end()) {
        return true;
    }
    return false;
}

bool TextHookTable::ResolveDrawText(std::string_view utf8, std::string &out) {
    if(!HasTextMappings() || utf8.empty()) return false;
    if(!HasMoreThanOneCodePoint(utf8)) return false;
    if(IsTranslatedOutput(utf8)) return false;

    std::string translated;
    if(!ResolveText(utf8, translated) || translated == utf8) return false;
    RecordTranslatedOutput(translated);
    out = std::move(translated);
    return true;
}

bool TextHookTable::RewriteAtCommandLine(std::string_view line,
                                         std::string &out) {
    std::size_t pos = 0;
    while(pos < line.size() && IsAsciiSpaceOrTab(line[pos])) ++pos;
    if(pos >= line.size() || line[pos] != '@') return false;
    ++pos;

    std::size_t after_cmd = 0;
    const std::string cmd = ParseAtCommandName(line.substr(pos), after_cmd);
    if(cmd != "ch" && cmd != "emb" && cmd != "glink") return false;

    pos += after_cmd;
    bool modified = false;
    std::string rebuilt;
    std::size_t copy_from = 0;

    while(pos < line.size()) {
        while(pos < line.size() && IsAsciiSpaceOrTab(line[pos])) ++pos;
        if(pos >= line.size()) break;

        if(line[pos] == '*') {
            ++pos;
            continue;
        }

        const std::size_t name_start = pos;
        while(pos < line.size() && !IsAsciiSpaceOrTab(line[pos]) &&
              line[pos] != '=') {
            ++pos;
        }
        const std::size_t name_end = pos;
        std::string attr_name;
        attr_name.reserve(name_end - name_start);
        for(std::size_t i = name_start; i < name_end; ++i) {
            attr_name.push_back(AsciiLower(line[i]));
        }

        while(pos < line.size() && IsAsciiSpaceOrTab(line[pos])) ++pos;
        if(pos >= line.size() || line[pos] != '=') continue;
        ++pos; // consume '='
        while(pos < line.size() && IsAsciiSpaceOrTab(line[pos])) ++pos;
        if(pos >= line.size()) break;

        bool is_expr_or_macro = false;
        if(line[pos] == '&' || line[pos] == '%') {
            is_expr_or_macro = true;
            ++pos;
            if(pos >= line.size()) break;
        }

        const std::size_t token_start = pos;
        char quote = 0;
        std::size_t val_start = pos;
        std::size_t val_end = pos;
        std::size_t token_end = pos;

        if(line[pos] == '"' || line[pos] == '\'') {
            quote = line[pos];
            ++pos;
            val_start = pos;
            while(pos < line.size() && line[pos] != quote) {
                if(line[pos] == '`' && pos + 1 < line.size()) {
                    pos += 2;
                    continue;
                }
                ++pos;
            }
            if(pos >= line.size()) break; // unclosed quote, do not rewrite
            val_end = pos;
            ++pos; // consume closing quote
            token_end = pos;
        } else {
            val_start = pos;
            while(pos < line.size() && !IsAsciiSpaceOrTab(line[pos])) {
                if(line[pos] == '`' && pos + 1 < line.size()) {
                    pos += 2;
                    continue;
                }
                ++pos;
            }
            val_end = pos;
            token_end = pos;
        }

        if(is_expr_or_macro || attr_name != "text" || val_end <= val_start) {
            continue;
        }
        const std::string_view raw_val =
            line.substr(val_start, val_end - val_start);
        if(!raw_val.empty() && (raw_val[0] == '&' || raw_val[0] == '%')) {
            continue;
        }

        const std::string unescaped = UnescapeKagAttrValue(raw_val);
        std::string translated;
        if(!FindInMap(by_text_, unescaped, translated) ||
           translated == unescaped) {
            continue;
        }

        if(!modified) {
            rebuilt.reserve(line.size() + translated.size());
        }
        if(quote != 0) {
            rebuilt.append(line.substr(copy_from, val_start - copy_from));
            rebuilt.append(EscapeKagQuotedValue(translated, quote));
            copy_from = val_end;
        } else {
            rebuilt.append(line.substr(copy_from, token_start - copy_from));
            if(NeedsQuotesInKagAttr(translated)) {
                rebuilt.push_back('"');
                rebuilt.append(EscapeKagQuotedValue(translated, '"'));
                rebuilt.push_back('"');
            } else {
                rebuilt.append(translated);
            }
            copy_from = token_end;
        }
        RecordTranslatedOutput(translated);
        modified = true;
    }

    if(!modified) return false;
    rebuilt.append(line.substr(copy_from));
    out = std::move(rebuilt);
    return true;
}

bool TextHookTable::RewriteSpeakerLine(std::string_view line,
                                       std::string &out) {
    std::size_t indent = 0;
    while(indent < line.size() && IsAsciiSpaceOrTab(line[indent])) ++indent;
    if(indent >= line.size() || line[indent] != '#') return false;

    const std::string_view body = line.substr(indent + 1);
    if(body.empty()) return false;

    std::string_view speaker = body;
    std::string_view face_suffix;
    const std::size_t colon = body.find(':');
    if(colon != std::string_view::npos) {
        speaker = body.substr(0, colon);
        face_suffix = body.substr(colon);
    }
    if(speaker.empty()) return false;

    std::string translated;
    if(!ResolveSpeaker(speaker, translated) || translated == speaker) {
        return false;
    }

    out.clear();
    out.reserve(indent + 1 + translated.size() + face_suffix.size());
    out.append(line.substr(0, indent + 1));
    out.append(translated);
    out.append(face_suffix);
    RecordTranslatedSpeaker(translated);
    return true;
}

bool TextHookTable::RewriteDialogueLine(std::string_view line, std::string &out,
                                        bool &in_iscript, bool &in_macro) {
    const auto segments = TokenizeKagLine(line);

    // Check if any tag on this line controls [iscript]/[macro] blocks.
    bool has_block_tag = false;
    for(const auto &seg : segments) {
        if(!seg.is_tag) continue;
        std::string name;
        bool has_no_attrs = false;
        if(!ExtractBracketTagInfo(line.substr(seg.start, seg.len), name,
                                  has_no_attrs)) {
            continue;
        }
        if(name == "iscript" || name == "endscript" || name == "macro" ||
           name == "endmacro") {
            has_block_tag = true;
            break;
        }
    }
    if(has_block_tag) {
        for(const auto &seg : segments) {
            if(!seg.is_tag) continue;
            std::string name;
            bool has_no_attrs = false;
            if(!ExtractBracketTagInfo(line.substr(seg.start, seg.len), name,
                                      has_no_attrs)) {
                continue;
            }
            if(in_iscript) {
                if(name == "endscript") in_iscript = false;
            } else {
                if(name == "iscript") {
                    in_iscript = true;
                } else if(name == "macro") {
                    in_macro = true;
                } else if(name == "endmacro") {
                    in_macro = false;
                }
            }
        }
        return false;
    }

    // Step 1a: Exact full-line match (handles tag-preserving translations).
    std::string translated;
    if(ResolveText(line, translated) && translated != line) {
        RecordTranslatedOutput(translated);
        out = std::move(translated);
        return true;
    }

    // Step 1b: Peel trailing control tags ([l]/[p]/[r]/[lr]/[er]/[cm]) and try
    // matching the remaining body (both with and without leading tags).
    std::size_t trailing_limit = segments.size();
    if(trailing_limit > 0 && !segments[trailing_limit - 1].is_tag &&
       IsWhitespaceOnly(line.substr(segments[trailing_limit - 1].start,
                                    segments[trailing_limit - 1].len))) {
        --trailing_limit;
    }

    std::size_t first_plain_idx = 0;
    while(first_plain_idx < trailing_limit &&
          (segments[first_plain_idx].is_tag ||
           IsWhitespaceOnly(line.substr(segments[first_plain_idx].start,
                                        segments[first_plain_idx].len)))) {
        ++first_plain_idx;
    }

    // Try peeling one or more trailing control tags from right to left.
    std::size_t cut = trailing_limit;
    while(cut > 0 && segments[cut - 1].is_tag &&
          IsTrailingControlTag(
              line.substr(segments[cut - 1].start, segments[cut - 1].len))) {
        --cut;
        if(cut == 0) break;
        const std::size_t body_end =
            segments[cut - 1].start + segments[cut - 1].len;
        const std::string_view body = line.substr(0, body_end);
        const std::string_view suffix = line.substr(body_end);
        if(ResolveText(body, translated) && translated != body) {
            RecordTranslatedOutput(translated);
            out.clear();
            out.reserve(translated.size() + suffix.size());
            out.append(translated);
            out.append(suffix);
            return true;
        }
        if(first_plain_idx > 0 && first_plain_idx < cut) {
            const std::size_t mid_start = segments[first_plain_idx].start;
            const std::string_view lead = line.substr(0, mid_start);
            const std::string_view mid =
                line.substr(mid_start, body_end - mid_start);
            if(ResolveText(mid, translated) && translated != mid) {
                RecordTranslatedOutput(translated);
                out.clear();
                out.reserve(lead.size() + translated.size() + suffix.size());
                out.append(lead);
                out.append(translated);
                out.append(suffix);
                return true;
            }
        }
    }

    // Also try leading-tag stripped body without trailing control tags if
    // there are multiple segments (e.g. [voice storage="v1"]おはよう[r]世界).
    if(first_plain_idx > 0 && first_plain_idx < trailing_limit) {
        const std::size_t mid_start = segments[first_plain_idx].start;
        const std::size_t body_end =
            segments[trailing_limit - 1].start + segments[trailing_limit - 1].len;
        const std::string_view lead = line.substr(0, mid_start);
        const std::string_view mid =
            line.substr(mid_start, body_end - mid_start);
        const std::string_view suffix = line.substr(body_end);
        if(ResolveText(mid, translated) && translated != mid) {
            RecordTranslatedOutput(translated);
            out.clear();
            out.reserve(lead.size() + translated.size() + suffix.size());
            out.append(lead);
            out.append(translated);
            out.append(suffix);
            return true;
        }
    }

    // Step 2: Translate each non-empty plain text run while keeping all [...]
    // tags (including [ruby text="..."] and [link ...]) intact.
    bool modified = false;
    std::string rebuilt;
    rebuilt.reserve(line.size());
    for(const auto &seg : segments) {
        const std::string_view slice = line.substr(seg.start, seg.len);
        if(seg.is_tag || slice.empty()) {
            rebuilt.append(slice);
            continue;
        }
        if(ResolveText(slice, translated) && translated != slice) {
            RecordTranslatedOutput(translated);
            rebuilt.append(translated);
            modified = true;
        } else {
            rebuilt.append(slice);
        }
    }

    if(!modified) return false;
    out = std::move(rebuilt);
    return true;
}

bool TextHookTable::RewriteKagScenario(std::string_view utf8_content,
                                       std::string &out) {
    if(!HasTextMappings() || utf8_content.empty()) {
        out.assign(utf8_content.data(), utf8_content.size());
        return false;
    }

    out.clear();
    out.reserve(utf8_content.size());

    bool changed = false;
    bool in_iscript = false;
    bool in_macro = false;

    std::size_t pos = 0;
    while(pos < utf8_content.size()) {
        std::size_t eol = pos;
        while(eol < utf8_content.size() && utf8_content[eol] != '\n' &&
              utf8_content[eol] != '\r') {
            ++eol;
        }
        const std::string_view line = utf8_content.substr(pos, eol - pos);
        std::string_view line_ending;
        if(eol < utf8_content.size()) {
            if(utf8_content[eol] == '\r' && eol + 1 < utf8_content.size() &&
               utf8_content[eol + 1] == '\n') {
                line_ending = utf8_content.substr(eol, 2);
                pos = eol + 2;
            } else {
                line_ending = utf8_content.substr(eol, 1);
                pos = eol + 1;
            }
        } else {
            pos = eol;
        }

        std::size_t indent = 0;
        while(indent < line.size() && IsAsciiSpaceOrTab(line[indent])) ++indent;
        const std::string_view trimmed = line.substr(indent);

        if(in_iscript) {
            if(IsEndScriptLine(trimmed)) {
                in_iscript = false;
            }
            out.append(line);
            out.append(line_ending);
            continue;
        }

        if(in_macro) {
            if(!trimmed.empty()) {
                if(trimmed[0] == '@') {
                    std::size_t ignored = 0;
                    const std::string cmd =
                        ParseAtCommandName(trimmed.substr(1), ignored);
                    if(cmd == "iscript") {
                        in_iscript = true;
                    } else if(cmd == "endmacro") {
                        in_macro = false;
                    }
                } else if(trimmed[0] != ';' && trimmed[0] != '*') {
                    const auto segments = TokenizeKagLine(line);
                    for(const auto &seg : segments) {
                        if(!seg.is_tag) continue;
                        std::string name;
                        bool has_no_attrs = false;
                        if(!ExtractBracketTagInfo(
                               line.substr(seg.start, seg.len), name,
                               has_no_attrs)) {
                            continue;
                        }
                        if(in_iscript) {
                            if(name == "endscript") in_iscript = false;
                        } else if(name == "iscript") {
                            in_iscript = true;
                        } else if(name == "endmacro") {
                            in_macro = false;
                        }
                    }
                }
            }
            out.append(line);
            out.append(line_ending);
            continue;
        }

        if(trimmed.empty() || trimmed[0] == ';' || trimmed[0] == '*') {
            out.append(line);
            out.append(line_ending);
            continue;
        }

        if(trimmed[0] == '@') {
            std::size_t ignored = 0;
            const std::string cmd =
                ParseAtCommandName(trimmed.substr(1), ignored);
            if(cmd == "iscript") {
                in_iscript = true;
                out.append(line);
                out.append(line_ending);
                continue;
            }
            if(cmd == "macro") {
                in_macro = true;
                out.append(line);
                out.append(line_ending);
                continue;
            }
            std::string rewritten;
            if(RewriteAtCommandLine(line, rewritten)) {
                out.append(rewritten);
                changed = true;
            } else {
                out.append(line);
            }
            out.append(line_ending);
            continue;
        }

        if(trimmed[0] == '#') {
            std::string rewritten;
            if(RewriteSpeakerLine(line, rewritten)) {
                out.append(rewritten);
                changed = true;
            } else {
                out.append(line);
            }
            out.append(line_ending);
            continue;
        }

        std::string rewritten;
        if(RewriteDialogueLine(line, rewritten, in_iscript, in_macro)) {
            out.append(rewritten);
            changed = true;
        } else {
            out.append(line);
        }
        out.append(line_ending);
    }

    return changed;
}

std::string Utf16ToUtf8(const char16_t *data, std::size_t length) {
    std::string out;
    if(!data || length == 0) return out;
    out.reserve(length);
    for(std::size_t i = 0; i < length; ++i) {
        std::uint32_t cp = data[i];
        if(cp >= 0xD800u && cp <= 0xDBFFu) {
            if(i + 1 < length) {
                const std::uint32_t lo = data[i + 1];
                if(lo >= 0xDC00u && lo <= 0xDFFFu) {
                    cp = 0x10000u + (((cp - 0xD800u) << 10u) | (lo - 0xDC00u));
                    ++i;
                } else {
                    cp = 0xFFFDu;
                }
            } else {
                cp = 0xFFFDu;
            }
        } else if(cp >= 0xDC00u && cp <= 0xDFFFu) {
            cp = 0xFFFDu;
        }

        if(cp < 0x80u) {
            out.push_back(static_cast<char>(cp));
        } else if(cp < 0x800u) {
            out.push_back(static_cast<char>(0xC0u | (cp >> 6u)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else if(cp < 0x10000u) {
            out.push_back(static_cast<char>(0xE0u | (cp >> 12u)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        } else {
            out.push_back(static_cast<char>(0xF0u | (cp >> 18u)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 12u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | ((cp >> 6u) & 0x3Fu)));
            out.push_back(static_cast<char>(0x80u | (cp & 0x3Fu)));
        }
    }
    return out;
}

std::u16string Utf8ToUtf16(std::string_view utf8) {
    std::u16string out;
    out.reserve(utf8.size());
    std::size_t i = 0;
    while(i < utf8.size()) {
        const unsigned char b0 = static_cast<unsigned char>(utf8[i]);
        if(b0 < 0x80u) {
            out.push_back(static_cast<char16_t>(b0));
            ++i;
            continue;
        }
        if(b0 >= 0xC2u && b0 <= 0xDFu) {
            if(i + 1 < utf8.size()) {
                const unsigned char b1 =
                    static_cast<unsigned char>(utf8[i + 1]);
                if((b1 & 0xC0u) == 0x80u) {
                    const std::uint32_t cp =
                        ((b0 & 0x1Fu) << 6u) | (b1 & 0x3Fu);
                    out.push_back(static_cast<char16_t>(cp));
                    i += 2;
                    continue;
                }
            }
            out.push_back(u'\xFFFD');
            ++i;
            continue;
        }
        if(b0 >= 0xE0u && b0 <= 0xEFu) {
            if(i + 2 < utf8.size()) {
                const unsigned char b1 =
                    static_cast<unsigned char>(utf8[i + 1]);
                const unsigned char b2 =
                    static_cast<unsigned char>(utf8[i + 2]);
                if((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
                    const std::uint32_t cp = ((b0 & 0x0Fu) << 12u) |
                                             ((b1 & 0x3Fu) << 6u) |
                                             (b2 & 0x3Fu);
                    if(cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                        out.push_back(static_cast<char16_t>(cp));
                        i += 3;
                        continue;
                    }
                }
            }
            out.push_back(u'\xFFFD');
            ++i;
            continue;
        }
        if(b0 >= 0xF0u && b0 <= 0xF4u) {
            if(i + 3 < utf8.size()) {
                const unsigned char b1 =
                    static_cast<unsigned char>(utf8[i + 1]);
                const unsigned char b2 =
                    static_cast<unsigned char>(utf8[i + 2]);
                const unsigned char b3 =
                    static_cast<unsigned char>(utf8[i + 3]);
                if((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u &&
                   (b3 & 0xC0u) == 0x80u) {
                    const std::uint32_t cp = ((b0 & 0x07u) << 18u) |
                                             ((b1 & 0x3Fu) << 12u) |
                                             ((b2 & 0x3Fu) << 6u) |
                                             (b3 & 0x3Fu);
                    if(cp >= 0x10000u && cp <= 0x10FFFFu) {
                        const std::uint32_t adjusted = cp - 0x10000u;
                        out.push_back(
                            static_cast<char16_t>(0xD800u + (adjusted >> 10u)));
                        out.push_back(static_cast<char16_t>(
                            0xDC00u + (adjusted & 0x3FFu)));
                        i += 4;
                        continue;
                    }
                }
            }
            out.push_back(u'\xFFFD');
            ++i;
            continue;
        }
        out.push_back(u'\xFFFD');
        ++i;
    }
    return out;
}

bool IsKagScenarioPath(std::string_view path) {
    if(path.size() < 3) return false;
    const std::size_t n = path.size();
    return path[n - 3] == '.' && AsciiLower(path[n - 2]) == 'k' &&
           AsciiLower(path[n - 1]) == 's';
}

bool IsUnderDataPath(std::string_view normalized_path,
                     std::string_view data_path) {
    if(data_path.empty() || normalized_path.size() < data_path.size()) {
        return false;
    }
    for(std::size_t i = 0; i < data_path.size(); ++i) {
        if(AsciiLower(normalized_path[i]) != AsciiLower(data_path[i])) {
            return false;
        }
    }
    if(data_path.back() == '/' || normalized_path.size() == data_path.size()) {
        return true;
    }
    const char next = normalized_path[data_path.size()];
    return next == '/' || next == '>';
}

} // namespace TVPWebTextHook

#ifdef __EMSCRIPTEN__

// Explicit Web boundary: reads optional pre-validated RTXTTHK1 translation
// table bytes from Module['_textHookBytes'] supplied by the browser host.
EM_JS(int, krkr2_web_text_hook_byte_length, (), {
    var raw = (typeof Module !== 'undefined') ? Module['_textHookBytes'] : null;
    if (!raw || typeof raw.byteLength !== 'number') return 0;
    if (raw instanceof Uint8Array || ArrayBuffer.isView(raw)) {
        if (raw.byteLength < 0 || raw.byteLength > 67108864) return -1;
        return raw.byteLength | 0;
    }
    return 0;
});

EM_JS(int, krkr2_web_text_hook_copy_bytes, (unsigned char *dst, int capacity), {
    var raw = (typeof Module !== 'undefined') ? Module['_textHookBytes'] : null;
    if (!raw || typeof raw.byteLength !== 'number') return 0;
    var view = (raw instanceof Uint8Array)
        ? raw
        : (ArrayBuffer.isView(raw)
            ? new Uint8Array(raw.buffer, raw.byteOffset, raw.byteLength)
            : null);
    if (!view || view.byteLength <= 0 || view.byteLength > capacity) return 0;
    HEAPU8.set(view, dst);
    return view.byteLength | 0;
});

extern "C" EMSCRIPTEN_KEEPALIVE int krkr2_host_text_hook_abi() { return 1; }

namespace {

struct WebTextHookRuntime {
    std::mutex mutex;
    bool initialized = false;
    TVPWebTextHook::TextHookTable table;

    void EnsureLoadedLocked() {
        if(initialized) return;
        initialized = true;
        const int len = krkr2_web_text_hook_byte_length();
        if(len <= 0 ||
           static_cast<std::size_t>(len) > TVPWebTextHook::kMaxPayloadBytes) {
            return;
        }
        std::vector<std::uint8_t> bytes(static_cast<std::size_t>(len));
        const int copied = krkr2_web_text_hook_copy_bytes(bytes.data(), len);
        if(copied != len) {
            return;
        }
        table.Load(bytes.data(), bytes.size());
    }
};

WebTextHookRuntime &GetWebTextHookRuntime() {
    static WebTextHookRuntime runtime;
    return runtime;
}

class tTVPWebTextHookReadStream final : public TJS::iTJSTextReadStream {
    std::u16string buffer_;
    std::size_t pos_ = 0;

public:
    explicit tTVPWebTextHookReadStream(std::u16string buffer)
        : buffer_(std::move(buffer)) {}

    tjs_uint Read(TJS::tTJSString &targ, tjs_uint size) override {
        static_assert(sizeof(tjs_char) == sizeof(char16_t),
                      "Char size mismatch");
        if(pos_ >= buffer_.size()) {
            targ.Clear();
            return 0;
        }
        const std::size_t remain = buffer_.size() - pos_;
        const std::size_t n =
            (size == 0 || static_cast<std::size_t>(size) > remain)
                ? remain
                : static_cast<std::size_t>(size);
        tjs_char *buf = targ.AllocBuffer(static_cast<tjs_uint>(n));
        std::copy_n(buffer_.data() + pos_, n, buf);
        buf[n] = 0;
        pos_ += n;
        for(std::size_t j = 0; j < n; ++j) {
            if(buf[j] == 0) buf[j] = 0x0020;
        }
        targ.FixLen();
        return static_cast<tjs_uint>(n);
    }

    void Destruct() override { delete this; }
};

std::string TtstrToUtf8(const TJS::ttstr &str) {
    const tjs_int len = str.length();
    if(len <= 0) return {};
    return TVPWebTextHook::Utf16ToUtf8(str.c_str(),
                                       static_cast<std::size_t>(len));
}

} // namespace

TJS::iTJSTextReadStream *TVPWebWrapTextReadStream(
    const TJS::ttstr &name, TJS::iTJSTextReadStream *stream) {
    if(!stream) return nullptr;

    auto &runtime = GetWebTextHookRuntime();
    {
        std::lock_guard<std::mutex> lock(runtime.mutex);
        runtime.EnsureLoadedLocked();
        if(!runtime.table.HasTextMappings()) return stream;
    }

    const std::string normalized = TtstrToUtf8(TVPNormalizeStorageName(name));
    if(!TVPWebTextHook::IsKagScenarioPath(normalized)) return stream;
    if(!TVPDataPath.IsEmpty()) {
        const std::string data_path = TtstrToUtf8(TVPDataPath);
        if(TVPWebTextHook::IsUnderDataPath(normalized, data_path)) {
            return stream;
        }
    }

    std::u16string original_u16;
    try {
        TJS::ttstr chunk;
        while(stream->Read(chunk, 0) > 0) {
            const tjs_int len = chunk.length();
            if(len > 0) {
                original_u16.append(chunk.c_str(),
                                    static_cast<std::size_t>(len));
            }
        }
    } catch(...) {
        stream->Destruct();
        throw;
    }
    stream->Destruct();

    const std::string utf8 =
        TVPWebTextHook::Utf16ToUtf8(original_u16.data(), original_u16.size());
    std::string rewritten;
    bool changed = false;
    {
        std::lock_guard<std::mutex> lock(runtime.mutex);
        changed = runtime.table.RewriteKagScenario(utf8, rewritten);
    }
    if(changed) {
        return new tTVPWebTextHookReadStream(
            TVPWebTextHook::Utf8ToUtf16(rewritten));
    }
    return new tTVPWebTextHookReadStream(std::move(original_u16));
}

void TVPWebTranslateDrawText(TJS::ttstr &text) {
    if(text.length() <= 1) return;

    auto &runtime = GetWebTextHookRuntime();
    std::lock_guard<std::mutex> lock(runtime.mutex);
    runtime.EnsureLoadedLocked();
    if(!runtime.table.HasTextMappings()) return;

    const std::string utf8 = TtstrToUtf8(text);
    std::string translated;
    if(!runtime.table.ResolveDrawText(utf8, translated)) return;

    const std::u16string u16 = TVPWebTextHook::Utf8ToUtf16(translated);
    text = u16.empty() ? TJS::ttstr() : TJS::ttstr(u16.data(), u16.size());
}

bool TVPWebTextHookFontPriority() {
    auto &runtime = GetWebTextHookRuntime();
    std::lock_guard<std::mutex> lock(runtime.mutex);
    runtime.EnsureLoadedLocked();
    return runtime.table.FontPriority();
}

#endif
