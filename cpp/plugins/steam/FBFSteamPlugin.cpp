// Offline-safe browser/portable implementation of FBFSteamPlugin.dll.
// Exposes the CFBFSteam wrapper class without initializing Valve's native SDK.
#define NCB_MODULE_NAME TJS_W("FBFSteamPlugin.dll")

#include "ncbind.hpp"

#include <set>
#include <string>

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace {

class CFBFSteam {
    bool initialized_ = false;
    std::set<ttstr> achievements_;

public:
    static tjs_error Factory(CFBFSteam **result, tjs_int, tTJSVariant **,
                             iTJSDispatch2 *) {
        *result = new CFBFSteam();
        return TJS_S_OK;
    }

    static tjs_error InitSteamAPI(tTJSVariant *result, tjs_int, tTJSVariant **,
                                  CFBFSteam *self) {
        if(self) self->initialized_ = true;
        if(result) *result = tjs_int(1);
        return TJS_S_OK;
    }

    static tjs_error ShutDownSteamAPI(tTJSVariant *result, tjs_int,
                                      tTJSVariant **, CFBFSteam *self) {
        if(self) self->initialized_ = false;
        if(result) *result = tjs_int(1);
        return TJS_S_OK;
    }

    static tjs_error ResetAllStats(tTJSVariant *result, tjs_int, tTJSVariant **,
                                   CFBFSteam *self) {
        if(self) self->achievements_.clear();
        if(result) *result = tjs_int(1);
        return TJS_S_OK;
    }

    static tjs_error RunCallBacks(tTJSVariant *result, tjs_int, tTJSVariant **,
                                  CFBFSteam *) {
        if(result) *result = tjs_int(1);
        return TJS_S_OK;
    }

    static tjs_error UnlockAchievement(tTJSVariant *result, tjs_int numparams,
                                       tTJSVariant **params, CFBFSteam *self) {
        if(self && numparams >= 1 && params[0]) {
            self->achievements_.insert(params[0]->AsStringNoAddRef());
        }
        if(result) *result = tjs_int(1);
        return TJS_S_OK;
    }

    static tjs_error UploadStats(tTJSVariant *result, tjs_int, tTJSVariant **,
                                 CFBFSteam *) {
        if(result) *result = tjs_int(1);
        return TJS_S_OK;
    }

    static tjs_error GetUserLanguage(tTJSVariant *result, tjs_int,
                                     tTJSVariant **, CFBFSteam *) {
        tjs_int lang = 0; // 0 = English/default, 1 = Japanese
#ifdef __EMSCRIPTEN__
        lang = MAIN_THREAD_EM_ASM_INT({
            try {
                var l = (typeof navigator !== 'undefined' && navigator.language)
                    ? String(navigator.language).toLowerCase()
                    : '';
                return (l === 'ja' || l.indexOf('ja-') === 0) ? 1 : 0;
            } catch (_) {
                return 0;
            }
        });
#endif
        if(result) *result = lang;
        return TJS_S_OK;
    }

    static tjs_error SetGUICorner(tTJSVariant *result, tjs_int, tTJSVariant **,
                                  CFBFSteam *) {
        if(result) *result = tjs_int(1);
        return TJS_S_OK;
    }
};

} // namespace

NCB_REGISTER_CLASS(CFBFSteam) {
    Factory(&ClassT::Factory);
    RawCallback(TJS_W("InitSteamAPI"), &ClassT::InitSteamAPI, 0);
    RawCallback(TJS_W("ShutDownSteamAPI"), &ClassT::ShutDownSteamAPI, 0);
    RawCallback(TJS_W("ResetAllStats"), &ClassT::ResetAllStats, 0);
    RawCallback(TJS_W("RunCallBacks"), &ClassT::RunCallBacks, 0);
    RawCallback(TJS_W("UnlockAchievement"), &ClassT::UnlockAchievement, 0);
    RawCallback(TJS_W("UploadStats"), &ClassT::UploadStats, 0);
    RawCallback(TJS_W("GetUserLanguage"), &ClassT::GetUserLanguage, 0);
    RawCallback(TJS_W("SetGUICorner"), &ClassT::SetGUICorner, 0);
}
