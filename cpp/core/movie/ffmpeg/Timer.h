#pragma once

#include "KRMovieDef.h"
#include "TickCount.h"

NS_KRMOVIE_BEGIN
#ifdef __EMSCRIPTEN__
// Web platform boundary: FFmpeg worker threads use Timer for real-time sleep
// and packet/audio wait timeouts. Using the real wall clock prevents worker
// timeout loops from stalling while the main thread is suspended in JSPI I/O.
inline unsigned int MovieRoughTick32() { return TVPGetRealRoughTickCount32(); }
#else
inline unsigned int MovieRoughTick32() { return TVPGetRoughTickCount32(); }
#endif

class Timer {
    // All four references keep Timer as exactly two uint32 fields (8 bytes).
    unsigned int startTime;
    unsigned int totalWaitTime;

public:
    static const unsigned int InfiniteValue;

    inline Timer() : startTime(0), totalWaitTime(0) {}

    inline Timer(unsigned int millisecondsIntoTheFuture) :
        startTime(MovieRoughTick32()),
        totalWaitTime(millisecondsIntoTheFuture) {}

    inline void Set(unsigned int millisecondsIntoTheFuture) {
        startTime = MovieRoughTick32();
        totalWaitTime = millisecondsIntoTheFuture;
    }

    [[nodiscard]] inline bool IsTimePast() const {
        // UINT_MAX is the infinite sentinel.  The elapsed subtraction is
        // deliberately uint32, preserving the reference's single-wrap rule.
        return totalWaitTime == InfiniteValue
            ? false
            : (totalWaitTime == 0
                   ? true
                   : (MovieRoughTick32() - startTime) >= totalWaitTime);
    }

    [[nodiscard]] inline unsigned int MillisLeft() const {
        if(totalWaitTime == InfiniteValue)
            return InfiniteValue;
        if(totalWaitTime == 0)
            return 0;
        unsigned int timeWaitedAlready = (MovieRoughTick32() - startTime);
        return (timeWaitedAlready >= totalWaitTime)
            ? 0
            : (totalWaitTime - timeWaitedAlready);
    }

    // These sentinel setters intentionally preserve startTime.
    inline void SetExpired() { totalWaitTime = 0; }

    inline void SetInfinite() { totalWaitTime = InfiniteValue; }

    [[nodiscard]] inline bool IsInfinite() const {
        return (totalWaitTime == InfiniteValue);
    }

    [[nodiscard]] inline unsigned int GetInitialTimeoutValue() const {
        return totalWaitTime;
    }

    [[nodiscard]] inline unsigned int GetStartTime() const { return startTime; }
};
NS_KRMOVIE_END
