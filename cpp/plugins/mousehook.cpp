// KiriKiri2 contrib mousehook.dll / msbtnhook.dll compatibility plugin.
// Exposes mbXButton1/mbXButton2 globals and Window mouse hook properties/methods
// so scripts linking mousehook.dll or msbtnhook.dll initialize cleanly.
#define NCB_MODULE_NAME TJS_W("mousehook.dll")

#include "ncbind.hpp"
#include "ScriptMgnIntf.h"

#include <unordered_map>

namespace {

struct MouseHookState {
    bool started = false;
    bool mouseDownHook = false;
    bool mouseUpHook = false;
};

std::unordered_map<iTJSDispatch2 *, MouseHookState> &HookStates() {
    static std::unordered_map<iTJSDispatch2 *, MouseHookState> states;
    return states;
}

struct WindowMouseHook {
    static tjs_error startMouseHook(tTJSVariant *result, tjs_int,
                                    tTJSVariant **, iTJSDispatch2 *objthis) {
        if(objthis) HookStates()[objthis].started = true;
        if(result) *result = tjs_int(1);
        return TJS_S_OK;
    }

    static tjs_error stopMouseHook(tTJSVariant *result, tjs_int,
                                   tTJSVariant **, iTJSDispatch2 *objthis) {
        if(objthis) HookStates()[objthis].started = false;
        if(result) *result = tjs_int(1);
        return TJS_S_OK;
    }

    static tjs_error getMouseDownHook(tTJSVariant *result, tjs_int,
                                      tTJSVariant **, iTJSDispatch2 *objthis) {
        bool value = false;
        if(objthis) {
            const auto it = HookStates().find(objthis);
            if(it != HookStates().end()) value = it->second.mouseDownHook;
        }
        if(result) *result = tjs_int(value ? 1 : 0);
        return TJS_S_OK;
    }

    static tjs_error setMouseDownHook(tTJSVariant *, tjs_int numparams,
                                      tTJSVariant **params,
                                      iTJSDispatch2 *objthis) {
        if(objthis && numparams >= 1 && params[0]) {
            HookStates()[objthis].mouseDownHook = (static_cast<tjs_int>(*params[0]) != 0);
        }
        return TJS_S_OK;
    }

    static tjs_error getMouseUpHook(tTJSVariant *result, tjs_int,
                                    tTJSVariant **, iTJSDispatch2 *objthis) {
        bool value = false;
        if(objthis) {
            const auto it = HookStates().find(objthis);
            if(it != HookStates().end()) value = it->second.mouseUpHook;
        }
        if(result) *result = tjs_int(value ? 1 : 0);
        return TJS_S_OK;
    }

    static tjs_error setMouseUpHook(tTJSVariant *, tjs_int numparams,
                                    tTJSVariant **params,
                                    iTJSDispatch2 *objthis) {
        if(objthis && numparams >= 1 && params[0]) {
            HookStates()[objthis].mouseUpHook = (static_cast<tjs_int>(*params[0]) != 0);
        }
        return TJS_S_OK;
    }

    static tjs_error hookMouseDown(tTJSVariant *result, tjs_int,
                                   tTJSVariant **, iTJSDispatch2 *) {
        if(result) *result = tjs_int(0);
        return TJS_S_OK;
    }

    static tjs_error hookMouseUp(tTJSVariant *result, tjs_int,
                                 tTJSVariant **, iTJSDispatch2 *) {
        if(result) *result = tjs_int(0);
        return TJS_S_OK;
    }
};

void RegisterMouseHookGlobals() {
    iTJSDispatch2 *global = TVPGetScriptDispatch();
    if(!global) return;

    tTJSVariant xbtn1(tjs_int(3));
    tTJSVariant xbtn2(tjs_int(4));
    global->PropSet(TJS_MEMBERENSURE, TJS_W("mbXButton1"), nullptr, &xbtn1,
                    global);
    global->PropSet(TJS_MEMBERENSURE, TJS_W("mbXButton2"), nullptr, &xbtn2,
                    global);
    global->Release();
}

} // namespace

NCB_ATTACH_CLASS(WindowMouseHook, Window) {
    RawCallback(TJS_W("startMouseHook"), &WindowMouseHook::startMouseHook, 0);
    RawCallback(TJS_W("stopMouseHook"), &WindowMouseHook::stopMouseHook, 0);
    RawCallback(TJS_W("mouseDownHook"), &WindowMouseHook::getMouseDownHook,
                &WindowMouseHook::setMouseDownHook, 0);
    RawCallback(TJS_W("mouseUpHook"), &WindowMouseHook::getMouseUpHook,
                &WindowMouseHook::setMouseUpHook, 0);
    RawCallback(TJS_W("hookMouseDown"), &WindowMouseHook::hookMouseDown, 0);
    RawCallback(TJS_W("hookMouseUp"), &WindowMouseHook::hookMouseUp, 0);
}

NCB_POST_REGIST_CALLBACK(RegisterMouseHookGlobals);

#undef NCB_MODULE_NAME
#define NCB_MODULE_NAME TJS_W("msbtnhook.dll")
static void MsBtnHook_PreRegist() {
    (void)ncbAutoRegister::LoadModule(TJS_W("mousehook.dll"));
}
NCB_PRE_REGIST_CALLBACK(MsBtnHook_PreRegist);
