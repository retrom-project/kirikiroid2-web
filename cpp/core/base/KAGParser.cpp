//---------------------------------------------------------------------------
/*
        TVP2 ( T Visual Presenter 2 )  A script authoring tool
        Copyright (C) 2000 W.Dee <dee@kikyou.info> and contributors

        See details of license at "license.txt"
*/
//---------------------------------------------------------------------------
// KAG Parser Utility Class
//---------------------------------------------------------------------------

#include "KAGParser.h"
#include "EventIntf.h"
#include "ScriptMgnIntf.h"
#include "tjsDictionary.h"
#include "DebugIntf.h"
#include "TextStream.h"
#include "tjsDebug.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>
#include <spdlog/spdlog.h>
#include "LogoTrace.h"

namespace TJS {
    ttstr TJSMapGlobalStringMap(const ttstr &string);
}

//---------------------------------------------------------------------------
/*
  KAG System (Kirikiri Adventure Game System) is an application script
  for TVP(Kirikiri), providing core system for Adventure Game/Visual
  Novel. KAG has a simple tag-based mark-up language ("scenario
  file"). Version under 2.x of KAG is slow since the parser is written
  in TJS1. KAG 3.x uses TVP's internal KAG parser written in C++ in
  this unit, will acquire speed in compensation for ability of
  customizing.
*/
//---------------------------------------------------------------------------
// #define TJS_strchr			wcschr
// #define TJS_strcmp			wcscmp
// #define TJS_strncpy			wcsncpy_s

const tjs_char *TVPKAGNoLine = TJS_W("Readed scenario file %1 is empty.");
const tjs_char *TVPKAGCannotOmmitFirstLabelName =
    TJS_W("Can not ommit first label name in scenario.");
// const tjs_char* TVPInternalError = TJS_W("内部エラーが発生しました:
// at %1 line %2");
const tjs_char *TVPKAGMalformedSaveData =
    TJS_W("Malformed savedata, data may damaged.");
const tjs_char *TVPKAGLabelNotFound =
    TJS_W("Label %2 not found in scenario file %1.");
const tjs_char *TVPLabelOrScriptInMacro =
    TJS_W("Label in macro 'iscript' is illegal.");
const tjs_char *TVPKAGInlineScriptNotEnd =
    TJS_W("Matched [endscript] or @endscript not found.");
const tjs_char *TVPKAGSyntaxError =
    TJS_W("Syntax error.'[' match to ']', \" match to \", 'macro' march to "
          "'endmacro'. Notice space and newline.");
const tjs_char *TVPKAGCallStackUnderflow =
    TJS_W("'return' is not matched to any 'call' ( 'return' is "
          "unexpected )");
const tjs_char *TVPKAGReturnLostSync =
    TJS_W("Lost return position due to the scenario file changed.");
const tjs_char *TVPKAGSpecifyKAGParser =
    TJS_W("Please specify KAGParser object.");
const tjs_char *TVPUnknownMacroName = TJS_W("Unknown macro \"%1\"");
static const tjs_char *TVPKAGWhileStackUnderflow =
    TJS_W("endwhile/continue/break is not matched to while.");
static const tjs_char *TVPKAGEndwhileLostSync =
    TJS_W("Lost endwhile position due to the scenario file changed.");
static const tjs_char *TVPKAGLocalStackUnderflow =
    TJS_W("Local variable stack underflow.");

#define TVPThrowInternalError                                                  \
    TVPThrowExceptionMessage(TVPInternalError, __FILE__, __LINE__)

#undef TJS_NATIVE_SET_ClassID
#define TJS_NATIVE_SET_ClassID ClassID_KAGParser = TJS_NCM_CLASSID;
static tjs_int32 ClassID_KAGParser = -1;

namespace {
    bool TVPKAGLogoChainTraceEnabled() {
        return TVPLogoTraceEnabled();
    }

    std::string TVPKAGTraceSanitize(std::string value,
                                    size_t limit = 240) {
        for(char &ch : value) {
            if(ch == '\n' || ch == '\r' || ch == '\t') {
                ch = ' ';
            }
        }
        if(value.size() > limit) {
            value.resize(limit);
            value += "...";
        }
        return value;
    }

    std::string TVPKAGTraceNarrow(const ttstr &value) {
        return TVPKAGTraceSanitize(value.AsStdString());
    }

    std::string TVPKAGTraceLower(std::string value) {
        std::transform(value.begin(), value.end(), value.begin(),
                       [](unsigned char ch) {
                           return static_cast<char>(std::tolower(ch));
                       });
        return value;
    }

    bool TVPKAGTraceContains(std::string haystack, const char *needle) {
        haystack = TVPKAGTraceLower(std::move(haystack));
        return haystack.find(needle) != std::string::npos;
    }

    std::string TVPKAGTraceProp(iTJSDispatch2 *dic, const tjs_char *name) {
        if(!dic)
            return {};
        tTJSVariant value;
        try {
            if(TJS_FAILED(dic->PropGet(0, name, 0, &value, dic)) ||
               value.Type() == tvtVoid) {
                return {};
            }
            return TVPKAGTraceNarrow(ttstr(value));
        } catch(...) {
            return "<exception>";
        }
    }

    std::string TVPKAGTraceTagList(iTJSDispatch2 *dic) {
        if(!dic)
            return "<no-dic>";
        tTJSVariant tagList;
        try {
            if(TJS_FAILED(dic->PropGet(0, TJS_W("taglist"), 0, &tagList,
                                       dic)) ||
               tagList.Type() == tvtVoid) {
                return "<void>";
            }
            if(tagList.Type() != tvtObject) {
                return "<non-object>";
            }
            tTJSVariant count;
            tTJSVariantClosure clo = tagList.AsObjectClosureNoAddRef();
            if(!clo.Object ||
               TJS_FAILED(clo.PropGet(0, TJS_W("count"), 0, &count,
                                      clo.ObjThis)) ||
               count.Type() == tvtVoid) {
                return "count=<void>";
            }
            return "count=" + std::to_string((tjs_int)count);
        } catch(...) {
            return "<exception>";
        }
    }

    bool TVPKAGTraceInterestingTag(const std::string &tag,
                                   const std::string &storage,
                                   const std::string &target,
                                   const std::string &name,
                                   const std::string &call,
                                   const std::string &exp,
                                   const std::string &cond,
                                   const std::string &text,
                                   const std::string &parserStorage,
                                   const std::string &note) {
        const std::string lowerTag = TVPKAGTraceLower(tag);
        if(lowerTag == "syshook" || lowerTag == "sysjump" ||
           lowerTag == "addsyshook" || lowerTag == "ev" ||
           lowerTag == "jump" || lowerTag == "call" ||
           lowerTag == "return" || lowerTag == "wait" ||
           lowerTag == "waittrig" || lowerTag == "waitclick" ||
           lowerTag == "macro" || lowerTag == "endmacro" ||
           lowerTag == "iscript" || lowerTag == "endscript") {
            return true;
        }

        const std::string joined = storage + " " + target + " " + name +
            " " + call + " " + exp + " " + cond + " " + text + " " +
            parserStorage + " " + note;
        return TVPKAGTraceContains(joined, "yuzulogo") ||
            TVPKAGTraceContains(joined, "m2logo") ||
            TVPKAGTraceContains(joined, "first.logo") ||
            TVPKAGTraceContains(joined, "first.init") ||
            TVPKAGTraceContains(joined, "custom.ks") ||
            TVPKAGTraceContains(joined, "first.ks") ||
            TVPKAGTraceContains(joined, "title") ||
            TVPKAGTraceContains(joined, "logo");
    }

    std::string TVPKAGTraceStack() {
        ttstr stack = TJSGetStackTraceString(8, TJS_W(" <- "));
        return TVPKAGTraceNarrow(stack);
    }

    void TVPKAGTraceScenario(const char *stage, const void *parser,
                             const ttstr &storageName,
                             const ttstr &curLabel, tjs_int curLine,
                             tjs_int curPos, const ttstr &storage,
                             const ttstr &target, const char *note = "") {
        if(!TVPKAGLogoChainTraceEnabled())
            return;

        const std::string storageNameText = TVPKAGTraceNarrow(storageName);
        const std::string storageText = TVPKAGTraceNarrow(storage);
        const std::string targetText = TVPKAGTraceNarrow(target);
        const std::string labelText = TVPKAGTraceNarrow(curLabel);
        const std::string noteText = TVPKAGTraceSanitize(note ? note : "");
        if(!TVPKAGTraceInterestingTag("", storageText, targetText, "", "",
                                      "", "", "", storageNameText,
                                      noteText)) {
            return;
        }

        if(auto logger = spdlog::get("core")) {
            logger->warn(
                "KCHAIN stage={} parser={} parserStorage='{}' curLabel='{}' line={} pos={} storage='{}' target='{}' note='{}' stack='{}'",
                stage ? stage : "", parser, storageNameText, labelText,
                curLine, curPos, storageText, targetText, noteText,
                TVPKAGTraceStack());
        }
    }

    void TVPKAGTraceTag(const char *stage, const void *parser,
                        const ttstr &parserStorage, const ttstr &curLabel,
                        tjs_int curLine, tjs_int curPos, tjs_int tagLine,
                        iTJSDispatch2 *dic, const char *note = "") {
        if(!TVPKAGLogoChainTraceEnabled())
            return;

        const std::string tag = TVPKAGTraceProp(dic, TJS_W("tagname"));
        const std::string storage = TVPKAGTraceProp(dic, TJS_W("storage"));
        const std::string target = TVPKAGTraceProp(dic, TJS_W("target"));
        const std::string name = TVPKAGTraceProp(dic, TJS_W("name"));
        const std::string call = TVPKAGTraceProp(dic, TJS_W("call"));
        const std::string exp = TVPKAGTraceProp(dic, TJS_W("exp"));
        const std::string cond = TVPKAGTraceProp(dic, TJS_W("cond"));
        const std::string text = TVPKAGTraceProp(dic, TJS_W("text"));
        const std::string parserStorageText =
            TVPKAGTraceNarrow(parserStorage);
        const std::string noteText = TVPKAGTraceSanitize(note ? note : "");

        if(!TVPKAGTraceInterestingTag(tag, storage, target, name, call, exp,
                                      cond, text, parserStorageText,
                                      noteText)) {
            return;
        }

        if(auto logger = spdlog::get("core")) {
            logger->warn(
                "KCHAIN stage={} parser={} parserStorage='{}' curLabel='{}' line={} pos={} tagLine={} tag='{}' storage='{}' target='{}' name='{}' call='{}' exp='{}' cond='{}' text='{}' taglist='{}' note='{}' stack='{}'",
                stage ? stage : "", parser, parserStorageText,
                TVPKAGTraceNarrow(curLabel), curLine, curPos, tagLine, tag,
                storage, target, name, call, exp, cond, text,
                TVPKAGTraceTagList(dic), noteText, TVPKAGTraceStack());
        }
    }
}

//---------------------------------------------------------------------------
// tTVPScenarioCacheItem : Scenario Cache Item
//---------------------------------------------------------------------------
tTVPScenarioCacheItem::tTVPScenarioCacheItem(const ttstr &name, bool isstring) {
    RefCount = 1;
    Lines = nullptr;
    LineCount = 0;
    LabelCached = false;
    try {
        LoadScenario(name, isstring);
    } catch(...) {
        delete[] Lines;
        throw;
    }
}

//---------------------------------------------------------------------------
tTVPScenarioCacheItem::~tTVPScenarioCacheItem() { delete[] Lines; }

//---------------------------------------------------------------------------
void tTVPScenarioCacheItem::AddRef() { RefCount++; }

//---------------------------------------------------------------------------
void tTVPScenarioCacheItem::Release() {
    if(RefCount == 1)
        delete this;
    else
        --RefCount;
}

//---------------------------------------------------------------------------
void tTVPScenarioCacheItem::LoadScenario(const ttstr &name, bool isstring) {
    // load scenario from file or string to buffer

    if(isstring) {
        // when onScenarioLoad returns string;
        // assumes the string is scenario
        Buffer = name.c_str();
    } else {
        // else load from file

        iTJSTextReadStream *stream = nullptr;

        try {
            stream = TVPCreateTextStreamForRead(name, TJS_W(""));
            ttstr tmp;
            if(stream) {
                stream->Read(tmp, 0);
            }
            Buffer = tmp.c_str();
        } catch(...) {
            if(stream)
                stream->Destruct();
            throw;
        }
        if(stream)
            stream->Destruct();
    }

    tjs_char *buffer_p = Buffer;

    // pass1: count lines
    tjs_int count = 0;
    tjs_char *ls = buffer_p;
    tjs_char *p = buffer_p;
    while(*p) {
        if(*p == TJS_W('\r') || *p == TJS_W('\n')) {
            count++;
            if(*p == TJS_W('\r') && p[1] == TJS_W('\n'))
                p++;
            p++;
            ls = p;
        } else {
            p++;
        }
    }

    if(p != ls) {
        count++;
    }

    if(count == 0)
        TVPThrowExceptionMessage(TVPKAGNoLine, name);

    Lines = new tLine[count];
    LineCount = count;

    // pass2: split lines
    count = 0;
    ls = buffer_p;
    while(*ls == '\t')
        ls++; // skip leading tabs
    p = ls;
    while(*p) {
        if(*p == TJS_W('\r') || *p == TJS_W('\n')) {
            Lines[count].Start = ls;
            Lines[count].Length = p - ls;
            count++;
            tjs_char *rp = p;
            if(*p == TJS_W('\r') && p[1] == TJS_W('\n'))
                p++;
            p++;
            ls = p;
            while(*ls == '\t')
                ls++; // skip leading tabs
            p = ls;
            *rp = 0; // end line with nullptr terminater
        } else {
            p++;
        }
    }

    if(p != ls) {
        Lines[count].Start = ls;
        Lines[count].Length = p - ls;
        count++;
    }

    LineCount = count;
    // tab-only last line will not be counted in pass2, thus makes
    // pass2 counted lines are lesser than pass1 lines.
}

//---------------------------------------------------------------------------
void tTVPScenarioCacheItem::EnsureLabelCache() {
    // construct label cache
    if(!LabelCached) {
        // make label cache
        LabelAliases.resize(LineCount);
        ttstr prevlabel;
        const tjs_char *p;
        const tjs_char *vl;
        tjs_int i;
        for(i = 0; i < LineCount; i++) {
            if(Lines[i].Length >= 2 && Lines[i].Start[0] == TJS_W('*')) {
                p = Lines[i].Start;
                vl = TJS_strchr(p, TJS_W('|'));
                ttstr label;
                if(vl) {
                    // page name found
                    label = ttstr(p, vl - p);
                } else {
                    label = p;
                }

                if(!label.c_str()[1]) {
                    if(prevlabel.IsEmpty())
                        TVPThrowExceptionMessage(
                            TVPKAGCannotOmmitFirstLabelName);
                    label = prevlabel;
                }

                prevlabel = label;

                tLabelCacheData *data = LabelCache.Find(label);
                if(data) {
                    // previous label name found (duplicated label)
                    data->Count++;
                    label = label + TJS_W(":") + ttstr(data->Count);
                }

                LabelCache.Add(label, tLabelCacheData(i, 1));
                LabelAliases[i] = label;
            }
        }

        LabelCached = true;
    }
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTVPScenarioCache
//---------------------------------------------------------------------------
#define TVP_SCENARIO_MAX_CACHE_SIZE 8
typedef tTJSRefHolder<tTVPScenarioCacheItem> tTVPScenarioCacheItemHolder;
typedef tTJSHashCache<ttstr, tTVPScenarioCacheItemHolder, tTJSHashFunc<ttstr>,
                      (TVP_SCENARIO_MAX_CACHE_SIZE * 2)>
    tTVPScenarioCache;
tTVPScenarioCache TVPScenarioCache(TVP_SCENARIO_MAX_CACHE_SIZE);

//---------------------------------------------------------------------------
void TVPClearScnearioCache() { TVPScenarioCache.Clear(); }

//---------------------------------------------------------------------------
struct tTVPClearScenarioCacheCallback : public tTVPCompactEventCallbackIntf {
    void OnCompact(tjs_int level) override {
        if(level >= TVP_COMPACT_LEVEL_DEACTIVATE) {
            // clear the scenario cache
#ifndef _DEBUG
            TVPClearScnearioCache();
#endif
        }
    }
} static TVPClearScenarioCacheCallback;

static bool TVPClearScenarioCacheCallbackInit = false;

//---------------------------------------------------------------------------
tTVPScenarioCacheItem *TVPGetScenario(const ttstr &storagename, bool isstring) {
    // compact interface initialization
    if(!TVPClearScenarioCacheCallbackInit) {
        TVPAddCompactEventHook(&TVPClearScenarioCacheCallback);
        TVPClearScenarioCacheCallbackInit = true;
    }

    if(isstring) {
        // we do not cache when the string is passed as a scenario
        return new tTVPScenarioCacheItem(storagename, true);
    }

    // make hash and search over cache
    tjs_uint32 hash = tTVPScenarioCache::MakeHash(storagename);

    tTVPScenarioCacheItemHolder *ptr =
        TVPScenarioCache.FindAndTouchWithHash(storagename, hash);
    if(ptr) {
        // found in the cache
        return ptr->GetObject();
    }

    // not found in the cache
    tTVPScenarioCacheItem *item = new tTVPScenarioCacheItem(storagename, false);
    try {
        // push into scenario cache hash
        tTVPScenarioCacheItemHolder holder(item);
        TVPScenarioCache.AddWithHash(storagename, hash, holder);
    } catch(...) {
        item->Release();
        throw;
    }

    return item;
}
//---------------------------------------------------------------------------

//---------------------------------------------------------------------------
// tTJSNI_KAGParser : KAGParser TJS native instance
//---------------------------------------------------------------------------
// KAGParser is implemented as a TJS native class/object
tTJSNI_KAGParser::tTJSNI_KAGParser() : tTJSNI_KAGParser(nullptr) {}

tTJSNI_KAGParser::tTJSNI_KAGParser(const tTVPKAGParserMethodCache *methods) {
    Owner = nullptr;
    OwnsMethods = methods == nullptr;
    Scenario = nullptr;
    Lines = nullptr;
    CurLineStr = nullptr;
    ProcessSpecialTags = true;
    IgnoreCR = false;
    MultiLineTagEnabled = false;
    DicClear = nullptr;
    DicAssign = nullptr;
    DicObj = nullptr;
    TagListClear = nullptr;
    ArrayAssign = nullptr;
    ArrayPush = nullptr;
    TagList = nullptr;
    Macros = nullptr;
    ParamMacros = nullptr;
    RecordingMacro = false;
    DebugLevel = tkdlSimple;
    Interrupted = false;
    MacroArgStackDepth = 0;
    MacroArgStackBase = 0;

    iTJSDispatch2 *dictclass = nullptr;
    DicObj = TJSCreateDictionaryObject(methods ? nullptr : &dictclass);
    Macros = TJSCreateDictionaryObject();
    ParamMacros = TJSCreateDictionaryObject();
    // Keep the current tag's attribute names in a private ordered Array.
    iTJSDispatch2 *arrayclass = nullptr;
    TagList = TJSCreateArrayObject(methods ? nullptr : &arrayclass);
    if(methods) {
        // Exb acquired these references once at module registration.
        DicClear = methods->DicClear;
        DicAssign = methods->DicAssign;
        TagListClear = methods->ArrayClear;
        ArrayAssign = methods->ArrayAssign;
        ArrayPush = methods->ArrayPush;
        return;
    }
    try {
        // retrieve clear method from dictclass
        tTJSVariant val;
        tjs_error er;

        er = dictclass->PropGet(0, TJS_W("clear"), nullptr, &val, dictclass);
        if(TJS_FAILED(er))
            TVPThrowInternalError;
        DicClear = val.AsObject();

        er = dictclass->PropGet(0, TJS_W("assign"), nullptr, &val, dictclass);
        if(TJS_FAILED(er))
            TVPThrowInternalError;
        DicAssign = val.AsObject();

        // retrieve the Array.clear method for TagList
        er = arrayclass->PropGet(0, TJS_W("clear"), nullptr, &val, arrayclass);
        if(TJS_FAILED(er))
            TVPThrowInternalError;
        TagListClear = val.AsObject();

        // Array.assign deep-copies the ordered names in macro arguments.
        er = arrayclass->PropGet(0, TJS_W("assign"), nullptr, &val, arrayclass);
        if(TJS_FAILED(er))
            TVPThrowInternalError;
        ArrayAssign = val.AsObject();

        // Array.push appends both single names and ordered (key,value) pairs.
        er = arrayclass->PropGet(0, TJS_W("push"), nullptr, &val, arrayclass);
        if(TJS_FAILED(er))
            TVPThrowInternalError;
        ArrayPush = val.AsObject();

    } catch(...) {
        dictclass->Release();
        arrayclass->Release();
        DicObj->Release();
        TagList->Release();
        Macros->Release();
        ParamMacros->Release();
        if(DicClear)
            DicClear->Release();
        if(DicAssign)
            DicAssign->Release();
        if(TagListClear)
            TagListClear->Release();
        if(ArrayAssign)
            ArrayAssign->Release();
        if(ArrayPush)
            ArrayPush->Release();
        throw;
    }

    dictclass->Release();
    arrayclass->Release();
}

//---------------------------------------------------------------------------
namespace {
    tTJSVariant TVPKAGNewArray() {
        iTJSDispatch2 *object = TJSCreateArrayObject();
        tTJSVariant value(object, object);
        object->Release();
        return value;
    }

    tTJSVariant TVPKAGNewDictionary() {
        iTJSDispatch2 *object = TJSCreateDictionaryObject();
        tTJSVariant value(object, object);
        object->Release();
        return value;
    }
}

void tTJSNI_KAGParser::InitializeExtendedControlFlow() {
    LocalVariables = TVPKAGNewArray();
    ResetLocalVariables();
}

tjs_int tTJSNI_KAGParser::GetLocalVariablesCount() const {
    iTJSDispatch2 *array = LocalVariables.AsObjectNoAddRef();
    tTJSVariant count;
    array->PropGet(0, TJS_W("count"), nullptr, &count, array);
    return (tjs_int)count;
}

void tTJSNI_KAGParser::ResetLocalVariables() {
    iTJSDispatch2 *array = LocalVariables.AsObjectNoAddRef();
    array->FuncCall(0, TJS_W("clear"), nullptr, nullptr, 0, nullptr, array);
    tTJSVariant value = TVPKAGNewDictionary();
    array->PropSetByNum(TJS_MEMBERENSURE, GetLocalVariablesCount(), &value,
                        array);
}

void tTJSNI_KAGParser::ApplyLocalArguments(iTJSDispatch2 *args) {
    // tTJSDic::GetKeys first snapshots Array.assign(dict)'s flat pairs,
    // then snapshots the even key slots before reading the values again.
    tTJSVariant pairs = TVPKAGNewArray();
    iTJSDispatch2 *pairarray = pairs.AsObjectNoAddRef();
    tTJSVariant source(args, args);
    tTJSVariant *param = &source;
    pairarray->FuncCall(0, TJS_W("assign"), nullptr, nullptr, 1, &param,
                        pairarray);
    tTJSVariant count;
    pairarray->PropGet(0, TJS_W("count"), nullptr, &count, pairarray);
    tTJSVariant keys = TVPKAGNewArray();
    iTJSDispatch2 *keyarray = keys.AsObjectNoAddRef();
    for(tjs_int i = 0; i < (tjs_int)count / 2; ++i) {
        tTJSVariant key;
        pairarray->PropGetByNum(TJS_MEMBERENSURE, i * 2, &key, pairarray);
        keyarray->PropSetByNum(TJS_MEMBERENSURE, i, &key, keyarray);
    }

    tTJSVariant top;
    iTJSDispatch2 *array = LocalVariables.AsObjectNoAddRef();
    array->PropGetByNum(TJS_MEMBERENSURE, GetLocalVariablesCount() - 1,
                        &top, array);
    iTJSDispatch2 *destination = top.AsObjectNoAddRef();
    keyarray->PropGet(0, TJS_W("count"), nullptr, &count, keyarray);
    for(tjs_int i = 0; i < (tjs_int)count; ++i) {
        tTJSVariant key, value;
        keyarray->PropGetByNum(TJS_MEMBERENSURE, i, &key, keyarray);
        ttstr name(key);
        args->PropGet(0, name.c_str(), name.GetHint(), &value, args);
        destination->PropSetByVS(TJS_MEMBERENSURE,
                                 name.AsVariantStringNoAddRef(), &value,
                                 destination);
    }
}

void tTJSNI_KAGParser::PushLocalVariables(const tTJSVariant &copyvar,
                                         iTJSDispatch2 *args) {
    tTJSVariant result;
    if(copyvar.Type() != tvtVoid)
        TVPExecuteExpression(ttstr(copyvar), nullptr, &result);
    tTJSVariant value = TVPKAGNewDictionary();
    iTJSDispatch2 *array = LocalVariables.AsObjectNoAddRef();
    if(result.operator bool()) {
        tTJSVariant top;
        array->PropGetByNum(TJS_MEMBERENSURE, GetLocalVariablesCount() - 1,
                            &top, array);
        tTJSVariant *param = &top;
        DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &param,
                            value.AsObjectNoAddRef());
    }
    array->PropSetByNum(TJS_MEMBERENSURE, GetLocalVariablesCount(), &value,
                        array);
    ApplyLocalArguments(args);
}

void tTJSNI_KAGParser::PopLocalVariables() {
    tjs_int count = GetLocalVariablesCount();
    if(count == 0 || (!CallStack.empty() &&
                     CallStack.back().LocalVariablesCount >= count))
        TVPThrowExceptionMessage(TVPKAGLocalStackUnderflow);
#ifndef __EMSCRIPTEN__
    // The four native wrappers copy from their own Variant address, not an
    // Array slot.  Their caller only destroys this unused temporary.  Web
    // omits that out-of-bounds copy: adjacent linear-memory parser fields can
    // otherwise become a random Variant type/object and corrupt refcounts.
    // Array.count still performs the real element removal below.
    tTJSVariant unused = (&LocalVariables)[count - 1];
#endif
    tTJSVariant size(count - 1);
    iTJSDispatch2 *array = LocalVariables.AsObjectNoAddRef();
    array->PropSet(0, TJS_W("count"), nullptr, &size, array);
}

void tTJSNI_KAGParser::PopLocalVariablesBeforeTheLatestCallStack() {
    tjs_int target = CallStack.empty() ? 1 :
        CallStack.back().LocalVariablesCount;
    tjs_int count = GetLocalVariablesCount();
    if(target > count)
        TVPThrowExceptionMessage(TJS_W("LocalVariables: savedsize = %1, size = %2"),
                                 ttstr(target), ttstr(count));
    for(; count > target; --count)
        PopLocalVariables();
}

void tTJSNI_KAGParser::PushWhileStack() {
    tjs_int labelline;
    ttstr label;
    FindNearestLabel(CurLine, labelline, label);
    if(labelline < 0)
        labelline = 0;
    const tjs_char *original = Lines && CurLine < LineCount ?
        Lines[CurLine].Start : TJS_W("");
    WhileStack.emplace_back(StorageName, label, CurLine - labelline,
                             original, LineBuffer, CurPos, LineBufferUsing,
                             ExcludeLevel, IfLevel, WhileLevelExp,
                             WhileLevelEach);
}

void tTJSNI_KAGParser::PopWhileStack(bool rewind) {
    if(WhileStack.empty() || (!CallStack.empty() &&
        CallStack.back().WhileStackDepth >= WhileStack.size()))
        TVPThrowExceptionMessage(TVPKAGWhileStackUnderflow);
    const tWhileStackData &data = WhileStack.back();
    if(rewind && Scenario) {
        if(!data.Label.IsEmpty()) {
            const auto *label = Scenario->GetLabelCache().Find(data.Label);
            if(!label)
                TVPThrowExceptionMessage(TVPKAGLabelNotFound, StorageName,
                                         data.Label);
            CurLine = label->Line;
        } else {
            CurLine = 0;
        }
        CurLine += data.Offset;
        if(CurLine > LineCount)
            TVPThrowExceptionMessage(TVPKAGWhileStackUnderflow);
        if(CurLine < LineCount && data.OrgLineStr != Lines[CurLine].Start)
            TVPThrowExceptionMessage(TVPKAGEndwhileLostSync);
        if(data.LineBufferUsing) {
            LineBuffer = data.LineBuffer;
            CurLineStr = LineBuffer.c_str();
            LineBufferUsing = true;
        } else if(CurLine < LineCount) {
            CurLineStr = Lines[CurLine].Start;
            LineBufferUsing = false;
        }
        CurPos = data.Pos;
    }
    ExcludeLevel = data.ExcludeLevel;
    IfLevel = data.IfLevel;
    WhileLevelExp = data.WhileLevelExp;
    WhileLevelEach = data.WhileLevelEach;
    WhileStack.pop_back();
}

void tTJSNI_KAGParser::WhileStackControlForEndwhile(bool repeat) {
    if(repeat) {
        ttstr exp = WhileLevelExp, each = WhileLevelEach;
        PopWhileStack(true);
        PushWhileStack();
        WhileLevelExp = exp;
        WhileLevelEach = each;
        ++IfLevel;
    } else {
        PopWhileStack(false);
    }
}

void tTJSNI_KAGParser::CheckWhileStack() {
    if(WhileStack.empty() || IfLevel - 1 != WhileStack.back().IfLevel) {
        if(!WhileStack.empty())
            TVPAddLog(TJS_W("IfLevel = ") + ttstr(IfLevel) +
                      TJS_W(", saved = ") + ttstr(WhileStack.back().IfLevel));
        TVPThrowExceptionMessage(TVPKAGWhileStackUnderflow);
    }
}

void tTJSNI_KAGParser::ClearWhileStack() {
    WhileStack.clear();
    WhileLevelExp.Clear();
    WhileLevelEach.Clear();
}

void tTJSNI_KAGParser::ClearWhileStackToTheLatestCallStack() {
    if(CallStack.empty()) {
        ClearWhileStack();
        return;
    }
    tjs_uint target = CallStack.back().WhileStackDepth;
    if(target > WhileStack.size())
        TVPThrowExceptionMessage(TJS_W("WhileStack: saveddepth = %1, size = %2"),
                                 ttstr((tjs_int)target),
                                 ttstr((tjs_int)WhileStack.size()));
    while(WhileStack.size() > target)
        PopWhileStack(false);
}

//---------------------------------------------------------------------------
tjs_error tTJSNI_KAGParser::Construct(tjs_int numparams, tTJSVariant **param,
                                      iTJSDispatch2 *tjs_obj) {
    tjs_error hr = inherited::Construct(numparams, param, tjs_obj);
    if(TJS_FAILED(hr))
        return hr;

    Owner = tjs_obj;

    return TJS_S_OK;
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::Invalidate() {
    // invalidate this object

    // release objects
    if(OwnsMethods) {
        if(DicAssign)
            DicAssign->Release();
        if(DicClear)
            DicClear->Release();
    }
    if(DicObj)
        DicObj->Release();
    if(OwnsMethods) {
        if(TagListClear)
            TagListClear->Release();
        if(ArrayAssign)
            ArrayAssign->Release();
        if(ArrayPush)
            ArrayPush->Release();
    }
    if(TagList)
        TagList->Release();
    if(Macros)
        Macros->Release();
    if(ParamMacros)
        ParamMacros->Release();

    ClearMacroArgs();
    ClearBuffer();

    Owner = nullptr;

    inherited::Invalidate();
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::operator=(const tTJSNI_KAGParser &ref) {
#ifdef __EMSCRIPTEN__
    // Different parser implementations retain incompatible macro stack
    // layouts; Web must not index the source's inactive container.
    if(ref.MacroArgStackDepth &&
       UsesDefaultMacroArgs() != ref.UsesDefaultMacroArgs())
        TVPThrowExceptionMessage(TVPKAGSpecifyKAGParser);
#endif

    // copy Macros
    {
        tTJSVariant src(ref.Macros, ref.Macros);
        tTJSVariant *psrc = &src;
        DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc, Macros);
    }

    // copy parameter macro dictionary, retaining the ordered pair arrays
    {
        tTJSVariant src(ref.ParamMacros, ref.ParamMacros);
        tTJSVariant *psrc = &src;
        DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc, ParamMacros);
    }

    // copy MacroArgs
    {
        ClearMacroArgs();

        if(UsesDefaultMacroArgs()) {
            for(tjs_uint i = 0; i < ref.MacroArgStackDepth; i++) {
                iTJSDispatch2 *slot = TJSCreateDictionaryObject();
                iTJSDispatch2 *isrc = ref.DefaultMacroArgs[i];
                tTJSVariant src(isrc, isrc);
                tTJSVariant *psrc = &src;
                DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc,
                                    slot);
                DefaultMacroArgs.push_back(slot);
            }
        } else {
            for(tjs_uint i = 0; i < ref.MacroArgStackDepth; i++) {
                iTJSDispatch2 *first = TJSCreateDictionaryObject();
                iTJSDispatch2 *second = TJSCreateArrayObject();

                iTJSDispatch2 *isrc = ref.MacroArgs[i].first;
                tTJSVariant src(isrc, isrc);
                tTJSVariant *psrc = &src;
                DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc,
                                    first);

                iTJSDispatch2 *isrc2 = ref.MacroArgs[i].second;
                tTJSVariant src2(isrc2, isrc2);
                tTJSVariant *psrc2 = &src2;
                ArrayAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc2,
                                      second);

                MacroArgs.push_back(std::make_pair(first, second));
            }
        }
        MacroArgStackDepth = ref.MacroArgStackDepth;
    }
    MacroArgStackBase = ref.MacroArgStackBase;

    // copy CallStack
    CallStack = ref.CallStack;

    // copy StorageName, StorageShortName
    StorageName = ref.StorageName;
    StorageShortName = ref.StorageShortName;

    // copy Scenario
    if(Scenario != ref.Scenario) {
        if(Scenario)
            Scenario->Release(), Scenario = nullptr, Lines = nullptr,
                                 CurLineStr = nullptr;
        Scenario = ref.Scenario;
        Lines = ref.Lines;
        LineCount = ref.LineCount;
        if(Scenario)
            Scenario->AddRef();
    }

    // copy CurStorage, CurLine, CurPos
    CurLine = ref.CurLine;
    CurPos = ref.CurPos;

    // copy CurLineStr, LineBuffer, LineBufferUsing
    CurLineStr = ref.CurLineStr;
    LineBuffer = ref.LineBuffer;
    LineBufferUsing = ref.LineBufferUsing;

    // copy CurLabel, CurPage, TagLine
    CurLabel = ref.CurLabel;
    CurPage = ref.CurPage;
    TagLine = ref.TagLine;

    // copy DebugLebel, IgnoreCR, MultiLineTagEnabled
    DebugLevel = ref.DebugLevel;
    IgnoreCR = ref.IgnoreCR;
    MultiLineTagEnabled = ref.MultiLineTagEnabled;

    // copy RecordingMacro, RecordingMacroStr, RecordingMacroName
    RecordingMacro = ref.RecordingMacro;
    RecordingMacroStr = ref.RecordingMacroStr;
    RecordingMacroName = ref.RecordingMacroName;

    // copy ExcludeLevel, IfLevel
    ExcludeLevel = ref.ExcludeLevel;
    IfLevel = ref.IfLevel;
    ExcludeLevelStack = ref.ExcludeLevelStack;
    IfLevelExecutedStack = ref.IfLevelExecutedStack;

    if(HasExtendedControlFlow()) {
        WhileLevelExp = ref.WhileLevelExp;
        WhileLevelEach = ref.WhileLevelEach;
        WhileStack = ref.WhileStack;
        tTJSVariant source(ref.LocalVariables);
        tTJSVariant *param = &source;
        iTJSDispatch2 *array = LocalVariables.AsObjectNoAddRef();
        array->FuncCall(0, TJS_W("assign"), nullptr, nullptr, 1, &param,
                        array);
    }
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::StoreExtendedState(iTJSDispatch2 *dic) {
    tTJSVariant val(WhileLevelExp);
    dic->PropSet(TJS_MEMBERENSURE, TJS_W("WhileLevelExp"), nullptr, &val, dic);
    val = WhileLevelEach;
    dic->PropSet(TJS_MEMBERENSURE, TJS_W("WhileLevelEach"), nullptr, &val, dic);
    tTJSVariant saved = TVPKAGNewArray();
    iTJSDispatch2 *array = saved.AsObjectNoAddRef();
    dic->PropSet(TJS_MEMBERENSURE, TJS_W("whileStack"), nullptr, &saved, dic);
    for(tjs_uint index = 0; index < WhileStack.size(); ++index) {
        const auto &data = WhileStack[index];
        tTJSVariant frame = TVPKAGNewDictionary();
        iTJSDispatch2 *item = frame.AsObjectNoAddRef();
        array->PropSetByNum(TJS_MEMBERENSURE, index, &frame, array);
        val = data.Storage;
        item->PropSet(TJS_MEMBERENSURE, TJS_W("storage"), nullptr, &val, item);
        val = data.Label;
        item->PropSet(TJS_MEMBERENSURE, TJS_W("label"), nullptr, &val, item);
        val = data.Offset;
        item->PropSet(TJS_MEMBERENSURE, TJS_W("offset"), nullptr, &val, item);
        val = data.OrgLineStr;
        item->PropSet(TJS_MEMBERENSURE, TJS_W("orgLineStr"), nullptr, &val, item);
        val = data.LineBuffer;
        item->PropSet(TJS_MEMBERENSURE, TJS_W("lineBuffer"), nullptr, &val, item);
        val = data.Pos;
        item->PropSet(TJS_MEMBERENSURE, TJS_W("pos"), nullptr, &val, item);
        val = (tjs_int)data.LineBufferUsing;
        item->PropSet(TJS_MEMBERENSURE, TJS_W("lineBufferUsing"), nullptr,
                      &val, item);
        val = data.ExcludeLevel;
        item->PropSet(TJS_MEMBERENSURE, TJS_W("ExcludeLevel"), nullptr, &val,
                      item);
        val = data.IfLevel;
        item->PropSet(TJS_MEMBERENSURE, TJS_W("IfLevel"), nullptr, &val, item);
        val = data.WhileLevelExp;
        item->PropSet(TJS_MEMBERENSURE, TJS_W("WhileLevelExp"), nullptr,
                      &val, item);
        val = data.WhileLevelEach;
        item->PropSet(TJS_MEMBERENSURE, TJS_W("WhileLevelEach"), nullptr,
                      &val, item);
    }
}

void tTJSNI_KAGParser::RestoreExtendedState(iTJSDispatch2 *dic) {
    tTJSVariant val;
    dic->PropGet(0, TJS_W("whileStack"), nullptr, &val, dic);
    if(val.Type() != tvtVoid) {
        tTJSVariantClosure array = val.AsObjectClosureNoAddRef();
        tTJSVariant count;
        array.PropGet(0, TJS_W("count"), nullptr, &count, nullptr);
        WhileStack.clear();
        for(tjs_int i = 0; i < (tjs_int)count; ++i) {
            tTJSVariant frame;
            array.PropGetByNum(0, i, &frame, nullptr);
            tTJSVariantClosure item = frame.AsObjectClosureNoAddRef();
            auto read = [&item](const tjs_char *name) {
                tTJSVariant value;
                item.PropGet(0, name, nullptr, &value, nullptr);
                return value;
            };
            ttstr storage(read(TJS_W("storage")));
            ttstr label(read(TJS_W("label")));
            tjs_int offset = read(TJS_W("offset"));
            ttstr original(read(TJS_W("orgLineStr")));
            ttstr buffer(read(TJS_W("lineBuffer")));
            tjs_int pos = read(TJS_W("pos"));
            bool usingbuffer = (tjs_int)read(TJS_W("lineBufferUsing")) != 0;
            tjs_int exclude = read(TJS_W("ExcludeLevel"));
            tjs_int iflevel = read(TJS_W("IfLevel"));
            ttstr exp(read(TJS_W("WhileLevelExp")));
            ttstr each(read(TJS_W("WhileLevelEach")));
            WhileStack.emplace_back(storage, label, offset, original, buffer,
                                     pos, usingbuffer, exclude, iflevel, exp,
                                     each);
        }
    }
    val.Clear();
    dic->PropGet(0, TJS_W("WhileLevelExp"), nullptr, &val, dic);
    if(val.Type() != tvtVoid)
        WhileLevelExp = val;
    val.Clear();
    dic->PropGet(0, TJS_W("WhileLevelEach"), nullptr, &val, dic);
    if(val.Type() != tvtVoid)
        WhileLevelEach = val;
}

iTJSDispatch2 *tTJSNI_KAGParser::Store() {
    // store current status into newly created dictionary object
    // and return the dictionary object.
    iTJSDispatch2 *dic = TJSCreateDictionaryObject();
    try {
        tTJSVariant val;

        if(HasExtendedControlFlow()) {
            tTJSVariant saved = TVPKAGNewArray();
            iTJSDispatch2 *array = saved.AsObjectNoAddRef();
            dic->PropSet(TJS_MEMBERENSURE, TJS_W("LocalVariables"), nullptr,
                         &saved, dic);
            tTJSVariant *param = &LocalVariables;
            array->FuncCall(0, TJS_W("assignStruct"), nullptr, nullptr, 1,
                            &param, array);
        }

        // create and assign macro dictionary
        {
            iTJSDispatch2 *dsp;

            dsp = TJSCreateDictionaryObject();
            tTJSVariant tmp(dsp, dsp);
            dsp->Release();
            dic->PropSet(TJS_MEMBERENSURE, TJS_W("macros"), nullptr, &tmp, dic);

            tTJSVariant src(Macros, Macros);
            tTJSVariant *psrc = &src;
            DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc, dsp);
        }

        // create and assign parameter macro dictionary
        {
            iTJSDispatch2 *dsp = TJSCreateDictionaryObject();
            tTJSVariant tmp(dsp, dsp);
            dsp->Release();
            dic->PropSet(TJS_MEMBERENSURE, TJS_W("paramMacros"), nullptr, &tmp,
                         dic);

            tTJSVariant src(ParamMacros, ParamMacros);
            tTJSVariant *psrc = &src;
            DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc, dsp);
        }

        // Create and assign macro arguments.
        {
            iTJSDispatch2 *dsp;
            dsp = TJSCreateArrayObject();
            tTJSVariant tmp(dsp, dsp);
            dsp->Release();
            dic->PropSet(TJS_MEMBERENSURE, TJS_W("macroArgs"), nullptr, &tmp,
                         dic);

            for(tjs_uint i = 0; i < MacroArgStackDepth; i++) {
                if(UsesDefaultMacroArgs()) {
                    iTJSDispatch2 *saved = TJSCreateDictionaryObject();
                    tTJSVariant savedvar(saved, saved);
                    saved->Release();
                    dsp->PropSetByNum(TJS_MEMBERENSURE, i, &savedvar, dsp);

                    iTJSDispatch2 *slot = DefaultMacroArgs[i];
                    tTJSVariant src(slot, slot);
                    tTJSVariant *psrc = &src;
                    DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc,
                                        saved);
                    continue;
                }

                // serializeMacroArg(MacroArgs[i]) -> flat pair array
                iTJSDispatch2 *flat;
                flat = TJSCreateArrayObject();
                tTJSVariant flatvar(flat, flat);
                flat->Release();
                dsp->PropSetByNum(TJS_MEMBERENSURE, i, &flatvar, dsp);

                iTJSDispatch2 *first = MacroArgs[i].first;
                iTJSDispatch2 *second = MacroArgs[i].second;

                // count = second(names-array) 成员数 (sub_98B034 @0x54B0E8)
                tTJSVariant cntval;
                second->PropGet(0, TJS_W("count"), nullptr, &cntval, second);
                tjs_int count = (tjs_int)cntval;

                for(tjs_int idx = 0; idx < count; idx++) {
                    // key = second.PropGetByNum(idx) (@0x54B128)
                    tTJSVariant key;
                    if(TJS_FAILED(
                           second->PropGetByNum(0, idx, &key, second)))
                        continue;

                    // value = first.PropGet(key) (@0x54B144)
                    tTJSVariant value;
                    first->PropGet(0, ttstr(key).c_str(), nullptr, &value,
                                   first);

                    // flat.push(key, value) (@0x54B1C8): 一次追加两元素
                    tTJSVariant *pp[2] = { &key, &value };
                    ArrayPush->FuncCall(0, nullptr, nullptr, nullptr, 2, pp,
                                        flat);
                }
            }
        }

        // create call stack array and copy call stack status
        {
            iTJSDispatch2 *dsp;
            dsp = TJSCreateArrayObject();
            tTJSVariant tmp(dsp, dsp);
            dsp->Release();
            dic->PropSet(TJS_MEMBERENSURE, TJS_W("callStack"), nullptr, &tmp,
                         dic);

            std::vector<tCallStackData>::iterator i;
            for(i = CallStack.begin(); i != CallStack.end(); i++) {
                iTJSDispatch2 *dic;
                dic = TJSCreateDictionaryObject();
                tTJSVariant tmp(dic, dic);
                dic->Release();
                dsp->PropSetByNum(TJS_MEMBERENSURE, i - CallStack.begin(), &tmp,
                                  dsp);

                tTJSVariant val;
                val = i->Storage;
                dic->PropSet(TJS_MEMBERENSURE, TJS_W("storage"), nullptr, &val,
                             dic);
                val = i->Label;
                dic->PropSet(TJS_MEMBERENSURE, TJS_W("label"), nullptr, &val,
                             dic);
                val = i->Offset;
                dic->PropSet(TJS_MEMBERENSURE, TJS_W("offset"), nullptr, &val,
                             dic);
                val = i->OrgLineStr;
                dic->PropSet(TJS_MEMBERENSURE, TJS_W("orgLineStr"), nullptr,
                             &val, dic);
                val = i->LineBuffer;
                dic->PropSet(TJS_MEMBERENSURE, TJS_W("lineBuffer"), nullptr,
                             &val, dic);
                val = i->Pos;
                dic->PropSet(TJS_MEMBERENSURE, TJS_W("pos"), nullptr, &val,
                             dic);
                val = (tjs_int)i->LineBufferUsing;
                dic->PropSet(TJS_MEMBERENSURE, TJS_W("lineBufferUsing"),
                             nullptr, &val, dic);
                val = (tjs_int)i->MacroArgStackBase;
                dic->PropSet(TJS_MEMBERENSURE, TJS_W("macroArgStackBase"),
                             nullptr, &val, dic);
                val = (tjs_int)i->MacroArgStackDepth;
                dic->PropSet(TJS_MEMBERENSURE, TJS_W("macroArgStackDepth"),
                             nullptr, &val, dic);
                val = i->ExcludeLevel;
                dic->PropSet(TJS_MEMBERENSURE, TJS_W("ExcludeLevel"), nullptr,
                             &val, dic);
                val = (tjs_int)i->IfLevel;
                dic->PropSet(TJS_MEMBERENSURE, TJS_W("IfLevel"), nullptr, &val,
                             dic);

                StoreIntStackToDic(dic, i->ExcludeLevelStack,
                                   TJS_W("ExcludeLevelStack"));
                StoreBoolStackToDic(dic, i->IfLevelExecutedStack,
                                    TJS_W("IfLevelExecutedStack"));
                if(HasExtendedControlFlow()) {
                    val = (tjs_int)i->WhileStackDepth;
                    dic->PropSet(TJS_MEMBERENSURE, TJS_W("WhileStackDepth"),
                                 nullptr, &val, dic);
                    val = i->LocalVariablesCount;
                    dic->PropSet(TJS_MEMBERENSURE,
                                 TJS_W("LocalVariablesCount"), nullptr,
                                 &val, dic);
                }
            }
        }

        if(HasExtendedControlFlow())
            StoreExtendedState(dic);

        // store StorageName, StorageShortName ( Buffer is not stored
        // )
        val = StorageName;
        dic->PropSet(TJS_MEMBERENSURE, TJS_W("storageName"), nullptr, &val,
                     dic);
        val = StorageShortName;
        dic->PropSet(TJS_MEMBERENSURE, TJS_W("storageShortName"), nullptr, &val,
                     dic);

        // ( Lines and LineCount are not stored )

        // store CurStorage, CurLine, CurPos
        val = CurLine;
        dic->PropSet(TJS_MEMBERENSURE, TJS_W("curLine"), nullptr, &val, dic);
        val = CurPos;
        dic->PropSet(TJS_MEMBERENSURE, TJS_W("curPos"), nullptr, &val, dic);

        // ( CurLineStr is not stored )

        // LineBuffer, LineBufferUsing
        val = LineBuffer;
        dic->PropSet(TJS_MEMBERENSURE, TJS_W("lineBuffer"), nullptr, &val, dic);
        val = (tjs_int)LineBufferUsing;
        dic->PropSet(TJS_MEMBERENSURE, TJS_W("lineBufferUsing"), nullptr, &val,
                     dic);

        // store CurLabel ( CurPage TagLine is not stored )
        val = CurLabel;
        dic->PropSet(TJS_MEMBERENSURE, TJS_W("curLabel"), nullptr, &val, dic);

        // The base parser does not store DebugLevel or IgnoreCR.
        if(HasExtendedControlFlow()) {
            val = (tjs_int)IgnoreCR;
            dic->PropSet(TJS_MEMBERENSURE, TJS_W("IgnoreCR"), nullptr,
                         &val, dic);
        }

        // ( RecordingMacro, RecordingMacroStr, RecordingMacroName are
        // not stored)

        // ExcludeLevel, IfLevel, ExcludeLevelStack,
        // IfLevelExecutedStack
        val = ExcludeLevel;
        dic->PropSet(TJS_MEMBERENSURE, TJS_W("ExcludeLevel"), nullptr, &val,
                     dic);
        val = IfLevel;
        dic->PropSet(TJS_MEMBERENSURE, TJS_W("IfLevel"), nullptr, &val, dic);
        StoreIntStackToDic(dic, ExcludeLevelStack, TJS_W("ExcludeLevelStack"));
        StoreBoolStackToDic(dic, IfLevelExecutedStack,
                            TJS_W("IfLevelExecutedStack"));

        // store MacroArgStackBase, MacroArgStackDepth
        val = (tjs_int)MacroArgStackBase;
        dic->PropSet(TJS_MEMBERENSURE, TJS_W("macroArgStackBase"), nullptr,
                     &val, dic);

        val = (tjs_int)MacroArgStackDepth;
        dic->PropSet(TJS_MEMBERENSURE, TJS_W("macroArgStackDepth"), nullptr,
                     &val, dic);

    } catch(...) {
        dic->Release();
        throw;
    }
    return dic;
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::StoreIntStackToDic(iTJSDispatch2 *dic,
                                          std::vector<tjs_int> &stack,
                                          const tjs_char *membername) {
    ttstr stack_str;
    const static tjs_char hex[] = TJS_W("0123456789abcdef");
    tjs_char *p = stack_str.AllocBuffer(stack.size() * 8);
    for(int v : stack) {
        p[0] = hex[(v >> 28) & 0x000f];
        p[1] = hex[(v >> 24) & 0x000f];
        p[2] = hex[(v >> 20) & 0x000f];
        p[3] = hex[(v >> 16) & 0x000f];
        p[4] = hex[(v >> 12) & 0x000f];
        p[5] = hex[(v >> 8) & 0x000f];
        p[6] = hex[(v >> 4) & 0x000f];
        p[7] = hex[(v >> 0) & 0x000f];
        p += 8;
    }
    *p = '\0';
    stack_str.FixLen();
    tTJSVariant val;
    val = stack_str;
    dic->PropSet(TJS_MEMBERENSURE, membername, nullptr, &val, dic);
}

void tTJSNI_KAGParser::RestoreIntStackFromStr(std::vector<tjs_int> &stack,
                                              const ttstr &str) {
    stack.clear();
    tjs_int len = str.length() / 8;
    for(tjs_int i = 0; i < len; ++i) {
        stack.push_back((((str[i + 0] <= '9') ? (str[i + 0] - '0')
                                              : (str[i + 0] - 'a' + 10))
                         << 28) |
                        (((str[i + 1] <= '9') ? (str[i + 1] - '0')
                                              : (str[i + 1] - 'a' + 10))
                         << 24) |
                        (((str[i + 2] <= '9') ? (str[i + 2] - '0')
                                              : (str[i + 2] - 'a' + 10))
                         << 20) |
                        (((str[i + 3] <= '9') ? (str[i + 3] - '0')
                                              : (str[i + 3] - 'a' + 10))
                         << 16) |
                        (((str[i + 4] <= '9') ? (str[i + 4] - '0')
                                              : (str[i + 4] - 'a' + 10))
                         << 12) |
                        (((str[i + 5] <= '9') ? (str[i + 5] - '0')
                                              : (str[i + 5] - 'a' + 10))
                         << 8) |
                        (((str[i + 6] <= '9') ? (str[i + 6] - '0')
                                              : (str[i + 6] - 'a' + 10))
                         << 4) |
                        (((str[i + 7] <= '9') ? (str[i + 7] - '0')
                                              : (str[i + 7] - 'a' + 10))
                         << 0));
    }
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::RestoreBoolStackFromStr(std::vector<bool> &stack,
                                               const ttstr &str) {
    stack.clear();
    tjs_int len = str.length();
    for(tjs_int i = 0; i < len; ++i) {
        stack.push_back(str[i] == '1');
    }
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::StoreBoolStackToDic(iTJSDispatch2 *dic,
                                           std::vector<bool> &stack,
                                           const tjs_char *membername) {
    ttstr stack_str;
    const static tjs_char bit[] = TJS_W("01");
    tjs_char *p = stack_str.AllocBuffer(stack.size());
    for(std::vector<bool>::iterator it = stack.begin(); it != stack.end();
        ++it) {
        *p = bit[(tjs_int)(*it)];
        ++p;
    }
    *p = '\0';
    stack_str.FixLen();
    tTJSVariant val;
    val = stack_str;
    dic->PropSet(TJS_MEMBERENSURE, membername, nullptr, &val, dic);
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::Restore(iTJSDispatch2 *dic) {
    // restore status from "dic"
    tTJSVariant val;
    //	tjs_error er;

    if(HasExtendedControlFlow()) {
        dic->PropGet(TJS_MEMBERENSURE, TJS_W("LocalVariables"), nullptr,
                     &val, dic);
        tTJSVariant *param = &val;
        iTJSDispatch2 *array = LocalVariables.AsObjectNoAddRef();
        array->FuncCall(0, TJS_W("assignStruct"), nullptr, nullptr, 1,
                        &param, array);
    }

    // restore macros
    {
        val.Clear();
        dic->PropGet(0, TJS_W("macros"), nullptr, &val, dic);
        if(val.Type() != tvtVoid) {
            tTJSVariant *psrc = &val;
            DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc, Macros);
        }
    }

    // restore parameter macros; an absent/void entry retains the registry
    {
        val.Clear();
        dic->PropGet(0, TJS_W("paramMacros"), nullptr, &val, dic);
        if(val.Type() != tvtVoid) {
            tTJSVariant *psrc = &val;
            DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc,
                                ParamMacros);
        }
    }

    {
        // restore macro args
        MacroArgStackDepth = 0;

        val.Clear();
        dic->PropGet(0, TJS_W("macroArgs"), nullptr, &val, dic);
        if(val.Type() != tvtVoid) {
            tTJSVariantClosure clo = val.AsObjectClosureNoAddRef();
            tTJSVariant v;
            tjs_int count = 0;
            clo.PropGet(0, TJS_W("count"), nullptr, &v, nullptr);
            count = v;

            ClearMacroArgs();

            val.Clear();
            dic->PropGet(0, TJS_W("macroArgStackDepth"), nullptr, &val, dic);
            if(val.Type() != tvtVoid)
                MacroArgStackDepth = (tjs_uint)(tjs_int)val;

            for(tjs_int i = 0; i < count; i++) {
                if(UsesDefaultMacroArgs()) {
                    iTJSDispatch2 *slot = TJSCreateDictionaryObject();
                    clo.PropGetByNum(0, i, &v, nullptr);
                    tTJSVariant *psrc = &v;
                    DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc,
                                        slot);
                    DefaultMacroArgs.push_back(slot);
                    continue;
                }

                iTJSDispatch2 *first = TJSCreateDictionaryObject();
                iTJSDispatch2 *second = TJSCreateArrayObject();

                // v = saved flat pair array at index i
                clo.PropGetByNum(0, i, &v, nullptr);
                tTJSVariantClosure flat = v.AsObjectClosureNoAddRef();

                // pair count = flat array 元素数 (sub_98B034 @0x54F00C)
                tTJSVariant flatcnt;
                flat.PropGet(0, TJS_W("count"), nullptr, &flatcnt, nullptr);
                tjs_int flatlen = (tjs_int)flatcnt;

                for(tjs_int j = 0; j + 1 < flatlen; j += 2) {
                    tTJSVariant key;
                    tTJSVariant value;
                    flat.PropGetByNum(0, j, &key, nullptr);
                    flat.PropGetByNum(0, j + 1, &value, nullptr);

                    // first.PropSet(key, value) (@0x54F120 addPair)
                    first->PropSetByVS(TJS_MEMBERENSURE,
                                       key.AsStringNoAddRef(), &value, first);
                    // second.push(key)
                    tTJSVariant *pk[1] = { &key };
                    ArrayPush->FuncCall(0, nullptr, nullptr, nullptr, 1, pk,
                                        second);
                }

                MacroArgs.push_back(std::make_pair(first, second));
            }
        }

        const size_t macroArgsSize = UsesDefaultMacroArgs()
            ? DefaultMacroArgs.size() : MacroArgs.size();
        if(MacroArgStackDepth != macroArgsSize)
            TVPThrowExceptionMessage(TVPKAGMalformedSaveData);

        MacroArgStackBase =
            macroArgsSize; // later reset to MacroArgStackBase

        // restore call stack
        val.Clear();
        dic->PropGet(0, TJS_W("callStack"), nullptr, &val, dic);
        if(val.Type() != tvtVoid) {
            tTJSVariantClosure clo = val.AsObjectClosureNoAddRef();
            tTJSVariant v;
            tjs_int count = 0;
            clo.PropGet(0, TJS_W("count"), nullptr, &v, nullptr);
            count = v;

            CallStack.clear();

            for(tjs_int i = 0; i < count; i++) {
                ttstr Storage;
                ttstr Label;
                tjs_int Offset;
                ttstr OrgLineStr;
                ttstr LineBuffer;
                tjs_int Pos;
                bool LineBufferUsing;
                tjs_uint MacroArgStackBase;
                tjs_uint MacroArgStackDepth;
                tjs_int ExcludeLevel;
                tjs_int IfLevel;
                std::vector<tjs_int> ExcludeLevelStack;
                std::vector<bool> IfLevelExecutedStack;

                tTJSVariant val;

                clo.PropGetByNum(0, i, &v, nullptr);
                tTJSVariantClosure dic = v.AsObjectClosureNoAddRef();
                dic.PropGet(0, TJS_W("storage"), nullptr, &val, nullptr);
                Storage = val;
                dic.PropGet(0, TJS_W("label"), nullptr, &val, nullptr);
                Label = val;
                dic.PropGet(0, TJS_W("offset"), nullptr, &val, nullptr);
                Offset = val;
                dic.PropGet(0, TJS_W("orgLineStr"), nullptr, &val, nullptr);
                OrgLineStr = val;
                dic.PropGet(0, TJS_W("lineBuffer"), nullptr, &val, nullptr);
                LineBuffer = val;
                dic.PropGet(0, TJS_W("pos"), nullptr, &val, nullptr);
                Pos = val;
                dic.PropGet(0, TJS_W("lineBufferUsing"), nullptr, &val,
                            nullptr);
                LineBufferUsing = 0 != (tjs_int)val;
                dic.PropGet(0, TJS_W("macroArgStackBase"), nullptr, &val,
                            nullptr);
                MacroArgStackBase = (tjs_int)val;
                dic.PropGet(0, TJS_W("macroArgStackDepth"), nullptr, &val,
                            nullptr);
                MacroArgStackDepth = (tjs_int)val;
                dic.PropGet(0, TJS_W("ExcludeLevel"), nullptr, &val, nullptr);
                ExcludeLevel = val;
                dic.PropGet(0, TJS_W("IfLevel"), nullptr, &val, nullptr);
                IfLevel = val;

                ttstr stack_str;
                dic.PropGet(0, TJS_W("ExcludeLevelStack"), nullptr, &val,
                            nullptr);
                stack_str = val;
                RestoreIntStackFromStr(ExcludeLevelStack, stack_str);

                dic.PropGet(0, TJS_W("IfLevelExecutedStack"), nullptr, &val,
                            nullptr);
                stack_str = val;
                RestoreBoolStackFromStr(IfLevelExecutedStack, stack_str);

                tjs_uint WhileStackDepth = 0;
                tjs_int LocalVariablesCount = 0;
                if(HasExtendedControlFlow()) {
                    val.Clear();
                    dic.PropGet(0, TJS_W("WhileStackDepth"), nullptr, &val,
                                nullptr);
                    WhileStackDepth = (tjs_int)val;
                    val.Clear();
                    dic.PropGet(0, TJS_W("LocalVariablesCount"), nullptr,
                                &val, nullptr);
                    LocalVariablesCount = (tjs_int)val;
                }

                CallStack.push_back(tCallStackData(
                    Storage, Label, Offset, OrgLineStr, LineBuffer, Pos,
                    LineBufferUsing, MacroArgStackBase, MacroArgStackDepth,
                    ExcludeLevelStack, ExcludeLevel, IfLevelExecutedStack,
                    IfLevel, WhileStackDepth, LocalVariablesCount));
            }
        }

        // restore StorageName, StorageShortName, CurStorage, CurLabel
        val.Clear();
        dic->PropGet(0, TJS_W("storageName"), nullptr, &val, dic);
        if(val.Type() != tvtVoid)
            StorageName = val;
        val.Clear();
        dic->PropGet(0, TJS_W("storageShortName"), nullptr, &val, dic);
        if(val.Type() != tvtVoid)
            StorageShortName = val;
        val.Clear();
        dic->PropGet(0, TJS_W("curLabel"), nullptr, &val, dic);
        if(val.Type() != tvtVoid)
            CurLabel = val;

        if(HasExtendedControlFlow())
            RestoreExtendedState(dic);

        // Ext restores the loop state before this reset.  The native reset
        // crops it to the latest call boundary and clears current exp/each.
        // Do not move the loop restoration after LoadScenario/GoToLabel.
        // load scenario
        ttstr storage = StorageName, label = CurLabel;
        ClearBuffer(); // ensure re-loading the scenario
        LoadScenario(storage);
        GoToLabel(label);

        if(HasExtendedControlFlow()) {
            val.Clear();
            dic->PropGet(0, TJS_W("IgnoreCR"), nullptr, &val, dic);
            IgnoreCR = (tjs_int)val != 0;
        }

        // ExcludeLevel, IfLevel
        val.Clear();
        dic->PropGet(0, TJS_W("ExcludeLevel"), nullptr, &val, dic);
        if(val.Type() != tvtVoid)
            ExcludeLevel = (tjs_int)val;
        val.Clear();
        dic->PropGet(0, TJS_W("IfLevel"), nullptr, &val, dic);
        if(val.Type() != tvtVoid)
            IfLevel = (tjs_int)val;

        // ExcludeLevelStack, IfLevelExecutedStack
        val.Clear();
        dic->PropGet(0, TJS_W("ExcludeLevelStack"), nullptr, &val, dic);
        if(val.Type() != tvtVoid) {
            ttstr stack_str;
            stack_str = val;
            RestoreIntStackFromStr(ExcludeLevelStack, stack_str);
        }

        val.Clear();
        dic->PropGet(0, TJS_W("IfLevelExecutedStack"), nullptr, &val, dic);
        if(val.Type() != tvtVoid) {
            ttstr stack_str;
            stack_str = val;
            RestoreBoolStackFromStr(IfLevelExecutedStack, stack_str);
        }

        // restore MacroArgStackBase
        val.Clear();
        dic->PropGet(0, TJS_W("macroArgStackBase"), nullptr, &val, dic);
        if(val.Type() != tvtVoid)
            MacroArgStackBase = (tjs_uint)(tjs_int)val;
    }
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::LoadScenario(const ttstr &name) {
    // load scenario to buffer

    TVPKAGTraceScenario("kag.loadScenario.request", this, StorageName,
                        CurLabel, CurLine, CurPos, name, {}, "enter");

    BreakConditionAndMacro();

    if(StorageName == name) {
        // avoid re-loading
        Rewind();
    } else {
        ClearBuffer();

        // fire onScenarioLoad
        tTJSVariant param = name;
        tTJSVariant *pparam = &param;
        tTJSVariant result;
        static ttstr funcname(TJSMapGlobalStringMap(TJS_W("onScenarioLoad")));
        tjs_error status =
            Owner->FuncCall(0, funcname.c_str(), funcname.GetHint(), &result, 1,
                            &pparam, Owner);

        if(status == TJS_S_OK && result.Type() == tvtString) {
            // when onScenarioLoad returns string;
            // assumes the string is scenario
            Scenario = TVPGetScenario(ttstr(result), true);
        } else {
            // else load from file
            Scenario = TVPGetScenario(name, false);
        }

        Lines = Scenario->GetLines();
        LineCount = Scenario->GetLineCount();

        Rewind();

        StorageName = name;
        StorageShortName = TVPExtractStorageName(name);

        if(DebugLevel >= tkdlSimple) {
            static ttstr hr(
                TJS_W("========================================")
                    TJS_W("========================================"));
            TVPAddLog(hr);
            TVPAddLog(TJS_W("Scenario loaded : ") + name);
        }
    }

    TVPKAGTraceScenario("kag.loadScenario.done", this, StorageName, CurLabel,
                        CurLine, CurPos, StorageName, {}, "done");

    if(Owner) {
        tTJSVariant param = StorageName;
        tTJSVariant *pparam = &param;
        static ttstr funcname(TJSMapGlobalStringMap(TJS_W("onScenarioLoaded")));
        Owner->FuncCall(0, funcname.c_str(), funcname.GetHint(), nullptr, 1,
                        &pparam, Owner);
    }
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::Clear() {
    // clear all states
    TVPClearScnearioCache(); // also invalidates the scenario cache
    ClearBuffer();
    ClearMacroArgs();
    ClearCallStack();
    if(HasExtendedControlFlow()) {
        ClearWhileStack();
        ResetLocalVariables();
    }
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::ClearBuffer() {
    // clear internal buffer
    if(HasExtendedControlFlow())
        BreakConditionAndMacro();
    if(Scenario)
        Scenario->Release(), Scenario = nullptr, Lines = nullptr,
                             CurLineStr = nullptr;
    StorageName.Clear();
    StorageShortName.Clear();
    if(!HasExtendedControlFlow())
        BreakConditionAndMacro();
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::Rewind() {
    // set current position to first
    CurLine = 0;
    CurPos = 0;
    CurLineStr = Lines[0].Start;
    LineBufferUsing = false;
    BreakConditionAndMacro();
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::BreakConditionAndMacro() {
    // break condition state and macro recording
    if(HasExtendedControlFlow()) {
        PopLocalVariablesBeforeTheLatestCallStack();
        ClearWhileStackToTheLatestCallStack();
        WhileLevelExp.Clear();
        WhileLevelEach.Clear();
    }
    RecordingMacro = false;
    ExcludeLevel = -1;
    ExcludeLevelStack.clear();
    IfLevelExecutedStack.clear();
    IfLevel = 0;
    PopMacroArgsTo(MacroArgStackBase);
    // clear macro argument down to current base stack position
}

//---------------------------------------------------------------------------
static bool inline TVPIsWS(tjs_char ch) {
    // is white space ?
    return (ch == TJS_W(' ') || ch == TJS_W('\t'));
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::GoToLabel(const ttstr &name) {
    // search label and set current position
    // parameter "name" must start with '*'
    if(name.IsEmpty())
        return;

    TVPKAGTraceScenario("kag.gotoLabel.request", this, StorageName, CurLabel,
                        CurLine, CurPos, {}, name, "enter");

    Scenario->EnsureLabelCache();

    tTVPScenarioCacheItem::tLabelCacheData *newline;

    newline = Scenario->GetLabelCache().Find(name);

    if(newline) {
        // found the label in cache
        const tjs_char *vl;
        vl = TJS_strchr(Lines[newline->Line].Start, TJS_W('|'));

        CurLabel = Scenario->GetLabelAliasFromLine(newline->Line);
        if(vl)
            CurPage = vl + 1;
        else
            CurPage.Clear();
        CurLine = newline->Line;
        CurPos = 0;
        LineBufferUsing = false;
    } else {
        // not found
        TVPThrowExceptionMessage(TVPKAGLabelNotFound, StorageName, name);
    }

    if(DebugLevel >= tkdlSimple) {
        static ttstr hr(TJS_W("- - - - - - - - - - - - - - - - - - - - ")
                            TJS_W("- - - - - - - - - - - - - - - - - - - - "));
        TVPAddLog(hr);
        TVPAddLog(StorageShortName + TJS_W(" : jumped to : ") + name);
    }

    BreakConditionAndMacro();

    TVPKAGTraceScenario("kag.gotoLabel.done", this, StorageName, CurLabel,
                        CurLine, CurPos, {}, name, "done");
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::GoToStorageAndLabel(const ttstr &storage,
                                           const ttstr &label) {
    TVPKAGTraceScenario("kag.gotoStorageAndLabel.request", this, StorageName,
                        CurLabel, CurLine, CurPos, storage, label, "enter");
    if(!storage.IsEmpty())
        LoadScenario(storage);
    if(!label.IsEmpty())
        GoToLabel(label);
    TVPKAGTraceScenario("kag.gotoStorageAndLabel.done", this, StorageName,
                        CurLabel, CurLine, CurPos, storage, label, "done");
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::CallLabel(const ttstr &name) {
    PushCallStack();
    GoToLabel(name);
}

//---------------------------------------------------------------------------
bool tTJSNI_KAGParser::SkipCommentOrLabel() {
    // skip comment or label, and go to next line.
    // Fire onScript for a complete standalone iscript block, or let the
    // extended parser record it through the ordinary macro tag path.
    Scenario->EnsureLabelCache();

    CurPos = 0;
    if(CurLine >= LineCount)
        return false;
    for(; CurLine < LineCount; CurLine++) {
        if(!Lines)
            return false; // in this loop, Lines can be nullptr when
                          // onScript does so.

        const tjs_char *p = Lines[CurLine].Start;

        if(p[0] == TJS_W(';'))
            continue; // comment

        if(p[0] == TJS_W('*')) {
            // label
            if(RecordingMacro)
                TVPThrowExceptionMessage(TVPLabelOrScriptInMacro);

            tjs_char *vl = TJS_strchr(const_cast<tjs_char *>(p), TJS_W('|'));
            bool pagename;
            if(vl) {
                CurLabel = Scenario->GetLabelAliasFromLine(CurLine);
                CurPage = ttstr(vl + 1);
                pagename = true;
            } else {
                CurLabel = Scenario->GetLabelAliasFromLine(CurLine);
                CurPage.Clear();
                pagename = false;
            }

            // fire onLabel callback event
            if(Owner) {
                tTJSVariant param[2];
                param[0] = CurLabel;
                if(pagename)
                    param[1] = CurPage;
                tTJSVariant *pparam[2] = { param, param + 1 };
                static ttstr onLabel_name(
                    TJSMapGlobalStringMap(TJS_W("onLabel")));
                Owner->FuncCall(0, onLabel_name.c_str(), onLabel_name.GetHint(),
                                nullptr, 2, pparam, Owner);
            }

            continue;
        }

        if((p[0] == TJS_W('[') &&
            (!TJS_strcmp(p, TJS_W("[iscript]")) ||
             !TJS_strcmp(p, TJS_W("[iscript]\\")))) ||
           (p[0] == TJS_W('@') && (!TJS_strcmp(p, TJS_W("@iscript"))))) {
            // inline TJS script
            if(RecordingMacro && !CanRecordInlineScript())
                TVPThrowExceptionMessage(TVPLabelOrScriptInMacro);

            ttstr script;
            CurLine++;

            tjs_int script_start = CurLine;

            for(; CurLine < LineCount; CurLine++) {
                p = Lines[CurLine].Start;
                if((p[0] == TJS_W('[') &&
                    (!TJS_strcmp(p, TJS_W("[endscript]")) ||
                     !TJS_strcmp(p, TJS_W("[endscript]\\")))) ||
                   (p[0] == TJS_W('@') &&
                    (!TJS_strcmp(p, TJS_W("@endscript"))))) {
                    break;
                }

                if(RecordingMacro) {
                    for(const tjs_char *sp = p; *sp; sp++) {
                        if(*sp == TJS_W('\'') || *sp == TJS_W('`'))
                            script += TJS_W('`');
                        script += *sp;
                    }
                    script += TJS_W("`\r`\n");
                } else if(ExcludeLevel == -1) {
                    script += p;
                    script += TJS_W("\r\n");
                }
            }

            if(CurLine == LineCount)
                TVPThrowExceptionMessage(TVPKAGInlineScriptNotEnd);

            if(RecordingMacro) {
                LineBuffer = TJS_W("[eval exp='") + script + TJS_W("']");
                LineBufferUsing = true;
                CurLineStr = LineBuffer.c_str();
                return true;
            }

            // fire onScript callback event
            if(ExcludeLevel == -1) {
                if(Owner) {
                    tTJSVariant param[3] = { script, StorageShortName,
                                             script_start };
                    tTJSVariant *pparam[3] = { param, param + 1, param + 2 };
                    static ttstr onScript_name(
                        TJSMapGlobalStringMap(TJS_W("onScript")));
                    Owner->FuncCall(0, onScript_name.c_str(),
                                    onScript_name.GetHint(), nullptr, 3, pparam,
                                    Owner);
                }
            }

            continue;
        }

        break;
    }

    if(CurLine >= LineCount)
        return false;

    CurLineStr = Lines[CurLine].Start;
    LineBufferUsing = false;

    if(DebugLevel >= tkdlVerbose) {
        TVPAddLog(StorageShortName + TJS_W(" : ") + CurLineStr);
    }

    return true;
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::PushMacroArgs(iTJSDispatch2 *values,
                                    iTJSDispatch2 *names) {
    if(UsesDefaultMacroArgs()) {
        iTJSDispatch2 *slot;
        if(DefaultMacroArgs.size() > MacroArgStackDepth) {
            slot = DefaultMacroArgs[MacroArgStackDepth];
        } else {
            if(MacroArgStackDepth > DefaultMacroArgs.size())
                TVPThrowInternalError;
            slot = TJSCreateDictionaryObject();
            DefaultMacroArgs.push_back(slot);
        }
        MacroArgStackDepth++;

        tTJSVariant src(values, values);
        tTJSVariant *psrc = &src;
        DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc, slot);
        return;
    }

    // Extended parsers retain both values and their ordered names.
    iTJSDispatch2 *first;
    iTJSDispatch2 *second;
    if(MacroArgs.size() > MacroArgStackDepth) {
        // reuse slot[MacroArgStackDepth] (sub_5698BC)
        first = MacroArgs[MacroArgStackDepth].first;
        second = MacroArgs[MacroArgStackDepth].second;
    } else {
        if(MacroArgStackDepth > MacroArgs.size())
            TVPThrowInternalError;
        first = TJSCreateDictionaryObject();
        second = TJSCreateArrayObject();
        MacroArgs.push_back(std::make_pair(first, second));
    }
    MacroArgStackDepth++;

    // Copy values into the retained dictionary.
    {
        tTJSVariant src(values, values);
        tTJSVariant *psrc = &src;
        DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc, first);
    }

    // Copy the ordered names into the retained array.
    {
        tTJSVariant src(names, names);
        tTJSVariant *psrc = &src;
        ArrayAssign->FuncCall(0, nullptr, nullptr, nullptr, 1, &psrc, second);
    }
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::PopMacroArgs() {
    if(MacroArgStackDepth == 0)
        TVPThrowExceptionMessage(TVPKAGSyntaxError);
    MacroArgStackDepth--;
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::ClearMacroArgs() {
    if(UsesDefaultMacroArgs()) {
        for(auto *arg : DefaultMacroArgs)
            arg->Release();
        DefaultMacroArgs.clear();
        MacroArgStackDepth = 0;
        return;
    }

    for(auto &MacroArg : MacroArgs) {
        MacroArg.first->Release();
        MacroArg.second->Release();
    }
    MacroArgs.clear();
    MacroArgStackDepth = 0;
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::PopMacroArgsTo(tjs_uint base) {
    MacroArgStackDepth = base;
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::FindNearestLabel(tjs_int start, tjs_int &labelline,
                                        ttstr &labelname) {
    // find nearest label which be pleced before "start".
    // "labelline" is to be the label's line number (0-based), and
    // "labelname" is to be its label name.
    // "labelline" will be -1 and "labelname" be empty if the label is
    // not found.
    Scenario->EnsureLabelCache();

    bool outside_script = true;
    start--;
    while(start >= 0) {
        if(HasExtendedControlFlow()) {
            const tjs_char *line = Lines[start].Start;
            if(!TJS_strcmp(line, TJS_W("[endscript]")) ||
               !TJS_strcmp(line, TJS_W("[endscript]\\")) ||
               !TJS_strcmp(line, TJS_W("@endscript"))) {
                outside_script = false;
                --start;
                continue;
            }
            if(!TJS_strcmp(line, TJS_W("[iscript]")) ||
               !TJS_strcmp(line, TJS_W("[iscript]\\")) ||
               !TJS_strcmp(line, TJS_W("@iscript"))) {
                outside_script = true;
                --start;
                continue;
            }
            if(!outside_script) {
                --start;
                continue;
            }
        }
        if(Lines[start].Start[0] == TJS_W('*')) {
            // label found
            labelname = Scenario->GetLabelAliasFromLine(start);
            break;
        }
        start--;
    }
    labelline = start;
    if(labelline == -1)
        labelname.Clear();
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::PushCallStack() {
    if(HasExtendedControlFlow()) {
        tTJSVariant args = TVPKAGNewDictionary();
        PushCallStack(tTJSVariant((tjs_int)0), args.AsObjectNoAddRef());
    } else {
        PushCallStack(tTJSVariant(), nullptr);
    }
}

void tTJSNI_KAGParser::PushCallStack(const tTJSVariant &copyvar,
                                    iTJSDispatch2 *args) {
    // push current position information
    if(DebugLevel >= tkdlVerbose) {
        TVPAddLog(StorageShortName +
                  TJS_W(" : call stack depth before calling : ") +
                  ttstr((int)CallStack.size()));
    }

    tjs_int labelline;
    ttstr labelname;
    FindNearestLabel(CurLine, labelline, labelname);
    if(labelline < 0)
        labelline = 0;

    const tjs_char *curline_content;
    if(Lines && CurLine < LineCount)
        curline_content = Lines[CurLine].Start;
    else
        curline_content = TJS_W("");

    if(HasExtendedControlFlow()) {
        PushWhileStack();
        PushLocalVariables(copyvar, args);
    }

    CallStack.push_back(
        tCallStackData(StorageName, labelname, CurLine - labelline,
                       curline_content, LineBuffer, CurPos, LineBufferUsing,
                       MacroArgStackBase, MacroArgStackDepth, ExcludeLevelStack,
                       ExcludeLevel, IfLevelExecutedStack, IfLevel,
                       HasExtendedControlFlow() ? WhileStack.size() : 0,
                       HasExtendedControlFlow() ? GetLocalVariablesCount() : 0));
    MacroArgStackBase = MacroArgStackDepth;
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::PopCallStack(const ttstr &storage, const ttstr &label) {
    // pop call stack information
    if(CallStack.size() == 0)
        TVPThrowExceptionMessage(TVPKAGCallStackUnderflow);

    // pop macro argument information
    tCallStackData &data = CallStack.back();
    MacroArgStackBase =
        data.MacroArgStackDepth; // later reset to MacroArgStackBase
    PopMacroArgsTo(data.MacroArgStackDepth);

    if(HasExtendedControlFlow()) {
        PopLocalVariablesBeforeTheLatestCallStack();
        ClearWhileStackToTheLatestCallStack();
    }

    // goto label or previous position
    if(!storage.IsEmpty() || !label.IsEmpty()) {
        // return to specified position
        GoToStorageAndLabel(storage, label);
    } else {
        // return to previous calling position
        LoadScenario(data.Storage);
        if(!data.Label.IsEmpty())
            GoToLabel(data.Label);
        CurLine += data.Offset;
        if(CurLine > LineCount)
            TVPThrowExceptionMessage(TVPKAGReturnLostSync);
        /* CurLine == LineCount is OK (at end of file) */
        if(CurLine < LineCount)
            if(data.OrgLineStr !=
               Lines[CurLine].Start) // check original line information
                TVPThrowExceptionMessage(TVPKAGReturnLostSync);
        if(data.LineBufferUsing) {
            LineBuffer = data.LineBuffer;
            CurLineStr = LineBuffer.c_str();
            LineBufferUsing = true;
        } else {
            if(CurLine < LineCount) {
                CurLineStr = Lines[CurLine].Start;
                LineBufferUsing = false;
            }
        }
        CurPos = data.Pos;

        ExcludeLevelStack = data.ExcludeLevelStack;
        ExcludeLevel = data.ExcludeLevel;
        IfLevelExecutedStack = data.IfLevelExecutedStack;
        IfLevel = data.IfLevel;

        if(DebugLevel >= tkdlSimple) {
            ttstr label;
            if(data.Label.IsEmpty())
                label = TJS_W("(start)");
            else
                label = data.Label;
            TVPAddLog(StorageShortName + TJS_W(" : returned to : ") + label +
                      TJS_W(" line offset ") + ttstr(data.Offset));
        }
    }

    // reset MacroArgStackBase
    MacroArgStackBase = data.MacroArgStackBase;

    // pop casll stack
    CallStack.pop_back();

    if(HasExtendedControlFlow()) {
        PopWhileStack(false);
        PopLocalVariables();
        if(!storage.IsEmpty() || !label.IsEmpty())
            BreakConditionAndMacro();
    }

    // call function back
    if(Owner) {
        static ttstr onAfterReturn_name(TJS_W("onAfterReturn"));
        Owner->FuncCall(0, onAfterReturn_name.c_str(),
                        onAfterReturn_name.GetHint(), nullptr, 0, nullptr,
                        Owner);
    }

    if(DebugLevel >= tkdlVerbose) {
        TVPAddLog(StorageShortName +
                  TJS_W(" : call stack depth after returning : ") +
                  ttstr((int)CallStack.size()));
    }
}

//---------------------------------------------------------------------------
void tTJSNI_KAGParser::ClearCallStack() {
    CallStack.clear();
    PopMacroArgsTo(MacroArgStackBase = 0); // macro arguments are also cleared
    if(HasExtendedControlFlow()) {
        ClearWhileStack();
        ResetLocalVariables();
    }
}

//---------------------------------------------------------------------------
// Keep attribute names in write order alongside the current tag dictionary.
void tTJSNI_KAGParser::TagListClearItems() {
    TagListClear->FuncCall(0, nullptr, nullptr, nullptr, 0, nullptr, TagList);
}

void tTJSNI_KAGParser::TagListAddName(const ttstr &name) {
    tTJSVariant nameval(name);
    tTJSVariant *args[1] = { &nameval };
    ArrayPush->FuncCall(0, nullptr, nullptr, nullptr, 1, args, TagList);
}

void tTJSNI_KAGParser::AttachTagList() {
    // taglist is part of the Ex / Exb return contract. Base and Ext parsers
    // return the tag dictionary without this extra enumerable member.
    if(!ReturnsTagList())
        return;

    static ttstr __taglist_name(TJSMapGlobalStringMap(TJS_W("taglist")));
    tTJSVariant tlval(TagList, TagList);
    DicObj->PropSetByVS(TJS_MEMBERENSURE,
                        __taglist_name.AsVariantStringNoAddRef(), &tlval,
                        DicObj);
}

//---------------------------------------------------------------------------
bool tTJSNI_KAGParser::ProcessAttribute(bool &condition, tTJSVariant &output,
                                       const ttstr &name, const ttstr &value,
                                       bool entity, bool macroarg,
                                       bool allowParamMacro) {
    tTJSVariant macro;
    if(allowParamMacro &&
       TJS_SUCCEEDED(ParamMacros->PropGet(0, name.c_str(), nullptr, &macro,
                                          ParamMacros)) &&
       macro.Type() == tvtObject) {
        tTJSVariantClosure pairs = macro.AsObjectClosureNoAddRef();
        tTJSVariant expanded;
        pairs.PropGet(0, TJS_W("count"), nullptr, &expanded, nullptr);
        tjs_int count = expanded;
        for(tjs_int i = 0; i < count; i += 2) {
            tTJSVariant key;
            tTJSVariant val;
            pairs.PropGetByNum(0, i, &key, nullptr);
            pairs.PropGetByNum(0, i + 1, &val, nullptr);
            ttstr expandedName(key);
            ttstr expandedValue(val);
            bool expandedEntity = false;
            bool expandedMacroarg = false;
            if(expandedValue.c_str()[0] == TJS_W('%')) {
                expandedValue = ttstr(expandedValue.c_str() + 1);
                expandedMacroarg = true;
            } else if(expandedValue.c_str()[0] == TJS_W('&')) {
                expandedValue = ttstr(expandedValue.c_str() + 1);
                expandedEntity = true;
            }
            if(ProcessAttribute(condition, expanded, expandedName,
                                expandedValue, expandedEntity,
                                expandedMacroarg,
                                /*allowParamMacro=*/false)) {
                DicObj->PropSetByVS(TJS_MEMBERENSURE,
                                    expandedName.AsVariantStringNoAddRef(),
                                    &expanded, DicObj);
                TagListAddName(expandedName);
            }
        }
        return false;
    }

    if(entity) {
        TVPExecuteExpression(value, Owner, &output);
        if(output.Type() != tvtVoid)
            output.ToString();
    } else if(macroarg) {
        iTJSDispatch2 *args = GetMacroTopNoAddRef();
        if(args) {
            const tjs_char *separator = TJS_strchr(
                const_cast<tjs_char *>(value.c_str()), TJS_W('|'));
            if(separator) {
                ttstr argname(value.c_str(), separator - value.c_str());
                args->PropGet(0, argname.c_str(), nullptr, &output, args);
                if(output.Type() == tvtVoid)
                    output = ttstr(separator + 1);
            } else {
                args->PropGet(0, value.c_str(), nullptr, &output, args);
            }
        } else {
            output = value;
        }
    } else {
        output = value;
    }

    if(name == TJS_W("cond")) {
        tTJSVariant val;
        TVPExecuteExpression(ttstr(output), Owner, &val);
        condition = val.operator bool();
        const std::string condNote =
            std::string("expr=") +
            TVPKAGTraceSanitize(ttstr(output).AsStdString());
        TVPKAGTraceTag(condition ? "kag.cond.true" : "kag.cond.false", this,
                       StorageName, CurLabel, CurLine, CurPos, TagLine, DicObj,
                       condNote.c_str());
        return false;
    }
    return true;
}

//---------------------------------------------------------------------------
iTJSDispatch2 *tTJSNI_KAGParser::_GetNextTag() {
// get next tag and return information dictionary object.
// return nullptr if the tag not found.
// normal characters are interpreted as a "ch" tag.
// CR code is interpreted as a "r" tag.
// returned tag's line number is stored to TagLine.
// tag paremeters are stored into return value.
// tag name is also stored into return value, naemd "__tag".

// pretty a nasty code.
parse_start:

    if(CurLine >= LineCount) {
        TVPKAGTraceScenario("kag.getNext.null", this, StorageName, CurLabel,
                            CurLine, CurPos, {}, {}, "curline>=linecount");
        return nullptr;
    }
    if(!Lines) {
        TVPKAGTraceScenario("kag.getNext.null", this, StorageName, CurLabel,
                            CurLine, CurPos, {}, {}, "lines=null");
        return nullptr;
    }

    static ttstr __tag_name(TJSMapGlobalStringMap(TJS_W("tagname")));
    static ttstr __eol_name(TJSMapGlobalStringMap(TJS_W("eol")));
    static ttstr __storage_name(TJSMapGlobalStringMap(TJS_W("storage")));
    static ttstr __target_name(TJSMapGlobalStringMap(TJS_W("target")));
    static ttstr __exp_name(TJSMapGlobalStringMap(TJS_W("exp")));
    static ttstr __escape_name(TJSMapGlobalStringMap(TJS_W("escape")));

    while(true) {
        DicClear->FuncCall(0, nullptr, nullptr, nullptr, 0, nullptr, DicObj);
        // clear dictionary object
        TagListClearItems(); // libkrkr2.so clears parser+24 alongside DicObj

        if(Interrupted) {
            // interrupt current parsing
            // return as "interrupted" tag
            static tTJSVariant r_val(TJS_W("interrupt"));
            DicObj->PropSetByVS(TJS_MEMBERENSURE,
                                __tag_name.AsVariantStringNoAddRef(), &r_val,
                                DicObj);
            TagListAddName(__tag_name);
            Interrupted = false;
            AttachTagList();
            DicObj->AddRef();
            TVPKAGTraceTag("kag.tag.return", this, StorageName, CurLabel,
                           CurLine, CurPos, TagLine, DicObj, "interrupt");
            return DicObj;
        }

        if(CurLine >= LineCount)
            break; // all of scenario was decoded

        tjs_int tagstartpos = CurPos;

        if(!LineBufferUsing && CurPos == 0)
            if(!SkipCommentOrLabel())
                return nullptr;

        if(!IgnoreCR) {
            if((CurLineStr[CurPos] == TJS_W('\\') &&
                CurLineStr[CurPos + 1] == 0) ||
               (CurLineStr[CurPos] == 0 && CurPos >= 3 &&
                CurLineStr[CurPos - 3] == TJS_W('[') &&
                CurLineStr[CurPos - 2] ==
                    TJS_W('p') && // for line ending with [p]
                CurLineStr[CurPos - 1] == TJS_W(']'))) {
                // line ended with '\\'
                CurLine++;
                CurPos = 0;
                LineBufferUsing = false;
                continue;
            }

            if(CurLineStr[CurPos] == 0) {
                // line ended ...
                TagLine = CurLine;
                static tTJSVariant r_val(TJS_W("r"));
                static tTJSVariant true_val(TJS_W("true"));
                DicObj->PropSetByVS(TJS_MEMBERENSURE,
                                    __tag_name.AsVariantStringNoAddRef(),
                                    &r_val, DicObj);
                DicObj->PropSetByVS(TJS_MEMBERENSURE,
                                    __eol_name.AsVariantStringNoAddRef(),
                                    &true_val, DicObj);
                TagListAddName(__tag_name);
                TagListAddName(__eol_name);
                if(RecordingMacro)
                    RecordingMacroStr += TJS_W("[r eol=true]");
                CurLine++;
                CurPos = 0;
                LineBufferUsing = false;
                if(!RecordingMacro && ExcludeLevel == -1) {
                    AttachTagList();
                    DicObj->AddRef();
                    TVPKAGTraceTag("kag.tag.return", this, StorageName,
                                   CurLabel, CurLine, CurPos, TagLine, DicObj,
                                   "line-end");
                    return DicObj;
                }
                continue;
            }
        }

        tjs_char ldelim; // last delimiter

        if(!LineBufferUsing && CurPos == 0 && CurLineStr[0] == TJS_W('@')) {
            // line command mode
            ldelim = 0; // tag last delimiter is a nullptr terminater
        } else {
            if(CurLineStr[CurPos] != TJS_W('[') ||
               CurLineStr[CurPos] == TJS_W('[') &&
                   CurLineStr[CurPos + 1] == TJS_W('[')) {
                // normal character
                tjs_char ch = CurLineStr[CurPos];
                TagLine = CurLine;

                if(ch == 0) {
                    // line ended
                    CurLine++;
                    CurPos = 0;
                    LineBufferUsing = false;
                    continue;
                } else if(ch == TJS_W('\t')) {
                    CurPos++;
                    continue;
                } else if(ch != TJS_W('\n')) {
                    static tTJSVariant tag_val(TJS_W("ch"));
                    DicObj->PropSetByVS(TJS_MEMBERENSURE,
                                        __tag_name.AsVariantStringNoAddRef(),
                                        &tag_val, DicObj);
                    tTJSVariant ch_val(ttstr(CurLineStr + CurPos, 1));
                    static ttstr text_name(
                        TJSMapGlobalStringMap(TJS_W("text")));
                    DicObj->PropSetByVS(TJS_MEMBERENSURE,
                                        text_name.AsVariantStringNoAddRef(),
                                        &ch_val, DicObj);
                    TagListAddName(__tag_name);
                    TagListAddName(text_name);

                    if(RecordingMacro) {
                        if(ch == TJS_W('['))
                            RecordingMacroStr += TJS_W("[[");
                        else
                            RecordingMacroStr += ch;
                    }
                } else {
                    // \n  ( reline )
                    static tTJSVariant r_val(TJS_W("r"));
                    DicObj->PropSetByVS(TJS_MEMBERENSURE,
                                        __tag_name.AsVariantStringNoAddRef(),
                                        &r_val, DicObj);
                    TagListAddName(__tag_name);
                    if(RecordingMacro)
                        RecordingMacroStr += TJS_W("[r]");
                }

                if(CurLineStr[CurPos] == TJS_W('['))
                    CurPos++;
                CurPos++;

                if(!RecordingMacro && ExcludeLevel == -1) {
                    AttachTagList();
                    DicObj->AddRef();
                    TVPKAGTraceTag("kag.tag.return", this, StorageName,
                                   CurLabel, CurLine, CurPos, TagLine, DicObj,
                                   "char-or-r");
                    return DicObj;
                }
                continue;
            }

            ldelim = TJS_W(']');
        }

        // a tag
        bool condition = true;
        TagLine = CurLine;
        tjs_int tagstart = CurPos;
        CurPos++;

        if(CurLineStr[CurPos] == 0)
            TVPThrowExceptionMessage(TVPKAGSyntaxError);

        // tag name
        while(TVPIsWS(CurLineStr[CurPos]))
            CurPos++;
        if(CurLineStr[CurPos] == 0)
            TVPThrowExceptionMessage(TVPKAGSyntaxError);
        const tjs_char *tagnamestart = CurLineStr + CurPos;
        while(CurLineStr[CurPos] && !TVPIsWS(CurLineStr[CurPos]) &&
              CurLineStr[CurPos] != ldelim)
            CurPos++;

        if(tagnamestart == CurLineStr + CurPos)
            TVPThrowExceptionMessage(TVPKAGSyntaxError);

        ttstr tagname(tagnamestart, CurLineStr + CurPos - tagnamestart);
        tagname.ToLowerCase();
        {

            tTJSVariant tag_val(tagname);
            DicObj->PropSetByVS(TJS_MEMBERENSURE,
                                __tag_name.AsVariantStringNoAddRef(), &tag_val,
                                DicObj);
            TagListAddName(__tag_name);
        }

        // check special control tags
        enum tSpecialTags {
            tag_other,
            tag_if,
            tag_else,
            tag_elsif,
            tag_ignore,
            tag_endif,
            tag_endignore,
            tag_emb,
            tag_macro,
            tag_endmacro,
            tag_macropop,
            tag_erasemacro,
            tag_jump,
            tag_call,
            tag_return,
            tag_pmacro,
            tag_erasepmacro,
            tag_while,
            tag_endwhile,
            tag_break,
            tag_continue
        } tagkind;
        static bool tag_checker_init = false;
        static tTJSHashTable<ttstr, tjs_int> special_tags_hash;
        if(!tag_checker_init) {
            tag_checker_init = true;
            special_tags_hash.Add(ttstr(TJS_W("if")), (tjs_int)tag_if);
            special_tags_hash.Add(ttstr(TJS_W("ignore")), (tjs_int)tag_ignore);
            special_tags_hash.Add(ttstr(TJS_W("endif")), (tjs_int)tag_endif);
            special_tags_hash.Add(ttstr(TJS_W("endignore")),
                                  (tjs_int)tag_endignore);
            special_tags_hash.Add(ttstr(TJS_W("else")), (tjs_int)tag_else);
            special_tags_hash.Add(ttstr(TJS_W("elsif")), (tjs_int)tag_elsif);
            special_tags_hash.Add(ttstr(TJS_W("emb")), (tjs_int)tag_emb);
            special_tags_hash.Add(ttstr(TJS_W("macro")), (tjs_int)tag_macro);
            special_tags_hash.Add(ttstr(TJS_W("endmacro")),
                                  (tjs_int)tag_endmacro);
            special_tags_hash.Add(ttstr(TJS_W("macropop")),
                                  (tjs_int)tag_macropop);
            special_tags_hash.Add(ttstr(TJS_W("erasemacro")),
                                  (tjs_int)tag_erasemacro);
            special_tags_hash.Add(ttstr(TJS_W("jump")), (tjs_int)tag_jump);
            special_tags_hash.Add(ttstr(TJS_W("call")), (tjs_int)tag_call);
            special_tags_hash.Add(ttstr(TJS_W("return")), (tjs_int)tag_return);
            special_tags_hash.Add(ttstr(TJS_W("pmacro")), (tjs_int)tag_pmacro);
            special_tags_hash.Add(ttstr(TJS_W("erasepmacro")),
                                  (tjs_int)tag_erasepmacro);
            special_tags_hash.Add(ttstr(TJS_W("while")), (tjs_int)tag_while);
            special_tags_hash.Add(ttstr(TJS_W("endwhile")),
                                  (tjs_int)tag_endwhile);
            special_tags_hash.Add(ttstr(TJS_W("break")), (tjs_int)tag_break);
            special_tags_hash.Add(ttstr(TJS_W("continue")),
                                  (tjs_int)tag_continue);
        }

        tjs_int *tag = special_tags_hash.Find(tagname);
        if(ProcessSpecialTags)
            tagkind = tag ? (tSpecialTags)*tag : tag_other;
        else
            tagkind = tag_other;
        if(!HasExtendedControlFlow() && tagkind >= tag_while &&
           tagkind <= tag_continue)
            tagkind = tag_other;

        if(tagkind == tag_macro)
            RecordingMacroName.Clear();

#define TVP_KAG_STEP_NEXT                                                      \
    if(ldelim == 0) {                                                          \
        CurLine++;                                                             \
        CurPos = 0;                                                            \
        LineBufferUsing = false;                                               \
    } else {                                                                   \
        CurPos++;                                                              \
    }

        // tag attributes
        tjs_int multiLineChunkIndex = 0;
        while(true) {
            while(TVPIsWS(CurLineStr[CurPos]))
                CurPos++;

            // KAGParserEx / ExtKAGParser multi-line tag continuation:
            // whitespace-separated trailing '\' followed by leading ';' on next line.
            if(MultiLineTagEnabled && !LineBufferUsing &&
               CurLineStr[CurPos] == TJS_W('\\')) {
                tjs_int look = CurPos + 1;
                while(TVPIsWS(CurLineStr[look]))
                    look++;
                if(CurLineStr[look] == 0) {
                    if(RecordingMacro) {
                        if(ldelim != 0) {
                            RecordingMacroStr += ttstr(CurLineStr + tagstart,
                                                       CurPos - tagstart);
                        } else if(multiLineChunkIndex == 0) {
                            if(CurPos - tagstart >= 1) {
                                RecordingMacroStr += TJS_W("[") +
                                    ttstr(CurLineStr + tagstart + 1,
                                          CurPos - tagstart - 1);
                            }
                        } else if(CurPos > tagstart) {
                            RecordingMacroStr += ttstr(CurLineStr + tagstart,
                                                       CurPos - tagstart);
                        }
                    }
                    CurLine++;
                    if(CurLine >= LineCount)
                        TVPThrowExceptionMessage(TVPKAGSyntaxError);
                    CurLineStr = Lines[CurLine].Start;
                    if(CurLineStr[0] != TJS_W(';'))
                        TVPThrowExceptionMessage(TVPKAGSyntaxError);
                    CurPos = 1;
                    tagstart = 1;
                    multiLineChunkIndex++;
                    continue;
                }
            }

            if(CurLineStr[CurPos] == ldelim) {
                // tag ended

                bool ismacro = false;
                ttstr macrocontent;

                if(condition && ExcludeLevel == -1) {
                    if(tagkind == tag_endmacro) {
                        // macro recording ended
                        // endmacro
                        if(!RecordingMacro)
                            TVPThrowExceptionMessage(TVPKAGSyntaxError);
                        RecordingMacro = false;
                        if(DebugLevel >= tkdlVerbose) {
                            TVPAddLog(TJS_W("macro : ") + RecordingMacroName +
                                      TJS_W(" : ") + RecordingMacroStr);
                        }

                        RecordingMacroStr += TJS_W("[macropop]");
                        // ensure macro arguments are to be popped

                        // register macro
                        tTJSVariant macrocontent(RecordingMacroStr);
                        Macros->PropSet(TJS_MEMBERENSURE,
                                        RecordingMacroName.c_str(), nullptr,
                                        &macrocontent, Macros);
                    }

                    // record macro
                    if(RecordingMacro) {
                        if(ldelim != 0) {
                            // normal tag
                            RecordingMacroStr += ttstr(CurLineStr + tagstart,
                                                       CurPos - tagstart + 1);
                        } else if(multiLineChunkIndex > 0) {
                            // final continuation line of an @-command
                            RecordingMacroStr += ttstr(CurLineStr + tagstart,
                                                       CurPos - tagstart) +
                                TJS_W("]");
                        } else {
                            // line command
                            if(CurPos - tagstart >= 1) {
                                RecordingMacroStr += TJS_W("[") +
                                    ttstr(CurLineStr + tagstart + 1,
                                          CurPos - tagstart - 1) +
                                    TJS_W("]");
                            }
                        }

                        TVP_KAG_STEP_NEXT;

                        break; // break
                    }

                    // is macro ?
                    tTJSVariant macroval;
                    ismacro = TJS_SUCCEEDED(Macros->PropGet(
                        0, tagname.c_str(), nullptr, &macroval, Macros));
                    if(ismacro)
                        ismacro = macroval.Type() != tvtVoid;
                    if(ismacro)
                        macrocontent = ttstr(macroval);
                }

                // tag-specific processing
                if(tagkind == tag_other && !ismacro) {
                    // not a control tag

                    TVP_KAG_STEP_NEXT;

                    if(condition && ExcludeLevel == -1) {
                        AttachTagList();
                        DicObj->AddRef();
                        TVPKAGTraceTag("kag.tag.return", this, StorageName,
                                       CurLabel, CurLine, CurPos, TagLine,
                                       DicObj, "normal");
                        return DicObj;
                    }

                    TVPKAGTraceTag("kag.tag.suppressed", this, StorageName,
                                   CurLabel, CurLine, CurPos, TagLine, DicObj,
                                   !condition ? "condition=false"
                                              : "exclude-level");
                    break;
                }

                // if/ignore
                if(tagkind == tag_if || tagkind == tag_ignore) {
                    IfLevel++;
                    IfLevelExecutedStack.push_back(false);
                    ExcludeLevelStack.push_back(ExcludeLevel);

                    if(ExcludeLevel == -1) {
                        tTJSVariant val;
                        ttstr exp;
                        DicObj->PropGet(0, __exp_name.c_str(),
                                        __exp_name.GetHint(), &val, DicObj);
                        exp = val;
                        if(exp == TJS_W(""))
                            TVPThrowExceptionMessage(TVPKAGSyntaxError);
                        TVPExecuteExpression(exp, Owner, &val);

                        bool cond = val.operator bool();
                        if(tagkind == tag_ignore)
                            cond = !cond;

                        IfLevelExecutedStack.back() = cond;
                        if(!cond) {
                            ExcludeLevel = IfLevel;
                        }
                    }
                }

                // elsif
                if(tagkind == tag_elsif) {
                    if(IfLevelExecutedStack.empty()) {
                        // no preceded if/ignore tag.
                        // should throw an exception?
                    } else if(IfLevelExecutedStack.back()) {
                        ExcludeLevel = IfLevel;
                    } else if(IfLevel == ExcludeLevel) {
                        tTJSVariant val;
                        ttstr exp;
                        DicObj->PropGet(0, __exp_name.c_str(),
                                        __exp_name.GetHint(), &val, DicObj);
                        exp = val;
                        // const std::string s = exp.AsStdString();
                        if(exp == TJS_W(""))
                            TVPThrowExceptionMessage(TVPKAGSyntaxError);
                        TVPExecuteExpression(exp, Owner, &val);

                        bool cond = val.operator bool();
                        if(cond) {
                            IfLevelExecutedStack.back() = true;
                            ExcludeLevel = -1;
                        }
                    }
                }

                // else
                if(tagkind == tag_else) {
                    if(IfLevelExecutedStack.empty()) {
                        // no preceded if/ignore tag.
                        // should throw an exception?
                    } else if(IfLevelExecutedStack.back()) {
                        ExcludeLevel = IfLevel;
                    } else if(IfLevel == ExcludeLevel) {
                        IfLevelExecutedStack.back() = true;
                        ExcludeLevel = -1;
                    }
                }

                // endif/endignore
                if(tagkind == tag_endif || tagkind == tag_endignore) {
                    // endif
                    if(!ExcludeLevelStack.empty()) {
                        ExcludeLevel = ExcludeLevelStack.back();
                        ExcludeLevelStack.pop_back();
                    }
                    if(!IfLevelExecutedStack.empty())
                        IfLevelExecutedStack.pop_back();

                    IfLevel--;
                    if(IfLevel < 0)
                        IfLevel = 0;

                    TVP_KAG_STEP_NEXT;

                    break; // break
                }

                if(tagkind == tag_while) {
                    // The saved entry is after the opener.  Native scanning
                    // has already consumed ']' and advances @while here.
                    TVP_KAG_STEP_NEXT;
                    PushWhileStack();
                    ++IfLevel;
                    if(ExcludeLevel == -1) {
                        tTJSVariant val, result;
                        DicObj->PropGet(0, TJS_W("init"), nullptr, &val,
                                        DicObj);
                        ttstr init(val);
                        if(!init.IsEmpty())
                            TVPExecuteExpression(init, nullptr, &result);
                        val.Clear();
                        DicObj->PropGet(0, __exp_name.c_str(),
                                        __exp_name.GetHint(), &val, DicObj);
                        WhileLevelExp = val;
                        if(WhileLevelExp.IsEmpty())
                            TVPThrowExceptionMessage(TVPKAGSyntaxError);
                        val.Clear();
                        DicObj->PropGet(0, TJS_W("each"), nullptr, &val,
                                        DicObj);
                        WhileLevelEach = val;
                        TVPExecuteExpression(WhileLevelExp, nullptr, &result);
                        if(!result.operator bool())
                            ExcludeLevel = IfLevel;
                    }
                    break;
                }

                if(tagkind == tag_endwhile) {
                    if(ldelim != 0)
                        ++CurPos;
                    CheckWhileStack();
                    bool repeat = false;
                    if(ExcludeLevel == -1) {
                        tTJSVariant result;
                        TVPExecuteExpression(WhileLevelEach, nullptr,
                                             &result);
                        TVPExecuteExpression(WhileLevelExp, nullptr,
                                             &result);
                        repeat = result.operator bool();
                    }
                    WhileStackControlForEndwhile(repeat);
                    if(!repeat && ldelim == 0) {
                        ++CurLine;
                        CurPos = 0;
                        LineBufferUsing = false;
                    }
                    break;
                }

                if(condition && ExcludeLevel == -1) {
                    if(tagkind == tag_break || tagkind == tag_continue) {
                        if(ldelim != 0)
                            ++CurPos;
                        CheckWhileStack();
                        WhileStackControlForEndwhile(true);
                        if(tagkind == tag_break) {
                            ExcludeLevel = IfLevel;
                        } else {
                            tTJSVariant result;
                            TVPExecuteExpression(WhileLevelEach, nullptr,
                                                 &result);
                            TVPExecuteExpression(WhileLevelExp, nullptr,
                                                 &result);
                            if(!result.operator bool())
                                ExcludeLevel = IfLevel;
                        }
                        break;
                    }

                    if(tagkind == tag_emb ||
                       (ismacro && tagkind == tag_other)) {
                        // embed string
                        // insert string to current position
                        if(ldelim != 0)
                            CurPos++;

                        if(!ismacro) {
                            // execute expression
                            tTJSVariant val;
                            ttstr exp;
                            DicObj->PropGet(0, __exp_name.c_str(),
                                            __exp_name.GetHint(), &val, DicObj);
                            exp = val;
                            if(exp == TJS_W(""))
                                TVPThrowExceptionMessage(TVPKAGSyntaxError);
                            TVPExecuteExpression(exp, Owner, &val);
                            exp = val;

                            DicObj->PropGet(0, __escape_name.c_str(),
                                            __escape_name.GetHint(), &val,
                                            DicObj);
                            const bool escape = val.Type() == tvtVoid
                                ? true : val.operator bool();

                            // count '['
                            const tjs_char *p = exp.c_str();
                            tjs_int r_count = 0;
                            while(*p) {
                                if(escape && *p == TJS_W('['))
                                    r_count++;
                                p++;
                                r_count++;
                            }

                            tjs_int curposlen = TJS_strlen(CurLineStr + CurPos);
                            tjs_int finallen =
                                r_count + tagstartpos + curposlen;

                            if(ldelim == 0 && !IgnoreCR)
                                finallen++;

                            ttstr newbuf;

                            tjs_char *d = newbuf.AllocBuffer(finallen + 1);

                            TJS_strncpy_s(d, finallen + 1, CurLineStr,
                                          tagstartpos);
                            d += tagstartpos;

                            // escape '['
                            p = exp.c_str();
                            while(*p) {
                                if(escape && *p == TJS_W('[')) {
                                    *d = TJS_W('[');
                                    d++;
                                    *d = TJS_W('[');
                                    d++;
                                } else {
                                    *d = *p;
                                    d++;
                                }
                                p++;
                            }

                            TJS_strcpy(d, CurLineStr + CurPos);

                            if(ldelim == 0 && !IgnoreCR) {
                                d += curposlen;
                                *d = TJS_W('\\');
                                d++;
                                *d = 0;
                            }

                            newbuf.FixLen();
                            LineBuffer = newbuf;
                        } else {
                            tjs_int maclen = macrocontent.GetLen();
                            tjs_int curposlen = TJS_strlen(CurLineStr + CurPos);
                            tjs_int finallen = tagstartpos + maclen + curposlen;

                            if(ldelim == 0 && !IgnoreCR)
                                finallen++;

                            ttstr newbuf;
                            tjs_char *d = newbuf.AllocBuffer(finallen + 1);

                            TJS_strncpy_s(d, finallen + 1, CurLineStr,
                                          tagstartpos);
                            d += tagstartpos;
                            TJS_strcpy(d, macrocontent.c_str());
                            d += maclen;
                            TJS_strcpy(d, CurLineStr + CurPos);

                            if(ldelim == 0 && !IgnoreCR) {
                                d += curposlen;
                                *d = TJS_W('\\');
                                d++;
                                *d = 0;
                            }

                            newbuf.FixLen();
                            LineBuffer = newbuf;
                        }

                        CurLineStr = LineBuffer.c_str();
                        CurPos = tagstartpos;

                        LineBufferUsing = true;

                        // push macro arguments (libkrkr2.so sub_561F3C
                        // @0x5666c0 push 源 = {DicObj@+16, TagList@+24})
                        if(ismacro)
                            PushMacroArgs(DicObj, TagList);

                        break;
                    } else if(tagkind == tag_jump) {
                        // jump tag
                        ttstr attrib_storage;
                        ttstr attrib_target;
                        tTJSVariant val;
                        DicObj->PropGet(0, __storage_name.c_str(),
                                        __storage_name.GetHint(), &val, DicObj);
                        attrib_storage = val;
                        DicObj->PropGet(0, __target_name.c_str(),
                                        __target_name.GetHint(), &val, DicObj);
                        attrib_target = val;

                        // fire onJump event
                        bool process = true;
                        if(Owner) {
                            tTJSVariant param(DicObj, DicObj);
                            tTJSVariant *pparam = &param;
                            static ttstr event_name(
                                TJSMapGlobalStringMap(TJS_W("onJump")));
                            tTJSVariant res;
                            tjs_error er = Owner->FuncCall(
                                0, event_name.c_str(), event_name.GetHint(),
                                &res, 1, &pparam, Owner);
                            if(er == TJS_S_OK)
                                process = res.operator bool();
                        }

                        if(process) {
                            TVPKAGTraceTag("kag.control.jump", this,
                                           StorageName, CurLabel, CurLine,
                                           CurPos, TagLine, DicObj,
                                           "process=true");
                            GoToStorageAndLabel(attrib_storage, attrib_target);
                            goto parse_start; // re-start parsing
                        }
                        TVPKAGTraceTag("kag.control.jump", this, StorageName,
                                       CurLabel, CurLine, CurPos, TagLine,
                                       DicObj, "process=false");
                    } else if(tagkind == tag_call) {
                        // call tag
                        ttstr attrib_storage;
                        ttstr attrib_target;
                        tTJSVariant val;
                        DicObj->PropGet(0, __storage_name.c_str(),
                                        __storage_name.GetHint(), &val, DicObj);
                        attrib_storage = val;
                        DicObj->PropGet(0, __target_name.c_str(),
                                        __target_name.GetHint(), &val, DicObj);
                        attrib_target = val;

                        // fire onCall event
                        bool process = true;
                        if(Owner) {
                            tTJSVariant param(DicObj, DicObj);
                            tTJSVariant *pparam = &param;
                            static ttstr event_name(
                                TJSMapGlobalStringMap(TJS_W("onCall")));
                            tTJSVariant res;
                            tjs_error er = Owner->FuncCall(
                                0, event_name.c_str(), event_name.GetHint(),
                                &res, 1, &pparam, Owner);
                            if(er == TJS_S_OK)
                                process = res.operator bool();
                        }

                        if(process) {
                            TVPKAGTraceTag("kag.control.call", this,
                                           StorageName, CurLabel, CurLine,
                                           CurPos, TagLine, DicObj,
                                           "process=true");
                            TVP_KAG_STEP_NEXT;

                            if(HasExtendedControlFlow()) {
                                tTJSVariant copyvar;
                                DicObj->PropGet(0, TJS_W("copyvar"), nullptr,
                                                &copyvar, DicObj);
                                PushCallStack(copyvar, DicObj);
                            } else {
                                PushCallStack();
                            }
                            GoToStorageAndLabel(attrib_storage, attrib_target);
                            goto parse_start;
                        }
                        TVPKAGTraceTag("kag.control.call", this, StorageName,
                                       CurLabel, CurLine, CurPos, TagLine,
                                       DicObj, "process=false");
                    } else if(tagkind == tag_return) {
                        // return tag
                        ttstr attrib_storage;
                        ttstr attrib_target;
                        tTJSVariant val;
                        DicObj->PropGet(0, __storage_name.c_str(),
                                        __storage_name.GetHint(), &val, DicObj);
                        attrib_storage = val;
                        DicObj->PropGet(0, __target_name.c_str(),
                                        __target_name.GetHint(), &val, DicObj);
                        attrib_target = val;

                        // fire onReturn event
                        bool process = true;
                        if(Owner) {
                            tTJSVariant param(DicObj, DicObj);
                            tTJSVariant *pparam = &param;
                            static ttstr event_name(
                                TJSMapGlobalStringMap(TJS_W("onReturn")));
                            tTJSVariant res;
                            tjs_error er = Owner->FuncCall(
                                0, event_name.c_str(), event_name.GetHint(),
                                &res, 1, &pparam, Owner);
                            if(er == TJS_S_OK)
                                process = res.operator bool();
                        }

                        if(process) {
                            TVPKAGTraceTag("kag.control.return", this,
                                           StorageName, CurLabel, CurLine,
                                           CurPos, TagLine, DicObj,
                                           "process=true");
                            PopCallStack(attrib_storage, attrib_target);
                            goto parse_start;
                        }
                        TVPKAGTraceTag("kag.control.return", this,
                                       StorageName, CurLabel, CurLine, CurPos,
                                       TagLine, DicObj, "process=false");
                    } else {
                        if(tagkind == tag_macro) {
                            tTJSVariant val;
                            DicObj->PropGet(0, TJS_W("name"), 0, &val, DicObj);
                            RecordingMacroName = val;
                            RecordingMacroName.ToLowerCase();
                            if(RecordingMacroName == TJS_W(""))
                                TVPThrowExceptionMessage(TVPKAGSyntaxError);
                            // missing macro name
                            RecordingMacro = true; // start recording macro
                            RecordingMacroStr.Clear();
                        } else if(tagkind == tag_macropop) {
                            // pop macro arguments
                            PopMacroArgs();
                        } else if(tagkind == tag_erasemacro) {
                            tTJSVariant val;
                            DicObj->PropGet(0, TJS_W("name"), 0, &val, DicObj);
                            ttstr macroname = val;
                            if(TJS_FAILED(Macros->DeleteMember(
                                   0, macroname.c_str(), 0, Macros)))
                                TVPThrowExceptionMessage(TVPUnknownMacroName,
                                                         macroname);
                        } else if(tagkind == tag_pmacro) {
                            tTJSVariant val;
                            DicObj->PropGet(0, TJS_W("name"), nullptr, &val,
                                            DicObj);
                            ttstr macroname(val);
                            iTJSDispatch2 *pairs = TJSCreateArrayObject();
                            tjs_int count = TJSGetArrayElementCount(TagList);
                            for(tjs_int i = 0; i < count; i++) {
                                tTJSVariant key;
                                tTJSVariant value;
                                if(TJS_FAILED(TagList->PropGetByNum(
                                       0, i, &key, TagList)))
                                    continue;
                                ttstr name(key);
                                if(TJS_FAILED(DicObj->PropGet(
                                       0, name.c_str(), name.GetHint(), &value,
                                       DicObj)))
                                    continue;
                                if(name == TJS_W("name") ||
                                   name == TJS_W("tagname"))
                                    continue;
                                tTJSVariant *args[2] = { &key, &value };
                                ArrayPush->FuncCall(0, nullptr, nullptr,
                                                    nullptr, 2, args, pairs);
                            }
                            {
                                tTJSVariant definition(pairs, pairs);
                                ParamMacros->PropSet(
                                    TJS_MEMBERENSURE, macroname.c_str(),
                                    nullptr, &definition, ParamMacros);
                            }
                            pairs->Release();
                        } else if(tagkind == tag_erasepmacro) {
                            tTJSVariant val;
                            DicObj->PropGet(0, TJS_W("name"), nullptr, &val,
                                            DicObj);
                            ttstr macroname(val);
                            if(TJS_FAILED(ParamMacros->DeleteMember(
                                   0, macroname.c_str(), nullptr,
                                   ParamMacros)))
                                TVPThrowExceptionMessage(TVPUnknownMacroName,
                                                         macroname);
                        }
                    }
                }

                TVP_KAG_STEP_NEXT;
                break;
            }

            if(CurLineStr[CurPos] == 0)
                TVPThrowExceptionMessage(TVPKAGSyntaxError);

            // attrib name
            if(CurLineStr[CurPos] == TJS_W('*')) {
                // macro entity all
                if(!RecordingMacro) {
                    if(UsesDefaultMacroArgs()) {
                        iTJSDispatch2 *values = GetMacroTopNoAddRef();
                        if(values) {
                            tTJSVariant src(values, values);
                            tTJSVariant *psrc = &src;
                            DicAssign->FuncCall(0, nullptr, nullptr, nullptr, 1,
                                                &psrc, DicObj);
                        }
                        tTJSVariant tag_val(tagname);
                        DicObj->PropSetByVS(
                            TJS_MEMBERENSURE,
                            __tag_name.AsVariantStringNoAddRef(), &tag_val,
                            DicObj);
                    } else if(MacroArgStackDepth != 0) {
                        // Extended parsers forward the recorded names in order.
                        iTJSDispatch2 *values =
                            MacroArgs[MacroArgStackDepth - 1].first;
                        iTJSDispatch2 *names =
                            MacroArgs[MacroArgStackDepth - 1].second;

                        // count = names-array 成员数 (sub_98B034 @0x564096)
                        tTJSVariant cntval;
                        names->PropGet(0, TJS_W("count"), nullptr, &cntval,
                                       names);
                        tjs_int count = (tjs_int)cntval;

                        for(tjs_int idx = 0; idx < count; idx++) {
                            // key = names.PropGetByNum(idx) (@0x5640b0)
                            tTJSVariant nameval;
                            if(TJS_FAILED(names->PropGetByNum(
                                   0, idx, &nameval, names)))
                                continue;
                            ttstr name(nameval);

                            // skip "tagname" (@0x5641a8 wcscmp L"tagname")
                            if(name == TJS_W("tagname"))
                                continue;

                            // value = values.PropGet(key) (@0x5640cc)
                            tTJSVariant value;
                            values->PropGet(0, name.c_str(), nullptr, &value,
                                            values);

                            // DicObj.PropSetByVS(MEMBERENSURE,key,value)
                            // and cached Array.push(key) into TagList.
                            DicObj->PropSetByVS(
                                TJS_MEMBERENSURE,
                                nameval.AsStringNoAddRef(), &value, DicObj);
                            TagListAddName(name);
                        }
                    }
                }

                CurPos++;
                while(CurLineStr[CurPos] && TVPIsWS(CurLineStr[CurPos]))
                    CurPos++;
                continue;
            }

            const tjs_char *attribnamestart = CurLineStr + CurPos;
            while(CurLineStr[CurPos] && !TVPIsWS(CurLineStr[CurPos]) &&
                  CurLineStr[CurPos] != TJS_W('=') &&
                  CurLineStr[CurPos] != ldelim)
                CurPos++;

            const tjs_char *attribnameend = CurLineStr + CurPos;

            ttstr attribname(attribnamestart, attribnameend - attribnamestart);
            attribname.ToLowerCase();

            // =
            while(TVPIsWS(CurLineStr[CurPos]))
                CurPos++;

            bool entity = false;
            bool macroarg = false;
            bool valueOmitted = false;
            ttstr value;

            if(CurLineStr[CurPos] != TJS_W('=')) {
                // arrtibute value omitted
                value = TJS_W("true"); // always true
                valueOmitted = true;
            } else {
                if(CurLineStr[CurPos] == 0)
                    TVPThrowExceptionMessage(TVPKAGSyntaxError);
                CurPos++;
                if(CurLineStr[CurPos] == 0)
                    TVPThrowExceptionMessage(TVPKAGSyntaxError);
                while(CurLineStr[CurPos] && TVPIsWS(CurLineStr[CurPos]))
                    CurPos++;
                if(CurLineStr[CurPos] == 0)
                    TVPThrowExceptionMessage(TVPKAGSyntaxError);

                // attrib value
                tjs_char vdelim = 0; // value delimiter

                if(CurLineStr[CurPos] == TJS_W('&'))
                    entity = true, CurPos++;
                else if(CurLineStr[CurPos] == TJS_W('%'))
                    macroarg = true, CurPos++;

                if(CurLineStr[CurPos] == TJS_W('\"') ||
                   CurLineStr[CurPos] == TJS_W('\'')) {
                    vdelim = CurLineStr[CurPos];
                    CurPos++;
                }

                const tjs_char *valuestart = CurLineStr + CurPos;

                while(CurLineStr[CurPos] &&
                      (vdelim ? (CurLineStr[CurPos] != vdelim)
                              : (CurLineStr[CurPos] != ldelim &&
                                 !TVPIsWS(CurLineStr[CurPos])))) {
                    if(CurLineStr[CurPos] == TJS_W('`')) {
                        // escaped with '`'
                        CurPos++;
                        if(CurLineStr[CurPos] == 0)
                            TVPThrowExceptionMessage(TVPKAGSyntaxError);
                    }
                    CurPos++;
                }

                if(ldelim != 0 && CurLineStr[CurPos] == 0)
                    TVPThrowExceptionMessage(TVPKAGSyntaxError);
                const tjs_char *valueend = CurLineStr + CurPos;

                if(vdelim)
                    CurPos++;

                // unescape ` character of value
                value = ttstr(valuestart, valueend - valuestart);
                if(valueend != valuestart) {
                    // value has at least one character
                    tjs_char *vp = value.Independ();
                    tjs_char *wvp = vp;

                    if(!entity && *vp == TJS_W('&'))
                        entity = true, vp++;
                    if(!macroarg && *vp == TJS_W('%'))
                        macroarg = true, vp++;

                    while(*vp) {
                        if(*vp == TJS_W('`')) {
                            vp++;
                            if(!*vp)
                                break;
                        }
                        *wvp = *vp;
                        vp++;
                        wvp++;
                    }
                    *wvp = 0;
                    value.FixLen();
                }
            }

            // special attibute processing
            bool store = true;
            if((!RecordingMacro && ExcludeLevel == -1) ||
               tagkind == tag_elsif) {
                const bool allowParamMacro =
                    valueOmitted && tagkind != tag_erasepmacro;
                store = ProcessAttribute(condition, ValueVariant, attribname,
                                         value, entity, macroarg,
                                         allowParamMacro);
            }

            // store value into the dictionary object
            if(store) {
                DicObj->PropSetByVS(TJS_MEMBERENSURE,
                                    attribname.AsVariantStringNoAddRef(),
                                    &ValueVariant, DicObj);
                TagListAddName(attribname); // libkrkr2.so sub_561F3C @0x564280
            }
        }
    }

    return nullptr;
}

//---------------------------------------------------------------------------
iTJSDispatch2 *tTJSNI_KAGParser::GetNextTag() { return _GetNextTag(); }

//---------------------------------------------------------------------------
iTJSDispatch2 *tTJSNI_KAGParser::GetMacroTopNoAddRef() const {
    if(MacroArgStackDepth == 0)
        return nullptr;

    if(UsesDefaultMacroArgs())
        return DefaultMacroArgs[MacroArgStackDepth - 1];
    return MacroArgs[MacroArgStackDepth - 1].first;
}
//---------------------------------------------------------------------------

static iTJSNativeInstance *Create_NI_KAGParser() {
    return new tTJSNI_KAGParser();
}

namespace {
    class tTJSNI_KAGParserEx : public tTJSNI_KAGParser {
    protected:
        bool ReturnsTagList() const override { return true; }
    };

    class tTJSNI_KAGParserExb : public tTJSNI_KAGParser {
    public:
        tTJSNI_KAGParserExb() :
            tTJSNI_KAGParser(&TVPGetKAGParserExbMethodCache()) {}

    protected:
        bool ReturnsTagList() const override { return true; }
    };

    iTJSNativeInstance *Create_NI_KAGParserEx() {
        return new tTJSNI_KAGParserEx();
    }

    iTJSNativeInstance *Create_NI_KAGParserExb() {
        return new tTJSNI_KAGParserExb();
    }

    // ExtKAGParser has its own instance factory.  Sharing the existing parser
    // implementation does not alter instances created from the base class.
    class tTJSNI_ExtKAGParser : public tTJSNI_KAGParser {
    public:
        tTJSNI_ExtKAGParser() { InitializeExtendedControlFlow(); }
    protected:
        bool CanRecordInlineScript() const override { return true; }
        bool HasExtendedControlFlow() const override { return true; }
    };

    iTJSNativeInstance *Create_NI_ExtKAGParser() {
        return new tTJSNI_ExtKAGParser();
    }
}

//---------------------------------------------------------------------------
// tTJSNC_KAGParser : KAGParser TJS native class
//---------------------------------------------------------------------------
static iTJSDispatch2 *TVPCreateKAGParserClass(
    iTJSNativeInstance *(*createInstance)()) {
    tTJSNativeClassForPlugin *classobj =
        TJSCreateNativeClassForPlugin(TJS_W("KAGParser"), createInstance);
    // register native methods/properties
#undef TJS_NCM_REG_THIS
#define TJS_NCM_REG_THIS classobj

    TJS_BEGIN_NATIVE_MEMBERS(KAGParser)
    TJS_DECL_EMPTY_FINALIZE_METHOD
    //----------------------------------------------------------------------
    // constructor/methods
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_CONSTRUCTOR_DECL(/*var.name*/ _this,
                                      /*var.type*/ tTJSNI_KAGParser,
                                      /*TJS class name*/ KAGParser) {
        return TJS_S_OK;
    }
    TJS_END_NATIVE_CONSTRUCTOR_DECL(/*TJS class name*/ KAGParser)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ loadScenario) {
        TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                /*var. type*/ tTJSNI_KAGParser);
        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        _this->LoadScenario(*param[0]);
        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(/*func. name*/ loadScenario)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ goToLabel) {
        TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                /*var. type*/ tTJSNI_KAGParser);
        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        _this->GoToLabel(*param[0]);
        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(/*func. name*/ goToLabel)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ callLabel) {
        TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                /*var. type*/ tTJSNI_KAGParser);
        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        _this->CallLabel(*param[0]);
        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(/*func. name*/ callLabel)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ getNextTag) {
        TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                /*var. type*/ tTJSNI_KAGParser);
        //	if(numparams < 0) return TJS_E_BADPARAMCOUNT;
        iTJSDispatch2 *dsp = _this->GetNextTag();
        if(dsp == nullptr) {
            if(result)
                result->Clear(); // return void ( not nullptr )
        } else {
            if(result)
                *result = tTJSVariant(dsp, dsp);
            dsp->Release();
        }

        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(/*func. name*/ getNextTag)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ assign) {
        TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                /*var. type*/ tTJSNI_KAGParser);

        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;

        tTJSNI_KAGParser *src = nullptr;
        tTJSVariantClosure clo = param[0]->AsObjectClosureNoAddRef();
        if(clo.Object) {
            if(TJS_FAILED(clo.Object->NativeInstanceSupport(
                   TJS_NIS_GETINSTANCE, ClassID_KAGParser,
                   (iTJSNativeInstance **)&src)))
                TVPThrowExceptionMessage(TVPKAGSpecifyKAGParser);
        } else {
            TVPThrowExceptionMessage(TVPKAGSpecifyKAGParser);
        }

        _this->Assign(*src);

        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(/*func. name*/ assign)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ clear) {
        TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                /*var. type*/ tTJSNI_KAGParser);

        _this->Clear();

        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(/*func. name*/ clear)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ store) {
        TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                /*var. type*/ tTJSNI_KAGParser);

        iTJSDispatch2 *dsp = _this->Store();
        if(result)
            *result = tTJSVariant(dsp, dsp);
        dsp->Release();

        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(/*func. name*/ store)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ restore) {
        TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                /*var. type*/ tTJSNI_KAGParser);

        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        iTJSDispatch2 *dsp = param[0]->AsObjectNoAddRef();

        _this->Restore(dsp);

        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(/*func. name*/ restore)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ clearCallStack) {
        TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                /*var. type*/ tTJSNI_KAGParser);

        _this->ClearCallStack();

        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(/*func. name*/ clearCallStack)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ popMacroArgs) // undoc
    {
        TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                /*var. type*/ tTJSNI_KAGParser);

        _this->PopMacroArgs();

        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(/*func. name*/ popMacroArgs)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ interrupt) {
        TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                /*var. type*/ tTJSNI_KAGParser);

        _this->Interrupt();

        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(/*func. name*/ interrupt)
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_METHOD_DECL(/*func. name*/ resetInterrupt) {
        TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                                /*var. type*/ tTJSNI_KAGParser);

        _this->ResetInterrupt();

        return TJS_S_OK;
    }
    TJS_END_NATIVE_METHOD_DECL(/*func. name*/ resetInterrupt)
    //----------------------------------------------------------------------

    //---------------------------------------------------------------------------

    //----------------------------------------------------------------------
    // properties
    //----------------------------------------------------------------------
    TJS_BEGIN_NATIVE_PROP_DECL(curLine){
        TJS_BEGIN_NATIVE_PROP_GETTER{ TJS_GET_NATIVE_INSTANCE(
            /*var. name*/ _this, /*var. type*/ tTJSNI_KAGParser);
    *result = _this->GetCurLine();
    return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(curLine)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(curPos){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
*result = _this->GetCurPos();
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(curPos)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(curLineStr){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
*result = ttstr(_this->GetCurLineStr());
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(curLineStr)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(processSpecialTags){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
*result = (tjs_int)_this->GetProcessSpecialTags();
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_BEGIN_NATIVE_PROP_SETTER {
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
    _this->SetProcessSpecialTags(param->operator bool());
    return TJS_S_OK;
}
TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(processSpecialTags)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(ignoreCR){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
*result = (tjs_int)_this->GetIgnoreCR();
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_BEGIN_NATIVE_PROP_SETTER {
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
    _this->SetIgnoreCR(param->operator bool());
    return TJS_S_OK;
}
TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(ignoreCR)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(multiLineTagEnabled){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
*result = (tjs_int)_this->GetMultiLineTagEnabled();
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_BEGIN_NATIVE_PROP_SETTER {
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
    _this->SetMultiLineTagEnabled(param->operator bool());
    return TJS_S_OK;
}
TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(multiLineTagEnabled)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(debugLevel){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
*result = (tjs_int)_this->GetDebugLevel();
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_BEGIN_NATIVE_PROP_SETTER {
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
    _this->SetDebugLevel((tTVPKAGDebugLevel)(tjs_int)(*param));
    return TJS_S_OK;
}
TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(debugLevel)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(macros){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
iTJSDispatch2 *macros = _this->GetMacrosNoAddRef();
*result = tTJSVariant(macros, macros);
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(macros)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(paramMacros){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
iTJSDispatch2 *macros = _this->GetParamMacrosNoAddRef();
*result = tTJSVariant(macros, macros);
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(paramMacros)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(macroParams){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
iTJSDispatch2 *params = _this->GetMacroTopNoAddRef();
*result = tTJSVariant(params, params);
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(macroParams)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(mp){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
iTJSDispatch2 *params = _this->GetMacroTopNoAddRef();
*result = tTJSVariant(params, params);
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(mp)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(callStackDepth){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
*result = _this->GetCallStackDepth();
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(callStackDepth)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(curStorage){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
*result = _this->GetStorageName();
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_BEGIN_NATIVE_PROP_SETTER {
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
    _this->LoadScenario(*param);
    return TJS_S_OK;
}
TJS_END_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(curStorage)
//----------------------------------------------------------------------
TJS_BEGIN_NATIVE_PROP_DECL(curLabel){ TJS_BEGIN_NATIVE_PROP_GETTER{
    TJS_GET_NATIVE_INSTANCE(/*var. name*/ _this,
                            /*var. type*/ tTJSNI_KAGParser);
*result = _this->GetCurLabel();
return TJS_S_OK;
}
TJS_END_NATIVE_PROP_GETTER

TJS_DENY_NATIVE_PROP_SETTER
}
TJS_END_NATIVE_PROP_DECL(curLabel)
//---------------------------------------------------------------------------

//----------------------------------------------------------------------
TJS_END_NATIVE_MEMBERS

return classobj;
}

#undef TJS_NATIVE_CLASSID_NAME
//---------------------------------------------------------------------------
iTJSDispatch2 *TVPCreateNativeClass_KAGParser() {
    return TVPCreateKAGParserClass(Create_NI_KAGParser);
}

iTJSDispatch2 *TVPCreateNativeClass_KAGParserEx() {
    return TVPCreateKAGParserClass(Create_NI_KAGParserEx);
}

iTJSDispatch2 *TVPCreateNativeClass_KAGParserExb() {
    return TVPCreateKAGParserClass(Create_NI_KAGParserExb);
}

iTJSDispatch2 *TVPCreateNativeClass_ExtKAGParser() {
    return TVPCreateKAGParserClass(Create_NI_ExtKAGParser);
}
//---------------------------------------------------------------------------
