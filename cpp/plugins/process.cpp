// Offline/sandbox-safe implementation of KiriKiri2 contrib process.dll.
// Provides the subclassable Process class and System.commandExecute without
// spawning external OS processes inside the browser sandbox.
#define NCB_MODULE_NAME TJS_W("process.dll")

#include "ncbind.hpp"
#include "ScriptMgnIntf.h"
#include "tjsArray.h"
#include "tjsDictionary.h"

namespace {

class Process {
    tjs_int status_ = psNone;
    tjs_int exitCode_ = -1;
    tjs_int timeout_ = 0;
    bool error_ = false;
    bool failed_ = false;
    ttstr stdout_;
    ttstr message_;

public:
    static constexpr tjs_int psNone = 0;
    static constexpr tjs_int psRunning = 1;
    static constexpr tjs_int psFinished = 2;

    static tjs_error Factory(Process **result, tjs_int, tTJSVariant **,
                             iTJSDispatch2 *) {
        *result = new Process();
        return TJS_S_OK;
    }

    static tjs_error execute(tTJSVariant *result, tjs_int, tTJSVariant **,
                             Process *self) {
        if(self) {
            self->status_ = psNone;
            self->exitCode_ = -1;
            self->error_ = true;
            self->failed_ = true;
            self->stdout_.Clear();
            self->message_ = TJS_W(
                "External process execution is not supported in browser runtime");
        }
        if(result) *result = tjs_int(0);
        return TJS_S_OK;
    }

    static tjs_error terminate(tTJSVariant *result, tjs_int numparams,
                               tTJSVariant **params, Process *self) {
        if(self) {
            self->status_ = psFinished;
            if(numparams >= 1 && params[0]) {
                self->exitCode_ = static_cast<tjs_int>(*params[0]);
            }
        }
        if(result) result->Clear();
        return TJS_S_OK;
    }

    static tjs_error sendSignal(tTJSVariant *result, tjs_int, tTJSVariant **,
                                Process *) {
        if(result) *result = tjs_int(0);
        return TJS_S_OK;
    }

    tjs_int getStatus() const { return status_; }
    tjs_int getExitCode() const { return exitCode_; }
    ttstr getStdout() const { return stdout_; }
    tjs_int getTimeout() const { return timeout_; }
    void setTimeout(tjs_int v) { timeout_ = v; }
    tjs_int getError() const { return error_ ? 1 : 0; }
    ttstr getMessage() const { return message_; }
    tjs_int getFailed() const { return failed_ ? 1 : 0; }
};

struct SystemProcess {
    static tjs_error commandExecute(tTJSVariant *result, tjs_int,
                                    tTJSVariant **, iTJSDispatch2 *) {
        if(!result) return TJS_S_OK;
        iTJSDispatch2 *dict = TJSCreateDictionaryObject();
        iTJSDispatch2 *arr = TJSCreateArrayObject();
        try {
            tTJSVariant statusVal(TJS_W("failed"));
            tTJSVariant exitVal(tjs_int(-1));
            tTJSVariant stdoutVal(arr, arr);
            dict->PropSet(TJS_MEMBERENSURE, TJS_W("status"), nullptr,
                          &statusVal, dict);
            dict->PropSet(TJS_MEMBERENSURE, TJS_W("exitcode"), nullptr,
                          &exitVal, dict);
            dict->PropSet(TJS_MEMBERENSURE, TJS_W("stdout"), nullptr,
                          &stdoutVal, dict);
            *result = tTJSVariant(dict, dict);
        } catch(...) {
            arr->Release();
            dict->Release();
            throw;
        }
        arr->Release();
        dict->Release();
        return TJS_S_OK;
    }
};

void RegisterProcessGlobals() {
    iTJSDispatch2 *global = TVPGetScriptDispatch();
    if(!global) return;

    tTJSVariant vNone(Process::psNone);
    tTJSVariant vRunning(Process::psRunning);
    tTJSVariant vFinished(Process::psFinished);
    global->PropSet(TJS_MEMBERENSURE, TJS_W("psNone"), nullptr, &vNone, global);
    global->PropSet(TJS_MEMBERENSURE, TJS_W("psRunning"), nullptr, &vRunning,
                    global);
    global->PropSet(TJS_MEMBERENSURE, TJS_W("psFinished"), nullptr, &vFinished,
                    global);
    global->Release();
}

} // namespace

NCB_REGISTER_CLASS(Process) {
    Factory(&ClassT::Factory);
    Variant(TJS_W("psNone"), ClassT::psNone);
    Variant(TJS_W("psRunning"), ClassT::psRunning);
    Variant(TJS_W("psFinished"), ClassT::psFinished);

    RawCallback(TJS_W("execute"), &ClassT::execute, 0);
    RawCallback(TJS_W("terminate"), &ClassT::terminate, 0);
    RawCallback(TJS_W("sendSignal"), &ClassT::sendSignal, 0);

    Property(TJS_W("status"), &ClassT::getStatus, static_cast<int>(0));
    Property(TJS_W("exitcode"), &ClassT::getExitCode, static_cast<int>(0));
    Property(TJS_W("stdout"), &ClassT::getStdout, static_cast<int>(0));
    Property(TJS_W("timeout"), &ClassT::getTimeout, &ClassT::setTimeout);
    Property(TJS_W("error"), &ClassT::getError, static_cast<int>(0));
    Property(TJS_W("message"), &ClassT::getMessage, static_cast<int>(0));
    Property(TJS_W("failed"), &ClassT::getFailed, static_cast<int>(0));
}

NCB_ATTACH_CLASS(SystemProcess, System) {
    RawCallback(TJS_W("commandExecute"), &SystemProcess::commandExecute,
                TJS_STATICMEMBER);
}

NCB_POST_REGIST_CALLBACK(RegisterProcessGlobals);
