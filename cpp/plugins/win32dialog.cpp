
#include "ncbind.hpp"
#ifdef __EMSCRIPTEN__
#include "tjsDictionary.h"
#include <emscripten.h>
#endif

#define NCB_MODULE_NAME TJS_W("win32dialog.dll")

static void InitPlugin_WIN32Dialog() {
    TVPExecuteScript(TJS_W("class WIN32Dialog {") TJS_W(
        "	function messageBox(message, caption, type) {return "
        "!System.inform(message, caption, 2);}") TJS_W("}"));
#ifdef __EMSCRIPTEN__
    static const tjs_char styles[] =
#include "win32dialog_web_constants.inc"
        ;
    TVPExecuteScript(styles);
    // Portable dialog libraries bind these template types when defining their
    // classes, before any native window is requested. Keep the data model on
    // Web even though a Win32 HWND cannot be created in the browser.
    TVPExecuteScript(TJS_W(R"TJS(
WIN32Dialog.WIN32Dialog = function(target) { _eventTarget = target; };
WIN32Dialog.finalize = function() { _eventTarget = null; };
WIN32Dialog._eventTarget = null;
WIN32Dialog.modeless = false;
// Browser messageBox aligns with Win32 WIN32Dialog.messageBox(win, text, caption, type)
// while returning Win32 ID* result codes over the interactive Web confirm/alert bridge.
WIN32Dialog.messageBox = function(win, text, caption, type = 0) {
    if (typeof win == "String" && type === void) {
        type = caption === void ? 0 : caption;
        caption = text;
        text = win;
    }
    var msg = text === void || text === null ? "" : (string)text;
    var cap = caption === void || caption === null ? "" : (string)caption;
    var buttons = (+type) & WIN32Dialog.MB_TYPEMASK;
    if (buttons == WIN32Dialog.MB_OK) {
        System.inform(msg, cap);
        return WIN32Dialog.IDOK;
    }
    if (buttons == WIN32Dialog.MB_OKCANCEL) {
        return System.inform(msg, cap, 2) == 0 ? WIN32Dialog.IDOK : WIN32Dialog.IDCANCEL;
    }
    if (buttons == WIN32Dialog.MB_YESNO) {
        return System.inform(msg, cap, ["Yes", "No"]) == 0 ? WIN32Dialog.IDYES : WIN32Dialog.IDNO;
    }
    if (buttons == WIN32Dialog.MB_YESNOCANCEL) {
        return System.inform(msg, cap, ["Yes", "Cancel"]) == 0 ? WIN32Dialog.IDYES : WIN32Dialog.IDCANCEL;
    }
    if (buttons == WIN32Dialog.MB_RETRYCANCEL) {
        return System.inform(msg, cap, ["Retry", "Cancel"]) == 0 ? WIN32Dialog.IDRETRY : WIN32Dialog.IDCANCEL;
    }
    if (buttons == WIN32Dialog.MB_ABORTRETRYIGNORE) {
        return System.inform(msg, cap, ["Retry", "Abort"]) == 0 ? WIN32Dialog.IDRETRY : WIN32Dialog.IDABORT;
    }
    if (buttons == WIN32Dialog.MB_CANCELTRYCONTINUE) {
        return System.inform(msg, cap, ["Continue", "Cancel"]) == 0 ? WIN32Dialog.IDCONTINUE : WIN32Dialog.IDCANCEL;
    }
    System.inform(msg, cap);
    return WIN32Dialog.IDOK;
};
// No Windows common-control registration occurs on this platform.
WIN32Dialog.initCommonControlsEx = function(flags) { return false; };
class WIN32DialogHeader {
    var helpID = 0, exStyle = 0, style = 0, dlgItems = 0;
    var x = 0, y = 0, cx = 0, cy = 0;
    var menu = "", windowClass = "", title = "";
    var pointSize = 0, weight = 0, italic = 0, charset = 0, typeFace = "";
    function store(source) {
        var fields = [];
        fields.assign(source);
        for(var i = 0; i < fields.count; i += 2)
            this[fields[i]] = fields[i + 1];
    }
}
class WIN32DialogItems {
    var helpID = 0, exStyle = 0, style = 0, id = 0;
    var x = 0, y = 0, cx = 0, cy = 0;
    var windowClass = "", title = "";
    function store(source) {
        var fields = [];
        fields.assign(source);
        for(var i = 0; i < fields.count; i += 2)
            this[fields[i]] = fields[i + 1];
    }
}
WIN32Dialog.Header = WIN32DialogHeader;
WIN32Dialog.Items = WIN32DialogItems;
delete global.WIN32DialogHeader;
delete global.WIN32DialogItems;
)TJS"));
#endif
}

NCB_PRE_REGIST_CALLBACK(InitPlugin_WIN32Dialog);

#ifdef __EMSCRIPTEN__
EM_JS(int, TVPWebDialogSystemUnits, (), {
    // CSS caption is the browser's system dialog font. Measure its actual
    // layout instead of importing pixel constants from a Windows desktop.
    const sample = document.createElement('span');
    sample.style.cssText = 'all:initial;font:caption;position:fixed;left:-10000px;top:0;white-space:pre;visibility:hidden;';
    sample.textContent = 'ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz';
    document.body.appendChild(sample);
    const bounds = sample.getBoundingClientRect();
    sample.remove();
    const horizontal = Math.round(bounds.width / 52);
    const vertical = Math.ceil(bounds.height);
    if(horizontal <= 0 || vertical <= 0 || horizontal > 65535 || vertical > 65535)
        throw new Error('Cannot measure the browser dialog font');
    return (vertical << 16) | horizontal;
});

namespace {
    struct WIN32DialogWebGeometry {
        static tjs_error getBaseUnits(tTJSVariant *result, tjs_int,
                                      tTJSVariant **, iTJSDispatch2 *) {
            iTJSDispatch2 *dictionary = TJSCreateDictionaryObject();
            tTJSVariant value(dictionary, dictionary);
            dictionary->Release();
            const tjs_uint32 units = TVPWebDialogSystemUnits();
            tTJSVariant horizontal(static_cast<tjs_int>(units & 0xffff));
            tTJSVariant vertical(static_cast<tjs_int>(units >> 16));
            dictionary->PropSet(TJS_MEMBERENSURE, TJS_W("h"), nullptr,
                                &horizontal, dictionary);
            dictionary->PropSet(TJS_MEMBERENSURE, TJS_W("v"), nullptr,
                                &vertical, dictionary);
            if(result) *result = value;
            return TJS_S_OK;
        }
    };
}

NCB_ATTACH_CLASS(WIN32DialogWebGeometry, WIN32Dialog) {
    RawCallback(TJS_W("getBaseUnits"), &WIN32DialogWebGeometry::getBaseUnits,
                 0);
}
#endif
