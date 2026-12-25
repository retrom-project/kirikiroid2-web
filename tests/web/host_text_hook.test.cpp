#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#ifdef KRKR2_TEST_EMSCRIPTEN_BRIDGE

#define __EMSCRIPTEN__ 1
#define EMSCRIPTEN_KEEPALIVE
#define TJS_W(x) u##x

using tjs_char = char16_t;
using tjs_int = int;
using tjs_uint = unsigned int;

namespace TJS {

class tTJSString {
    std::u16string value_;

public:
    tTJSString() = default;
    tTJSString(const char16_t *s) : value_(s ? s : u"") {}
    tTJSString(const char16_t *s, std::size_t n) : value_(s ? s : u"", n) {}
    explicit tTJSString(std::u16string s) : value_(std::move(s)) {}
    const tjs_char *c_str() const { return value_.c_str(); }
    tjs_int length() const { return static_cast<tjs_int>(value_.size()); }
    bool IsEmpty() const { return value_.empty(); }
    void Clear() { value_.clear(); }
    tjs_char *AllocBuffer(tjs_uint len) {
        value_.assign(len, u'\0');
        return value_.data();
    }
    void FixLen() {
        const auto nul = value_.find(u'\0');
        if(nul != std::u16string::npos) value_.resize(nul);
    }
    bool operator==(const tTJSString &rhs) const { return value_ == rhs.value_; }
    bool operator!=(const tTJSString &rhs) const { return value_ != rhs.value_; }
};

using ttstr = tTJSString;

class iTJSTextReadStream {
public:
    virtual ~iTJSTextReadStream() = default;
    virtual tjs_uint Read(tTJSString &targ, tjs_uint size) = 0;
    virtual void Destruct() = 0;
};

} // namespace TJS

using TJS::iTJSTextReadStream;
using TJS::ttstr;

struct MockTvpException final : std::runtime_error {
    using std::runtime_error::runtime_error;
};

static void TVPThrowExceptionMessage(const tjs_char *msg) {
    std::string utf8;
    if(msg) {
        for(const tjs_char *p = msg; *p; ++p) {
            if(*p < 0x80) utf8.push_back(static_cast<char>(*p));
            else utf8.push_back('?');
        }
    }
    throw MockTvpException(utf8);
}

enum class MockJsKind {
    Absent,
    ValidBytes,
    InvalidType,
    SizeOutOfBounds,
    CopyFail,
};

static MockJsKind gMockJsKind = MockJsKind::Absent;
static std::uint64_t gMockJsGen = 0;
static std::uint64_t gMockJsLastPolledGen = UINT64_MAX;
static std::vector<std::uint8_t> gMockTextHookBytes;
static std::vector<std::string> gMockFatalReports;
static ttstr TVPDataPath;

static void SetMockHook(MockJsKind kind, std::vector<std::uint8_t> bytes = {}) {
    gMockJsKind = kind;
    gMockTextHookBytes = std::move(bytes);
    ++gMockJsGen;
}

static ttstr TVPNormalizeStorageName(const ttstr &name) {
    const std::u16string s(name.c_str(), static_cast<std::size_t>(name.length()));
    if(s.find(u"://") != std::u16string::npos) return name;
    return ttstr(u"file://./" + s);
}

static ttstr TVPGetPlacedPath(const ttstr &name) {
    // Simulate KAG3 autoPath resolution (`[jump storage="pro.ks"]` ->
    // `file://./data.xp3>scenario/pro.ks`).
    if(name == ttstr(u"pro.ks")) {
        return ttstr(u"file://./data.xp3>scenario/pro.ks");
    }
    return TVPNormalizeStorageName(name);
}

#define EM_JS(ret, name, params, ...) static ret name params;

static int krkr2_web_text_hook_poll(int force_reload) {
    if(!force_reload && gMockJsLastPolledGen == gMockJsGen) return 0;
    gMockJsLastPolledGen = gMockJsGen;
    switch(gMockJsKind) {
        case MockJsKind::Absent:
            return 1;
        case MockJsKind::InvalidType:
            return -1;
        case MockJsKind::SizeOutOfBounds:
            return -2;
        case MockJsKind::ValidBytes:
        case MockJsKind::CopyFail:
            if(gMockTextHookBytes.empty() ||
               gMockTextHookBytes.size() > 67108864u) {
                return -2;
            }
            return 2;
    }
    return -1;
}

static int krkr2_web_text_hook_byte_length() {
    if(gMockJsKind != MockJsKind::ValidBytes &&
       gMockJsKind != MockJsKind::CopyFail) {
        return -1;
    }
    return static_cast<int>(gMockTextHookBytes.size());
}

static int krkr2_web_text_hook_copy_bytes(unsigned char *dst, int capacity) {
    if(gMockJsKind == MockJsKind::CopyFail) return -1;
    if(gMockTextHookBytes.empty() ||
       static_cast<int>(gMockTextHookBytes.size()) > capacity) {
        return -1;
    }
    std::memcpy(dst, gMockTextHookBytes.data(), gMockTextHookBytes.size());
    return static_cast<int>(gMockTextHookBytes.size());
}

static void krkr2_web_text_hook_report_fatal(const char *message) {
    gMockFatalReports.emplace_back(message ? message : "");
}

#include "cpp/core/environ/web/HostTextHook.cpp"

#else

#include "cpp/core/environ/web/HostTextHook.h"

#endif

namespace {

using PairList = std::vector<std::pair<std::string, std::string>>;

void AppendU32LE(std::vector<std::uint8_t> &buf, std::uint32_t v) {
    buf.push_back(static_cast<std::uint8_t>(v & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((v >> 8u) & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((v >> 16u) & 0xFFu));
    buf.push_back(static_cast<std::uint8_t>((v >> 24u) & 0xFFu));
}

void AppendSection(std::vector<std::uint8_t> &buf, const PairList &entries) {
    AppendU32LE(buf, static_cast<std::uint32_t>(entries.size()));
    for(const auto &[k, v] : entries) {
        AppendU32LE(buf, static_cast<std::uint32_t>(k.size()));
        buf.insert(buf.end(), k.begin(), k.end());
        AppendU32LE(buf, static_cast<std::uint32_t>(v.size()));
        buf.insert(buf.end(), v.begin(), v.end());
    }
}

std::vector<std::uint8_t> BuildPayload(std::uint32_t flags,
                                       const PairList &speakers,
                                       const PairList &by_id,
                                       const PairList &by_text,
                                       std::uint32_t version = 1u,
                                       const char *magic = "RTXTTHK1") {
    std::vector<std::uint8_t> buf;
    buf.insert(buf.end(), magic, magic + 8);
    AppendU32LE(buf, version);
    AppendU32LE(buf, flags);
    AppendSection(buf, speakers);
    AppendSection(buf, by_id);
    AppendSection(buf, by_text);
    return buf;
}

std::string MakeScriptId(const std::string &script, const std::string &id) {
    std::string key;
    key.reserve(script.size() + 1 + id.size());
    key.append(script);
    key.push_back('\0');
    key.append(id);
    return key;
}

bool HasRtxtthk1Prefix(const std::string &err) {
    return err.size() >= 9 && err.compare(0, 9, "RTXTTHK1 ") == 0;
}

void TestBinaryDecodingAndUtf8Validation() {
    TVPWebTextHook::TextHookTable table;
    std::string err;

    // 1. Valid payload with all 3 sections (including NUL-delimited by_id) and fontPriority.
    auto valid = BuildPayload(
        1u,
        {{"akane", "茜"}, {"あかね", "茜"}},
        {{MakeScriptId("scenario/first.ks", "1"), "第一行"}},
        {{"おはよう", "早上好"}});
    assert(table.Load(valid.data(), valid.size(), &err));
    assert(err.empty());
    assert(table.IsActive());
    assert(table.FontPriority());
    assert(table.HasTextMappings());
    assert(table.SpeakerCount() == 2);
    assert(table.ByIdCount() == 1);
    assert(table.ByTextCount() == 1);
    std::string out;
    assert(table.ResolveById(MakeScriptId("scenario/first.ks", "1"), out) &&
           out == "第一行");
    assert(!table.ResolveById("missing", out));

    // 1b. by_id-only table MUST report HasTextMappings() == true (issue #52).
    auto by_id_only = BuildPayload(
        0u, {}, {{MakeScriptId("scenario/pro.ks", "16"), "只有by_id"}}, {});
    assert(table.Load(by_id_only.data(), by_id_only.size(), &err));
    assert(err.empty());
    assert(table.IsActive());
    assert(!table.FontPriority());
    assert(table.HasTextMappings());

    // 2. Valid empty payload with flags = 0 -> loaded cleanly, inactive.
    auto empty0 = BuildPayload(0u, {}, {}, {});
    assert(table.Load(empty0.data(), empty0.size(), &err));
    assert(err.empty());
    assert(!table.IsActive());
    assert(!table.FontPriority());
    assert(!table.HasTextMappings());

    // 3. Valid empty payload with fontPriority flag = 1 -> active font priority only.
    auto empty1 = BuildPayload(1u, {}, {}, {});
    assert(table.Load(empty1.data(), empty1.size(), &err));
    assert(err.empty());
    assert(table.IsActive());
    assert(table.FontPriority());
    assert(!table.HasTextMappings());

    // 4. Reject invalid payloads with descriptive RTXTTHK1-prefixed errors.
    assert(!table.Load(nullptr, 0, &err));
    assert(HasRtxtthk1Prefix(err));
    assert(!table.IsActive());

    assert(!table.Load(nullptr, 32, &err));
    assert(HasRtxtthk1Prefix(err));

    assert(!table.Load(valid.data(), 15, &err)); // too short
    assert(HasRtxtthk1Prefix(err));

    auto bad_magic = BuildPayload(0u, {}, {}, {}, 1u, "BADMAGIC");
    assert(!table.Load(bad_magic.data(), bad_magic.size(), &err));
    assert(HasRtxtthk1Prefix(err));
    assert(err.find("magic") != std::string::npos);

    auto bad_ver = BuildPayload(0u, {}, {}, {}, 2u);
    assert(!table.Load(bad_ver.data(), bad_ver.size(), &err));
    assert(HasRtxtthk1Prefix(err));
    assert(err.find("version") != std::string::npos);

    // Trailing bytes rejected.
    auto trailing = valid;
    trailing.push_back(0x00);
    assert(!table.Load(trailing.data(), trailing.size(), &err));
    assert(HasRtxtthk1Prefix(err));
    assert(err.find("trailing") != std::string::npos);
    assert(!table.IsActive());

    // Truncated payload rejected.
    assert(!table.Load(valid.data(), valid.size() - 1, &err));
    assert(HasRtxtthk1Prefix(err));
    assert(err.find("truncated") != std::string::npos);

    // Crafted huge section count in tiny buffer rejected without OOM.
    std::vector<std::uint8_t> huge_count;
    huge_count.insert(huge_count.end(), {'R', 'T', 'X', 'T', 'T', 'H', 'K', '1'});
    AppendU32LE(huge_count, 1u);
    AppendU32LE(huge_count, 0u);
    AppendU32LE(huge_count, 2000000u);
    assert(!table.Load(huge_count.data(), huge_count.size(), &err));
    assert(HasRtxtthk1Prefix(err));

    // Over-limit section count (> 2_000_000) rejected.
    std::vector<std::uint8_t> over_count;
    over_count.insert(over_count.end(), {'R', 'T', 'X', 'T', 'T', 'H', 'K', '1'});
    AppendU32LE(over_count, 1u);
    AppendU32LE(over_count, 0u);
    AppendU32LE(over_count, 2000001u);
    assert(!table.Load(over_count.data(), over_count.size(), &err));
    assert(HasRtxtthk1Prefix(err));
    assert(err.find("exceeds limit") != std::string::npos);

    // Over-limit string length (> 1_048_576) rejected.
    std::vector<std::uint8_t> over_str;
    over_str.insert(over_str.end(), {'R', 'T', 'X', 'T', 'T', 'H', 'K', '1'});
    AppendU32LE(over_str, 1u);
    AppendU32LE(over_str, 0u);
    AppendU32LE(over_str, 1u);
    AppendU32LE(over_str, 1048577u);
    AppendU32LE(over_str, 0u);
    assert(!table.Load(over_str.data(), over_str.size(), &err));
    assert(HasRtxtthk1Prefix(err));
    assert(err.find("exceeds limit") != std::string::npos);

    // 5. Strict UTF-8 validation across speakers, by_id, and by_text (keys & values).
    const std::vector<std::string> bad_utf8_samples = {
        std::string("\xC0\xAF", 2),             // overlong 2-byte '/'
        std::string("\xE0\x80\xAF", 3),         // overlong 3-byte
        std::string("\xF0\x80\x80\xAF", 4),     // overlong 4-byte
        std::string("\xED\xA0\x80", 3),         // UTF-16 high surrogate U+D800
        std::string("\xED\xBF\xBF", 3),         // UTF-16 low surrogate U+DFFF
        std::string("\xF4\x90\x80\x80", 4),     // > U+10FFFF
        std::string("\xE3\x81", 2),             // truncated 3-byte
        std::string("\xF0\x9F\x98", 3),         // truncated 4-byte
        std::string("\x80", 1),                 // lone continuation byte
        std::string("\xFF", 1),                 // invalid lead byte
    };
    for(const std::string &bad : bad_utf8_samples) {
        auto p1 = BuildPayload(0u, {{bad, "ok"}}, {}, {});
        assert(!table.Load(p1.data(), p1.size(), &err));
        assert(HasRtxtthk1Prefix(err));
        assert(err.find("speakers[0] key is invalid UTF-8") != std::string::npos);

        auto p2 = BuildPayload(0u, {{"ok", bad}}, {}, {});
        assert(!table.Load(p2.data(), p2.size(), &err));
        assert(HasRtxtthk1Prefix(err));
        assert(err.find("speakers[0] value is invalid UTF-8") != std::string::npos);

        auto p3 = BuildPayload(0u, {}, {{bad, "ok"}}, {});
        assert(!table.Load(p3.data(), p3.size(), &err));
        assert(HasRtxtthk1Prefix(err));
        assert(err.find("by_id[0] key is invalid UTF-8") != std::string::npos);

        auto p4 = BuildPayload(0u, {}, {{MakeScriptId("scenario/a.ks", "1"), bad}}, {});
        assert(!table.Load(p4.data(), p4.size(), &err));
        assert(HasRtxtthk1Prefix(err));
        assert(err.find("by_id[0] value is invalid UTF-8") != std::string::npos);

        auto p5 = BuildPayload(0u, {}, {}, {{bad, "ok"}});
        assert(!table.Load(p5.data(), p5.size(), &err));
        assert(HasRtxtthk1Prefix(err));
        assert(err.find("by_text[0] key is invalid UTF-8") != std::string::npos);

        auto p6 = BuildPayload(0u, {}, {}, {{"ok", bad}});
        assert(!table.Load(p6.data(), p6.size(), &err));
        assert(HasRtxtthk1Prefix(err));
        assert(err.find("by_text[0] value is invalid UTF-8") != std::string::npos);
    }

    // Valid supplementary 4-byte UTF-8 (U+1F600 and U+10FFFF) must be accepted.
    auto valid_4b = BuildPayload(
        0u, {}, {},
        {{"\xF0\x9F\x98\x80", "\xF4\x8F\xBF\xBF"}});
    assert(table.Load(valid_4b.data(), valid_4b.size(), &err));
    assert(err.empty());
}

void TestLookupResolution() {
    TVPWebTextHook::TextHookTable table;
    auto payload = BuildPayload(
        0u,
        {
            {"あかね", "茜"},
            {"【みさき】", "【美咲】"},
            {"共通", "说话人版"},
        },
        {},
        {
            {"おはよう", "早上好"},
            {"共通", "正文版"},
            {"空訳", ""},
        });
    assert(table.Load(payload.data(), payload.size()));

    std::string out;
    assert(!table.ResolveText("空訳", out));
    assert(table.ResolveText("共通", out) && out == "正文版");
    assert(table.ResolveSpeaker("共通", out) && out == "说话人版");

    assert(table.ResolveText("あかね", out) && out == "茜");
    assert(table.ResolveText("【あかね】", out) && out == "【茜】");
    assert(table.ResolveSpeaker("【あかね】", out) && out == "【茜】");
    assert(table.ResolveSpeaker("みさき", out) && out == "美咲");
    assert(table.ResolveText("みさき", out) && out == "美咲");
    assert(table.ResolveText("【みさき】", out) && out == "【美咲】");

    assert(!table.ResolveText("【あかね】テスト【みさき】", out));

    assert(table.ResolveText("  おはよう\t", out) && out == "  早上好\t");
    assert(table.ResolveText("　おはよう　", out) && out == "　早上好　");
    assert(table.ResolveText("  【あかね】 ", out) && out == "  【茜】 ");
    assert(table.ResolveSpeaker(" あかね ", out) && out == " 茜 ");
    assert(!table.ResolveText("   　\t ", out));
}

void TestRewriteKagScenarioAndBracketTags() {
    TVPWebTextHook::TextHookTable table;
    auto payload = BuildPayload(
        1u,
        {
            {"akane", "茜"},
            {"あかね", "茜"},
        },
        {},
        {
            {"おはよう", "早上好"},
            {"おはよう[r]世界", "早上好[r]世界"},
            {"赤い", "红色"},
            {"文字です", "的文字"},
            {"選択肢A", "选项A"},
            {"漢字", "汉字"},
            {"かな", "SHOULD_NOT_TOUCH_RUBY"},
            {"次へ進む", "继续前进"},
            {"背景名", "SHOULD_NOT_TOUCH_BG"},
            {"[[特別]]挨拶", "[[特别]]问候"},
            {"引用\"付き", "带\"引号"},
            {"埋め込み", "嵌入文本"},
            {"最初からはじめます。", "从头开始游戏。"},
            {"次", "下"},
            {"表示文本", "显示文本"},
            {"スペース 含む", "包含 空格"},
        });
    assert(table.Load(payload.data(), payload.size()));

    const std::string input =
        "; おはよう\r\n"
        "*start|おはよう\r\n"
        "\r\n"
        "@bg storage=\"背景名\"\r\n"
        "@glink text=\"次へ進む\" target=*next\r\n"
        "@ch text=\"おはよう\"\r\n"
        "@emb exp=\"f.val\" text=\"埋め込み\"\r\n"
        "@glink text=&f.dynamic target=*next\r\n"
        "@glink text=\"引用\" target=*q\r\n"
        "[glink text=\"次へ進む\" target=*next]\r\n"
        "[glink text=次へ進む target=*next]\\\r\n"
        "[glink text=&f.dynamic target=*next]\r\n"
        "[glink text=%macro_param target=*next]\r\n"
        "[ch text=\"次\"][ch text=\"おはよう\"][p]\r\n"
        "[emb exp=\"f.x\" text=\"埋め込み\"]\r\n"
        "[ptext layer=1 text=\"表示文本\" x=10 y=20]\r\n"
        "[button graphic=\"start\" target=\"*start\" hint=最初からはじめます。]\\\r\n"
        "[glink text=次へ進む hint=最初からはじめます。 target=*go]\r\n"
        "#akane\r\n"
        "#akane:happy\r\n"
        "#\r\n"
        "【あかね】[r]\r\n"
        "おはよう[p]\r\n"
        "おはよう[l][r]\r\n"
        "　おはよう　[lr]  \r\n"
        "おはよう[r]世界[p]\r\n"
        "[voice storage=\"v01\"]おはよう[r]世界[p]\r\n"
        "[font color=0xff0000]赤い[resetfont]文字です[p]\r\n"
        "[link target=*a]選択肢A[endlink][r]\r\n"
        "[ruby text=\"かな\"]漢字[p]\r\n"
        "[[特別]]挨拶[er]\r\n"
        "[iscript]\r\n"
        "おはよう\r\n"
        "var x = \"おはよう\";\r\n"
        "[endscript]\r\n"
        "@iscript\r\n"
        "おはよう\r\n"
        "@endscript\r\n"
        "[iscript]var inline_ok = \"おはよう\";[endscript]\r\n"
        "[macro name=greet]\r\n"
        "おはよう[p]\r\n"
        "[iscript]\r\n"
        "var fake = \"[endmacro]\";\r\n"
        "[endscript]\\\r\n"
        "おはよう[p]\r\n"
        "[endmacro]\r\n"
        "@macro name=greet2\r\n"
        "おはよう[p]\r\n"
        "@endmacro\r\n"
        "おはよう[cm]";

    const std::string expected =
        "; おはよう\r\n"
        "*start|おはよう\r\n"
        "\r\n"
        "@bg storage=\"背景名\"\r\n"
        "@glink text=\"继续前进\" target=*next\r\n"
        "@ch text=\"早上好\"\r\n"
        "@emb exp=\"f.val\" text=\"嵌入文本\"\r\n"
        "@glink text=&f.dynamic target=*next\r\n"
        "@glink text=\"引用\" target=*q\r\n"
        "[glink text=\"继续前进\" target=*next]\r\n"
        "[glink text=继续前进 target=*next]\\\r\n"
        "[glink text=&f.dynamic target=*next]\r\n"
        "[glink text=%macro_param target=*next]\r\n"
        "[ch text=\"下\"][ch text=\"早上好\"][p]\r\n"
        "[emb exp=\"f.x\" text=\"嵌入文本\"]\r\n"
        "[ptext layer=1 text=\"显示文本\" x=10 y=20]\r\n"
        "[button graphic=\"start\" target=\"*start\" hint=从头开始游戏。]\\\r\n"
        "[glink text=继续前进 hint=从头开始游戏。 target=*go]\r\n"
        "#茜\r\n"
        "#茜:happy\r\n"
        "#\r\n"
        "【茜】[r]\r\n"
        "早上好[p]\r\n"
        "早上好[l][r]\r\n"
        "　早上好　[lr]  \r\n"
        "早上好[r]世界[p]\r\n"
        "[voice storage=\"v01\"]早上好[r]世界[p]\r\n"
        "[font color=0xff0000]红色[resetfont]的文字[p]\r\n"
        "[link target=*a]选项A[endlink][r]\r\n"
        "[ruby text=\"かな\"]汉字[p]\r\n"
        "[[特别]]问候[er]\r\n"
        "[iscript]\r\n"
        "おはよう\r\n"
        "var x = \"おはよう\";\r\n"
        "[endscript]\r\n"
        "@iscript\r\n"
        "おはよう\r\n"
        "@endscript\r\n"
        "[iscript]var inline_ok = \"おはよう\";[endscript]\r\n"
        "[macro name=greet]\r\n"
        "おはよう[p]\r\n"
        "[iscript]\r\n"
        "var fake = \"[endmacro]\";\r\n"
        "[endscript]\\\r\n"
        "おはよう[p]\r\n"
        "[endmacro]\r\n"
        "@macro name=greet2\r\n"
        "おはよう[p]\r\n"
        "@endmacro\r\n"
        "早上好[cm]";

    std::string rewritten;
    assert(table.RewriteKagScenario(input, rewritten));
    if(rewritten != expected) {
        std::cerr << "KAG rewrite mismatch!\n--- ACTUAL ---\n"
                  << rewritten << "\n--- EXPECTED ---\n"
                  << expected << "\n";
        assert(rewritten == expected);
    }

    // Verify LF-only scripts preserve LF and report unchanged=false when nothing matches.
    std::string unchanged_out;
    assert(!table.RewriteKagScenario("; comment\n*lbl\n未登録テキスト[p]\n",
                                     unchanged_out));
    assert(unchanged_out == "; comment\n*lbl\n未登録テキスト[p]\n");

    // Verify KAG backtick escaping on both @glink and [glink] with quotes & spaces.
    std::string quoted_out;
    assert(table.RewriteKagScenario("@glink text=\"引用`\"付き\" target=*ok\n",
                                    quoted_out));
    assert(quoted_out == "@glink text=\"带`\"引号\" target=*ok\n");

    assert(table.RewriteKagScenario("[glink text=\"引用`\"付き\" target=*ok]\n",
                                    quoted_out));
    assert(quoted_out == "[glink text=\"带`\"引号\" target=*ok]\n");

    // Unquoted bracket attr whose translation contains spaces gets auto-quoted.
    assert(table.RewriteKagScenario("[glink text=\"スペース 含む\" target=*ok]\n",
                                    quoted_out));
    assert(quoted_out == "[glink text=\"包含 空格\" target=*ok]\n");
    std::string unquoted_space;
    auto space_payload = BuildPayload(0u, {}, {}, {{"次へ", "继 续"}});
    TVPWebTextHook::TextHookTable space_table;
    assert(space_table.Load(space_payload.data(), space_payload.size()));
    assert(space_table.RewriteKagScenario("[glink text=次へ target=*ok]\n",
                                          unquoted_space));
    assert(unquoted_space == "[glink text=\"继 续\" target=*ok]\n");
}

void TestByIdRewritingAndIsolation() {
    TVPWebTextHook::TextHookTable table;
    auto payload = BuildPayload(
        1u,
        {{"akane", "说话人表茜"}},
        {
            // Bare integer IDs (e.g. single-file MTool) MUST NEVER match KAG lines!
            {"1", "BARE_ID_MUST_NEVER_MATCH"},
            {"2", "BARE_ID_MUST_NEVER_MATCH"},
            {"5", "BARE_ID_MUST_NEVER_MATCH"},
            // .json file path MUST NEVER match!
            {MakeScriptId("ManualTransFile.json", "5"), "JSON_MUST_NEVER_MATCH"},
            // Script-qualified by_id entries (line numbers are exact 1-based).
            {MakeScriptId("scenario/pro.ks", "4"), "行4说话人覆盖"},
            {MakeScriptId("scenario/pro.ks", "5"), "来自by_id的第一句"},
            {MakeScriptId("scenario/pro.ks", "6"), "来自by_id的语音行"},
            {MakeScriptId("scenario/pro.ks", "7"), "保留[r]内联标签"},
            {MakeScriptId("scenario/pro.ks", "8"), "全行带控制[l]结束[p]"},
            {MakeScriptId("scenario/pro.ks", "9"), "选项来自by_id"},
            {MakeScriptId("scenario/pro.ks", "10"), "方括号选项by_id"},
            {MakeScriptId("scenario/pro.ks", "11:1"), "左"},
            {MakeScriptId("scenario/pro.ks", "11:2"), "右"},
            {MakeScriptId("scenario/pro.ks", "12"), "开始按钮提示by_id"},
            {MakeScriptId("scenario/pro.ks", "17"), "iscript之后行号精确"},
            // Basename fallback (when archive path isn't prefixed)
            {MakeScriptId("other.ks", "2"), "basename精确命中"},
        },
        {
            {"おはよう", "by_text低优先级"},
            {"選択肢A", "by_text选项"},
        });
    assert(table.Load(payload.data(), payload.size()));

    // Verify 1-based line counting across comments, blank lines, and iscript/macro:
    const std::string script =
        "; line 1 comment\n"                                           // L1
        "*start|label\n"                                               // L2
        "\n"                                                           // L3
        "#akane:smile\n"                                               // L4
        "おはよう[p]\n"                                                 // L5
        "[voice storage=\"v01\"]おはよう[l][r]\n"                       // L6
        "[voice storage=\"v02\"]おはよう[r]世界[p]\n"                   // L7
        "おはよう[l]世界[p]\n"                                          // L8
        "@glink text=\"選択肢A\" target=*a\n"                          // L9
        "[glink text=\"選択肢A\" target=*b]\\\n"                        // L10
        "[ch text=\"A\"][ch text=\"B\"]\n"                             // L11
        "[button graphic=\"start\" hint=最初からはじめます。]\\\n"       // L12
        "[iscript]\n"                                                  // L13
        "var x = 1;\n"                                                 // L14
        "var y = 2;\n"                                                 // L15
        "[endscript]\n"                                                // L16
        "おはよう[cm]\n";                                               // L17

    const std::string expected =
        "; line 1 comment\n"
        "*start|label\n"
        "\n"
        "#行4说话人覆盖:smile\n"
        "来自by_id的第一句[p]\n"
        "[voice storage=\"v01\"]来自by_id的语音行[l][r]\n"
        "[voice storage=\"v02\"]保留[r]内联标签[p]\n"
        "全行带控制[l]结束[p]\n"
        "@glink text=\"选项来自by_id\" target=*a\n"
        "[glink text=\"方括号选项by_id\" target=*b]\\\n"
        "[ch text=\"左\"][ch text=\"右\"]\n"
        "[button graphic=\"start\" hint=开始按钮提示by_id]\\\n"
        "[iscript]\n"
        "var x = 1;\n"
        "var y = 2;\n"
        "[endscript]\n"
        "iscript之后行号精确[cm]\n";

    std::string out;
    // Normalized archive path with uppercase + backslashes resolves lowercase scenario/pro.ks!
    assert(table.RewriteKagScenario(
        script, out, "file://./data.xp3>SCENARIO\\PRO.KS"));
    if(out != expected) {
        std::cerr << "by_id rewrite mismatch!\n--- ACTUAL ---\n"
                  << out << "\n--- EXPECTED ---\n"
                  << expected << "\n";
        assert(out == expected);
    }

    // Basename candidate works when full path isn't present in by_id.
    std::string other_out;
    assert(table.RewriteKagScenario(
        "; l1\n未登録テキスト[p]\n", other_out,
        "file://./data.xp3>subdir/other.ks"));
    assert(other_out == "; l1\nbasename精确命中[p]\n");

    // Different script path MUST NOT hit bare integer IDs ("1", "2", "5").
    std::string unrelated_out;
    assert(!table.RewriteKagScenario(
        "未登録1[p]\n未登録2[p]\n", unrelated_out,
        "file://./data.xp3>scenario/unrelated.ks"));
    assert(unrelated_out == "未登録1[p]\n未登録2[p]\n");

    // .json script_path MUST NEVER match .json entries in by_id.
    std::string json_out;
    assert(!table.RewriteKagScenario(
        "\n\n\n\n未登録5[p]\n", json_out,
        "file://./ManualTransFile.json"));
    assert(json_out == "\n\n\n\n未登録5[p]\n");

    // Pure by_id-only table (empty speakers & by_text) rewrites .ks!
    TVPWebTextHook::TextHookTable by_id_only_table;
    auto by_id_only_payload = BuildPayload(
        1u, {},
        {
            {MakeScriptId("scenario/pro.ks", "2"), "纯by_id对话"},
            {MakeScriptId("scenario/pro.ks", "3"), "纯by_id按钮"},
        },
        {});
    assert(by_id_only_table.Load(by_id_only_payload.data(),
                                 by_id_only_payload.size()));
    assert(by_id_only_table.HasTextMappings());
    std::string only_out;
    assert(by_id_only_table.RewriteKagScenario(
        "*pro\n　列車に揺られながら。[l]\n[glink text=\"進む\" target=*next]\n",
        only_out, "file://./data.xp3>scenario/pro.ks"));
    assert(only_out ==
           "*pro\n纯by_id对话[l]\n[glink text=\"纯by_id按钮\" target=*next]\n");
}

void TestResolveDrawTextDoubleTranslationGuard() {
    TVPWebTextHook::TextHookTable table;
    auto payload = BuildPayload(
        1u,
        {
            {"akane", "茜"},
            {"あかね", "茜"},
        },
        {},
        {
            {"あ", "SINGLE_CHAR_MUST_SKIP"},
            {"おはよう[r]世界", "早上好[r]世界"},
            {"早上好", "DOUBLE_TRANSLATED_MORNING"},
            {"世界", "DOUBLE_TRANSLATED_WORLD"},
            {"早上好世界", "DOUBLE_TRANSLATED_JOINED"},
            {"【茜】", "DOUBLE_TRANSLATED_SPEAKER"},
            {"セーブ", "保存"},
            {"保存", "DOUBLE_TRANSLATED_SAVE"},
            {"ロード", "读取"},
        });
    assert(table.Load(payload.data(), payload.size()));

    std::string ks_out;
    assert(table.RewriteKagScenario("#akane\nおはよう[r]世界[p]\n", ks_out));
    assert(ks_out == "#茜\n早上好[r]世界[p]\n");

    std::string draw_out;
    // 1-codepoint strings are intentionally skipped in Layer.drawText to
    // protect KAG3 MessageLayer.tjs / EditLayer.tjs per-glyph rendering.
    assert(!table.ResolveDrawText("あ", draw_out));
    assert(!table.ResolveDrawText("a", draw_out));
    assert(!table.ResolveDrawText("\xF0\x9F\x98\x80", draw_out));

    // Strings already produced by .ks hook must never be double-translated.
    assert(!table.ResolveDrawText("早上好", draw_out));
    assert(!table.ResolveDrawText("  早上好 ", draw_out));
    assert(!table.ResolveDrawText("世界", draw_out));
    assert(!table.ResolveDrawText("早上好世界", draw_out));
    assert(!table.ResolveDrawText("早上好[r]世界", draw_out));
    assert(!table.ResolveDrawText("【茜】", draw_out));

    // Multi-char UI labels and TJS-driven text are translated.
    assert(table.ResolveDrawText("セーブ", draw_out) && draw_out == "保存");
    assert(table.ResolveDrawText("セーブ", draw_out) && draw_out == "保存");
    assert(!table.ResolveDrawText("保存", draw_out));
    assert(table.ResolveDrawText("ロード", draw_out) && draw_out == "读取");
    assert(table.ResolveDrawText("【あかね】", draw_out) && draw_out == "【茜】");
}

void TestUtfConversionAndPathHelpers() {
    const std::string utf8 = "Hello 日本語 中文 \xF0\x9F\x98\x80 \xF0\xA0\x80\x8B";
    const std::u16string u16 = TVPWebTextHook::Utf8ToUtf16(utf8);
    const std::string roundtrip =
        TVPWebTextHook::Utf16ToUtf8(u16.data(), u16.size());
    assert(roundtrip == utf8);

    assert(TVPWebTextHook::IsKagScenarioPath("first.ks"));
    assert(TVPWebTextHook::IsKagScenarioPath("file://./data.xp3>scenario/01.SCN.KS"));
    assert(!TVPWebTextHook::IsKagScenarioPath("file://./data.xp3>scenario/01.ks.scn"));
    assert(!TVPWebTextHook::IsKagScenarioPath("Initialize.tjs"));

    assert(TVPWebTextHook::IsUnderDataPath("file://./savedata/data0.ks",
                                           "file://./savedata/"));
    assert(TVPWebTextHook::IsUnderDataPath("FILE://./SAVEDATA/slot1.ks",
                                           "file://./savedata"));
    assert(!TVPWebTextHook::IsUnderDataPath("file://./savedata2/01.ks",
                                            "file://./savedata"));
    assert(!TVPWebTextHook::IsUnderDataPath("file://./data.xp3>first.ks",
                                            "file://./savedata/"));
}

#ifdef KRKR2_TEST_EMSCRIPTEN_BRIDGE

class MockTextReadStream final : public iTJSTextReadStream {
    std::u16string data_;
    std::size_t pos_ = 0;

public:
    bool *destructed_flag = nullptr;
    MockTextReadStream(std::u16string data, bool *flag)
        : data_(std::move(data)), destructed_flag(flag) {}

    tjs_uint Read(TJS::tTJSString &targ, tjs_uint size) override {
        if(pos_ >= data_.size()) {
            targ.Clear();
            return 0;
        }
        const std::size_t remain = data_.size() - pos_;
        const std::size_t n =
            (size == 0 || static_cast<std::size_t>(size) > remain)
                ? remain
                : static_cast<std::size_t>(size);
        tjs_char *buf = targ.AllocBuffer(static_cast<tjs_uint>(n));
        std::copy_n(data_.data() + pos_, n, buf);
        pos_ += n;
        targ.FixLen();
        return static_cast<tjs_uint>(n);
    }

    void Destruct() override {
        if(destructed_flag) *destructed_flag = true;
        delete this;
    }
};

void TestEmscriptenBridge() {
    assert(krkr2_host_text_hook_abi() == 1);
    TVPDataPath = ttstr(u"file://./savedata/");

    // 0. Absent Module['_textHookBytes'] starts cleanly without error.
    SetMockHook(MockJsKind::Absent);
    TVPWebEnsureTextHookLoaded();
    assert(!TVPWebTextHookFontPriority());
    assert(gMockFatalReports.empty());

    // 1. Reference-change auto-reload breaks the first-query lock: setting a
    //    by_id-only table AFTER initial absent query takes effect automatically!
    SetMockHook(
        MockJsKind::ValidBytes,
        BuildPayload(
            1u, {},
            {{MakeScriptId("scenario/pro.ks", "2"), "实机by_id命中"}},
            {}));
    assert(TVPWebTextHookFontPriority());
    {
        bool ks_destructed = false;
        auto *ks_stream =
            new MockTextReadStream(u"*pro\nおはよう[p]\n", &ks_destructed);
        // Open by basename "pro.ks" (like KAG3 `[jump storage="pro.ks"]`) and
        // verify TVPGetPlacedPath resolves `scenario/pro.ks` for by_id lookup!
        auto *wrapped = TVPWebWrapTextReadStream(ttstr(u"pro.ks"), ks_stream);
        assert(wrapped != nullptr);
        assert(ks_destructed);
        std::u16string read_back;
        ttstr chunk;
        while(wrapped->Read(chunk, 0) > 0) {
            read_back.append(chunk.c_str(),
                             static_cast<std::size_t>(chunk.length()));
        }
        wrapped->Destruct();
        assert(read_back == u"*pro\n实机by_id命中[p]\n");
    }

    // 2. Explicit krkr2_host_text_hook_reload() swaps to a new valid table.
    SetMockHook(
        MockJsKind::ValidBytes,
        BuildPayload(
            1u,
            {{"akane", "茜"}},
            {},
            {
                {"おはよう", "早上好"},
                {"早上好", "DOUBLE_BAD"},
                {"セーブ", "保存"},
                {"あ", "SINGLE_BAD"},
            }));
    assert(krkr2_host_text_hook_reload() == 1);
    assert(TVPWebTextHookFontPriority());

    // Non-.ks files are returned unwrapped.
    bool tjs_destructed = false;
    auto *tjs_stream = new MockTextReadStream(u"おはよう", &tjs_destructed);
    auto *wrapped_tjs = TVPWebWrapTextReadStream(ttstr(u"Initialize.tjs"), tjs_stream);
    assert(wrapped_tjs == tjs_stream);
    assert(!tjs_destructed);
    wrapped_tjs->Destruct();
    assert(tjs_destructed);

    // .ks files under TVPDataPath (save files) are returned unwrapped.
    bool save_destructed = false;
    auto *save_stream = new MockTextReadStream(u"おはよう[p]", &save_destructed);
    auto *wrapped_save = TVPWebWrapTextReadStream(
        ttstr(u"file://./savedata/slot0.ks"), save_stream);
    assert(wrapped_save == save_stream);
    wrapped_save->Destruct();
    assert(save_destructed);

    // .ks scenario stream is rewritten and original stream is destructed.
    bool ks_destructed = false;
    auto *ks_stream = new MockTextReadStream(u"#akane\nおはよう[p]\n", &ks_destructed);
    auto *wrapped_ks = TVPWebWrapTextReadStream(
        ttstr(u"file://./data.xp3>scenario/01.SCN.KS"), ks_stream);
    assert(wrapped_ks != nullptr);
    assert(ks_destructed);

    std::u16string read_back;
    ttstr chunk;
    while(wrapped_ks->Read(chunk, 3) > 0) {
        read_back.append(chunk.c_str(), static_cast<std::size_t>(chunk.length()));
    }
    assert(wrapped_ks->Read(chunk, 0) == 0 && chunk.IsEmpty());
    wrapped_ks->Destruct();
    assert(read_back == u"#茜\n早上好[p]\n");

    // TVPWebTranslateDrawText skips 1-char, translates UI labels, guards .ks output.
    ttstr single(u"あ");
    TVPWebTranslateDrawText(single);
    assert(single == ttstr(u"あ"));

    ttstr from_ks(u"早上好");
    TVPWebTranslateDrawText(from_ks);
    assert(from_ks == ttstr(u"早上好"));

    ttstr ui_label(u"セーブ");
    TVPWebTranslateDrawText(ui_label);
    assert(ui_label == ttstr(u"保存"));

    // 3. Strict Fail-Fast on invalid JS type -> reports RTXTTHK1 & throws!
    gMockFatalReports.clear();
    SetMockHook(MockJsKind::InvalidType);
    bool threw = false;
    try {
        TVPWebEnsureTextHookLoaded();
    } catch(const MockTvpException &ex) {
        threw = true;
        assert(HasRtxtthk1Prefix(ex.what()));
    }
    assert(threw);
    assert(gMockFatalReports.size() == 1);
    assert(HasRtxtthk1Prefix(gMockFatalReports.back()));

    // 4. Strict Fail-Fast on 0-byte / >64MiB buffer.
    gMockFatalReports.clear();
    SetMockHook(MockJsKind::SizeOutOfBounds);
    assert(krkr2_host_text_hook_reload() == -1);
    assert(gMockFatalReports.size() == 1);
    assert(HasRtxtthk1Prefix(gMockFatalReports.back()));

    // 5. Strict Fail-Fast on corrupted / bad-magic / bad-UTF-8 RTXTTHK1 table,
    //    and TVPWebWrapTextReadStream cleans up stream on throw.
    gMockFatalReports.clear();
    SetMockHook(MockJsKind::ValidBytes,
                BuildPayload(0u, {}, {}, {}, 1u, "BADMAGIC"));
    bool bad_stream_destructed = false;
    auto *bad_stream =
        new MockTextReadStream(u"おはよう[p]", &bad_stream_destructed);
    threw = false;
    try {
        TVPWebWrapTextReadStream(ttstr(u"scenario/first.ks"), bad_stream);
    } catch(const MockTvpException &ex) {
        threw = true;
        assert(HasRtxtthk1Prefix(ex.what()));
        assert(std::string(ex.what()).find("magic") != std::string::npos);
    }
    assert(threw);
    assert(bad_stream_destructed);
    assert(gMockFatalReports.size() == 1);
    assert(HasRtxtthk1Prefix(gMockFatalReports.back()));

    // 6. Reloading with Absent clears latched fatal error cleanly.
    SetMockHook(MockJsKind::Absent);
    assert(krkr2_host_text_hook_reload() == 0);
    TVPWebEnsureTextHookLoaded();
    assert(!TVPWebTextHookFontPriority());
}

#endif

} // namespace

int main() {
    TestBinaryDecodingAndUtf8Validation();
    TestLookupResolution();
    TestRewriteKagScenarioAndBracketTags();
    TestByIdRewritingAndIsolation();
    TestResolveDrawTextDoubleTranslationGuard();
    TestUtfConversionAndPathHelpers();
#ifdef KRKR2_TEST_EMSCRIPTEN_BRIDGE
    TestEmscriptenBridge();
    std::cout << "HostTextHook Emscripten bridge tests passed\n";
#else
    std::cout << "HostTextHook native unit tests passed\n";
#endif
    return 0;
}
