#include <cassert>
#include <cstdint>
#include <cstring>
#include <iostream>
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

static std::vector<std::uint8_t> gMockTextHookBytes;
static ttstr TVPDataPath;

static ttstr TVPNormalizeStorageName(const ttstr &name) {
    const std::u16string s(name.c_str(), static_cast<std::size_t>(name.length()));
    if(s.find(u"://") != std::u16string::npos) return name;
    return ttstr(u"file://./" + s);
}

#define EM_JS(ret, name, params, body) static ret name params;

static int krkr2_web_text_hook_byte_length() {
    return static_cast<int>(gMockTextHookBytes.size());
}

static int krkr2_web_text_hook_copy_bytes(unsigned char *dst, int capacity) {
    if(gMockTextHookBytes.empty() ||
       static_cast<int>(gMockTextHookBytes.size()) > capacity) {
        return 0;
    }
    std::memcpy(dst, gMockTextHookBytes.data(), gMockTextHookBytes.size());
    return static_cast<int>(gMockTextHookBytes.size());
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

void TestBinaryDecoding() {
    TVPWebTextHook::TextHookTable table;

    // 1. Valid payload with all 3 sections and fontPriority flag.
    auto valid = BuildPayload(
        1u,
        {{"akane", "茜"}, {"あかね", "茜"}},
        {{"line_001", "第一行"}},
        {{"おはよう", "早上好"}});
    assert(table.Load(valid.data(), valid.size()));
    assert(table.IsActive());
    assert(table.FontPriority());
    assert(table.HasTextMappings());
    assert(table.SpeakerCount() == 2);
    assert(table.ByIdCount() == 1);
    assert(table.ByTextCount() == 1);
    std::string out;
    assert(table.ResolveById("line_001", out) && out == "第一行");
    assert(!table.ResolveById("missing", out));

    // 2. Valid empty payload with flags = 0 -> loaded cleanly, inactive.
    auto empty0 = BuildPayload(0u, {}, {}, {});
    assert(table.Load(empty0.data(), empty0.size()));
    assert(!table.IsActive());
    assert(!table.FontPriority());
    assert(!table.HasTextMappings());

    // 3. Valid empty payload with fontPriority flag = 1 -> active font priority only.
    auto empty1 = BuildPayload(1u, {}, {}, {});
    assert(table.Load(empty1.data(), empty1.size()));
    assert(table.IsActive());
    assert(table.FontPriority());
    assert(!table.HasTextMappings());

    // 4. Reject invalid payloads and verify table is cleared on failure.
    assert(!table.Load(nullptr, 0));
    assert(!table.IsActive());

    assert(!table.Load(valid.data(), 15)); // too short
    auto bad_magic = BuildPayload(0u, {}, {}, {}, 1u, "BADMAGIC");
    assert(!table.Load(bad_magic.data(), bad_magic.size()));
    auto bad_ver = BuildPayload(0u, {}, {}, {}, 2u);
    assert(!table.Load(bad_ver.data(), bad_ver.size()));

    // Trailing bytes rejected.
    auto trailing = valid;
    trailing.push_back(0x00);
    assert(!table.Load(trailing.data(), trailing.size()));
    assert(!table.IsActive());

    // Truncated payload rejected.
    assert(!table.Load(valid.data(), valid.size() - 1));

    // Crafted huge section count in tiny buffer rejected without OOM.
    std::vector<std::uint8_t> huge_count;
    huge_count.insert(huge_count.end(), {'R', 'T', 'X', 'T', 'T', 'H', 'K', '1'});
    AppendU32LE(huge_count, 1u);
    AppendU32LE(huge_count, 0u);
    AppendU32LE(huge_count, 2000000u);
    assert(!table.Load(huge_count.data(), huge_count.size()));

    // Over-limit section count (> 2_000_000) rejected.
    std::vector<std::uint8_t> over_count;
    over_count.insert(over_count.end(), {'R', 'T', 'X', 'T', 'T', 'H', 'K', '1'});
    AppendU32LE(over_count, 1u);
    AppendU32LE(over_count, 0u);
    AppendU32LE(over_count, 2000001u);
    assert(!table.Load(over_count.data(), over_count.size()));

    // Over-limit string length (> 1_048_576) rejected.
    std::vector<std::uint8_t> over_str;
    over_str.insert(over_str.end(), {'R', 'T', 'X', 'T', 'T', 'H', 'K', '1'});
    AppendU32LE(over_str, 1u);
    AppendU32LE(over_str, 0u);
    AppendU32LE(over_str, 1u);
    AppendU32LE(over_str, 1048577u);
    AppendU32LE(over_str, 0u);
    assert(!table.Load(over_str.data(), over_str.size()));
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
    // Empty translation value must not blank out source text.
    assert(!table.ResolveText("空訳", out));
    // ResolveText prefers by_text over speakers; ResolveSpeaker prefers speakers.
    assert(table.ResolveText("共通", out) && out == "正文版");
    assert(table.ResolveSpeaker("共通", out) && out == "说话人版");

    // Speaker lookup via bare and 【speaker】 wrappers (both directions).
    assert(table.ResolveText("あかね", out) && out == "茜");
    assert(table.ResolveText("【あかね】", out) && out == "【茜】");
    assert(table.ResolveSpeaker("【あかね】", out) && out == "【茜】");
    assert(table.ResolveSpeaker("みさき", out) && out == "美咲");
    assert(table.ResolveText("みさき", out) && out == "美咲");
    assert(table.ResolveText("【みさき】", out) && out == "【美咲】");

    // Do not falsely unwrap two separate 【...】 segments.
    assert(!table.ResolveText("【あかね】テスト【みさき】", out));

    // Leading/trailing ASCII and full-width space preservation.
    assert(table.ResolveText("  おはよう\t", out) && out == "  早上好\t");
    assert(table.ResolveText("　おはよう　", out) && out == "　早上好　");
    assert(table.ResolveText("  【あかね】 ", out) && out == "  【茜】 ");
    assert(table.ResolveSpeaker(" あかね ", out) && out == " 茜 ");
    assert(!table.ResolveText("   　\t ", out));
}

void TestRewriteKagScenario() {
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

    // Verify KAG backtick escaping on @glink text attribute with quotes.
    std::string quoted_out;
    assert(table.RewriteKagScenario("@glink text=\"引用`\"付き\" target=*ok\n",
                                    quoted_out));
    assert(quoted_out == "@glink text=\"带`\"引号\" target=*ok\n");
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

    // First rewrite a .ks scenario that produces "茜", "【茜】", and "早上好[r]世界".
    std::string ks_out;
    assert(table.RewriteKagScenario("#akane\nおはよう[r]世界[p]\n", ks_out));
    assert(ks_out == "#茜\n早上好[r]世界[p]\n");

    std::string draw_out;
    // 1-char KAG [ch] emission must be skipped.
    assert(!table.ResolveDrawText("あ", draw_out));
    assert(!table.ResolveDrawText("a", draw_out));
    assert(!table.ResolveDrawText("\xF0\x9F\x98\x80", draw_out)); // single 4-byte emoji

    // Strings already produced by .ks hook must never be double-translated.
    assert(!table.ResolveDrawText("早上好", draw_out));
    assert(!table.ResolveDrawText("  早上好 ", draw_out));
    assert(!table.ResolveDrawText("世界", draw_out));
    assert(!table.ResolveDrawText("早上好世界", draw_out));
    assert(!table.ResolveDrawText("早上好[r]世界", draw_out));
    assert(!table.ResolveDrawText("【茜】", draw_out));

    // Multi-char UI labels and TJS-driven text are translated.
    assert(table.ResolveDrawText("セーブ", draw_out) && draw_out == "保存");
    // Re-drawing the same original UI label on the next frame still translates.
    assert(table.ResolveDrawText("セーブ", draw_out) && draw_out == "保存");
    // Output of DrawText itself is also guarded against double-translation.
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

    // Path detection helpers.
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

    gMockTextHookBytes = BuildPayload(
        1u,
        {{"akane", "茜"}},
        {},
        {
            {"おはよう", "早上好"},
            {"早上好", "DOUBLE_BAD"},
            {"セーブ", "保存"},
            {"あ", "SINGLE_BAD"},
        });
    TVPDataPath = ttstr(u"file://./savedata/");

    assert(TVPWebTextHookFontPriority());

    // 1. Non-.ks files are returned unwrapped.
    bool tjs_destructed = false;
    auto *tjs_stream = new MockTextReadStream(u"おはよう", &tjs_destructed);
    auto *wrapped_tjs = TVPWebWrapTextReadStream(ttstr(u"Initialize.tjs"), tjs_stream);
    assert(wrapped_tjs == tjs_stream);
    assert(!tjs_destructed);
    wrapped_tjs->Destruct();
    assert(tjs_destructed);

    // 2. .ks files under TVPDataPath (save files) are returned unwrapped.
    bool save_destructed = false;
    auto *save_stream = new MockTextReadStream(u"おはよう[p]", &save_destructed);
    auto *wrapped_save = TVPWebWrapTextReadStream(
        ttstr(u"file://./savedata/slot0.ks"), save_stream);
    assert(wrapped_save == save_stream);
    wrapped_save->Destruct();
    assert(save_destructed);

    // 3. .ks scenario stream is rewritten and original stream is destructed.
    bool ks_destructed = false;
    auto *ks_stream = new MockTextReadStream(u"#akane\nおはよう[p]\n", &ks_destructed);
    auto *wrapped_ks = TVPWebWrapTextReadStream(
        ttstr(u"file://./data.xp3>scenario/01.SCN.KS"), ks_stream);
    assert(wrapped_ks != nullptr && wrapped_ks != ks_stream);
    assert(ks_destructed);

    // Verify chunked Read() + EOF.
    std::u16string read_back;
    ttstr chunk;
    while(wrapped_ks->Read(chunk, 3) > 0) {
        read_back.append(chunk.c_str(), static_cast<std::size_t>(chunk.length()));
    }
    assert(wrapped_ks->Read(chunk, 0) == 0 && chunk.IsEmpty());
    wrapped_ks->Destruct();
    assert(read_back == u"#茜\n早上好[p]\n");

    // 4. TVPWebTranslateDrawText skips 1-char, translates UI labels, and guards .ks output.
    ttstr single(u"あ");
    TVPWebTranslateDrawText(single);
    assert(single == ttstr(u"あ"));

    ttstr from_ks(u"早上好");
    TVPWebTranslateDrawText(from_ks);
    assert(from_ks == ttstr(u"早上好"));

    ttstr ui_label(u"セーブ");
    TVPWebTranslateDrawText(ui_label);
    assert(ui_label == ttstr(u"保存"));
}

#endif

} // namespace

int main() {
    TestBinaryDecoding();
    TestLookupResolution();
    TestRewriteKagScenario();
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
