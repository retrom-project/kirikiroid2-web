// Web-only offline-safe httprequest.dll contract. The mobile Kirikiroid2 1.3.9
// references do not ship WinHTTP httprequest.dll; this plugin follows the
// Windows httprequest.dll TJS class surface documented in
// analysis/web-httprequest-boundary.md and completes requests offline without
// issuing arbitrary cross-origin network traffic from the browser sandbox.
#define NCB_MODULE_NAME TJS_W("httprequest.dll")
#include "ncbind.hpp"
#include "EventIntf.h"
#include "MsgIntf.h"

#include <cstdint>
#include <string>
#include <vector>

namespace {

std::string EncodeBase64Bytes(const std::uint8_t *data, std::size_t size) {
    static constexpr char kAlphabet[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((size + 2) / 3) * 4);
    for(std::size_t i = 0; i < size; i += 3) {
        const std::uint32_t b0 = data[i];
        const std::uint32_t b1 = (i + 1 < size) ? data[i + 1] : 0;
        const std::uint32_t b2 = (i + 2 < size) ? data[i + 2] : 0;
        const std::uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
        out.push_back(kAlphabet[(triple >> 18) & 0x3fu]);
        out.push_back(kAlphabet[(triple >> 12) & 0x3fu]);
        out.push_back(i + 1 < size ? kAlphabet[(triple >> 6) & 0x3fu] : '=');
        out.push_back(i + 2 < size ? kAlphabet[triple & 0x3fu] : '=');
    }
    return out;
}

std::vector<tjs_uint8> DecodeBase64String(const std::string &text) {
    auto valueOf = [](unsigned char c) -> int {
        if(c >= 'A' && c <= 'Z') return c - 'A';
        if(c >= 'a' && c <= 'z') return c - 'a' + 26;
        if(c >= '0' && c <= '9') return c - '0' + 52;
        if(c == '+') return 62;
        if(c == '/') return 63;
        return -1;
    };
    std::vector<tjs_uint8> out;
    std::uint32_t accum = 0;
    int bits = 0;
    for(unsigned char c : text) {
        if(c == '=') break;
        const int v = valueOf(c);
        if(v < 0) continue;
        accum = (accum << 6) | static_cast<std::uint32_t>(v);
        bits += 6;
        if(bits >= 8) {
            bits -= 8;
            out.push_back(static_cast<tjs_uint8>((accum >> bits) & 0xffu));
        }
    }
    return out;
}

class HttpRequest {
    iTJSDispatch2 *objthis;
    tjs_int readyStateValue = 0;
    tjs_int statusValue = 0;
    ttstr statusTextValue;
    ttstr contentTypeValue;
    ttstr contentTypeEncodingValue;

    void PostReadyState(tjs_int state) {
        readyStateValue = state;
        if(!objthis)
            return;
        static ttstr eventName(TJS_W("onReadyStateChange"));
        tTJSVariant param(state);
        TVPPostEvent(objthis, objthis, eventName, 0, TVP_EPT_POST, 1, &param);
    }

    void EnsureOpen() const {
        if(readyStateValue == 0)
            TVPThrowExceptionMessage(TJS_W("not open"));
    }

public:
    static constexpr tjs_int UNINITIALIZED = 0;
    static constexpr tjs_int OPEN = 1;
    static constexpr tjs_int SENT = 2;
    static constexpr tjs_int RECEIVING = 3;
    static constexpr tjs_int LOADED = 4;

    explicit HttpRequest(iTJSDispatch2 *owner) : objthis(owner) {}

    ~HttpRequest() {
        if(objthis)
            TVPCancelSourceEvents(objthis);
    }

    static tjs_error Factory(HttpRequest **result, tjs_int numparams,
                             tTJSVariant **param, iTJSDispatch2 *objthis) {
        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        if(param[0]->Type() != tvtObject)
            TVPThrowExceptionMessage(TJS_W("InvalidObject"));
        iTJSDispatch2 *win = param[0]->AsObjectNoAddRef();
        if(!win ||
           win->IsInstanceOf(0, nullptr, nullptr, TJS_W("Window"), win) !=
               TJS_S_TRUE) {
            TVPThrowExceptionMessage(TJS_W("InvalidObject"));
        }
        *result = new HttpRequest(objthis);
        return TJS_S_OK;
    }

    static tjs_error open(tTJSVariant *, tjs_int numparams, tTJSVariant **,
                          HttpRequest *self) {
        if(numparams < 2)
            return TJS_E_BADPARAMCOUNT;
        if(self->objthis)
            TVPCancelSourceEvents(self->objthis);
        self->statusValue = 0;
        self->statusTextValue.Clear();
        self->contentTypeValue.Clear();
        self->contentTypeEncodingValue.Clear();
        self->PostReadyState(OPEN);
        return TJS_S_OK;
    }

    void setRequestHeader(const tjs_char *, const tjs_char *) {}

    static tjs_error send(tTJSVariant *, tjs_int, tTJSVariant **,
                          HttpRequest *self) {
        self->EnsureOpen();
        self->statusValue = 0;
        self->statusTextValue.Clear();
        self->PostReadyState(LOADED);
        return TJS_S_OK;
    }

    static tjs_error sendSync(tTJSVariant *result, tjs_int, tTJSVariant **,
                              HttpRequest *self) {
        self->EnsureOpen();
        self->statusValue = 0;
        self->statusTextValue.Clear();
        self->readyStateValue = LOADED;
        if(result)
            *result = self->statusValue;
        return TJS_S_OK;
    }

    static tjs_error sendStorage(tTJSVariant *, tjs_int numparams,
                                 tTJSVariant **, HttpRequest *self) {
        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        self->EnsureOpen();
        self->statusValue = 0;
        self->statusTextValue.Clear();
        self->PostReadyState(LOADED);
        return TJS_S_OK;
    }

    static tjs_error sendStorageSync(tTJSVariant *result, tjs_int numparams,
                                     tTJSVariant **, HttpRequest *self) {
        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        self->EnsureOpen();
        self->statusValue = 0;
        self->statusTextValue.Clear();
        self->readyStateValue = LOADED;
        if(result)
            *result = self->statusValue;
        return TJS_S_OK;
    }

    void abort() {
        if(objthis)
            TVPCancelSourceEvents(objthis);
        readyStateValue = UNINITIALIZED;
    }

    ttstr getAllResponseHeaders() const { return ttstr(); }
    ttstr getResponseHeader(const tjs_char *) const { return ttstr(); }

    static tjs_error getResponseText(tTJSVariant *result, tjs_int,
                                     tTJSVariant **, HttpRequest *) {
        if(result)
            *result = ttstr();
        return TJS_S_OK;
    }

    tjs_int getReadyState() const { return readyStateValue; }
    tTJSVariant getResponse() const { return tTJSVariant(ttstr()); }
    tTJSVariant getResponseData() const {
        return tTJSVariant(static_cast<const tjs_uint8 *>(nullptr), 0);
    }
    tjs_int getStatus() const { return statusValue; }
    const tjs_char *getStatusText() const { return statusTextValue.c_str(); }
    const tjs_char *getContentType() const { return contentTypeValue.c_str(); }
    const tjs_char *getContentTypeEncoding() const {
        return contentTypeEncodingValue.c_str();
    }
    tjs_uint32 getContentLength() const { return 0; }

    static tjs_error encodeBase64(tTJSVariant *result, tjs_int numparams,
                                  tTJSVariant **param, iTJSDispatch2 *) {
        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        std::string encoded;
        if(param[0]->Type() == tvtOctet) {
            const auto *oct = param[0]->AsOctetNoAddRef();
            if(oct && oct->GetLength())
                encoded = EncodeBase64Bytes(oct->GetData(), oct->GetLength());
        } else if(param[0]->Type() == tvtString) {
            const std::string utf8 = ttstr(*param[0]).AsStdString();
            encoded = EncodeBase64Bytes(
                reinterpret_cast<const std::uint8_t *>(utf8.data()),
                utf8.size());
        }
        if(result)
            *result = ttstr(encoded.c_str());
        return TJS_S_OK;
    }

    static tjs_error decodeBase64(tTJSVariant *result, tjs_int numparams,
                                  tTJSVariant **param, iTJSDispatch2 *) {
        if(numparams < 1)
            return TJS_E_BADPARAMCOUNT;
        const std::string text = ttstr(*param[0]).AsStdString();
        const auto bytes = DecodeBase64String(text);
        if(result) {
            *result = tTJSVariant(
                bytes.empty() ? nullptr : bytes.data(),
                static_cast<tjs_uint>(bytes.size()));
        }
        return TJS_S_OK;
    }
};

} // namespace

NCB_REGISTER_CLASS(HttpRequest) {
    Factory(&ClassT::Factory);
    Variant(TJS_W("UNINITIALIZED"), ClassT::UNINITIALIZED);
    Variant(TJS_W("OPEN"), ClassT::OPEN);
    Variant(TJS_W("SENT"), ClassT::SENT);
    Variant(TJS_W("RECEIVING"), ClassT::RECEIVING);
    Variant(TJS_W("LOADED"), ClassT::LOADED);

    RawCallback(TJS_W("open"), &ClassT::open, 0);
    NCB_METHOD(setRequestHeader);
    RawCallback(TJS_W("send"), &ClassT::send, 0);
    RawCallback(TJS_W("sendSync"), &ClassT::sendSync, 0);
    RawCallback(TJS_W("sendStorage"), &ClassT::sendStorage, 0);
    RawCallback(TJS_W("sendStorageSync"), &ClassT::sendStorageSync, 0);
    NCB_METHOD(abort);
    NCB_METHOD(getAllResponseHeaders);
    NCB_METHOD(getResponseHeader);
    RawCallback(TJS_W("getResponseText"), &ClassT::getResponseText, 0);

    Property(TJS_W("readyState"), &ClassT::getReadyState, static_cast<int>(0));
    Property(TJS_W("response"), &ClassT::getResponse, static_cast<int>(0));
    Property(TJS_W("responseData"), &ClassT::getResponseData, static_cast<int>(0));
    Property(TJS_W("status"), &ClassT::getStatus, static_cast<int>(0));
    Property(TJS_W("statusText"), &ClassT::getStatusText, static_cast<int>(0));
    Property(TJS_W("contentType"), &ClassT::getContentType, static_cast<int>(0));
    Property(TJS_W("contentTypeEncoding"), &ClassT::getContentTypeEncoding,
             static_cast<int>(0));
    Property(TJS_W("contentLength"), &ClassT::getContentLength, static_cast<int>(0));

    RawCallback(TJS_W("encodeBase64"), &ClassT::encodeBase64, TJS_STATICMEMBER);
    RawCallback(TJS_W("decodeBase64"), &ClassT::decodeBase64, TJS_STATICMEMBER);
}
