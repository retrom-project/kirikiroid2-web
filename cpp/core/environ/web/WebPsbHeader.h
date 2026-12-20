#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace TVPWebPsbHeaderDetail {
    inline std::uint32_t read32(const std::uint8_t *bytes) {
        return std::uint32_t(bytes[0]) | (std::uint32_t(bytes[1]) << 8u) |
            (std::uint32_t(bytes[2]) << 16u) |
            (std::uint32_t(bytes[3]) << 24u);
    }

    inline std::uint32_t checksum(const std::uint8_t *header,
                                  std::size_t length) {
        std::uint32_t a = 1, b = 0;
        for(std::size_t at = 8; at < length; ++at) {
            if(at >= 40 && at < 44) continue;
            a += header[at];
            b += a;
        }
        return ((b % 65521u) << 16u) | (a % 65521u);
    }

    inline bool valid(const std::uint8_t *header, std::size_t length,
                      std::size_t size) {
        if(read32(header + 8) != length ||
           read32(header + 40) != checksum(header, length)) return false;
        for(std::size_t at = 12; at < 40; at += 4) {
            const auto offset = read32(header + at);
            if(offset < length || offset > size) return false;
        }
        const auto names = read32(header + 12);
        const auto entries = read32(header + 36);
        const auto strings = read32(header + 16);
        if(names >= size || entries >= size || names > entries ||
           entries > strings || strings > read32(header + 20) ||
           read32(header + 24) > read32(header + 28) ||
           read32(header + 28) > read32(header + 32)) return false;
        for(std::size_t at = 44; at < length; at += 4) {
            if(read32(header + at) > size) return false;
        }
        return true;
    }

    struct PsbArrayView {
        std::uint32_t count = 0;
        std::uint32_t width = 0;
        std::uint32_t nBytes = 0;
        const std::uint8_t *data = nullptr;
    };

    inline std::uint32_t readLE(const std::uint8_t *p, std::uint32_t width) {
        std::uint32_t v = 0;
        for(std::uint32_t i = 0; i < width; ++i) {
            v |= std::uint32_t(p[i]) << (i * 8u);
        }
        return v;
    }

    inline bool parseArray(const std::uint8_t *buf, std::size_t offset,
                           std::size_t limit, PsbArrayView &out) {
        if(offset >= limit) return false;
        const std::uint8_t tag = buf[offset];
        if(tag < 0x0du || tag > 0x10u) return false;
        const std::uint32_t cntBytes = std::uint32_t(tag - 0x0cu);
        const std::size_t headerLen = std::size_t(cntBytes) + 2u;
        if(headerLen > limit - offset) return false;
        const std::uint32_t count = readLE(buf + offset + 1u, cntBytes);
        const std::uint8_t wtag = buf[offset + cntBytes + 1u];
        if(wtag < 0x0du || wtag > 0x10u) return false;
        const std::uint32_t width = std::uint32_t(wtag - 0x0cu);
        const std::uint64_t payload =
            static_cast<std::uint64_t>(count) * width;
        if(payload > limit - offset - headerLen) return false;
        out.count = count;
        out.width = width;
        out.nBytes = static_cast<std::uint32_t>(headerLen + payload);
        out.data = buf + offset + headerLen;
        return true;
    }

    inline std::uint32_t readElem(const PsbArrayView &arr,
                                  std::uint32_t index) {
        return readLE(arr.data + std::size_t(index) * arr.width, arr.width);
    }

    inline bool isValidPsbTag(std::uint8_t tag) {
        switch(tag) {
            case 0x01: case 0x02: case 0x03: case 0x04: case 0x05: case 0x06:
            case 0x07: case 0x08: case 0x09: case 0x0a: case 0x0b: case 0x0c:
            case 0x15: case 0x16: case 0x17: case 0x18: case 0x19: case 0x1a:
            case 0x1b: case 0x1c: case 0x1d: case 0x1e: case 0x1f: case 0x20:
            case 0x21: case 0x23: case 0x24: case 0x25: case 0x26: case 0x27:
            case 0x28: case 0x29: case 0x2c: case 0x2d: case 0x2e: case 0x2f:
            case 0x30: case 0x31: case 0x33: case 0x34: case 0x35: case 0x37:
            case 0x38: case 0x39: case 0x3b: case 0x3c: case 0x3d: case 0x3f:
            case 0x41:
                return true;
            default:
                return false;
        }
    }

    struct BodyOffsets {
        std::uint32_t encrypt = 0;
        std::uint32_t names = 0;
        std::uint32_t strings = 0;
        std::uint32_t stringsData = 0;
        std::uint32_t chunkOffsets = 0;
        std::uint32_t chunkLengths = 0;
        std::uint32_t chunkData = 0;
        std::uint32_t entries = 0;
    };

    inline bool readBodyOffsets(const std::uint8_t *header,
                                std::size_t headerLen, std::size_t size,
                                BodyOffsets &o,
                                bool allowZeroEncrypt = false) {
        if(size < headerLen) return false;
        o.encrypt = read32(header + 8);
        o.names = read32(header + 12);
        o.strings = read32(header + 16);
        o.stringsData = read32(header + 20);
        o.chunkOffsets = read32(header + 24);
        o.chunkLengths = read32(header + 28);
        o.chunkData = read32(header + 32);
        o.entries = read32(header + 36);
        const bool encryptOk =
            (o.encrypt >= headerLen && o.encrypt <= o.names) ||
            (allowZeroEncrypt && o.encrypt == 0 && o.names >= headerLen);
        return encryptOk &&
            o.names < o.entries && o.entries <= o.strings &&
            o.strings <= o.stringsData && o.stringsData <= o.chunkOffsets &&
            o.chunkOffsets <= o.chunkLengths &&
            o.chunkLengths <= o.chunkData && o.chunkData <= size;
    }

    inline bool validateBody(const std::uint8_t *buf, std::size_t baseOffset,
                             std::size_t bufSize, const BodyOffsets &o,
                             bool allowPlainEdgeCases = false) {
        const bool encryptOk =
            o.encrypt >= baseOffset ||
            (allowPlainEdgeCases && o.encrypt == 0 && o.names >= baseOffset);
        if(!encryptOk || o.names < baseOffset || o.chunkOffsets < baseOffset ||
           o.chunkOffsets - baseOffset > bufSize) {
            return false;
        }
        const std::size_t namesRel = o.names - baseOffset;
        const std::size_t entriesRel = o.entries - baseOffset;
        const std::size_t stringsRel = o.strings - baseOffset;
        const std::size_t stringsDataRel = o.stringsData - baseOffset;
        const std::size_t endRel = o.chunkOffsets - baseOffset;

        PsbArrayView charset, namesData, nameIndexes;
        if(!parseArray(buf, namesRel, entriesRel, charset) ||
           charset.count == 0) {
            return false;
        }
        const std::size_t namesDataRel = namesRel + charset.nBytes;
        if(!parseArray(buf, namesDataRel, entriesRel, namesData)) {
            return false;
        }
        const bool namesDataCountOk = allowPlainEdgeCases
            ? (namesData.count >= charset.count)
            : (namesData.count == charset.count);
        if(!namesDataCountOk || readElem(namesData, 0) != 0) {
            return false;
        }
        const std::size_t nameIndexesRel = namesDataRel + namesData.nBytes;
        if(!parseArray(buf, nameIndexesRel, entriesRel, nameIndexes) ||
           nameIndexesRel + nameIndexes.nBytes > entriesRel) {
            return false;
        }

        // Validate every double-array trie entry against PSBRawFile's lookup
        // and parent-walk invariants. Plaintext PSBs may legitimately carry an
        // empty name table (e.g., array or scalar root), whereas ciphertext
        // seed recovery rejects degenerate 0-key candidates.
        if(nameIndexes.count == 0) {
            if(!allowPlainEdgeCases || readElem(charset, 0) >= charset.count) {
                return false;
            }
        } else if(readElem(charset, 0) == 0 ||
                  readElem(charset, 0) >= charset.count) {
            return false;
        }
        for(std::uint32_t idx = 0; idx < nameIndexes.count; ++idx) {
            const std::uint32_t term = readElem(nameIndexes, idx);
            if(term == 0 || term >= charset.count ||
               readElem(charset, term) != idx) {
                return false;
            }
            const std::uint32_t parent = readElem(namesData, term);
            if(parent >= charset.count || readElem(charset, parent) != term) {
                return false;
            }
            std::uint32_t node = parent;
            unsigned steps = 0;
            while(node != 0) {
                const std::uint32_t p = readElem(namesData, node);
                if(p >= charset.count) return false;
                const std::uint32_t base = readElem(charset, p);
                if(node <= base || node - base > 255u) return false;
                node = p;
                if(++steps > 1024u) return false;
            }
        }

        // Validate root node at entries.
        if(entriesRel >= stringsRel) return false;
        const std::uint8_t rootTag = buf[entriesRel];
        if(rootTag == 0x21u) {
            PsbArrayView keys, offsets;
            if(!parseArray(buf, entriesRel + 1u, stringsRel, keys)) {
                return false;
            }
            if(!parseArray(buf, entriesRel + 1u + keys.nBytes, stringsRel,
                           offsets) ||
               keys.count != offsets.count) {
                return false;
            }
            const std::size_t valsBase =
                entriesRel + 1u + keys.nBytes + offsets.nBytes;
            std::uint32_t prevKey = 0;
            for(std::uint32_t i = 0; i < keys.count; ++i) {
                const std::uint32_t k = readElem(keys, i);
                if(k >= nameIndexes.count || (i > 0 && k <= prevKey)) {
                    return false;
                }
                prevKey = k;
                const std::uint32_t off = readElem(offsets, i);
                if(off >= stringsRel - valsBase ||
                   !isValidPsbTag(buf[valsBase + off])) {
                    return false;
                }
            }
        } else if(rootTag == 0x20u) {
            PsbArrayView offsets;
            if(!parseArray(buf, entriesRel + 1u, stringsRel, offsets)) {
                return false;
            }
            const std::size_t valsBase = entriesRel + 1u + offsets.nBytes;
            for(std::uint32_t i = 0; i < offsets.count; ++i) {
                const std::uint32_t off = readElem(offsets, i);
                if(off >= stringsRel - valsBase ||
                   !isValidPsbTag(buf[valsBase + off])) {
                    return false;
                }
            }
        } else if(!allowPlainEdgeCases || !isValidPsbTag(rootTag)) {
            return false;
        }

        // Validate string offset table and NUL termination in stringsData.
        if(stringsRel < stringsDataRel) {
            PsbArrayView strOffsets;
            if(!parseArray(buf, stringsRel, stringsDataRel, strOffsets)) {
                return false;
            }
            const std::size_t strBytes = endRel - stringsDataRel;
            for(std::uint32_t i = 0; i < strOffsets.count; ++i) {
                const std::uint32_t so = readElem(strOffsets, i);
                if(so >= strBytes ||
                   std::memchr(buf + stringsDataRel + so, 0,
                               strBytes - so) == nullptr) {
                    return false;
                }
            }
        }
        return true;
    }

    inline std::uint32_t seedFromFirstWord(std::uint32_t firstWord) {
        constexpr std::uint32_t t0 = 123456789u ^ (123456789u << 11u);
        const std::uint32_t inverse = firstWord ^ t0 ^ (t0 >> 8u);
        return inverse ^ (inverse >> 19u);
    }

    inline void decryptRange(const std::uint8_t *src, std::uint8_t *dst,
                             std::size_t length, std::uint32_t seed) {
        std::uint32_t x = 123456789u;
        std::uint32_t y = 362436069u;
        std::uint32_t z = 521288629u;
        std::uint32_t w = seed;
        std::uint32_t remaining = 0;
        for(std::size_t at = 0; at < length; ++at) {
            if(remaining == 0) {
                const std::uint32_t t = x ^ (x << 11u);
                x = y;
                y = z;
                z = w;
                w = w ^ (w >> 19u) ^ t ^ (t >> 8u);
                remaining = w;
            }
            dst[at] = src[at] ^ static_cast<std::uint8_t>(remaining);
            remaining >>= 8u;
        }
    }

    // Recover an arbitrary 32-bit xorshift128 body seed from PSB double-array
    // trie invariants alone, with zero hardcoded keys or game identity.
    inline bool decodeEncryptedBody(const std::uint8_t *data,
                                    const BodyOffsets &o,
                                    std::vector<std::uint8_t> &decodedBody) {
        if(o.encrypt != o.names) return false;
        const std::size_t bodyLen = o.chunkOffsets - o.encrypt;
        const std::size_t namesBudget = o.entries - o.names;
        if(bodyLen < 16u || namesBudget < 8u) return false;

        const std::uint8_t *enc = data + o.encrypt;
        std::vector<std::uint8_t> candidate;
        bool found = false;
        bool ambiguous = false;
        std::uint32_t foundSeed = 0;

        auto testSeed = [&](std::uint32_t seed) {
            if(ambiguous) return;
            if(found && seed == foundSeed) return;

            std::uint8_t head[16];
            std::uint32_t x = 123456789u;
            std::uint32_t y = 362436069u;
            std::uint32_t z = 521288629u;
            std::uint32_t w = seed;
            std::uint32_t remaining = 0;
            for(std::size_t at = 0; at < 16u; ++at) {
                if(remaining == 0) {
                    const std::uint32_t t = x ^ (x << 11u);
                    x = y;
                    y = z;
                    z = w;
                    w = w ^ (w >> 19u) ^ t ^ (t >> 8u);
                    remaining = w;
                }
                head[at] = enc[at] ^ static_cast<std::uint8_t>(remaining);
                remaining >>= 8u;
            }

            const std::uint8_t tag = head[0];
            if(tag < 0x0du || tag > 0x10u) return;
            const std::uint32_t cntBytes = std::uint32_t(tag - 0x0cu);
            const std::size_t hdrLen = std::size_t(cntBytes) + 2u;
            const std::uint32_t cnt = readLE(head + 1u, cntBytes);
            if(cnt == 0) return;
            const std::uint8_t wtag = head[cntBytes + 1u];
            if(wtag < 0x0du || wtag > 0x10u) return;
            const std::uint32_t elemWidth = std::uint32_t(wtag - 0x0cu);
            if(elemWidth == 1u && cnt > 1024u) return;
            const std::uint64_t charsetBytes =
                static_cast<std::uint64_t>(cnt) * elemWidth + hdrLen;
            if(charsetBytes + cnt + 6u > namesBudget) return;

            const std::size_t availElems = (16u - hdrLen) / elemWidth;
            const std::size_t checkElems =
                std::min<std::size_t>(cnt, availElems);
            for(std::size_t i = 0; i < checkElems; ++i) {
                const std::uint32_t val =
                    readLE(head + hdrLen + i * elemWidth, elemWidth);
                if(val >= cnt || (i == 0 && val == 0)) {
                    return;
                }
            }

            // Before decrypting the entire body, read namesData's array header
            // at offset charsetBytes (reusing head[] bytes when < 16 so small
            // tries never desynchronize the keystream) and verify tag/count.
            if(charsetBytes + hdrLen > bodyLen) return;
            std::size_t at = 16u;
            std::uint8_t ndHdr[8];
            for(std::size_t i = 0; i < hdrLen; ++i) {
                const std::size_t pos =
                    static_cast<std::size_t>(charsetBytes) + i;
                if(pos < 16u) {
                    ndHdr[i] = head[pos];
                } else {
                    while(at <= pos) {
                        if(remaining == 0) {
                            const std::uint32_t t = x ^ (x << 11u);
                            x = y;
                            y = z;
                            z = w;
                            w = w ^ (w >> 19u) ^ t ^ (t >> 8u);
                            remaining = w;
                        }
                        const std::uint8_t kbyte =
                            static_cast<std::uint8_t>(remaining);
                        remaining >>= 8u;
                        if(at == pos) {
                            ndHdr[i] = enc[pos] ^ kbyte;
                        }
                        ++at;
                    }
                }
            }
            if(ndHdr[0] != head[0]) return;
            for(std::uint32_t i = 1u; i <= cntBytes; ++i) {
                if(ndHdr[i] != head[i]) return;
            }
            const std::uint8_t ndWtag = ndHdr[cntBytes + 1u];
            if(ndWtag < 0x0du || ndWtag > 0x10u) return;

            candidate.resize(bodyLen);
            decryptRange(enc, candidate.data(), bodyLen, seed);
            if(!validateBody(candidate.data(), o.encrypt, bodyLen, o, false)) {
                return;
            }
            if(found) {
                ambiguous = true;
                return;
            }
            found = true;
            foundSeed = seed;
            decodedBody.swap(candidate);
        };

        const std::uint32_t e0 = enc[0];
        const std::uint32_t e1 = enc[1];
        const std::uint32_t e2 = enc[2];
        const std::uint32_t e3 = enc[3];

        // First-word width 1 (w1 < 256): 4 possible array tags.
        for(std::uint32_t tag = 0x0du; tag <= 0x10u && !ambiguous; ++tag) {
            testSeed(seedFromFirstWord(e0 ^ tag));
        }

        // First-word width 2 (256 <= w1 < 65536).
        for(std::uint32_t tag = 0x0du; tag <= 0x10u && !ambiguous; ++tag) {
            const std::uint32_t k0 = e0 ^ tag;
            for(std::uint32_t b1 = 0; b1 < 256u && !ambiguous; ++b1) {
                const std::uint32_t k1 = e1 ^ b1;
                if(k1 != 0) {
                    testSeed(seedFromFirstWord(k0 | (k1 << 8u)));
                }
            }
        }

        // First-word width 3 (65536 <= w1 < 16777216).
        {
            const std::uint32_t maxCnt16 = static_cast<std::uint32_t>(
                std::min<std::size_t>(65535u, (namesBudget - 8u) / 2u));
            const std::uint32_t k0 = e0 ^ 0x0eu;
            for(std::uint32_t cnt = 1u; cnt <= maxCnt16 && !ambiguous; ++cnt) {
                const std::uint32_t k2 = e2 ^ (cnt >> 8u);
                if(k2 != 0) {
                    const std::uint32_t w1 =
                        k0 | ((e1 ^ (cnt & 0xffu)) << 8u) | (k2 << 16u);
                    testSeed(seedFromFirstWord(w1));
                }
            }
            if(!ambiguous) {
                const std::uint32_t maxCnt8 = static_cast<std::uint32_t>(
                    std::min<std::size_t>(255u, (namesBudget - 6u) / 2u));
                const std::uint32_t k0d = e0 ^ 0x0du;
                for(std::uint32_t cnt = 1u; cnt <= maxCnt8 && !ambiguous;
                    ++cnt) {
                    const std::uint32_t k1 = e1 ^ cnt;
                    for(std::uint32_t wtag = 0x0du; wtag <= 0x10u && !ambiguous;
                        ++wtag) {
                        const std::uint32_t k2 = e2 ^ wtag;
                        if(k2 != 0) {
                            testSeed(
                                seedFromFirstWord(k0d | (k1 << 8u) | (k2 << 16u)));
                        }
                    }
                }
            }
            if(namesBudget >= 196618u && !ambiguous) {
                const std::uint32_t k0f = e0 ^ 0x0fu;
                for(std::uint32_t b2 = 0; b2 < 256u && !ambiguous; ++b2) {
                    const std::uint32_t k2 = e2 ^ b2;
                    if(k2 == 0) continue;
                    for(std::uint32_t b1 = 0; b1 < 256u && !ambiguous; ++b1) {
                        testSeed(seedFromFirstWord(
                            k0f | ((e1 ^ b1) << 8u) | (k2 << 16u)));
                    }
                }
            }
        }

        // First-word width 4 (w1 >= 16777216).
        {
            const std::uint32_t k0 = e0 ^ 0x0eu;
            for(std::uint32_t wtag = 0x0du; wtag <= 0x10u && !ambiguous;
                ++wtag) {
                const std::uint32_t k3 = e3 ^ wtag;
                if(k3 == 0) continue;
                const std::uint32_t elemWidth = wtag - 0x0cu;
                std::uint32_t maxCnt = static_cast<std::uint32_t>(
                    std::min<std::size_t>(
                        65535u, (namesBudget - 8u) / (elemWidth + 1u)));
                // Double-array trie transitions are charset[p] + uint8 <= 510
                // when charset entries are 1 byte; allow generous headroom.
                if(elemWidth == 1u && maxCnt > 1024u) {
                    maxCnt = 1024u;
                }
                const std::uint32_t hi = k0 | (k3 << 24u);
                for(std::uint32_t cnt = 1u; cnt <= maxCnt && !ambiguous;
                    ++cnt) {
                    const std::uint32_t w1 = hi |
                        ((e1 ^ (cnt & 0xffu)) << 8u) |
                        ((e2 ^ (cnt >> 8u)) << 16u);
                    testSeed(seedFromFirstWord(w1));
                }
            }
            if((namesBudget <= 4096u || !found) && !ambiguous) {
                const std::uint32_t k0d = e0 ^ 0x0du;
                for(std::uint32_t wtag = 0x0du; wtag <= 0x10u && !ambiguous;
                    ++wtag) {
                    const std::uint32_t elemWidth = wtag - 0x0cu;
                    const std::uint32_t maxCnt = static_cast<std::uint32_t>(
                        std::min<std::size_t>(
                            255u, (namesBudget - 6u) / (elemWidth + 1u)));
                    const std::uint32_t k2 = (e2 ^ wtag) << 16u;
                    for(std::uint32_t cnt = 1u; cnt <= maxCnt && !ambiguous;
                        ++cnt) {
                        const std::uint32_t base =
                            k0d | ((e1 ^ cnt) << 8u) | k2;
                        for(std::uint32_t c0 = 1u; c0 < cnt && !ambiguous;
                            ++c0) {
                            const std::uint32_t k3 = e3 ^ c0;
                            if(k3 != 0) {
                                testSeed(
                                    seedFromFirstWord(base | (k3 << 24u)));
                            }
                        }
                    }
                }
            }
            if(namesBudget >= 196618u && !ambiguous) {
                const std::uint32_t k0f = e0 ^ 0x0fu;
                // Bound 24-bit count search so malformed multi-megabyte inputs
                // cannot stall the main thread.
                const std::uint32_t maxCnt24 = static_cast<std::uint32_t>(
                    std::min<std::size_t>(262144u, (namesBudget - 10u) / 3u));
                for(std::uint32_t cnt = 65536u; cnt <= maxCnt24 && !ambiguous;
                    ++cnt) {
                    const std::uint32_t k3 = e3 ^ ((cnt >> 16u) & 0xffu);
                    if(k3 != 0) {
                        const std::uint32_t w1 = k0f |
                            ((e1 ^ (cnt & 0xffu)) << 8u) |
                            ((e2 ^ ((cnt >> 8u) & 0xffu)) << 16u) |
                            (k3 << 24u);
                        testSeed(seedFromFirstWord(w1));
                    }
                }
            }
        }

        return found && !ambiguous;
    }
}

// Web cannot load the PC Emote DLL which normally decodes encrypted PSB headers
// and OEM-seeded PSB bodies. This bounded storage adaptation precedes the
// native PSB owner/view lifetime. Explicit native decrypt filters bypass it at
// the caller.
inline bool TVPWebDecodePsbHeader(std::uint8_t *data, std::size_t size) {
    using namespace TVPWebPsbHeaderDetail;
    if(size < 8 || read32(data) != 0x00425350u) return true;
    const unsigned version = unsigned(data[4]) | (unsigned(data[5]) << 8u);
    const unsigned encrypt = unsigned(data[6]) | (unsigned(data[7]) << 8u);
    if((encrypt & ~3u) != 0) return false;
    if((encrypt & 1u) != 0 && version != 3 && version != 4) return false;

    std::size_t headerLen = 0;
    if(version == 2) headerLen = 40;
    else if(version == 3) headerLen = 44;
    else if(version == 4) headerLen = 56;
    else return encrypt == 0;

    if(size < headerLen) return false;

    std::array<std::uint8_t, 56> workingHeader{};
    std::copy_n(data, headerLen, workingHeader.data());
    bool headerDecoded = false;

    if((encrypt & 1u) != 0) {
        if(valid(data, headerLen, size)) {
            // Repacked v3/v4 PSBs may leave header-encrypt bit 0 set on an
            // already-plaintext header whose offsets and Adler-32 checksum
            // already validate verbatim. Accept it and clear the flag without
            // XORing over plaintext bytes.
            headerDecoded = true;
        } else {
            const auto first = read32(data + 8) ^ std::uint32_t(headerLen);
            std::array<std::uint8_t, 56> accepted{};
            bool found = false;
            // The native stream refills when the remaining word becomes zero, so
            // its first word can occupy one through four bytes. The header
            // checksum and offsets validate the result before any input byte is
            // changed.
            for(unsigned width = 1; width <= 4; ++width) {
                const auto mask = width == 4 ? UINT32_MAX :
                    (std::uint32_t(1) << (width * 8u)) - 1u;
                const auto word = first & mask;
                if(width > 1 && (word >> ((width - 1u) * 8u)) == 0) continue;
                std::array<std::uint8_t, 56> candidate{};
                std::copy_n(data, headerLen, candidate.data());
                decryptRange(data + 8, candidate.data() + 8, headerLen - 8,
                             seedFromFirstWord(word));
                if(!valid(candidate.data(), headerLen, size)) continue;
                if(found && !std::equal(candidate.begin(),
                                        candidate.begin() + headerLen,
                                        accepted.begin())) return false;
                accepted = candidate;
                found = true;
            }
            if(!found) return false;
            workingHeader = accepted;
            headerDecoded = true;
        }
    }

    const bool bodyFlagged = (encrypt & 2u) != 0;
    // PSB v3/v4 explicitly signals body encryption with bit 1 (encrypt & 2).
    // When bit 1 is clear on v3/v4, preserve the header-only contract so valid
    // plain bodies (empty tries, scalar roots, non-monotonic chunk/string
    // layouts accepted by valid()) are never rejected.
    if((version == 3 || version == 4) && !bodyFlagged) {
        if(headerDecoded) {
            std::memcpy(data + 8, workingHeader.data() + 8, headerLen - 8);
            data[6] = data[7] = 0;
        }
        return true;
    }

    BodyOffsets offsets{};
    if(!readBodyOffsets(workingHeader.data(), headerLen, size, offsets,
                        !bodyFlagged)) {
        return false;
    }

    const bool plainBodyOk =
        !bodyFlagged && validateBody(data, 0, size, offsets, true);
    std::vector<std::uint8_t> decodedBody;
    bool bodyDecoded = false;

    if(!plainBodyOk) {
        if(offsets.encrypt < headerLen || offsets.encrypt > offsets.names ||
           !decodeEncryptedBody(data, offsets, decodedBody)) {
            return false;
        }
        bodyDecoded = true;
    }

    if(headerDecoded) {
        std::memcpy(data + 8, workingHeader.data() + 8, headerLen - 8);
    }
    if(bodyDecoded) {
        std::memcpy(data + offsets.encrypt, decodedBody.data(),
                    decodedBody.size());
    }
    if(headerDecoded || bodyFlagged) {
        data[6] = data[7] = 0;
    }
    return true;
}
