#include "Reader.h"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <utility>

namespace DataPack {
namespace {

std::uint32_t ReadBigEndian32(const std::uint8_t *bytes) {
    return (std::uint32_t(bytes[0]) << 24) |
           (std::uint32_t(bytes[1]) << 16) |
           (std::uint32_t(bytes[2]) << 8) | std::uint32_t(bytes[3]);
}

std::uint16_t ReadBigEndian16(const std::uint8_t *bytes) {
    return (std::uint16_t(bytes[0]) << 8) | std::uint16_t(bytes[1]);
}

class PNGChunkStreamReader final : public Reader {
    std::unique_ptr<Reader> source;
    std::uint32_t remaining;

public:
    PNGChunkStreamReader(std::unique_ptr<Reader> reader, std::uint32_t size)
        : source(std::move(reader)), remaining(size) {}

    std::size_t Read(void *destination, std::size_t size) override {
        if (!source) return 0;
        const auto count = std::min(size, std::size_t(remaining));
        if (!source->Read(destination, count)) return 0;
        // The native reader treats every positive read as the full request.
        remaining -= static_cast<std::uint32_t>(count);
        return count;
    }
};

bool ProbePng(Reader &source, std::uint32_t &payloadSize) {
    constexpr std::array<std::uint8_t, 8> signature = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
    std::array<std::uint8_t, 8> header{};
    if (source.Read(header.data(), header.size()) != header.size() ||
        header != signature)
        return false;

    while (source.Read(header.data(), header.size()) == header.size()) {
        const auto size = ReadBigEndian32(header.data());
        if (size & 0x80000000u) return false;
        if (std::memcmp(header.data() + 4, "tjSs", 4) == 0) {
            payloadSize = size;
            return true;
        }
        // Keep the native signed 32-bit addition before the 64-bit seek.
        const auto skip = static_cast<std::int32_t>(size + 4u);
        if (source.Seek(skip, SEEK_CUR) < 0) return false;
    }
    return false;
}

class StreamEscapeCharFilter : public Reader {
    std::uint8_t escape;
    std::uint8_t following;

    std::size_t Fill(std::size_t requested) {
        if (!ReadNextChunk(requested)) {
            buffer.resize(0);
            return 0;
        }
        const auto end = requested;
        std::size_t output = 0;
        for (std::size_t input = 0; input < end; ++input) {
            buffer[output] = buffer[input];
            if (buffer[input] == escape) {
                if (input + 1 >= end) {
                    // The PE32 filter reads into one byte beyond the raw chunk.
                    // Keep its stream consumption with a valid scratch element.
                    buffer.push_back(0);
                    if (source->Read(buffer.data() + end, 1) < 1)
                        buffer[end] = following;
                    ++requested;
                }
                const auto decoded = DecodeEscape(buffer.data() + input);
                if (decoded >= 0) {
                    ++input;
                    buffer[output] = static_cast<std::uint8_t>(decoded);
                }
            }
            ++output;
        }
        buffer.resize(output);
        return buffer.size();
    }

protected:
    std::unique_ptr<Reader> source;
    std::vector<std::uint8_t> buffer;

    StreamEscapeCharFilter(std::unique_ptr<Reader> reader,
                           std::uint8_t escapeByte,
                           std::uint8_t followingByte)
        : escape(escapeByte), following(followingByte),
          source(std::move(reader)) {}

    virtual bool ReadNextChunk(std::size_t &size) = 0;

    virtual int DecodeEscape(const std::uint8_t *input) const {
        return input[1] == following ? escape : -1;
    }

public:
    std::size_t Read(void *destination, std::size_t size) override {
        auto *output = static_cast<std::uint8_t *>(destination);
        std::size_t copied = 0;
        while (copied < size) {
            if (buffer.empty() && !Fill(size - copied)) break;
            const auto count = std::min(buffer.size(), size - copied);
            std::memcpy(output + copied, buffer.data(), count);
            copied += count;
            if (count == buffer.size()) {
                buffer.resize(0);
            } else {
                const auto remaining = buffer.size() - count;
                std::memmove(buffer.data(), buffer.data() + count, remaining);
                buffer.resize(remaining);
            }
        }
        return copied;
    }

    void SetBlockSize(std::size_t size) override {
        source->SetBlockSize(size);
        buffer.reserve(4 * size);
    }
};

class JPGChunkStreamReader final : public StreamEscapeCharFilter {
    bool ReadNextChunk(std::size_t &size) override {
        std::array<std::uint8_t, 4> header{};
        if (source->Read(header.data(), header.size()) != header.size() ||
            header[0] != 0xff || header[1] != 0xeb)
            return false;
        size = ReadBigEndian16(header.data() + 2);
        if (size < 2) return false;
        size -= 2;
        buffer.resize(size, 0);
        source->Read(buffer.data(), size);
        return true;
    }

public:
    explicit JPGChunkStreamReader(std::unique_ptr<Reader> reader)
        : StreamEscapeCharFilter(std::move(reader), 0xff, 0x00) {}

    ~JPGChunkStreamReader() override {
        // Native ownership cleanup precedes destruction of the filter buffer.
        source.reset();
    }
};

bool ProbeJpg(Reader &source) {
    std::array<std::uint8_t, 2> pair{};
    if (source.Read(pair.data(), pair.size()) != pair.size() ||
        pair[0] != 0xff || pair[1] != 0xd8)
        return false;

    if (source.Read(pair.data(), pair.size()) == pair.size()) {
        for (;;) {
            if (pair[0] != 0xff) return false;
            if (pair[1] == 0xda) break;
            if (source.Read(pair.data(), pair.size()) != pair.size())
                return false;
            const auto size = ReadBigEndian16(pair.data());
            if (size < 2) return false;
            if (source.Seek(size - 2, SEEK_CUR) < 0) return false;
            // The native probe also enters scanning after this partial read.
            if (source.Read(pair.data(), pair.size()) != pair.size()) break;
        }
    }

    std::vector<std::uint8_t> scan(0x4000, 0);
    for (;;) {
        const auto count = source.Read(scan.data(), 0x3fff);
        if (!count) return false;
        auto *cursor = scan.data();
        auto *end = scan.data() + count;
        while (cursor < end) {
            auto *marker = static_cast<std::uint8_t *>(
                std::memchr(cursor, 0xff, end - cursor));
            if (!marker) break;
            cursor = marker + 1;
            auto tail = end - cursor;
            if (cursor == end) {
                if (!source.Read(cursor, 1)) return false;
                ++tail;
            }
            if (*cursor == 0xeb) {
                source.Seek(-1 - static_cast<std::int64_t>(tail), SEEK_CUR);
                return true;
            }
            if (*cursor == 0xd9) return false;
        }
    }
}

} // namespace

bool UnwrapCarrier(std::unique_ptr<Reader> &reader) {
    if (!reader) return false;
    const auto position = reader->Seek(0, SEEK_CUR);
    std::array<std::uint8_t, 4> prefix{};
    const auto count = reader->Read(prefix.data(), prefix.size());
    if (position >= 0) reader->Seek(position, SEEK_SET);
    if (count != prefix.size()) return false;

    if (std::memcmp(prefix.data(), "TJS/", 4) == 0 ||
        std::memcmp(prefix.data(), "TJS\\", 4) == 0)
        return true;

    constexpr std::array<std::uint8_t, 4> png = {0x89, 0x50, 0x4e, 0x47};
    if (prefix == png) {
        std::uint32_t payloadSize = 0;
        if (!ProbePng(*reader, payloadSize)) return false;
        reader = std::make_unique<PNGChunkStreamReader>(std::move(reader),
                                                       payloadSize);
        return true;
    }

    constexpr std::array<std::uint8_t, 4> jpg = {0xff, 0xd8, 0xff, 0xe0};
    if (prefix != jpg || !ProbeJpg(*reader)) return false;
    reader = std::make_unique<JPGChunkStreamReader>(std::move(reader));
    return true;
}

namespace {

void PutBigEndian32(std::uint8_t *out, std::uint32_t value) {
    out[0] = static_cast<std::uint8_t>(value >> 24);
    out[1] = static_cast<std::uint8_t>(value >> 16);
    out[2] = static_cast<std::uint8_t>(value >> 8);
    out[3] = static_cast<std::uint8_t>(value);
}

void PutBigEndian16(std::uint8_t *out, std::uint16_t value) {
    out[0] = static_cast<std::uint8_t>(value >> 8);
    out[1] = static_cast<std::uint8_t>(value);
}

std::uint32_t UpdateCrc32(std::uint32_t crc, const void *data, std::size_t size) {
    static const std::array<std::uint32_t, 256> table = []() {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit)
                c = (c & 1u) ? ((c >> 1) ^ 0xedb88320u) : (c >> 1);
            t[i] = c;
        }
        return t;
    }();
    const auto *bytes = static_cast<const std::uint8_t *>(data);
    for (std::size_t i = 0; i < size; ++i)
        crc = table[(crc ^ bytes[i]) & 0xffu] ^ (crc >> 8);
    return crc;
}

class MemoryReader final : public Reader {
    const std::uint8_t *data;
    std::size_t length;
    std::size_t position = 0;

public:
    MemoryReader(const std::uint8_t *ptr, std::size_t size)
        : data(ptr), length(size) {}

    std::size_t Read(void *buffer, std::size_t size) override {
        if (!data || !size) return 0;
        const auto count = std::min(size, length - position);
        std::memcpy(buffer, data + position, count);
        position += count;
        return count;
    }

    std::int64_t Seek(std::int64_t offset, int origin) override {
        const std::int64_t base = origin == SEEK_SET ? 0 :
            origin == SEEK_CUR ? static_cast<std::int64_t>(position) :
            static_cast<std::int64_t>(length);
        if (offset < -base || offset > static_cast<std::int64_t>(length) - base)
            return -1;
        position = static_cast<std::size_t>(base + offset);
        return static_cast<std::int64_t>(position);
    }

    std::size_t Position() const { return position; }
};

bool FindPngInsertOffset(const std::uint8_t *data, std::size_t size,
                         std::size_t &offset) {
    constexpr std::array<std::uint8_t, 8> signature = {
        0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
    if (size < signature.size() ||
        std::memcmp(data, signature.data(), signature.size()) != 0)
        return false;
    std::size_t pos = signature.size();
    while (pos + 8 < size) {
        if (std::memcmp(data + pos + 4, "IEND", 4) == 0 ||
            std::memcmp(data + pos + 4, "tjSs", 4) == 0) {
            offset = pos;
            return true;
        }
        const auto chunkLen = ReadBigEndian32(data + pos);
        if (chunkLen > size - pos || pos + 12 > size - chunkLen)
            return false;
        pos += static_cast<std::size_t>(chunkLen) + 12;
    }
    return false;
}

class PNGChunkWriterImpl final : public CarrierWriter {
    class StreamWriter final : public Writer {
        Writer *sink = nullptr;
        std::uint32_t crc = 0xffffffffu;
        std::uint32_t written = 0;
        std::int64_t lengthPos = -1;

    public:
        void Open(Writer &target) {
            sink = &target;
            written = 0;
            crc = 0xffffffffu;
            lengthPos = sink->Seek(0, SEEK_CUR);
            std::uint8_t zero[4] = {};
            sink->Write(zero, 4);
            sink->Write("tjSs", 4);
            crc = UpdateCrc32(crc, "tjSs", 4);
        }

        std::size_t Write(const void *buffer, std::size_t size) override {
            if (!sink) return 0;
            crc = UpdateCrc32(crc, buffer, size);
            written += static_cast<std::uint32_t>(size);
            return sink->Write(buffer, size);
        }

        std::uint32_t FinalCrc() const { return ~crc; }
        std::uint32_t Written() const { return written; }
        std::int64_t LengthPos() const { return lengthPos; }
    };

    StreamWriter streamWriter;

public:
    bool Start(Writer &sink, Writer *&payloadSink) override {
        streamWriter.Open(sink);
        payloadSink = &streamWriter;
        return true;
    }

    void Finish(Writer &sink, const std::string *commentUtf8) override {
        std::uint8_t be4[4];
        PutBigEndian32(be4, streamWriter.FinalCrc());
        sink.Write(be4, 4);

        if (commentUtf8 && !commentUtf8->empty()) {
            std::string chunk("iTXtComment\0\0\0\0\0", 16);
            chunk.append(*commentUtf8);
            chunk.push_back('\0');
            const auto dataSize = static_cast<std::uint32_t>(chunk.size() - 4);
            PutBigEndian32(be4, dataSize);
            sink.Write(be4, 4);
            sink.Write(chunk.data(), chunk.size());
            PutBigEndian32(be4, ~UpdateCrc32(0xffffffffu, chunk.data(), chunk.size()));
            sink.Write(be4, 4);
        }

        constexpr std::array<std::uint8_t, 12> iend = {
            0x00, 0x00, 0x00, 0x00, 'I', 'E', 'N', 'D', 0xae, 0x42, 0x60, 0x82};
        sink.Write(iend.data(), iend.size());

        const auto endPos = sink.Seek(0, SEEK_CUR);
        if (streamWriter.LengthPos() >= 0 && endPos >= 0) {
            sink.Seek(streamWriter.LengthPos(), SEEK_SET);
            PutBigEndian32(be4, streamWriter.Written());
            sink.Write(be4, 4);
            sink.Seek(endPos, SEEK_SET);
        }
    }
};

class JPGChunkWriterImpl final : public CarrierWriter {
    class StreamWriter final : public Writer {
        Writer *sink = nullptr;
        std::vector<std::uint8_t> escaped;
        std::size_t remaining = 0;
        std::int64_t payloadStartPos = -1;

    public:
        explicit StreamWriter(Writer &target) : sink(&target) {}

        bool CloseChunk() {
            if (!sink || payloadStartPos < 0) return false;
            const auto endPos = sink->Seek(0, SEEK_CUR);
            if (endPos < payloadStartPos) return false;
            if (sink->Seek(payloadStartPos - 2, SEEK_SET) >= 0) {
                std::uint8_t be2[2];
                PutBigEndian16(be2, static_cast<std::uint16_t>(
                    (endPos - payloadStartPos) + 2));
                sink->Write(be2, 2);
            }
            payloadStartPos = -1;
            remaining = 0;
            sink->Seek(endPos, SEEK_SET);
            return true;
        }

        std::size_t Write(const void *buffer, std::size_t size) override {
            if (!sink || !size) return size;
            const auto *bytes = static_cast<const std::uint8_t *>(buffer);
            std::size_t written = 0;
            while (written < size) {
                if (!remaining) {
                    constexpr std::array<std::uint8_t, 4> marker = {
                        0xff, 0xeb, 0x00, 0x00};
                    if (sink->Write(marker.data(), marker.size()) != marker.size())
                        return 0;
                    payloadStartPos = sink->Seek(0, SEEK_CUR);
                    if (payloadStartPos < 0) return 0;
                    remaining = 0x4000;
                }
                const auto chunk = std::min(remaining, size - written);
                escaped.resize(chunk * 2);
                std::size_t outLen = 0;
                for (std::size_t i = 0; i < chunk; ++i) {
                    const auto b = bytes[written + i];
                    escaped[outLen++] = b;
                    if (b == 0xff) escaped[outLen++] = 0x00;
                }
                if (sink->Write(escaped.data(), outLen) != outLen)
                    return 0;
                written += chunk;
                remaining -= chunk;
                if (!remaining) CloseChunk();
            }
            return written;
        }
    };

    std::unique_ptr<StreamWriter> streamWriter;

public:
    bool Start(Writer &sink, Writer *&payloadSink) override {
        if (streamWriter) return false;
        streamWriter = std::make_unique<StreamWriter>(sink);
        payloadSink = streamWriter.get();
        return true;
    }

    void Finish(Writer &sink, const std::string *commentUtf8) override {
        if (!streamWriter) return;
        streamWriter->CloseChunk();
        if (commentUtf8 && !commentUtf8->empty()) {
            constexpr std::array<std::uint8_t, 2> comMarker = {0xff, 0xfe};
            const auto textSize = commentUtf8->size() + 1;
            std::uint8_t be2[2];
            PutBigEndian16(be2, static_cast<std::uint16_t>(textSize + 2));
            sink.Write(comMarker.data(), comMarker.size());
            sink.Write(be2, 2);
            sink.Write(commentUtf8->c_str(), textSize);
        }
        constexpr std::array<std::uint8_t, 2> eoi = {0xff, 0xd9};
        sink.Write(eoi.data(), eoi.size());
    }
};

} // namespace

bool PrepareCarrierWriter(const std::uint8_t *thumbData, std::size_t thumbSize,
                          std::size_t &prefixSize,
                          std::unique_ptr<CarrierWriter> &carrier) {
    if (!thumbData || !thumbSize) return false;
    std::size_t offset = 0;
    if (FindPngInsertOffset(thumbData, thumbSize, offset)) {
        prefixSize = offset;
        carrier = std::make_unique<PNGChunkWriterImpl>();
        return true;
    }
    MemoryReader probeReader(thumbData, thumbSize);
    if (ProbeJpg(probeReader)) {
        prefixSize = probeReader.Position();
        carrier = std::make_unique<JPGChunkWriterImpl>();
        return true;
    }
    if (thumbSize >= 4 && thumbData[0] == 0xff && thumbData[1] == 0xd8 &&
        thumbData[thumbSize - 2] == 0xff && thumbData[thumbSize - 1] == 0xd9) {
        prefixSize = thumbSize - 2;
        carrier = std::make_unique<JPGChunkWriterImpl>();
        return true;
    }
    return false;
}

} // namespace DataPack
