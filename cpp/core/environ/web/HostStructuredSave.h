#ifndef TVP_HOST_STRUCTURED_SAVE_H
#define TVP_HOST_STRUCTURED_SAVE_H

#ifdef __EMSCRIPTEN__
#include "tjsString.h"

// Web publication boundary; the original serializer owns the file and result.
bool TVPIsImageBackedStructuredSave(const TJS::ttstr &name,
                                    const TJS::ttstr &mode) noexcept;
void TVPNoteSavedLayerImage(const TJS::ttstr &name,
                            const unsigned char *rgba, int width,
                            int height) noexcept;
void *TVPBeginStructuredSaveObservation(const TJS::ttstr &name,
                                        const TJS::ttstr &mode,
                                        bool string_name) noexcept;
void *TVPBeginGameSaveObservation() noexcept;
void TVPEndGameSaveObservation(void *call, bool success) noexcept;
void TVPDeferGameSaveObservation(void *call, bool success) noexcept;
void TVPPublishGameSaveImage(void *call, const unsigned char *rgba,
                             int width, int height) noexcept;

class tTVPStructuredSaveObservation final {
    void *call_;
public:
    tTVPStructuredSaveObservation(const TJS::ttstr &name,
                                 const TJS::ttstr &mode, bool string_name)
        : call_(TVPBeginStructuredSaveObservation(name, mode, string_name)) {}
    ~tTVPStructuredSaveObservation() { TVPEndGameSaveObservation(call_, false); }
    void complete() noexcept {
        TVPDeferGameSaveObservation(call_, true);
        call_ = nullptr;
    }
    tTVPStructuredSaveObservation(const tTVPStructuredSaveObservation &) = delete;
    tTVPStructuredSaveObservation &operator=(const tTVPStructuredSaveObservation &) = delete;
};
#endif
#endif
