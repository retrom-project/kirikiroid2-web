#include "Reader.h"
#include "Crypt.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <lz4.h>

namespace DataPack {
namespace {

std::uint32_t Number(const std::uint8_t *data, unsigned size, bool bigendian) {
    std::uint32_t value = 0;
    for(unsigned i = 0; i < size; ++i) {
        const unsigned index = bigendian ? i : size - i - 1;
        value = (value << 8) | data[index];
    }
    return value;
}

void PutNumber(std::uint8_t *data, unsigned size, std::uint32_t value,
               bool bigendian) {
    for(unsigned i = 0; i < size; ++i) {
        const unsigned index = bigendian ? size - i - 1 : i;
        data[index] = static_cast<std::uint8_t>(value & 0xffu);
        value >>= 8;
    }
}

class StreamCryptWriter final : public Writer {
    std::unique_ptr<Writer> sink;
    std::unique_ptr<BasicCryptFilter> filter;
    std::vector<std::uint8_t> scratch;

public:
    StreamCryptWriter(std::unique_ptr<Writer> writer, const Options &options) :
        sink(std::move(writer)) {
        if(options.cryptmode >= 1 && options.cryptmode <= 6) {
            const auto &iv = options.outeriv.empty() ? options.iv : options.outeriv;
            filter = std::make_unique<BasicCryptFilter>(options.seed, iv,
                                                       options.cryptmode);
        }
    }

    std::size_t Write(const void *buffer, std::size_t size) override {
        if(!filter)
            return sink->Write(buffer, size);
        if(scratch.size() < size)
            scratch.resize(size * 2);
        std::memcpy(scratch.data(), buffer, size);
        filter->Transform(scratch.data(), size);
        return sink->Write(scratch.data(), size);
    }

    void SetBlockSize(std::size_t size) override { sink->SetBlockSize(size); }
};

class LZ4CompressStream final : public Writer {
    std::unique_ptr<Writer> sink;
    std::array<std::vector<char>, 2> input;
    std::vector<char> packed;
    LZ4_stream_t encode{};
    int current = 1;
    int blockSize = 0;
    int packedLimit = 0;

public:
    explicit LZ4CompressStream(std::unique_ptr<Writer> writer) :
        sink(std::move(writer)) {
        LZ4_resetStream(&encode);
    }

    void SetBlockSize(std::size_t size) override {
        sink->SetBlockSize(size);
        current = 1;
        blockSize = static_cast<int>(size);
        packedLimit = LZ4_compressBound(blockSize);
        input[0].resize(size);
        input[1].resize(size);
        packed.resize(static_cast<std::size_t>(packedLimit) + 2);
    }

    std::size_t Write(const void *buffer, std::size_t size) override {
        if(!size || !blockSize)
            return 0;
        const auto *bytes = static_cast<const char *>(buffer);
        std::size_t written = 0;
        while(written < size) {
            const auto chunk =
                std::min(size - written, static_cast<std::size_t>(blockSize));
            current = 1 - current;
            std::memmove(input[current].data(), bytes + written, chunk);
            if(chunk < static_cast<std::size_t>(blockSize))
                std::memset(input[current].data() + chunk, 0,
                            static_cast<std::size_t>(blockSize) - chunk);
            const int count = LZ4_compress_fast_continue(
                &encode, input[current].data(), packed.data() + 2,
                static_cast<int>(chunk), packedLimit, 1);
            if(count <= 0 || count > 0xffff)
                return 0;
            PutNumber(reinterpret_cast<std::uint8_t *>(packed.data()), 2,
                      static_cast<std::uint32_t>(count), false);
            const auto packedSize = static_cast<std::size_t>(count) + 2;
            if(sink->Write(packed.data(), packedSize) != packedSize)
                return 0;
            written += chunk;
        }
        return written;
    }
};

class StreamCryptReaderWriter final : public Reader {
    std::unique_ptr<Reader> source;
    std::unique_ptr<BasicCryptFilter> filter;

public:
    StreamCryptReaderWriter(std::unique_ptr<Reader> reader,
                            const Options &options) : source(std::move(reader)) {
        if(options.cryptmode >= 1 && options.cryptmode <= 6) {
            const auto &iv = options.outeriv.empty() ? options.iv : options.outeriv;
            filter = std::make_unique<BasicCryptFilter>(options.seed, iv,
                                                       options.cryptmode);
        }
    }

    std::size_t Read(void *buffer, std::size_t size) override {
        const auto count = source->Read(buffer, size);
        if(filter)
            filter->Transform(buffer, count);
        return count;
    }

    void SetBlockSize(std::size_t size) override { source->SetBlockSize(size); }
};

class LZ4DecompressStream final : public Reader {
    std::unique_ptr<Reader> source;
    std::array<std::vector<char>, 2> output;
    std::vector<char> packed;
    LZ4_streamDecode_t decode{};
    int current = 1;
    int blockSize = 0;
    int packedLimit = 0;

public:
    explicit LZ4DecompressStream(std::unique_ptr<Reader> reader) :
        source(std::move(reader)) {
        LZ4_setStreamDecode(&decode, nullptr, 0);
    }

    void SetBlockSize(std::size_t size) override {
        source->SetBlockSize(size);
        current = 1;
        blockSize = static_cast<int>(size);
        packedLimit = LZ4_compressBound(blockSize);
        output[0].resize(size);
        output[1].resize(size);
        packed.resize(packedLimit + 2);
    }

    std::size_t Read(void *buffer, std::size_t size) override {
        std::uint8_t prefix[2];
        if(source->Read(prefix, 2) != 2)
            return 0;
        const auto length = Number(prefix, 2, false);
        if(!length || length > static_cast<unsigned>(packedLimit) ||
           source->Read(packed.data(), length) != length)
            return 0;
        current = 1 - current;
        const auto count = LZ4_decompress_safe_continue(
            &decode, packed.data(), output[current].data(), length, blockSize);
        if(count <= 0 || static_cast<std::size_t>(count) > size)
            return 0;
        std::memcpy(buffer, output[current].data(), count);
        return count;
    }
};

} // namespace

void ReadExact(Reader &reader, void *buffer, std::size_t size) {
    if(reader.Read(buffer, size) != size)
        throw std::runtime_error("malformed data");
}

void WriteExact(Writer &writer, const void *buffer, std::size_t size) {
    if(size && writer.Write(buffer, size) != size)
        throw std::runtime_error("write error");
}

void ReadHeader(Reader &reader, Options &options) {
    std::array<std::uint8_t, 16> header;
    ReadExact(reader, header.data(), header.size());
    Options parsed;
    if(std::memcmp(header.data(), "TJS/", 4) == 0)
        parsed.bigendian = false;
    else if(std::memcmp(header.data(), "TJS\\", 4) == 0)
        parsed.bigendian = true;
    else
        throw std::runtime_error("malformed data");
    if(header[5] != 's' || header[6] != '0' || header[7] != 0 ||
       (header[4] != 'n' && header[4] != '4'))
        throw std::runtime_error("malformed data");
    parsed.compress = header[4] == '4' ? 1 : 0;
    parsed.seed = Number(header.data() + 8, 4, parsed.bigendian);
    parsed.cryptmode = Number(header.data() + 12, 2, parsed.bigendian);
    const auto ivSize = Number(header.data() + 14, 2, parsed.bigendian);
    parsed.iv.resize(ivSize);
    if(ivSize)
        ReadExact(reader, parsed.iv.data(), ivSize);
    parsed.outeriv = options.outeriv;
    parsed.nocheck = options.nocheck;
    options = std::move(parsed);
}

void WriteHeader(Writer &writer, Options &options) {
    if(!options.seed)
        options.seed = 0x00534a54u;
    if(options.iv.size() > 0xffffu)
        throw std::runtime_error("iv too large");
    std::array<std::uint8_t, 16> header{};
    std::memcpy(header.data(), options.bigendian ? "TJS\\" : "TJS/", 4);
    header[4] = options.compress == 1 ? '4' : 'n';
    if(options.compress != 1)
        options.compress = 0;
    header[5] = 's';
    header[6] = '0';
    header[7] = 0;
    PutNumber(header.data() + 8, 4, options.seed, options.bigendian);
    PutNumber(header.data() + 12, 2,
              static_cast<std::uint32_t>(options.cryptmode), options.bigendian);
    PutNumber(header.data() + 14, 2,
              static_cast<std::uint32_t>(options.iv.size()), options.bigendian);
    WriteExact(writer, header.data(), header.size());
    if(!options.iv.empty())
        WriteExact(writer, options.iv.data(), options.iv.size());
}

std::unique_ptr<Reader> MakeReadFilters(std::unique_ptr<Reader> source,
                                      const Options &options) {
    if(options.cryptmode)
        source = std::make_unique<StreamCryptReaderWriter>(std::move(source), options);
    if(options.compress)
        source = std::make_unique<LZ4DecompressStream>(std::move(source));
    return source;
}

std::unique_ptr<Writer> MakeWriteFilters(std::unique_ptr<Writer> sink,
                                         const Options &options) {
    if(options.cryptmode)
        sink = std::make_unique<StreamCryptWriter>(std::move(sink), options);
    if(options.compress == 1)
        sink = std::make_unique<LZ4CompressStream>(std::move(sink));
    return sink;
}

ArchiveStreamBuf::ArchiveStreamBuf(Reader &reader, std::size_t blockSize) :
    source(reader), buffer(blockSize) {
    source.SetBlockSize(blockSize);
    setg(buffer.data(), buffer.data(), buffer.data());
}

ArchiveStreamBuf::int_type ArchiveStreamBuf::underflow() {
    if(gptr() < egptr())
        return traits_type::to_int_type(*gptr());
    const auto count = source.Read(buffer.data(), buffer.size());
    if(!count)
        return traits_type::eof();
    setg(buffer.data(), buffer.data(), buffer.data() + count);
    return traits_type::to_int_type(*gptr());
}

ArchiveOutStreamBuf::ArchiveOutStreamBuf(Writer &writer, std::size_t blockSize) :
    sink(writer), buffer(blockSize) {
    sink.SetBlockSize(blockSize);
    setp(buffer.data(), buffer.data() + buffer.size());
}

ArchiveOutStreamBuf::~ArchiveOutStreamBuf() {
    FlushBuffer();
}

bool ArchiveOutStreamBuf::FlushBuffer() {
    const auto count = static_cast<std::size_t>(pptr() - pbase());
    if(!count)
        return true;
    setp(buffer.data(), buffer.data() + buffer.size());
    return sink.Write(buffer.data(), count) == count;
}

ArchiveOutStreamBuf::int_type ArchiveOutStreamBuf::overflow(int_type ch) {
    if(!FlushBuffer())
        return traits_type::eof();
    if(!traits_type::eq_int_type(ch, traits_type::eof())) {
        *pptr() = traits_type::to_char_type(ch);
        pbump(1);
    }
    return traits_type::not_eof(ch);
}

int ArchiveOutStreamBuf::sync() {
    return FlushBuffer() ? 0 : -1;
}

} // namespace DataPack
