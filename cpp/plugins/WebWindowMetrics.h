#pragma once

#include <cstddef>

#include "WebWindowPlacement.h"

namespace WindowExWeb {

struct SystemMetricEntry {
    const char *name;
    int id;
};

// Standard Win32 GetSystemMetrics() keys (without the "SM_" prefix), matching
// upstream wamsoft/windowEx's System.metrics table.
inline constexpr SystemMetricEntry kSystemMetrics[] = {
    {"CXSCREEN", 0},
    {"CYSCREEN", 1},
    {"CXVSCROLL", 2},
    {"CYHSCROLL", 3},
    {"CYCAPTION", 4},
    {"CXBORDER", 5},
    {"CYBORDER", 6},
    {"CXDLGFRAME", 7},
    {"CXFIXEDFRAME", 7},
    {"CYDLGFRAME", 8},
    {"CYFIXEDFRAME", 8},
    {"CYVTHUMB", 9},
    {"CXHTHUMB", 10},
    {"CXICON", 11},
    {"CYICON", 12},
    {"CXCURSOR", 13},
    {"CYCURSOR", 14},
    {"CYMENU", 15},
    {"CXFULLSCREEN", 16},
    {"CYFULLSCREEN", 17},
    {"CYKANJIWINDOW", 18},
    {"MOUSEPRESENT", 19},
    {"CYVSCROLL", 20},
    {"CXHSCROLL", 21},
    {"DEBUG", 22},
    {"SWAPBUTTON", 23},
    {"CXMIN", 28},
    {"CYMIN", 29},
    {"CXSIZE", 30},
    {"CYSIZE", 31},
    {"CXFRAME", 32},
    {"CXSIZEFRAME", 32},
    {"CYFRAME", 33},
    {"CYSIZEFRAME", 33},
    {"CXMINTRACK", 34},
    {"CYMINTRACK", 35},
    {"CXDOUBLECLK", 36},
    {"CYDOUBLECLK", 37},
    {"CXICONSPACING", 38},
    {"CYICONSPACING", 39},
    {"MENUDROPALIGNMENT", 40},
    {"PENWINDOWS", 41},
    {"DBCSENABLED", 42},
    {"CMOUSEBUTTONS", 43},
    {"SECURE", 44},
    {"CXEDGE", 45},
    {"CYEDGE", 46},
    {"CXMINSPACING", 47},
    {"CYMINSPACING", 48},
    {"CXSMICON", 49},
    {"CYSMICON", 50},
    {"CYSMCAPTION", 51},
    {"CXSMSIZE", 52},
    {"CYSMSIZE", 53},
    {"CXMENUSIZE", 54},
    {"CYMENUSIZE", 55},
    {"ARRANGE", 56},
    {"CXMINIMIZED", 57},
    {"CYMINIMIZED", 58},
    {"CXMAXTRACK", 59},
    {"CYMAXTRACK", 60},
    {"CXMAXIMIZED", 61},
    {"CYMAXIMIZED", 62},
    {"NETWORK", 63},
    {"CLEANBOOT", 67},
    {"CXDRAG", 68},
    {"CYDRAG", 69},
    {"SHOWSOUNDS", 70},
    {"CXMENUCHECK", 71},
    {"CYMENUCHECK", 72},
    {"SLOWMACHINE", 73},
    {"MIDEASTENABLED", 74},
    {"MOUSEWHEELPRESENT", 75},
    {"XVIRTUALSCREEN", 76},
    {"YVIRTUALSCREEN", 77},
    {"CXVIRTUALSCREEN", 78},
    {"CYVIRTUALSCREEN", 79},
    {"CMONITORS", 80},
    {"SAMEDISPLAYFORMAT", 81},
    {"IMMENABLED", 82},
    {"CXFOCUSBORDER", 83},
    {"CYFOCUSBORDER", 84},
    {"TABLETPC", 86},
    {"MEDIACENTER", 87},
    {"STARTER", 88},
    {"SERVERR2", 89},
    {"MOUSEHORIZONTALWHEELPRESENT", 91},
    {"CXPADDEDBORDER", 92},
    {"DIGITIZER", 94},
    {"MAXIMUMTOUCHES", 95},
    {"REMOTESESSION", 0x1000},
    {"SHUTTINGDOWN", 0x2000},
    {"REMOTECONTROL", 0x2001},
};

inline int resolveSystemMetric(int metricId, int screenWidth,
                               int screenHeight) {
    switch(metricId) {
        case 0:  // SM_CXSCREEN
        case 16: // SM_CXFULLSCREEN
        case 59: // SM_CXMAXTRACK
        case 61: // SM_CXMAXIMIZED
        case 78: // SM_CXVIRTUALSCREEN
            return screenWidth > 0 ? screenWidth : 0;
        case 1:  // SM_CYSCREEN
        case 17: // SM_CYFULLSCREEN
        case 60: // SM_CYMAXTRACK
        case 62: // SM_CYMAXIMIZED
        case 79: // SM_CYVIRTUALSCREEN
            return screenHeight > 0 ? screenHeight : 0;
        case 11: // SM_CXICON
        case 12: // SM_CYICON
        case 13: // SM_CXCURSOR
        case 14: // SM_CYCURSOR
            return 32;
        case 49: // SM_CXSMICON
        case 50: // SM_CYSMICON
            return 16;
        case 36: // SM_CXDOUBLECLK
        case 37: // SM_CYDOUBLECLK
        case 68: // SM_CXDRAG
        case 69: // SM_CYDRAG
            return 4;
        case 38: // SM_CXICONSPACING
        case 39: // SM_CYICONSPACING
            return 75;
        case 43: // SM_CMOUSEBUTTONS
            return 3;
        case 56: // SM_ARRANGE
            return 8;
        case 63: // SM_NETWORK
            return 3;
        case 19: // SM_MOUSEPRESENT
        case 42: // SM_DBCSENABLED
        case 75: // SM_MOUSEWHEELPRESENT
        case 80: // SM_CMONITORS
        case 81: // SM_SAMEDISPLAYFORMAT
        case 82: // SM_IMMENABLED
        case 83: // SM_CXFOCUSBORDER
        case 84: // SM_CYFOCUSBORDER
        case 91: // SM_MOUSEHORIZONTALWHEELPRESENT
            return 1;
        default:
            // Virtual borderless viewport has zero OS chrome (menu bar,
            // title bar, borders, scrollbars, padded borders).
            return 0;
    }
}

inline int hitTestClient(int x, int y, const Rect &windowRect, int htClient,
                         int htNoWhere) {
    if(windowRect.width > 0 && windowRect.height > 0 &&
       x >= windowRect.x && x < windowRect.x + windowRect.width &&
       y >= windowRect.y && y < windowRect.y + windowRect.height) {
        return htClient;
    }
    return htNoWhere;
}

} // namespace WindowExWeb
