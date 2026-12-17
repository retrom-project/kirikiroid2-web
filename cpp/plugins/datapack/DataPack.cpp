// Supplemental PackinOne reader/writer; evidence and platform boundary are
// recorded in analysis/datapack-reader.md and analysis/datapack-writer.md.
// This does not change the built-in Scripts API.
#define NCB_MODULE_NAME TJS_W("PackinOne.dll")
#include "ncbind.hpp"
#include "Reader.h"
#include "VariantArchive.h"
#include "StorageIntf.h"
#include "DebugIntf.h"
#include "MsgIntf.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <istream>
#include <memory>
#include <ostream>
#include <stdexcept>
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
}

NCB_ATTACH_CLASS(StoragesDataPack, Storages) {
    RawCallback("saveOctet", &StoragesDataPack::saveOctet, TJS_STATICMEMBER);
    RawCallback("loadOctet", &StoragesDataPack::loadOctet, TJS_STATICMEMBER);
}
