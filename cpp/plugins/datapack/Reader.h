#ifndef KRKR2_DATAPACK_READER_H
#define KRKR2_DATAPACK_READER_H

#include <cstddef>
#include <cstdint>
#include <memory>
#include <streambuf>
#include <string>
#include <vector>

namespace DataPack {

class Reader {
public:
    virtual ~Reader() = default;
    virtual std::size_t Read(void *buffer, std::size_t size) = 0;
    virtual void SetBlockSize(std::size_t) {}
    virtual std::int64_t Seek(std::int64_t, int) { return -1; }
};

class Writer {
public:
    virtual ~Writer() = default;
    virtual std::size_t Write(const void *buffer, std::size_t size) = 0;
    virtual void SetBlockSize(std::size_t) {}
    virtual std::int64_t Seek(std::int64_t, int) { return -1; }
};

class CarrierWriter {
public:
    virtual ~CarrierWriter() = default;
    virtual bool Start(Writer &sink, Writer *&payloadSink) = 0;
    virtual void Finish(Writer &sink, const std::string *commentUtf8) = 0;
};

void ReadExact(Reader &reader, void *buffer, std::size_t size);
void WriteExact(Writer &writer, const void *buffer, std::size_t size);
bool UnwrapCarrier(std::unique_ptr<Reader> &reader);
bool PrepareCarrierWriter(const std::uint8_t *thumbData, std::size_t thumbSize,
                          std::size_t &prefixSize,
                          std::unique_ptr<CarrierWriter> &carrier);

struct Options {
    bool nocheck = false;
    bool checkfail = false;
    bool bigendian = false;
    int compress = 0;
    int cryptmode = 0;
    std::uint32_t seed = 0;
    std::string iv;
    std::string outeriv;
    std::string commentUtf8;
};

void ReadHeader(Reader &reader, Options &options);
void WriteHeader(Writer &writer, Options &options);
std::unique_ptr<Reader> MakeReadFilters(std::unique_ptr<Reader> source,
                                      const Options &options);
std::unique_ptr<Writer> MakeWriteFilters(std::unique_ptr<Writer> sink,
                                         const Options &options);

class ArchiveStreamBuf final : public std::streambuf {
    Reader &source;
    std::vector<char> buffer;

protected:
    int_type underflow() override;

public:
    ArchiveStreamBuf(Reader &reader, std::size_t blockSize);
};

class ArchiveOutStreamBuf final : public std::streambuf {
    Writer &sink;
    std::vector<char> buffer;

    bool FlushBuffer();

protected:
    int_type overflow(int_type ch) override;
    int sync() override;

public:
    ArchiveOutStreamBuf(Writer &writer, std::size_t blockSize);
    ~ArchiveOutStreamBuf() override;
};

} // namespace DataPack

#endif
