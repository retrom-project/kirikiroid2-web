#include <cassert>
#include <cstring>

#include "cpp/plugins/WebWindowMetrics.h"

using WindowExWeb::Rect;
using WindowExWeb::hitTestClient;
using WindowExWeb::kSystemMetrics;
using WindowExWeb::resolveSystemMetric;

namespace {

int findMetricId(const char *name) {
    for(const auto &entry : kSystemMetrics) {
        if(std::strcmp(entry.name, name) == 0)
            return entry.id;
    }
    return -1;
}

} // namespace

int main() {
    // Key Win32 metric names used by KAGEX pseudo-fullscreen and layout scripts
    // must exist in System.metrics and resolve cleanly.
    const int cyMenu = findMetricId("CYMENU");
    assert(cyMenu == 15);
    assert(resolveSystemMetric(cyMenu, 1280, 720) == 0);

    const int cxScreen = findMetricId("CXSCREEN");
    const int cyScreen = findMetricId("CYSCREEN");
    assert(cxScreen == 0);
    assert(cyScreen == 1);
    assert(resolveSystemMetric(cxScreen, 1280, 720) == 1280);
    assert(resolveSystemMetric(cyScreen, 1280, 720) == 720);
    assert(resolveSystemMetric(findMetricId("CXFULLSCREEN"), 1920, 1080) == 1920);
    assert(resolveSystemMetric(findMetricId("CYFULLSCREEN"), 1920, 1080) == 1080);
    assert(resolveSystemMetric(findMetricId("CMONITORS"), 1280, 720) == 1);
    assert(resolveSystemMetric(findMetricId("CYCAPTION"), 1280, 720) == 0);
    assert(resolveSystemMetric(findMetricId("CXFRAME"), 1280, 720) == 0);
    assert(resolveSystemMetric(findMetricId("CYFRAME"), 1280, 720) == 0);
    assert(resolveSystemMetric(findMetricId("CXBORDER"), 1280, 720) == 0);
    assert(resolveSystemMetric(findMetricId("CYBORDER"), 1280, 720) == 0);
    assert(findMetricId("NONEXISTENT_METRIC") == -1);

    // Non-client hit test returns HTCLIENT inside window bounds and HTNOWHERE
    // outside (including negative coordinates), never HTMENU (5).
    constexpr int kHtNoWhere = 0;
    constexpr int kHtClient = 1;
    const Rect win{100, 50, 1280, 720};
    assert(hitTestClient(100, 50, win, kHtClient, kHtNoWhere) == kHtClient);
    assert(hitTestClient(740, 410, win, kHtClient, kHtNoWhere) == kHtClient);
    assert(hitTestClient(1379, 769, win, kHtClient, kHtNoWhere) == kHtClient);
    assert(hitTestClient(1380, 769, win, kHtClient, kHtNoWhere) == kHtNoWhere);
    assert(hitTestClient(100, 770, win, kHtClient, kHtNoWhere) == kHtNoWhere);
    assert(hitTestClient(99, 50, win, kHtClient, kHtNoWhere) == kHtNoWhere);
    assert(hitTestClient(-10, -20, win, kHtClient, kHtNoWhere) == kHtNoWhere);

    const Rect empty{0, 0, 0, 0};
    assert(hitTestClient(0, 0, empty, kHtClient, kHtNoWhere) == kHtNoWhere);
    return 0;
}
