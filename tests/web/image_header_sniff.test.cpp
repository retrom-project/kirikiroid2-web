#include "cpp/core/visual/ImageHeaderSniff.h"
#include <cassert>
#include <cstdint>

int main() {
    using KirikiriVisual::isJpegHeader;

    // Standard APP0 (JFIF) and APP1 (Exif) and APP15 headers.
    const std::uint8_t jfif[16] = {0xFF, 0xD8, 0xFF, 0xE0, 0x00, 0x10, 'J', 'F'};
    const std::uint8_t exif[16] = {0xFF, 0xD8, 0xFF, 0xE1, 0x00, 0x10, 'E', 'x'};
    const std::uint8_t app15[16] = {0xFF, 0xD8, 0xFF, 0xEF, 0x00, 0x02};
    assert(isJpegHeader(jfif, sizeof(jfif)));
    assert(isJpegHeader(exif, sizeof(exif)));
    assert(isJpegHeader(app15, sizeof(app15)));

    // Valid non-APPn JPEG headers: DQT (FF DB), SOF0 (FF C0), SOF2 (FF C2),
    // DHT (FF C4), COM (FF FE), and FF marker fill bytes before DQT.
    const std::uint8_t dqt[16] = {0xFF, 0xD8, 0xFF, 0xDB, 0x00, 0x43, 0x00, 0x08};
    const std::uint8_t sof0[16] = {0xFF, 0xD8, 0xFF, 0xC0, 0x00, 0x11};
    const std::uint8_t sof2[16] = {0xFF, 0xD8, 0xFF, 0xC2, 0x00, 0x11};
    const std::uint8_t dht[16] = {0xFF, 0xD8, 0xFF, 0xC4, 0x00, 0x1F};
    const std::uint8_t com[16] = {0xFF, 0xD8, 0xFF, 0xFE, 0x00, 0x04};
    const std::uint8_t padded[16] = {0xFF, 0xD8, 0xFF, 0xFF, 0xFF, 0xDB, 0x00};
    assert(isJpegHeader(dqt, sizeof(dqt)));
    assert(isJpegHeader(sof0, sizeof(sof0)));
    assert(isJpegHeader(sof2, sizeof(sof2)));
    assert(isJpegHeader(dht, sizeof(dht)));
    assert(isJpegHeader(com, sizeof(com)));
    assert(isJpegHeader(padded, sizeof(padded)));

    // Reject byte-stuffed 0x00, all-FF, truncated buffers, and other formats.
    const std::uint8_t stuffed[16] = {0xFF, 0xD8, 0xFF, 0x00, 0xDB};
    const std::uint8_t all_ff[16] = {
        0xFF, 0xD8, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
        0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};
    const std::uint8_t png[16] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
    const std::uint8_t short_buf[3] = {0xFF, 0xD8, 0xFF};
    assert(!isJpegHeader(stuffed, sizeof(stuffed)));
    assert(!isJpegHeader(all_ff, sizeof(all_ff)));
    assert(!isJpegHeader(png, sizeof(png)));
    assert(!isJpegHeader(short_buf, sizeof(short_buf)));
    assert(!isJpegHeader(nullptr, 16));
    return 0;
}
