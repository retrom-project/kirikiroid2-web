#include "cpp/core/environ/web/WebPsbHeader.h"

#include <cassert>
#include <fstream>
#include <iterator>
#include <vector>

int main(int argc, char **argv) {
    assert(argc > 1);
    for(int file = 1; file < argc; ++file) {
        std::ifstream input(argv[file], std::ios::binary);
        assert(input);
        const std::vector<std::uint8_t> original(
            (std::istreambuf_iterator<char>(input)),
            std::istreambuf_iterator<char>());
        assert(original.size() >= 64);
        const unsigned version =
            unsigned(original[4]) | (unsigned(original[5]) << 8u);
        const std::size_t length =
            version == 4 ? 56 : (version == 3 ? 44 : 40);

        auto decoded = original;
        assert(TVPWebDecodePsbHeader(decoded.data(), decoded.size()));
        assert(decoded[6] == 0 && decoded[7] == 0);

        TVPWebPsbHeaderDetail::BodyOffsets offsets{};
        assert(TVPWebPsbHeaderDetail::readBodyOffsets(
            decoded.data(), length, decoded.size(), offsets));
        assert(TVPWebPsbHeaderDetail::validateBody(
            decoded.data(), 0, decoded.size(), offsets));

        // Idempotent once decoded (also covers plain PSBs).
        auto repeated = decoded;
        assert(TVPWebDecodePsbHeader(repeated.data(), repeated.size()));
        assert(repeated == decoded);

        if((original[6] & 1u) != 0) {
            assert(TVPWebPsbHeaderDetail::valid(decoded.data(), length,
                                                decoded.size()));
            assert(!std::equal(original.begin(), original.begin() + length,
                               decoded.begin()));
            if((original[6] & 2u) == 0) {
                assert(std::equal(original.begin() + length, original.end(),
                                  decoded.begin() + length));
            }
            // Corrupt only the existing input, without manufacturing a PSB fixture.
            for(std::size_t at = 8; at < length; ++at) {
                auto corrupted = original;
                corrupted[at] ^= 1;
                const auto before = corrupted;
                assert(!TVPWebDecodePsbHeader(corrupted.data(),
                                              corrupted.size()));
                assert(corrupted == before);
            }
        } else if(decoded != original) {
            // Encrypted body (e.g., OEM-seeded PSB v2): header and chunks stay
            // untouched, only [offsetEncrypt, offsetChunkOffsets) changes.
            assert(std::equal(original.begin(),
                              original.begin() + offsets.encrypt,
                              decoded.begin()));
            assert(std::equal(original.begin() + offsets.chunkOffsets,
                              original.end(),
                              decoded.begin() + offsets.chunkOffsets));
            for(std::size_t at = offsets.names; at < offsets.names + 16; ++at) {
                auto corrupted = original;
                corrupted[at] ^= 1;
                const auto before = corrupted;
                assert(!TVPWebDecodePsbHeader(corrupted.data(),
                                              corrupted.size()));
                assert(corrupted == before);
            }
            // Re-encrypt the existing decoded PSB with seeds exercising all
            // four first-word widths (including first word == 0) to prove no
            // hardcoded seed is involved.
            const std::uint32_t targetFirstWords[] = {
                0x00000000u, 0x0000005Au, 0x0000AB12u, 0x00C34567u, 0xDEADBEEFu,
            };
            for(std::uint32_t firstWord : targetFirstWords) {
                const std::uint32_t seed =
                    TVPWebPsbHeaderDetail::seedFromFirstWord(firstWord);
                auto reencrypted = decoded;
                TVPWebPsbHeaderDetail::decryptRange(
                    decoded.data() + offsets.encrypt,
                    reencrypted.data() + offsets.encrypt,
                    offsets.chunkOffsets - offsets.encrypt, seed);
                assert(reencrypted != decoded);
                assert(TVPWebDecodePsbHeader(reencrypted.data(),
                                             reencrypted.size()));
                assert(reencrypted == decoded);
            }
        }

        for(std::size_t size = 8; size < length; ++size) {
            auto truncated = original;
            assert(!TVPWebDecodePsbHeader(truncated.data(), size));
            assert(truncated == original);
        }
    }

    // Exercise boundary layouts that real PSBs can produce without committing
    // extra binary fixtures: tiny encrypted tries (charsetBytes < 16), plain
    // empty-trie / scalar-root v2 PSBs, v4 encrypt==1 header-only PSBs, v4
    // encrypt==3 header+body PSBs, and padded tag==0x0d tries (namesBudget>4096).
    {
        auto write32 = [](std::vector<std::uint8_t> &buf, std::size_t off,
                          std::uint32_t v) {
            buf[off] = static_cast<std::uint8_t>(v & 0xffu);
            buf[off + 1] = static_cast<std::uint8_t>((v >> 8u) & 0xffu);
            buf[off + 2] = static_cast<std::uint8_t>((v >> 16u) & 0xffu);
            buf[off + 3] = static_cast<std::uint8_t>((v >> 24u) & 0xffu);
        };
        auto pushArr1 = [](std::vector<std::uint8_t> &buf,
                           std::initializer_list<std::uint8_t> elems) {
            buf.push_back(0x0du);
            buf.push_back(static_cast<std::uint8_t>(elems.size()));
            buf.push_back(0x0du);
            buf.insert(buf.end(), elems.begin(), elems.end());
        };
        auto buildV2 = [&](int mode) {
            // mode 0: tiny 3-node trie (charsetBytes=6 < 16)
            // mode 1: empty trie (root array [])
            // mode 2: scalar root with valid 3-node trie
            // mode 3: 15-byte charset spanning head[0..15] into ndHdr (charsetBytes=14 < 16, ndHdr straddles byte 16)
            std::vector<std::uint8_t> buf(40, 0);
            buf[0] = 'P'; buf[1] = 'S'; buf[2] = 'B'; buf[3] = 0;
            buf[4] = 2; buf[5] = 0;
            if(mode == 1) {
                pushArr1(buf, {0});
                pushArr1(buf, {0});
                pushArr1(buf, {});
            } else if(mode == 3) {
                // cnt=11, hdrLen=3 -> charsetBytes=14, so ndHdr occupies bytes 14, 15, 16 (straddling 16!).
                std::vector<std::uint8_t> cs(11, 0), nd(11, 0);
                cs[0] = 1; // char 0x09 -> node 10
                nd[10] = 0;
                cs[10] = 2; // '\0' -> node 2
                nd[2] = 10;
                cs[2] = 0;
                buf.push_back(0x0du); buf.push_back(11u); buf.push_back(0x0du);
                buf.insert(buf.end(), cs.begin(), cs.end());
                buf.push_back(0x0du); buf.push_back(11u); buf.push_back(0x0du);
                buf.insert(buf.end(), nd.begin(), nd.end());
                pushArr1(buf, {2});
            } else {
                pushArr1(buf, {1, 0, 1});
                pushArr1(buf, {0, 2, 0});
                pushArr1(buf, {1});
            }
            const std::uint32_t offEntries =
                static_cast<std::uint32_t>(buf.size());
            if(mode == 2) {
                buf.push_back(0x04u);
            } else if(mode == 1) {
                buf.push_back(0x20u);
                pushArr1(buf, {});
            } else {
                buf.push_back(0x21u);
                pushArr1(buf, {0});
                pushArr1(buf, {0});
                buf.push_back(0x04u);
            }
            const std::uint32_t offStrings =
                static_cast<std::uint32_t>(buf.size());
            pushArr1(buf, {0});
            const std::uint32_t offStringsData =
                static_cast<std::uint32_t>(buf.size());
            buf.push_back('x');
            buf.push_back(0);
            while(buf.size() < 64u) buf.push_back(0);
            const std::uint32_t offChunks =
                static_cast<std::uint32_t>(buf.size());
            pushArr1(buf, {});
            const std::uint32_t offChunkLens =
                static_cast<std::uint32_t>(buf.size());
            pushArr1(buf, {});
            const std::uint32_t offChunkData =
                static_cast<std::uint32_t>(buf.size());
            write32(buf, 8, 40u);
            write32(buf, 12, 40u);
            write32(buf, 16, offStrings);
            write32(buf, 20, offStringsData);
            write32(buf, 24, offChunks);
            write32(buf, 28, offChunkLens);
            write32(buf, 32, offChunkData);
            write32(buf, 36, offEntries);
            return buf;
        };

        // 1. Tiny encrypted trie (charsetBytes=6 < 16) + charset[0]==0 trie.
        for(int mode : {0, 3}) {
            const auto plain = buildV2(mode);
            const std::uint32_t offChunks =
                TVPWebPsbHeaderDetail::read32(plain.data() + 24);
            for(std::uint32_t fw : {0x00000033u, 0x00007788u, 0x00556677u,
                                    0x12345678u}) {
                const std::uint32_t seed =
                    TVPWebPsbHeaderDetail::seedFromFirstWord(fw);
                auto buf = plain;
                TVPWebPsbHeaderDetail::decryptRange(
                    plain.data() + 40, buf.data() + 40, offChunks - 40, seed);
                assert(buf != plain);
                assert(TVPWebDecodePsbHeader(buf.data(), buf.size()));
                assert(buf == plain);
            }
        }

        // 2. Plain empty-trie and scalar-root v2 PSBs pass untouched.
        for(int mode : {1, 2}) {
            const auto plain = buildV2(mode);
            auto copy = plain;
            assert(TVPWebDecodePsbHeader(copy.data(), copy.size()));
            assert(copy == plain);
        }

        // 3. Encrypted tag==0x0d trie with padded namesBudget > 4096.
        {
            auto plain = buildV2(0);
            const std::uint32_t offEntries =
                TVPWebPsbHeaderDetail::read32(plain.data() + 36);
            plain.insert(plain.begin() + offEntries, 4200u, 0);
            for(std::size_t at : {16u, 20u, 24u, 28u, 32u, 36u}) {
                write32(plain, at,
                        TVPWebPsbHeaderDetail::read32(plain.data() + at) +
                            4200u);
            }
            const std::uint32_t offChunks =
                TVPWebPsbHeaderDetail::read32(plain.data() + 24);
            auto enc = plain;
            const std::uint32_t seed =
                TVPWebPsbHeaderDetail::seedFromFirstWord(0xDEADBEEFu);
            TVPWebPsbHeaderDetail::decryptRange(
                plain.data() + 40, enc.data() + 40, offChunks - 40, seed);
            assert(TVPWebDecodePsbHeader(enc.data(), enc.size()));
            assert(enc == plain);
        }

        // 4. PSB v4 encrypt==1 (header-only, empty trie and non-monotonic
        // chunkOffsets < stringsData) and encrypt==3 (header + body).
        auto toV4 = [&](std::vector<std::uint8_t> v, std::uint8_t encFlag,
                        bool chunksBeforeStrings) {
            v.insert(v.begin() + 40, 16u, 0);
            v[4] = 4; v[5] = 0; v[6] = encFlag; v[7] = 0;
            for(std::size_t at = 8; at < 40; at += 4) {
                write32(v, at,
                        TVPWebPsbHeaderDetail::read32(v.data() + at) + 16u);
            }
            const std::uint32_t refOff = TVPWebPsbHeaderDetail::read32(
                v.data() + (chunksBeforeStrings ? 16u : 32u));
            if(chunksBeforeStrings) {
                for(std::size_t at = 24; at < 36; at += 4) write32(v, at, refOff);
            }
            for(std::size_t at = 44; at < 56; at += 4) write32(v, at, refOff);
            write32(v, 40, TVPWebPsbHeaderDetail::checksum(v.data(), 56));
            return v;
        };
        for(bool cbs : {false, true}) {
            auto expected = toV4(buildV2(cbs ? 0 : 1), 1, cbs);
            auto enc = expected;
            expected[6] = 0;
            TVPWebPsbHeaderDetail::decryptRange(enc.data() + 8, enc.data() + 8,
                                                48, 0xCAFEBABEu);
            assert(TVPWebDecodePsbHeader(enc.data(), enc.size()));
            assert(enc == expected);
        }
        {
            auto expected = toV4(buildV2(0), 3, false);
            auto enc = expected;
            expected[6] = 0;
            const std::uint32_t offChunks =
                TVPWebPsbHeaderDetail::read32(enc.data() + 24);
            TVPWebPsbHeaderDetail::decryptRange(enc.data() + 8, enc.data() + 8,
                                                48, 0xCAFEBABEu);
            TVPWebPsbHeaderDetail::decryptRange(enc.data() + 56, enc.data() + 56,
                                                offChunks - 56, 0x13579BDFu);
            assert(TVPWebDecodePsbHeader(enc.data(), enc.size()));
            assert(enc == expected);
        }

        // 5. Plaintext v2 PSB with trailing extra namesData entry (namesData.count
        // > charset.count) and optional encrypt offset == 0 passes untouched.
        {
            std::vector<std::uint8_t> plain(40, 0);
            plain[0] = 'P'; plain[1] = 'S'; plain[2] = 'B';
            plain[4] = 2;
            pushArr1(plain, {1, 0, 1});
            pushArr1(plain, {0, 2, 0, 0}); // 4 entries vs 3 in charset
            pushArr1(plain, {1});
            const std::uint32_t offEntries =
                static_cast<std::uint32_t>(plain.size());
            plain.push_back(0x21u);
            pushArr1(plain, {0});
            pushArr1(plain, {0});
            plain.push_back(0x04u);
            const std::uint32_t offStrings =
                static_cast<std::uint32_t>(plain.size());
            pushArr1(plain, {0});
            const std::uint32_t offStringsData =
                static_cast<std::uint32_t>(plain.size());
            plain.push_back('x');
            plain.push_back(0);
            const std::uint32_t offChunks =
                static_cast<std::uint32_t>(plain.size());
            pushArr1(plain, {});
            const std::uint32_t offChunkLens =
                static_cast<std::uint32_t>(plain.size());
            pushArr1(plain, {});
            const std::uint32_t offChunkData =
                static_cast<std::uint32_t>(plain.size());
            write32(plain, 8, 40u);
            write32(plain, 12, 40u);
            write32(plain, 16, offStrings);
            write32(plain, 20, offStringsData);
            write32(plain, 24, offChunks);
            write32(plain, 28, offChunkLens);
            write32(plain, 32, offChunkData);
            write32(plain, 36, offEntries);

            auto copy1 = plain;
            assert(TVPWebDecodePsbHeader(copy1.data(), copy1.size()));
            assert(copy1 == plain);

            // Also with offset_encrypt == 0 on plaintext v2 PSB.
            auto plainZeroEnc = plain;
            write32(plainZeroEnc, 8, 0u);
            auto copy2 = plainZeroEnc;
            assert(TVPWebDecodePsbHeader(copy2.data(), copy2.size()));
            assert(copy2 == plainZeroEnc);

            // Corrupted body with offset_encrypt == 0 must still be rejected
            // rather than attempting encrypted body decryption from offset 0.
            auto brokenZeroEnc = plainZeroEnc;
            brokenZeroEnc[40] ^= 0xffu;
            assert(!TVPWebDecodePsbHeader(brokenZeroEnc.data(),
                                          brokenZeroEnc.size()));
        }

        // 6. Plaintext v3 and v4 PSBs that retain encrypt bit 0 (encrypt == 1)
        // with a valid plaintext header & checksum must clear encrypt without
        // XORing over the header, while invalid headers remain rejected.
        {
            auto buildPlainV3 = [&](std::uint8_t encFlag) {
                auto v2 = buildV2(0);
                std::vector<std::uint8_t> v(44, 0);
                v[0] = 'P'; v[1] = 'S'; v[2] = 'B';
                v[4] = 3; v[6] = encFlag;
                v.insert(v.end(), v2.begin() + 40, v2.end());
                for(std::size_t at = 8; at < 40; at += 4)
                    write32(v, at, TVPWebPsbHeaderDetail::read32(v2.data() + at) + 4u);
                write32(v, 40, TVPWebPsbHeaderDetail::checksum(v.data(), 44));
                return v;
            };
            auto v3Flagged = buildPlainV3(1);
            auto v3Expected = buildPlainV3(0);
            assert(TVPWebDecodePsbHeader(v3Flagged.data(), v3Flagged.size()));
            assert(v3Flagged == v3Expected);

            auto v3Corrupt = buildPlainV3(1);
            v3Corrupt[40] ^= 1u;
            const auto v3Before = v3Corrupt;
            assert(!TVPWebDecodePsbHeader(v3Corrupt.data(), v3Corrupt.size()));
            assert(v3Corrupt == v3Before);

            auto v4Flagged = toV4(buildV2(0), 1, false);
            auto v4Expected = v4Flagged;
            v4Expected[6] = 0;
            assert(TVPWebDecodePsbHeader(v4Flagged.data(), v4Flagged.size()));
            assert(v4Flagged == v4Expected);
        }
    }
}
