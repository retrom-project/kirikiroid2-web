#include <algorithm>
#include <cassert>
#include <cmath>
#include <cstdint>
#include <iostream>
#include <limits>

using tjs_int = int;
struct tTVPPointD {
    double x;
    double y;
};
struct tTVPRect {
    int left, top, right, bottom;
    int get_width() const { return right - left; }
    int get_height() const { return bottom - top; }
};

#include "production-quad-helpers.h"

int main() {
    // 1. 90-degree rotated sprite (26x26) inside 1920x1080 clip must be detected
    //    as a parallelogram and clipped tightly to [0, 0, 26, 26].
    {
        const tTVPPointD lt{25.5, -0.5};
        const tTVPPointD rt{25.5, 25.5};
        const tTVPPointD rb{-0.5, 25.5};
        const tTVPPointD lb{-0.5, -0.5};
        assert(isParallelogramQuad(lt, rt, rb, lb));

        tTVPRect rcdest{0, 0, 0, 0};
        const tTVPRect rcclip{0, 0, 1920, 1080};
        assert(computeClippedQuadBounds(lt, rt, rb, lb, rcclip, rcdest));
        assert(rcdest.left == 0);
        assert(rcdest.top == 0);
        assert(rcdest.right == 26);
        assert(rcdest.bottom == 26);
    }

    // 2. Arbitrary rotated/sheared parallelogram inside clip.
    {
        const tTVPPointD lt{100.2, 50.8};
        const tTVPPointD rt{140.2, 60.8};
        const tTVPPointD lb{90.2, 110.8};
        const tTVPPointD rb{130.2, 120.8};
        assert(isParallelogramQuad(lt, rt, rb, lb));

        tTVPRect rcdest{0, 0, 0, 0};
        const tTVPRect rcclip{0, 0, 1280, 720};
        assert(computeClippedQuadBounds(lt, rt, rb, lb, rcclip, rcdest));
        assert(rcdest.left == 90);
        assert(rcdest.top == 50);
        assert(rcdest.right == 141);
        assert(rcdest.bottom == 121);
    }

    // 3. Perspective trapezoid must NOT be misclassified as a parallelogram.
    {
        const tTVPPointD lt{10.0, 10.0};
        const tTVPPointD rt{90.0, 10.0};
        const tTVPPointD rb{110.0, 80.0};
        const tTVPPointD lb{0.0, 80.0};
        assert(!isParallelogramQuad(lt, rt, rb, lb));

        tTVPRect rcdest{0, 0, 0, 0};
        const tTVPRect rcclip{20, 20, 100, 70};
        assert(computeClippedQuadBounds(lt, rt, rb, lb, rcclip, rcdest));
        assert(rcdest.left == 20);
        assert(rcdest.top == 20);
        assert(rcdest.right == 100);
        assert(rcdest.bottom == 70);
    }

    // 4. Completely off-screen quad must return false without integer overflow.
    {
        const tTVPPointD lt{-1e12, -1e12};
        const tTVPPointD rt{-1e12 + 50.0, -1e12};
        const tTVPPointD rb{-1e12 + 50.0, -1e12 + 50.0};
        const tTVPPointD lb{-1e12, -1e12 + 50.0};
        tTVPRect rcdest{0, 0, 0, 0};
        const tTVPRect rcclip{0, 0, 1280, 720};
        assert(!computeClippedQuadBounds(lt, rt, rb, lb, rcclip, rcdest));
    }

    // 5. Non-finite coordinates safely fall back to rcclip.
    {
        const double inf = std::numeric_limits<double>::infinity();
        const tTVPPointD lt{inf, 0.0};
        const tTVPPointD rt{10.0, 0.0};
        const tTVPPointD rb{10.0, 10.0};
        const tTVPPointD lb{0.0, 10.0};
        tTVPRect rcdest{0, 0, 0, 0};
        const tTVPRect rcclip{5, 6, 100, 200};
        assert(computeClippedQuadBounds(lt, rt, rb, lb, rcclip, rcdest));
        assert(rcdest.left == 5 && rcdest.top == 6 && rcdest.right == 100 &&
               rcdest.bottom == 200);
    }

    std::cout << "Software quad bounds clipping and parallelogram detection passed\n";
    return 0;
}
