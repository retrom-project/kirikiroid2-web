#pragma once

#include <cstddef>
#include <cstdint>

namespace KirikiriVisual {

// ITU-T T.81 JPEG streams start with SOI (FF D8) followed by a marker
// (FF <marker>), optionally preceded by FF fill bytes; 0x00 is byte-stuffing
// and not a valid marker.
inline bool isJpegHeader(const std::uint8_t *header, std::size_t size) {
    if(!header || size < 4 || header[0] != 0xFF || header[1] != 0xD8 ||
       header[2] != 0xFF) {
        return false;
    }
    for(std::size_t i = 3; i < size; ++i) {
        if(header[i] == 0xFF) {
            continue;
        }
        return header[i] != 0x00;
    }
    return false;
}

} // namespace KirikiriVisual
