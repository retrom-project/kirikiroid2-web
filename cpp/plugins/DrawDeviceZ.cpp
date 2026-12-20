// Kirikiri-Z DrawDeviceZ.dll compatibility alias for Window.BasicDrawDevice.
#define NCB_MODULE_NAME TJS_W("DrawDeviceZ.dll")

#include "ncbind.hpp"
#include "ScriptMgnIntf.h"
#include "visual/impl/BasicDrawDevice.h"

namespace {

void RegisterDrawDeviceZ() {
    iTJSDispatch2 *global = TVPGetScriptDispatch();
    if(!global)
        return;

    iTJSDispatch2 *classobj = nullptr;
    tTJSVariant winVar;
    iTJSDispatch2 *winObj = nullptr;
    if(TJS_SUCCEEDED(global->PropGet(0, TJS_W("Window"), nullptr, &winVar,
                                     global)) &&
       winVar.Type() == tvtObject) {
        winObj = winVar.AsObjectNoAddRef();
        tTJSVariant basicVar;
        if(winObj &&
           TJS_SUCCEEDED(winObj->PropGet(0, TJS_W("BasicDrawDevice"), nullptr,
                                         &basicVar, winObj)) &&
           basicVar.Type() == tvtObject) {
            classobj = basicVar.AsObject();
        }
    }

    if(!classobj) {
        classobj = new tTJSNC_BasicDrawDevice();
    }

    tTJSVariant value(classobj);
    classobj->Release();

    global->PropSet(TJS_MEMBERENSURE, TJS_W("DrawDeviceZ"), nullptr, &value,
                    global);
    if(winObj) {
        winObj->PropSet(TJS_MEMBERENSURE, TJS_W("DrawDeviceZ"), nullptr, &value,
                        winObj);
    }

    global->Release();
}

} // namespace

NCB_POST_REGIST_CALLBACK(RegisterDrawDeviceZ);
