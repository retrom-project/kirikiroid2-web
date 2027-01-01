//---------------------------------------------------------------------------
// Web JSPI Suspension Guard — Input Isolation & Virtual Clock Compensation
//
// Platform boundary (Web/Emscripten only):
// On native Android/iOS/Windows, filesystem reads are local and synchronous.
// On Web, VirtualLazyFS on-demand reads and async audio/futex continuations
// suspend the Wasm main thread via JSPI while returning control to the browser
// event loop. Without isolation and clock compensation:
//   1. SDL2's DOM listeners enqueue touch/mouse/keyboard events tapped on the
//      frozen pre-load frame and replay them on resume, cancelling transitions
//      or skipping dialogue lines.
//   2. TVPGetRoughTickCount32() and tTVPTimerThread advance along real wall
//      clock during the stall, snapping in-flight transitions and timers
//      straight to completion on the first resumed frame.
//
// This header keeps both state machines pure C++ with no SDL/Emscripten header
// dependency so host unit tests can exercise every transition deterministically.
//---------------------------------------------------------------------------
#pragma once

#include <atomic>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

namespace tvp::web {

// Lock-free seqlock virtual clock compensator shared between the main browser
// thread (writer on JSPI suspend/resume) and worker threads such as
// tTVPTimerThread (readers).
class WebJspiClockCompensator {
public:
    // Called only on the browser main thread when entering a JSPI suspension.
    void beginSuspend(int64_t rawNowUs) noexcept {
        if(depth_++ != 0)
            return;
        const uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1U, std::memory_order_release);
        activeStartUs_.store(rawNowUs, std::memory_order_relaxed);
        suspended_.store(true, std::memory_order_relaxed);
        seq_.store(s + 2U, std::memory_order_release);
    }

    // Called only on the browser main thread when resuming from JSPI suspension.
    void endSuspend(int64_t rawNowUs) noexcept {
        if(depth_ == 0)
            return;
        if(--depth_ != 0)
            return;
        const int64_t startUs = activeStartUs_.load(std::memory_order_relaxed);
        const int64_t deltaUs =
            (rawNowUs > startUs) ? (rawNowUs - startUs) : 0;
        const uint32_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1U, std::memory_order_release);
        accumUs_.store(accumUs_.load(std::memory_order_relaxed) + deltaUs,
                       std::memory_order_relaxed);
        activeStartUs_.store(0, std::memory_order_relaxed);
        suspended_.store(false, std::memory_order_relaxed);
        seq_.store(s + 2U, std::memory_order_release);
    }

    [[nodiscard]] bool isSuspended() const noexcept {
        return suspended_.load(std::memory_order_acquire);
    }

    [[nodiscard]] double accumulatedMs() const noexcept {
        int64_t accum = 0;
        for(;;) {
            const uint32_t s1 = seq_.load(std::memory_order_acquire);
            if(s1 & 1U)
                continue;
            accum = accumUs_.load(std::memory_order_relaxed);
            std::atomic_thread_fence(std::memory_order_acquire);
            const uint32_t s2 = seq_.load(std::memory_order_relaxed);
            if(s1 == s2)
                break;
        }
        return static_cast<double>(accum) / 1000.0;
    }

    // Thread-safe read of the compensated engine clock in milliseconds.
    // `sampleRawUs` is invoked inside the seqlock retry loop when unsuspended
    // so the returned timestamp is strictly monotonic across concurrent
    // suspend/resume transitions on all threads.
    template <typename RawClockFn>
    [[nodiscard]] double compensatedNowMs(RawClockFn &&sampleRawUs) const noexcept {
        int64_t effectiveUs = 0;
        for(;;) {
            const uint32_t s1 = seq_.load(std::memory_order_acquire);
            if(s1 & 1U)
                continue;
            const int64_t accum = accumUs_.load(std::memory_order_relaxed);
            const bool isSusp = suspended_.load(std::memory_order_relaxed);
            const int64_t activeStart =
                activeStartUs_.load(std::memory_order_relaxed);
            const int64_t rawUs = isSusp ? activeStart : sampleRawUs();
            std::atomic_thread_fence(std::memory_order_acquire);
            const uint32_t s2 = seq_.load(std::memory_order_relaxed);
            if(s1 == s2) {
                effectiveUs = rawUs - accum;
                break;
            }
        }
        if(effectiveUs < 0)
            effectiveUs = 0;
        return static_cast<double>(effectiveUs) / 1000.0;
    }

private:
    std::atomic<uint32_t> seq_{0};
    std::atomic<int64_t> accumUs_{0};
    std::atomic<int64_t> activeStartUs_{0};
    std::atomic<bool> suspended_{false};
    uint32_t depth_{0};
};

// Tracks pressed vs suppressed input state across JSPI suspensions so stale
// taps/clicks/keys on a frozen frame are dropped while pre-stall held inputs
// still release cleanly (preventing stuck keys, stuck mouse capture, or stuck
// touch pointers) and non-input events (e.g. SDL_WINDOWEVENT) are preserved.
class WebJspiInputIsolator {
public:
    enum class EventKind : int {
        NonInput = 0,
        KeyDown = 1,
        KeyUp = 2,
        TextInput = 3,
        MouseDown = 4,
        MouseUp = 5,
        MouseMotion = 6,
        MouseWheel = 7,
        FingerDown = 8,
        FingerUp = 9,
        FingerMotion = 10,
    };

    // Returns true if the event should enter SDL's event queue, false to drop.
    bool filterEvent(EventKind kind, int64_t id, bool suspended) {
        if(kind == EventKind::NonInput)
            return true;

        if(suspended) {
            switch(kind) {
                case EventKind::KeyDown:
                    if(pressedKeys_.count(id) == 0)
                        suppressedKeys_.insert(id);
                    return false;
                case EventKind::KeyUp:
                    if(suppressedKeys_.erase(id) > 0)
                        return false;
                    if(pressedKeys_.erase(id) > 0)
                        return true;
                    return false;
                case EventKind::MouseDown:
                    if(pressedMouseButtons_.count(id) == 0)
                        suppressedMouseButtons_.insert(id);
                    return false;
                case EventKind::MouseUp:
                    if(suppressedMouseButtons_.erase(id) > 0)
                        return false;
                    if(pressedMouseButtons_.erase(id) > 0) {
                        ++cancelledMouseUpCount_[id];
                        return true;
                    }
                    return false;
                case EventKind::FingerDown:
                    if(pressedFingers_.count(id) == 0)
                        suppressedFingers_.insert(id);
                    return false;
                case EventKind::FingerUp:
                    if(suppressedFingers_.erase(id) > 0)
                        return false;
                    if(pressedFingers_.erase(id) > 0) {
                        ++cancelledFingerUpCount_[id];
                        return true;
                    }
                    return false;
                case EventKind::FingerMotion:
                case EventKind::MouseMotion:
                case EventKind::MouseWheel:
                case EventKind::TextInput:
                    return false;
                case EventKind::NonInput:
                    return true;
            }
            return false;
        }

        switch(kind) {
            case EventKind::KeyDown:
                suppressedKeys_.erase(id);
                pressedKeys_.insert(id);
                return true;
            case EventKind::KeyUp:
                if(suppressedKeys_.erase(id) > 0)
                    return false;
                pressedKeys_.erase(id);
                return true;
            case EventKind::MouseDown:
                suppressedMouseButtons_.erase(id);
                pressedMouseButtons_.insert(id);
                return true;
            case EventKind::MouseUp:
                if(suppressedMouseButtons_.erase(id) > 0)
                    return false;
                pressedMouseButtons_.erase(id);
                return true;
            case EventKind::FingerDown:
                suppressedFingers_.erase(id);
                pressedFingers_.insert(id);
                return true;
            case EventKind::FingerMotion:
                return suppressedFingers_.count(id) == 0;
            case EventKind::FingerUp:
                if(suppressedFingers_.erase(id) > 0)
                    return false;
                pressedFingers_.erase(id);
                return true;
            case EventKind::MouseMotion:
            case EventKind::MouseWheel:
            case EventKind::TextInput:
            case EventKind::NonInput:
                return true;
        }
        return true;
    }

    // Consumes one queued cancel marker for a finger that was pressed before a
    // JSPI stall and lifted during the stall. Preserves FIFO ordering even when
    // mobile browsers reuse fingerId=0 for subsequent touches.
    bool consumeCancelledFingerUp(int64_t fingerId) {
        auto it = cancelledFingerUpCount_.find(fingerId);
        if(it == cancelledFingerUpCount_.end() || it->second == 0)
            return false;
        if(--it->second == 0)
            cancelledFingerUpCount_.erase(it);
        return true;
    }

    // Consumes one queued cancel marker for a mouse button pressed before a
    // JSPI stall and released during the stall, so the release clears button
    // capture/state without emitting a phantom post-stall click.
    bool consumeCancelledMouseUp(int64_t button) {
        auto it = cancelledMouseUpCount_.find(button);
        if(it == cancelledMouseUpCount_.end() || it->second == 0)
            return false;
        if(--it->second == 0)
            cancelledMouseUpCount_.erase(it);
        return true;
    }

private:
    std::unordered_set<int64_t> pressedKeys_;
    std::unordered_set<int64_t> suppressedKeys_;
    std::unordered_set<int64_t> pressedMouseButtons_;
    std::unordered_set<int64_t> suppressedMouseButtons_;
    std::unordered_set<int64_t> pressedFingers_;
    std::unordered_set<int64_t> suppressedFingers_;
    std::unordered_map<int64_t, uint32_t> cancelledFingerUpCount_;
    std::unordered_map<int64_t, uint32_t> cancelledMouseUpCount_;
};

} // namespace tvp::web

#ifdef __EMSCRIPTEN__

#include <emscripten/threading.h>

extern "C" {
void krkr2_web_jspi_suspend_begin(void);
void krkr2_web_jspi_suspend_end(void);
int krkr2_web_is_jspi_suspended(void);
int krkr2_web_filter_input_event(int kind, int64_t id);
int krkr2_web_consume_cancelled_finger_up(int64_t finger_id);
int krkr2_web_consume_cancelled_mouse_up(int64_t button);
void krkr2_web_set_mouse_up_cancelled(int cancelled);
int krkr2_web_is_mouse_up_cancelled(void);
}

class TVPWebJspiSuspendScope final {
public:
    TVPWebJspiSuspendScope() noexcept
        : active_(emscripten_is_main_runtime_thread() != 0) {
        if(active_)
            krkr2_web_jspi_suspend_begin();
    }
    ~TVPWebJspiSuspendScope() {
        if(active_)
            krkr2_web_jspi_suspend_end();
    }
    TVPWebJspiSuspendScope(const TVPWebJspiSuspendScope &) = delete;
    TVPWebJspiSuspendScope &operator=(const TVPWebJspiSuspendScope &) = delete;

private:
    bool active_;
};

#endif // __EMSCRIPTEN__
