// Supplemental PackinOne reader/writer; evidence and platform boundary are
// recorded in analysis/datapack-reader.md and analysis/datapack-writer.md.
// This does not change the built-in Scripts API.
#define NCB_MODULE_NAME TJS_W("PackinOne.dll")
#include "ncbind.hpp"
#include "Reader.h"
#include "VariantArchive.h"
#include "StorageIntf.h"
#include "UtilStreams.h"
#include "LayerBitmapIntf.h"
#include "GraphicsLoaderIntf.h"
#include "DebugIntf.h"
#include "MsgIntf.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <istream>
#include <memory>
#include <ostream>
#include <stdexcept>
#include <string>
#include <vector>

namespace DataPack {
namespace {

class StorageReader final : public Reader {
    std::unique_ptr<tTJSBinaryStream> stream;

public:
    explicit StorageReader(const ttstr &name) :
        stream(TVPCreateStream(TVPNormalizeStorageName(name), TJS_BS_READ)) {}

    std::size_t Read(void *buffer, std::size_t size) override {
        return stream->Read(buffer, static_cast<tjs_uint>(size));
    }

    std::int64_t Seek(std::int64_t offset, int origin) override {
        return stream->Seek(offset, origin);
    }
};

class StringReader final : public Reader {
    const tjs_uint8 *data;
    std::size_t length;
    std::size_t position = 0;

public:
    explicit StringReader(tTJSVariantOctet *octet) :
        data(octet->GetData()), length(octet->GetLength()) {}

    std::size_t Read(void *buffer, std::size_t size) override {
        if(!data || !size)
            return 0;
        const auto count = std::min(size, length - position);
        std::memcpy(buffer, data + position, count);
        position += count;
        return count;
    }

    std::int64_t Seek(std::int64_t offset, int origin) override {
        const std::int64_t base = origin == SEEK_SET ? 0 :
            origin == SEEK_CUR ? position : length;
        if(offset < -base || offset > static_cast<std::int64_t>(length) - base)
            return -1;
        position = static_cast<std::size_t>(base + offset);
        return position;
    }
};

class StorageWriter final : public Writer {
    std::unique_ptr<tTJSBinaryStream> stream;

public:
    explicit StorageWriter(const ttstr &name) :
        stream(TVPCreateStream(TVPNormalizeStorageName(name), TJS_BS_WRITE)) {}

    std::size_t Write(const void *buffer, std::size_t size) override {
        return stream->Write(buffer, static_cast<tjs_uint>(size));
    }

    std::int64_t Seek(std::int64_t offset, int origin) override {
        return stream->Seek(offset, origin);
    }
};

class StringWriter final : public Writer {
    std::string &output;

public:
    explicit StringWriter(std::string &dest) : output(dest) {}

    std::size_t Write(const void *buffer, std::size_t size) override {
        output.append(static_cast<const char *>(buffer), size);
        return size;
    }
};

class StreamMultiplyer final : public Writer {
    Writer *first;
    Writer *second;

public:
    StreamMultiplyer(Writer *a, Writer *b) : first(a), second(b) {
        if(!first && second) {
            first = second;
            second = nullptr;
        }
    }

    std::size_t Write(const void *buffer, std::size_t size) override {
        if(first && first->Write(buffer, size) != size)
            return 0;
        if(second && second->Write(buffer, size) != size)
            return 0;
        return size;
    }

    void SetBlockSize(std::size_t size) override {
        if(first)
            first->SetBlockSize(size);
        if(second)
            second->SetBlockSize(size);
    }
};

class NonOwningWriter final : public Writer {
    Writer &target;

public:
    explicit NonOwningWriter(Writer &writer) : target(writer) {}

    std::size_t Write(const void *buffer, std::size_t size) override {
        return target.Write(buffer, size);
    }

    void SetBlockSize(std::size_t size) override { target.SetBlockSize(size); }

    std::int64_t Seek(std::int64_t offset, int origin) override {
        return target.Seek(offset, origin);
    }
};

class XXH32Writer final : public Writer {
    static constexpr std::uint32_t P1 = 2654435761u;
    static constexpr std::uint32_t P2 = 2246822519u;
    static constexpr std::uint32_t P3 = 3266489917u;
    static constexpr std::uint32_t P4 = 668265263u;
    static constexpr std::uint32_t P5 = 374761393u;

    std::uint32_t totalLen = 0;
    bool largeLen = false;
    std::uint32_t v1 = 0, v2 = 0, v3 = 0, v4 = 0;
    std::uint8_t mem[16]{};
    std::size_t memSize = 0;

    static std::uint32_t rotl(std::uint32_t x, unsigned r) {
        return (x << r) | (x >> (32u - r));
    }
    static std::uint32_t read32(const std::uint8_t *p) {
        return static_cast<std::uint32_t>(p[0]) |
               (static_cast<std::uint32_t>(p[1]) << 8) |
               (static_cast<std::uint32_t>(p[2]) << 16) |
               (static_cast<std::uint32_t>(p[3]) << 24);
    }
    static std::uint32_t round(std::uint32_t acc, std::uint32_t input) {
        acc += input * P2;
        acc = rotl(acc, 13);
        return acc * P1;
    }

public:
    explicit XXH32Writer(std::uint32_t seed) {
        v1 = seed + P1 + P2;
        v2 = seed + P2;
        v3 = seed;
        v4 = seed - P1;
    }

    std::size_t Write(const void *buffer, std::size_t size) override {
        const auto *p = static_cast<const std::uint8_t *>(buffer);
        const auto *end = p + size;
        totalLen += static_cast<std::uint32_t>(size);
        if(size >= 16 || totalLen >= 16)
            largeLen = true;
        if(memSize + size < 16) {
            std::memcpy(mem + memSize, p, size);
            memSize += size;
            return size;
        }
        if(memSize > 0) {
            const std::size_t need = 16 - memSize;
            std::memcpy(mem + memSize, p, need);
            v1 = round(v1, read32(mem + 0));
            v2 = round(v2, read32(mem + 4));
            v3 = round(v3, read32(mem + 8));
            v4 = round(v4, read32(mem + 12));
            p += need;
            memSize = 0;
        }
        while(p + 16 <= end) {
            v1 = round(v1, read32(p + 0));
            v2 = round(v2, read32(p + 4));
            v3 = round(v3, read32(p + 8));
            v4 = round(v4, read32(p + 12));
            p += 16;
        }
        if(p < end) {
            memSize = static_cast<std::size_t>(end - p);
            std::memcpy(mem, p, memSize);
        }
        return size;
    }

    std::int64_t Final() const {
        std::uint32_t h32 = largeLen
            ? (rotl(v1, 1) + rotl(v2, 7) + rotl(v3, 12) + rotl(v4, 18))
            : (v3 + P5);
        h32 += totalLen;
        const std::uint8_t *p = mem;
        const std::uint8_t *end = mem + memSize;
        while(p + 4 <= end) {
            h32 += read32(p) * P3;
            h32 = rotl(h32, 17) * P4;
            p += 4;
        }
        while(p < end) {
            h32 += (*p++) * P5;
            h32 = rotl(h32, 11) * P1;
        }
        h32 ^= h32 >> 15;
        h32 *= P2;
        h32 ^= h32 >> 13;
        h32 *= P3;
        h32 ^= h32 >> 16;
        return static_cast<std::int64_t>(static_cast<std::uint64_t>(h32));
    }
};

class Blake2s64Writer final : public Writer {
    static constexpr std::uint32_t IV[8] = {
        0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
        0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u,
    };
    static constexpr std::uint8_t SIGMA[10][16] = {
        { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 },
        { 14, 10, 4, 8, 9, 15, 13, 6, 1, 12, 0, 2, 11, 7, 5, 3 },
        { 11, 8, 12, 0, 5, 2, 15, 13, 10, 14, 3, 6, 7, 1, 9, 4 },
        { 7, 9, 3, 1, 13, 12, 11, 14, 2, 6, 5, 10, 4, 0, 15, 8 },
        { 9, 0, 5, 7, 2, 4, 10, 15, 14, 1, 11, 12, 6, 8, 3, 13 },
        { 2, 12, 6, 10, 0, 11, 8, 3, 4, 13, 7, 5, 15, 14, 1, 9 },
        { 12, 5, 1, 15, 14, 13, 4, 10, 0, 7, 6, 3, 9, 2, 8, 11 },
        { 13, 11, 7, 14, 12, 1, 3, 9, 5, 0, 15, 4, 8, 6, 2, 10 },
        { 6, 15, 14, 9, 11, 3, 0, 8, 12, 2, 13, 7, 1, 4, 10, 5 },
        { 10, 2, 8, 4, 7, 6, 1, 5, 15, 11, 9, 14, 3, 12, 13, 0 },
    };

    std::uint32_t h[8]{};
    std::uint32_t t[2]{};
    std::uint8_t buf[64]{};
    std::size_t bufLen = 0;

    static std::uint32_t rotr(std::uint32_t x, unsigned r) {
        return (x >> r) | (x << (32u - r));
    }
    static std::uint32_t read32(const std::uint8_t *p) {
        return static_cast<std::uint32_t>(p[0]) |
               (static_cast<std::uint32_t>(p[1]) << 8) |
               (static_cast<std::uint32_t>(p[2]) << 16) |
               (static_cast<std::uint32_t>(p[3]) << 24);
    }
    void compress(const std::uint8_t block[64], bool last) {
        std::uint32_t m[16];
        for(int i = 0; i < 16; ++i)
            m[i] = read32(block + i * 4);
        std::uint32_t v[16];
        for(int i = 0; i < 8; ++i) {
            v[i] = h[i];
            v[i + 8] = IV[i];
        }
        v[12] ^= t[0];
        v[13] ^= t[1];
        if(last)
            v[14] = ~v[14];
        auto g = [&](int a, int b, int c, int d, std::uint32_t x, std::uint32_t y) {
            v[a] = v[a] + v[b] + x;
            v[d] = rotr(v[d] ^ v[a], 16);
            v[c] = v[c] + v[d];
            v[b] = rotr(v[b] ^ v[c], 12);
            v[a] = v[a] + v[b] + y;
            v[d] = rotr(v[d] ^ v[a], 8);
            v[c] = v[c] + v[d];
            v[b] = rotr(v[b] ^ v[c], 7);
        };
        for(int r = 0; r < 10; ++r) {
            const auto *s = SIGMA[r];
            g(0, 4, 8, 12, m[s[0]], m[s[1]]);
            g(1, 5, 9, 13, m[s[2]], m[s[3]]);
            g(2, 6, 10, 14, m[s[4]], m[s[5]]);
            g(3, 7, 11, 15, m[s[6]], m[s[7]]);
            g(0, 5, 10, 15, m[s[8]], m[s[9]]);
            g(1, 6, 11, 12, m[s[10]], m[s[11]]);
            g(2, 7, 8, 13, m[s[12]], m[s[13]]);
            g(3, 4, 9, 14, m[s[14]], m[s[15]]);
        }
        for(int i = 0; i < 8; ++i)
            h[i] ^= v[i] ^ v[i + 8];
    }
    void addCounter(std::uint32_t inc) {
        t[0] += inc;
        if(t[0] < inc)
            ++t[1];
    }

public:
    explicit Blake2s64Writer(std::uint32_t seed) {
        for(int i = 0; i < 8; ++i)
            h[i] = IV[i];
        h[0] ^= 0x01010408u;
        std::uint8_t keyBlock[64]{};
        keyBlock[0] = static_cast<std::uint8_t>(seed & 0xffu);
        keyBlock[1] = static_cast<std::uint8_t>((seed >> 8) & 0xffu);
        keyBlock[2] = static_cast<std::uint8_t>((seed >> 16) & 0xffu);
        keyBlock[3] = static_cast<std::uint8_t>((seed >> 24) & 0xffu);
        Write(keyBlock, sizeof(keyBlock));
    }

    std::size_t Write(const void *buffer, std::size_t size) override {
        const auto *p = static_cast<const std::uint8_t *>(buffer);
        std::size_t rem = size;
        while(rem > 0) {
            if(bufLen == 64) {
                addCounter(64);
                compress(buf, false);
                bufLen = 0;
            }
            const std::size_t take = std::min(rem, 64 - bufLen);
            std::memcpy(buf + bufLen, p, take);
            bufLen += take;
            p += take;
            rem -= take;
        }
        return size;
    }

    std::int64_t Final() {
        addCounter(static_cast<std::uint32_t>(bufLen));
        if(bufLen < 64)
            std::memset(buf + bufLen, 0, 64 - bufLen);
        compress(buf, true);
        const std::uint64_t lo = h[0];
        const std::uint64_t hi = h[1];
        return static_cast<std::int64_t>(lo | (hi << 32));
    }
};

struct DecodedThumbTarget {
    std::unique_ptr<tTVPBaseBitmap> bitmap;
    tjs_uint width = 0;
    tjs_uint height = 0;

    static int SizeCallback(void *data, tjs_uint w, tjs_uint h,
                            tTVPGraphicPixelFormat) {
        auto *self = static_cast<DecodedThumbTarget *>(data);
        self->width = w;
        self->height = h;
        self->bitmap = std::make_unique<tTVPBaseBitmap>(w, h, 32);
        return static_cast<int>(self->bitmap->GetPitchBytes());
    }

    static void *ScanLineCallback(void *data, tjs_int y) {
        auto *self = static_cast<DecodedThumbTarget *>(data);
        if(y < 0 || !self->bitmap)
            return nullptr;
        return self->bitmap->GetScanLineForWrite(static_cast<tjs_uint>(y));
    }

    static void IgnoreMetaInfo(void *, const ttstr &, const ttstr &) {}
};

bool GetObjectIntProp(iTJSDispatch2 *obj, const tjs_char *name, tjs_int64 &out) {
    tTJSVariant val;
    if(TJS_FAILED(obj->PropGet(0, name, nullptr, &val, obj)) ||
       val.Type() == tvtVoid) {
        return false;
    }
    out = val.AsInteger();
    return true;
}

bool GetObjectPtrProp(iTJSDispatch2 *obj, const tjs_char *name,
                      std::uintptr_t &out) {
    tTJSVariant val;
    if(TJS_FAILED(obj->PropGet(0, name, nullptr, &val, obj)) ||
       val.Type() == tvtVoid) {
        return false;
    }
    out = static_cast<std::uintptr_t>(val.AsInteger());
    return true;
}

std::string VariantBytes(const tTJSVariant &value) {
    if(value.Type() == tvtString) {
        const ttstr text(value);
        return { reinterpret_cast<const char *>(text.c_str()),
                 (text.length() + 1) * sizeof(tjs_char) };
    }
    if(value.Type() == tvtOctet) {
        const auto *octet = value.AsOctetNoAddRef();
        if(octet && octet->GetLength())
            return { reinterpret_cast<const char *>(octet->GetData()),
                     octet->GetLength() };
    }
    return {};
}

Options ReadOptions(iTJSDispatch2 *object) {
    Options options;
    if(!object)
        return options;
    auto get = [&](const tjs_char *name, auto apply) {
        tTJSVariant value;
        if(TJS_SUCCEEDED(object->PropGet(TJS_MEMBERMUSTEXIST, name, nullptr, &value, object)))
            apply(value);
    };
    get(TJS_W("nocheck"), [&](const auto &v) { options.nocheck = bool(v); });
    get(TJS_W("bigendian"), [&](const auto &v) { options.bigendian = bool(v); });
    get(TJS_W("compress"), [&](const auto &v) { options.compress = tjs_int(v); });
    get(TJS_W("cryptmode"), [&](const auto &v) { options.cryptmode = tjs_int(v); });
    get(TJS_W("seed"), [&](const auto &v) { options.seed = tjs_int(v); });
    get(TJS_W("iv"), [&](const auto &v) { options.iv = VariantBytes(v); });
    get(TJS_W("outeriv"), [&](const auto &v) { options.outeriv = VariantBytes(v); });
    get(TJS_W("comment"), [&](const auto &v) { options.commentUtf8 = ttstr(v).AsStdString(); });
    return options;
}

void WriteOptions(iTJSDispatch2 *object, const Options &options) {
    if(!object)
        return;
    auto put = [&](const tjs_char *name, const tTJSVariant &value) {
        object->PropSet(TJS_MEMBERENSURE, name, nullptr, &value, object);
    };
    put(TJS_W("checkfail"), tTJSVariant(options.checkfail));
    put(TJS_W("bigendian"), tTJSVariant(options.bigendian));
    put(TJS_W("compress"), tTJSVariant(options.compress));
    put(TJS_W("cryptmode"), tTJSVariant(options.cryptmode));
    put(TJS_W("seed"), tTJSVariant(static_cast<tTVInteger>(options.seed)));
    put(TJS_W("iv"), tTJSVariant(
        reinterpret_cast<const tjs_uint8 *>(options.iv.data()), options.iv.size()));
}

} // namespace

class ScriptsDataPack {
public:
    static tjs_error loadDataPack(tTJSVariant *result, tjs_int count,
                                  tTJSVariant **parameters, iTJSDispatch2 *) {
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        try {
            iTJSDispatch2 *optionObject = count > 1 && parameters[1]->Type() == tvtObject
                ? parameters[1]->AsObjectNoAddRef() : nullptr;
            auto options = ReadOptions(optionObject);
            std::unique_ptr<Reader> reader;
            if(parameters[0]->Type() == tvtString) {
                reader = std::make_unique<StorageReader>(ttstr(*parameters[0]));
            } else if(parameters[0]->Type() == tvtOctet) {
                auto *octet = parameters[0]->AsOctetNoAddRef();
                if(!octet)
                    return TJS_E_INVALIDPARAM;
                reader = std::make_unique<StringReader>(octet);
            } else {
                return TJS_E_INVALIDPARAM;
            }
            if(result)
                result->Clear();
            if(!UnwrapCarrier(reader))
                throw std::runtime_error("unrecognized data-pack stream");
            ReadHeader(*reader, options);
            reader = MakeReadFilters(std::move(reader), options);
            ArchiveStreamBuf buffer(*reader, options.compress ? 4100 : 4096);
            std::istream input(&buffer);
            tTJSVariant root;
            options.checkfail = !ReadVariantArchive(input, root, options.seed,
                                                   options.bigendian);
            if(!options.nocheck && options.checkfail)
                throw std::runtime_error("data-pack check failed");
            if(result)
                *result = root;
            WriteOptions(optionObject, options);
            return TJS_S_OK;
        } catch(const std::exception &error) {
            TVPThrowExceptionMessage(ttstr(error.what()).c_str());
        }
        return TJS_E_FAIL;
    }

    static tjs_error saveDataPack(tTJSVariant *result, tjs_int count,
                                  tTJSVariant **parameters, iTJSDispatch2 *) {
        if(count < 2)
            return TJS_E_BADPARAMCOUNT;
        try {
            iTJSDispatch2 *optionObject = count > 2 && parameters[2]->Type() == tvtObject
                ? parameters[2]->AsObjectNoAddRef() : nullptr;
            auto options = ReadOptions(optionObject);

            const std::uint8_t *thumbPtr = nullptr;
            std::size_t thumbSize = 0;
            std::vector<std::uint8_t> thumbBuffer;
            if(count > 3) {
                if(parameters[3]->Type() == tvtOctet) {
                    const auto *octet = parameters[3]->AsOctetNoAddRef();
                    if(octet && octet->GetLength()) {
                        thumbPtr = octet->GetData();
                        thumbSize = octet->GetLength();
                    }
                } else if(parameters[3]->Type() == tvtString) {
                    const ttstr thumbPath(*parameters[3]);
                    std::unique_ptr<tTJSBinaryStream> thumbStream(
                        TVPCreateStream(TVPNormalizeStorageName(thumbPath), TJS_BS_READ));
                    const auto fileSize = thumbStream->GetSize();
                    if(fileSize > 0xffffffffull)
                        throw std::runtime_error("too large thumbnail input");
                    thumbBuffer.resize(static_cast<std::size_t>(fileSize));
                    if(!thumbBuffer.empty() &&
                       thumbStream->Read(thumbBuffer.data(),
                                         static_cast<tjs_uint>(thumbBuffer.size())) !=
                           thumbBuffer.size()) {
                        throw std::runtime_error("cannot read thumbnail file");
                    }
                    thumbPtr = thumbBuffer.data();
                    thumbSize = thumbBuffer.size();
                }
            }

            std::size_t prefixSize = 0;
            std::unique_ptr<CarrierWriter> carrier;
            if(thumbPtr && thumbSize) {
                if(!PrepareCarrierWriter(thumbPtr, thumbSize, prefixSize, carrier)) {
                    TVPAddLog(TJS_W("saveDataPack: unknown thumboct format"));
                    prefixSize = 0;
                    carrier.reset();
                }
            }

            std::unique_ptr<StorageWriter> storageWriter;
            if(parameters[0]->Type() == tvtString) {
                storageWriter = std::make_unique<StorageWriter>(ttstr(*parameters[0]));
                if(thumbPtr && prefixSize)
                    WriteExact(*storageWriter, thumbPtr, prefixSize);
            }

            Writer *fileSink = storageWriter.get();
            if(storageWriter && carrier)
                carrier->Start(*storageWriter, fileSink);

            std::string packedBytes;
            StringWriter stringWriter(packedBytes);
            Writer *octetSink = result ? &stringWriter : nullptr;
            StreamMultiplyer multiplyer(fileSink, octetSink);

            WriteHeader(multiplyer, options);
            auto filtered = MakeWriteFilters(
                std::make_unique<NonOwningWriter>(multiplyer), options);
            {
                ArchiveOutStreamBuf buffer(*filtered, 4096);
                std::ostream output(&buffer);
                WriteVariantArchive(output, *parameters[1], options.seed,
                                    options.bigendian);
                output.flush();
                if(output.fail())
                    throw std::runtime_error("write error");
            }
            filtered.reset();

            if(storageWriter && carrier) {
                const std::string *comment =
                    options.commentUtf8.empty() ? nullptr : &options.commentUtf8;
                carrier->Finish(*storageWriter, comment);
            }
            storageWriter.reset();

            if(result) {
                *result = tTJSVariant(
                    reinterpret_cast<const tjs_uint8 *>(packedBytes.data()),
                    static_cast<tjs_uint>(packedBytes.size()));
            }
            return TJS_S_OK;
        } catch(const std::exception &error) {
            TVPThrowExceptionMessage(ttstr(error.what()).c_str());
        }
        return TJS_E_FAIL;
    }

    static tjs_error makeDataPackDigest(tTJSVariant *result, tjs_int count,
                                        tTJSVariant **parameters,
                                        iTJSDispatch2 *) {
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        if(!result)
            return TJS_S_OK;
        try {
            const std::uint32_t seed = count > 1 && parameters[1]->Type() != tvtVoid
                ? static_cast<std::uint32_t>(parameters[1]->AsInteger()) : 0u;
            tTJSVariant emptyExtra;
            const tTJSVariant &extra = count > 2 ? *parameters[2] : emptyExtra;
            const tjs_int64 mode = count > 3 && parameters[3]->Type() != tvtVoid
                ? parameters[3]->AsInteger() : 0;

            auto feed = [&](Writer &writer) {
                ArchiveOutStreamBuf buf(writer, 4096);
                std::ostream output(&buf);
                WriteVariantArchive(output, *parameters[0], 0, false);
                WriteVariantArchive(output, extra, 0, false);
                output.flush();
                if(output.fail())
                    throw std::runtime_error("digest write error");
            };

            if(mode == 0) {
                XXH32Writer hasher(seed);
                feed(hasher);
                *result = static_cast<tTVInteger>(hasher.Final());
            } else if(mode == 1) {
                Blake2s64Writer hasher(seed);
                feed(hasher);
                *result = static_cast<tTVInteger>(hasher.Final());
            } else {
                *result = static_cast<tTVInteger>(-1);
            }
            return TJS_S_OK;
        } catch(const std::exception &error) {
            TVPThrowExceptionMessage(ttstr(error.what()).c_str());
        }
        return TJS_E_FAIL;
    }

    static tjs_error makeDataPackThumb(tTJSVariant *result, tjs_int count,
                                       tTJSVariant **parameters,
                                       iTJSDispatch2 *) {
        if(count < 2)
            return TJS_E_BADPARAMCOUNT;
        const auto secondType = parameters[1]->Type();
        if(secondType != tvtVoid && secondType != tvtString &&
           secondType != tvtOctet) {
            return TJS_E_INVALIDPARAM;
        }
        try {
            iTJSDispatch2 *layer = parameters[0]->Type() == tvtObject
                ? parameters[0]->AsObjectNoAddRef() : nullptr;

            if(secondType == tvtOctet) {
                const auto *octet = parameters[1]->AsOctetNoAddRef();
                if(!octet || !layer || octet->GetLength() == 0)
                    return TJS_S_OK;
                const tjs_uint8 *data = octet->GetData();
                const tjs_uint len = octet->GetLength();
                tTVPMemoryStream src(data, len);
                DecodedThumbTarget target;
                if(len >= 8 && data[0] == 0x89 && data[1] == 0x50 &&
                   data[2] == 0x4e && data[3] == 0x47) {
                    TVPLoadPNG(nullptr, &target, &DecodedThumbTarget::SizeCallback,
                               &DecodedThumbTarget::ScanLineCallback,
                               &DecodedThumbTarget::IgnoreMetaInfo,
                               &src, -1, glmNormal);
                } else if(len >= 2 && data[0] == 0xff && data[1] == 0xd8) {
                    TVPLoadJPEG(nullptr, &target, &DecodedThumbTarget::SizeCallback,
                                &DecodedThumbTarget::ScanLineCallback,
                                &DecodedThumbTarget::IgnoreMetaInfo,
                                &src, -1, glmNormal);
                } else if(len >= 2 && data[0] == 0x42 && data[1] == 0x4d) {
                    TVPLoadBMP(nullptr, &target, &DecodedThumbTarget::SizeCallback,
                               &DecodedThumbTarget::ScanLineCallback,
                               &DecodedThumbTarget::IgnoreMetaInfo,
                               &src, -1, glmNormal);
                } else {
                    TVPThrowExceptionMessage(TJS_W("decode failed"));
                }
                if(!target.bitmap || target.width == 0 || target.height == 0)
                    TVPThrowExceptionMessage(TJS_W("decode failed"));

                tTJSVariant wVal(static_cast<tjs_int64>(target.width));
                tTJSVariant hVal(static_cast<tjs_int64>(target.height));
                tTJSVariant *sizeArgs[2] = { &wVal, &hVal };
                layer->FuncCall(0, TJS_W("setImageSize"), nullptr, nullptr, 2,
                                sizeArgs, layer);
                std::uintptr_t dstPtr = 0;
                tjs_int64 dstPitch = 0;
                if(GetObjectPtrProp(layer, TJS_W("mainImageBufferForWrite"), dstPtr) &&
                   GetObjectIntProp(layer, TJS_W("mainImageBufferPitch"), dstPitch) &&
                   dstPtr != 0) {
                    auto *dstBase = reinterpret_cast<tjs_uint8 *>(dstPtr);
                    const std::size_t rowBytes = static_cast<std::size_t>(target.width) * 4;
                    for(tjs_uint y = 0; y < target.height; ++y) {
                        std::memcpy(dstBase + static_cast<std::ptrdiff_t>(y) * dstPitch,
                                    target.bitmap->GetScanLine(y), rowBytes);
                    }
                    layer->FuncCall(0, TJS_W("update"), nullptr, nullptr, 0,
                                    nullptr, layer);
                }
                return TJS_S_OK;
            }

            tjs_int64 quality = 0;
            if(count > 2 && parameters[2]->Type() != tvtVoid)
                quality = parameters[2]->AsInteger();
            tjs_int64 components = 3;
            if(count > 3 && parameters[3]->Type() != tvtVoid)
                components = parameters[3]->AsInteger();
            if(components < 0 || components > 4)
                TVPThrowExceptionMessage(TJS_W("no image data"));

            tjs_int64 hasImage = 1;
            tjs_int64 width = 0;
            tjs_int64 height = 0;
            tjs_int64 pitch = 0;
            std::uintptr_t bufferPtr = 0;
            if(!layer ||
               (GetObjectIntProp(layer, TJS_W("hasImage"), hasImage) && !hasImage) ||
               !GetObjectIntProp(layer, TJS_W("imageWidth"), width) ||
               !GetObjectIntProp(layer, TJS_W("imageHeight"), height) ||
               !GetObjectIntProp(layer, TJS_W("mainImageBufferPitch"), pitch) ||
               !GetObjectPtrProp(layer, TJS_W("mainImageBuffer"), bufferPtr) ||
               width <= 0 || height <= 0 || bufferPtr == 0) {
                TVPThrowExceptionMessage(TJS_W("no image data"));
            }
            if(components == 0) {
                tjs_int64 layerType = 0;
                components = (GetObjectIntProp(layer, TJS_W("type"), layerType) &&
                              layerType == 1) ? 3 : 4;
            }

            tTVPBaseBitmap bmp(static_cast<tjs_uint>(width),
                               static_cast<tjs_uint>(height), 32);
            const auto *srcBase = reinterpret_cast<const tjs_uint8 *>(bufferPtr);
            for(tjs_int64 y = 0; y < height; ++y) {
                const auto *srcRow = srcBase + static_cast<std::ptrdiff_t>(y) * pitch;
                auto *dstRow = static_cast<tjs_uint8 *>(
                    bmp.GetScanLineForWrite(static_cast<tjs_uint>(y)));
                if(components == 4) {
                    std::memcpy(dstRow, srcRow, static_cast<std::size_t>(width) * 4);
                } else if(components == 3) {
                    for(tjs_int64 x = 0; x < width; ++x) {
                        dstRow[x * 4 + 0] = srcRow[x * 4 + 0];
                        dstRow[x * 4 + 1] = srcRow[x * 4 + 1];
                        dstRow[x * 4 + 2] = srcRow[x * 4 + 2];
                        dstRow[x * 4 + 3] = 0xff;
                    }
                } else {
                    for(tjs_int64 x = 0; x < width; ++x) {
                        const tjs_uint8 alpha = srcRow[x * 4 + 3];
                        dstRow[x * 4 + 0] = alpha;
                        dstRow[x * 4 + 1] = alpha;
                        dstRow[x * 4 + 2] = alpha;
                        dstRow[x * 4 + 3] = components == 2 ? alpha : 0xff;
                    }
                }
            }

            ttstr format;
            if(secondType == tvtString)
                format = ttstr(*parameters[1]);
            if(format.IsEmpty())
                format = TJS_W("png");
            else if(format[0] == TJS_W('.'))
                format = ttstr(format.c_str() + 1);
            format.ToLowerCase();
            if(format == TJS_W("jpg"))
                format = TJS_W("jpeg");

            tTVPMemoryStream outStream;
            if(format == TJS_W("png")) {
                TVPSaveAsPNG(nullptr, &outStream, &bmp,
                             components == 3 ? TJS_W("png24") : TJS_W("png"),
                             nullptr);
            } else if(format == TJS_W("jpeg")) {
                tjs_int64 q = quality > 0 ? quality : 90;
                if(q < 1) q = 1;
                if(q > 100) q = 100;
                iTJSDispatch2 *meta = TJSCreateDictionaryObject();
                try {
                    TVPSaveAsJPG(nullptr, &outStream, &bmp,
                                 TJS_W("jpg") + ttstr(static_cast<tjs_int>(q)),
                                 meta);
                } catch(...) {
                    meta->Release();
                    throw;
                }
                meta->Release();
            } else {
                TVPThrowExceptionMessage(TJS_W("encode failed: %1"), format);
            }

            if(outStream.GetSize() == 0)
                TVPThrowExceptionMessage(TJS_W("encode failed: %1"), format);

            if(result) {
                *result = tTJSVariant(
                    static_cast<const tjs_uint8 *>(outStream.GetInternalBuffer()),
                    static_cast<tjs_uint>(outStream.GetSize()));
            }
            return TJS_S_OK;
        } catch(const std::exception &error) {
            TVPThrowExceptionMessage(ttstr(error.what()).c_str());
        }
        return TJS_E_FAIL;
    }
};

class StoragesDataPack {
public:
    static tjs_error saveOctet(tTJSVariant *, tjs_int count,
                               tTJSVariant **parameters, iTJSDispatch2 *) {
        if(count < 2)
            return TJS_E_BADPARAMCOUNT;
        if(parameters[1]->Type() != tvtOctet)
            return TJS_E_INVALIDPARAM;
        const auto *octet = parameters[1]->AsOctetNoAddRef();
        const bool normalize =
            count <= 2 || parameters[2]->Type() == tvtVoid || bool(*parameters[2]);
        ttstr path(*parameters[0]);
        if(normalize)
            path = TVPNormalizeStorageName(path);
        std::unique_ptr<tTJSBinaryStream> stream(
            TVPCreateStream(path, TJS_BS_WRITE));
        if(!stream)
            TVPThrowExceptionMessage(TJS_W("cannot open file: %1"), path);
        if(octet && octet->GetLength()) {
            const auto length = octet->GetLength();
            if(stream->Write(octet->GetData(), length) != length)
                TVPThrowExceptionMessage(TJS_W("write failed: %1"), path);
        }
        return TJS_S_OK;
    }

    static tjs_error loadOctet(tTJSVariant *result, tjs_int count,
                               tTJSVariant **parameters, iTJSDispatch2 *) {
        if(count < 1)
            return TJS_E_BADPARAMCOUNT;
        const bool normalize =
            count <= 1 || parameters[1]->Type() == tvtVoid || bool(*parameters[1]);
        ttstr path(*parameters[0]);
        if(normalize)
            path = TVPNormalizeStorageName(path);
        std::unique_ptr<tTJSBinaryStream> stream(
            TVPCreateStream(path, TJS_BS_READ));
        if(!stream)
            TVPThrowExceptionMessage(TJS_W("cannot open file: %1"), path);
        const auto fileSize = stream->GetSize();
        if(fileSize > 0xffffffffull)
            TVPThrowExceptionMessage(TJS_W("too large input: %1"), path);
        std::vector<tjs_uint8> bytes(static_cast<std::size_t>(fileSize));
        if(!bytes.empty() &&
           stream->Read(bytes.data(), static_cast<tjs_uint>(bytes.size())) !=
               bytes.size()) {
            TVPThrowExceptionMessage(TJS_W("cannot read file: %1"), path);
        }
        if(result) {
            *result = tTJSVariant(bytes.data(),
                                  static_cast<tjs_uint>(bytes.size()));
        }
        return TJS_S_OK;
    }
};

} // namespace DataPack

using DataPack::ScriptsDataPack;
using DataPack::StoragesDataPack;

NCB_ATTACH_CLASS(ScriptsDataPack, Scripts) {
    RawCallback("loadDataPack", &ScriptsDataPack::loadDataPack, TJS_STATICMEMBER);
    RawCallback("saveDataPack", &ScriptsDataPack::saveDataPack, TJS_STATICMEMBER);
    RawCallback("makeDataPackThumb", &ScriptsDataPack::makeDataPackThumb, TJS_STATICMEMBER);
    RawCallback("makeDataPackDigest", &ScriptsDataPack::makeDataPackDigest, TJS_STATICMEMBER);
}

NCB_ATTACH_CLASS(StoragesDataPack, Storages) {
    RawCallback("saveOctet", &StoragesDataPack::saveOctet, TJS_STATICMEMBER);
    RawCallback("loadOctet", &StoragesDataPack::loadOctet, TJS_STATICMEMBER);
}
