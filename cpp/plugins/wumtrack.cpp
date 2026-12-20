// KiriKiri2/Z MultiTrack sound plugin (wumtrack.dll) compatibility layer.
// Exposes WaveSoundBuffer.multiTrackOpenCallbacks, setMultiTrackMask, and
// rebindMultiTrackID, and registers a .mtrk wave decoder creator that opens
// a primary track or falls back to silent PCM so multitrack BGM never aborts.
#define NCB_MODULE_NAME TJS_W("wumtrack.dll")

#include "ncbind.hpp"
#include "StorageIntf.h"
#include "WaveIntf.h"
#include "tjsArray.h"

#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

tTJSVariant &MultiTrackCallbacksStorage() {
    static tTJSVariant callbacks;
    return callbacks;
}

void EnsureMultiTrackCallbacksArray() {
    tTJSVariant &callbacks = MultiTrackCallbacksStorage();
    if(callbacks.Type() != tvtObject || !callbacks.AsObjectNoAddRef()) {
        iTJSDispatch2 *arr = TJSCreateArrayObject();
        callbacks = tTJSVariant(arr, arr);
        arr->Release();
    }
}

void ReleaseMultiTrackCallbacksArray() {
    MultiTrackCallbacksStorage().Clear();
}

struct WaveSoundBufferMultiTrack {
    static tjs_error getMultiTrackOpenCallbacks(tTJSVariant *result, tjs_int,
                                                tTJSVariant **,
                                                iTJSDispatch2 *) {
        EnsureMultiTrackCallbacksArray();
        if(result) *result = MultiTrackCallbacksStorage();
        return TJS_S_OK;
    }

    static tjs_error setMultiTrackOpenCallbacks(tTJSVariant *,
                                                tjs_int numparams,
                                                tTJSVariant **params,
                                                iTJSDispatch2 *) {
        if(numparams >= 1 && params[0]) {
            MultiTrackCallbacksStorage() = *params[0];
        }
        return TJS_S_OK;
    }

    static tjs_error setMultiTrackMask(tTJSVariant *result, tjs_int,
                                       tTJSVariant **, iTJSDispatch2 *) {
        if(result) result->Clear();
        return TJS_S_OK;
    }

    static tjs_error rebindMultiTrackID(tTJSVariant *result, tjs_int,
                                        tTJSVariant **, iTJSDispatch2 *) {
        if(result) result->Clear();
        return TJS_S_OK;
    }
};

class SilentMtrkWaveDecoder final : public tTVPWaveDecoder {
    static constexpr tjs_uint kSampleRate = 44100;
    static constexpr tjs_uint kChannels = 2;
    static constexpr tjs_uint kBytesPerSample = 2;
    static constexpr tjs_uint64 kTotalSamples = kSampleRate; // 1s loopable
    tjs_uint64 pos_ = 0;

public:
    void GetFormat(tTVPWaveFormat &format) override {
        std::memset(&format, 0, sizeof(format));
        format.SamplesPerSec = kSampleRate;
        format.Channels = kChannels;
        format.BitsPerSample = 16;
        format.BytesPerSample = kBytesPerSample;
        format.TotalSamples = kTotalSamples;
        format.TotalTime = 1000;
        format.SpeakerConfig = 0;
        format.IsFloat = false;
        format.Seekable = true;
    }

    bool Render(void *buf, tjs_uint bufsamplelen,
                tjs_uint &rendered) override {
        if(pos_ >= kTotalSamples) {
            rendered = 0;
            return false;
        }
        tjs_uint64 avail = kTotalSamples - pos_;
        tjs_uint count = bufsamplelen;
        if(static_cast<tjs_uint64>(count) > avail) {
            count = static_cast<tjs_uint>(avail);
        }
        std::memset(buf, 0,
                    static_cast<size_t>(count) * kChannels * kBytesPerSample);
        pos_ += count;
        rendered = count;
        return pos_ < kTotalSamples;
    }

    bool SetPosition(tjs_uint64 samplepos) override {
        if(samplepos > kTotalSamples) samplepos = kTotalSamples;
        pos_ = samplepos;
        return true;
    }
};

bool IsMtrkExtension(const ttstr &ext) {
    ttstr lower(ext);
    lower.ToLowerCase();
    return lower == TJS_W(".mtrk");
}

std::string PickPrimaryTrackFromMtrk(const std::string &content) {
    std::string firstTrack;
    std::string preferredTrack;
    size_t pos = 0;
    while(pos < content.size()) {
        size_t end = content.find('\n', pos);
        if(end == std::string::npos) end = content.size();
        std::string line = content.substr(pos, end - pos);
        pos = end + 1;
        while(!line.empty() && (line.back() == '\r' || line.back() == ' ' ||
                                line.back() == '\t')) {
            line.pop_back();
        }
        size_t lead = 0;
        while(lead < line.size() && (line[lead] == ' ' || line[lead] == '\t')) {
            ++lead;
        }
        if(lead >= line.size() || line[lead] == '#' || line[lead] == ';') {
            continue;
        }
        line.erase(0, lead);
        size_t sep = line.find_first_of("\t ");
        std::string key;
        std::string file;
        if(sep != std::string::npos) {
            key = line.substr(0, sep);
            size_t fstart = line.find_first_not_of("\t ", sep);
            if(fstart != std::string::npos) {
                file = line.substr(fstart);
            }
        } else {
            file = line;
        }
        if(file.empty()) continue;
        if(firstTrack.empty()) firstTrack = file;
        if(preferredTrack.empty() &&
           (key == "m" || key == "main" || key == "melody")) {
            preferredTrack = file;
        }
    }
    return preferredTrack.empty() ? firstTrack : preferredTrack;
}

tTVPWaveDecoder *OpenMtrkFromStream(const ttstr &storagename,
                                    tTJSBinaryStream *stream) {
    std::unique_ptr<tTJSBinaryStream> owned(stream);
    if(!owned) return new SilentMtrkWaveDecoder();

    std::string content;
    try {
        tjs_uint64 size = owned->GetSize();
        if(size > 0 && size <= 1024 * 1024) {
            content.resize(static_cast<size_t>(size));
            owned->SetPosition(0);
            tjs_uint read =
                owned->Read(content.data(), static_cast<tjs_uint>(size));
            content.resize(read);
        }
    } catch(...) {
        content.clear();
    }
    owned.reset();

    const std::string track = PickPrimaryTrackFromMtrk(content);
    if(!track.empty()) {
        ttstr trackName(track.c_str());
        std::vector<ttstr> candidates;
        ttstr dir = TVPExtractStoragePath(storagename);
        if(!dir.IsEmpty()) {
            candidates.push_back(dir + trackName);
        }
        candidates.push_back(trackName);
        for(const ttstr &cand : candidates) {
            try {
                ttstr placed = TVPGetPlacedPath(cand);
                if(!placed.IsEmpty()) {
                    if(tTVPWaveDecoder *dec = TVPCreateWaveDecoder(placed)) {
                        return dec;
                    }
                }
            } catch(...) {
            }
        }
    }
    return new SilentMtrkWaveDecoder();
}

class MtrkWaveDecoderCreator final : public tTVPWaveDecoderCreator {
public:
    tTVPWaveDecoder *Create(const ttstr &storagename,
                            const ttstr &extension) override {
        if(!IsMtrkExtension(extension)) return nullptr;
        tTJSBinaryStream *stream = nullptr;
        try {
            stream = TVPCreateStream(storagename, TJS_BS_READ);
        } catch(...) {
            return new SilentMtrkWaveDecoder();
        }
        return OpenMtrkFromStream(storagename, stream);
    }

#ifdef __EMSCRIPTEN__
    tTVPWaveDecoder *CreateFromStream(const ttstr &storagename,
                                      const ttstr &extension,
                                      tTJSBinaryStream *stream) override {
        if(!IsMtrkExtension(extension)) {
            delete stream;
            return nullptr;
        }
        return OpenMtrkFromStream(storagename, stream);
    }
#endif
};

MtrkWaveDecoderCreator gMtrkDecoderCreator;

void PreRegistWuMTrack() {
    TVPRegisterWaveDecoderCreator(&gMtrkDecoderCreator);
}

void PostUnregistWuMTrack() {
    TVPUnregisterWaveDecoderCreator(&gMtrkDecoderCreator);
    ReleaseMultiTrackCallbacksArray();
}

} // namespace

NCB_PRE_REGIST_CALLBACK(PreRegistWuMTrack);
NCB_POST_UNREGIST_CALLBACK(PostUnregistWuMTrack);

NCB_ATTACH_CLASS(WaveSoundBufferMultiTrack, WaveSoundBuffer) {
    RawCallback(TJS_W("multiTrackOpenCallbacks"),
                &WaveSoundBufferMultiTrack::getMultiTrackOpenCallbacks,
                &WaveSoundBufferMultiTrack::setMultiTrackOpenCallbacks,
                TJS_STATICMEMBER);
    RawCallback(TJS_W("setMultiTrackMask"),
                &WaveSoundBufferMultiTrack::setMultiTrackMask,
                TJS_STATICMEMBER);
    RawCallback(TJS_W("rebindMultiTrackID"),
                &WaveSoundBufferMultiTrack::rebindMultiTrackID,
                TJS_STATICMEMBER);
}
