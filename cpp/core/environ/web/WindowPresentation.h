#pragma once
#include <cstdint>
#include <numeric>

namespace KirikiriWeb {

struct WindowSize { int width, height; };

// Web has one virtual display inside the canvas. Its fullscreen state does
// not request browser fullscreen or change the user's windowed zoom setting.
class FullScreenWindow {
    bool enabled_ = false;
    WindowSize normal_{0, 0};
public:
    bool enabled() const { return enabled_; }
    bool setEnabled(bool value, WindowSize current) {
        if(value == enabled_) return false;
        if(value) normal_ = current;
        enabled_ = value;
        return true;
    }
    void resizeNormal(WindowSize size) { normal_ = size; }
    WindowSize normalSize() const { return normal_; }
};

struct FullScreenFit {
    int numer = 0, denom = 1;
    double x = 0, y = 0;
    bool valid() const { return numer > 0 && denom > 0; }
};

inline FullScreenFit fitFullScreen(WindowSize view, WindowSize paint) {
    if(view.width <= 0 || view.height <= 0 || paint.width <= 0 || paint.height <= 0)
        return {};
    const bool widthFits = std::int64_t(view.width) * paint.height <=
                           std::int64_t(view.height) * paint.width;
    int numer = widthFits ? view.width : view.height;
    int denom = widthFits ? paint.width : paint.height;
    const int divisor = std::gcd(numer, denom);
    numer /= divisor; denom /= divisor;
    const double scale = double(numer) / denom;
    return {numer, denom, (view.width - paint.width * scale) / 2,
                          (view.height - paint.height * scale) / 2};
}

struct WindowViewportLayout {
    float scale = 1.0f;
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    bool valid = false;
};

inline WindowViewportLayout fitWindowToViewport(WindowSize view,
                                                WindowSize content) {
    if(view.width <= 0 || view.height <= 0 || content.width <= 0 ||
       content.height <= 0) {
        return {};
    }
    const float r = float(view.width) / float(view.height);
    const float R = float(content.width) / float(content.height);
    if(R > r) {
        const float scale = float(view.width) / float(content.width);
        return {scale, 0.0f, (float(view.height) - float(content.height) * scale) * 0.5f, true};
    }
    const float scale = float(view.height) / float(content.height);
    return {scale, (float(view.width) - float(content.width) * scale) * 0.5f, 0.0f, true};
}

// Present a modal window at the underlying host window's logical-to-viewport
// scale (clamped so the modal never overflows the viewport) and centered within
// the host window's pillarboxed/letterboxed presentation area.
inline WindowViewportLayout fitModalOverHost(WindowSize view,
                                             WindowSize hostContent,
                                             WindowSize modalContent) {
    const auto modalFit = fitWindowToViewport(view, modalContent);
    if(!modalFit.valid) {
        return {};
    }
    const auto hostFit = fitWindowToViewport(view, hostContent);
    if(!hostFit.valid) {
        return modalFit;
    }
    const float scale =
        hostFit.scale < modalFit.scale ? hostFit.scale : modalFit.scale;
    const float modalW = float(modalContent.width) * scale;
    const float modalH = float(modalContent.height) * scale;
    const float hostW = float(hostContent.width) * hostFit.scale;
    const float hostH = float(hostContent.height) * hostFit.scale;
    const float centerX = hostFit.offsetX + hostW * 0.5f;
    const float centerY = hostFit.offsetY + hostH * 0.5f;
    float offsetX = centerX - modalW * 0.5f;
    float offsetY = centerY - modalH * 0.5f;
    if(offsetX < 0.0f) {
        offsetX = 0.0f;
    } else if(offsetX + modalW > float(view.width)) {
        offsetX = (float(view.width) - modalW) * 0.5f;
    }
    if(offsetY < 0.0f) {
        offsetY = 0.0f;
    } else if(offsetY + modalH > float(view.height)) {
        offsetY = (float(view.height) - modalH) * 0.5f;
    }
    return {scale, offsetX, offsetY, true};
}

} // namespace KirikiriWeb
