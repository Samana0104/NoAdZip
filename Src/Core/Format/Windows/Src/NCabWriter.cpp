#include "NCabWriter.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCountingSink.h"
#include "NDeflateEncoder.h"
#include "NParallelEncoder.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CHUNK_SIZE = 32 * 1024;
constexpr size_t MAX_FILES = 65535;
constexpr quint64 MAX_FOLDER_SIZE = 0x7FFF8000; // the last position where a file can start
constexpr quint64 HEADER_SIZE = 36;
constexpr quint64 FOLDER_SIZE = 8;

struct NCabPart
{
    QList<NPackItem> files;
    quint64 size = 0;
    quint64 offset = 0; // in the cabinet
};

// Joins the files of a folder, which are packed as one stream.
class NFolderSource final : public NByteSource
{
public:
    NFolderSource(const QList<NPackItem>& files, const NPackInput& input)
        : files(files)
        , input(input)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        size_t count = 0;
        while(count == 0 && size > 0 && (this->current || this->next < this->files.size()))
        {
            if(!this->current)
            {
                this->current = this->input.Open(this->files.at(this->next++));
            }
            count = this->current->Read(out, size);
            if(count == 0)
            {
                this->current.reset();
            }
        }
        return count;
    }

private:
    const QList<NPackItem>& files;
    const NPackInput& input;
    qsizetype next = 0;
    NSourcePtr current;
};

// Deflate in chunks of 32 KB, which can refer to the one before
class NMsZipEncoder final : public NBlockEncoder
{
public:
    explicit NMsZipEncoder(NPackLevel level)
        : level(level)
    {
    }

    [[nodiscard]] size_t GetBlockSize() const override
    {
        return NDeflateEncoder::BLOCK_SIZE;
    }

    [[nodiscard]] size_t GetHistorySize() const override
    {
        return CHUNK_SIZE;
    }

    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, size_t historySize, [[maybe_unused]] bool isLast, NByteSink& sink) override
    {
        NByteBuilder blocks;
        for(size_t start = historySize; start < data.size(); start += CHUNK_SIZE)
        {
            const size_t size = std::min(CHUNK_SIZE, data.size() - start);
            const size_t history = std::min(start, CHUNK_SIZE);
            NByteBuilder block;
            block.AddLe(quint16{ 0x4B43 }); // "CK"
            block.AddBytes(NDeflateEncoder::Pack(data.subspan(start - history, history + size), history, true, this->level));
            const quint32 sizes = static_cast<quint32>(block.GetBytes().size() | size << 16);
            blocks.AddLe(GetChecksum(block.GetBytes()) ^ sizes);
            blocks.AddLe(sizes);
            blocks.AddBytes(block.GetBytes());
            Advance(size);
        }
        return [blocks = std::move(blocks), &sink]
        {
            sink.Write(blocks.GetBytes());
        };
    }

private:
    [[nodiscard]] static quint32 GetChecksum(const std::vector<quint8>& data)
    {
        quint32 sum = 0;
        size_t pos = 0;
        for(; pos + sizeof(quint32) <= data.size(); pos += sizeof(quint32))
        {
            sum ^= qFromLittleEndian<quint32>(data.data() + pos);
        }
        quint32 rest = 0; // The remaining bytes come in the other order.
        for(; pos < data.size(); pos++)
        {
            rest = rest << 8 | data[pos];
        }
        return sum ^ rest;
    }

    NPackLevel level;
};

quint32 ToField(quint64 value)
{
    if(value > std::numeric_limits<quint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    return static_cast<quint32>(value);
}

}

QStringList NCabWriter::GetSuffixes() const
{
    return { QStringLiteral("cab"), QStringLiteral("msu") };
}

void NCabWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    out.WriteAt(0, WriteFiles(job.GetFiles(), input, job.level, out));
}

std::vector<quint8> NCabWriter::WriteFiles(const QList<NPackItem>& files, const NPackInput& input, NPackLevel level, NByteSink& sink)
{
    constexpr quint16 METHOD_MSZIP = 1;
    constexpr quint16 VERSION = 0x0103;
    constexpr quint16 ATTRIBUTE_ARCHIVE = 0x20;
    constexpr quint16 ATTRIBUTE_EXECUTABLE = 0x40;
    constexpr quint16 ATTRIBUTE_UTF8 = 0x80;
    constexpr qsizetype MAX_NAME_SIZE = 255;
    NCountingSink out(sink);
    if(files.size() > static_cast<qsizetype>(MAX_FILES))
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    std::vector<NCabPart> parts(1);
    for(const NPackItem& file : files)
    {
        if(file.size > MAX_FOLDER_SIZE)
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        if(parts.back().size + file.size > MAX_FOLDER_SIZE)
        {
            parts.emplace_back();
        }
        parts.back().files.push_back(file);
        parts.back().size += file.size;
    }

    NByteBuilder list;
    for(size_t part = 0; part < parts.size(); part++)
    {
        quint32 offset = 0;
        for(const NPackItem& file : parts[part].files)
        {
            const quint32 time = NTimeEncoder::ToDos(file.modified);
            const QByteArray name = QString(file.path).replace(QLatin1Char('/'), QLatin1Char('\\')).toUtf8();
            const bool isAscii = name.size() == file.path.size();
            if(name.size() > MAX_NAME_SIZE)
            {
                ThrowUnsupported(QStringLiteral("CAB: ") + file.path);
            }
            list.AddLe(static_cast<quint32>(file.size));
            list.AddLe(offset);
            list.AddLe(static_cast<quint16>(part));
            list.AddLe(static_cast<quint16>(time >> 16));
            list.AddLe(static_cast<quint16>(time));
            list.AddLe(static_cast<quint16>(ATTRIBUTE_ARCHIVE | (file.isExecutable ? ATTRIBUTE_EXECUTABLE : 0) | (isAscii ? 0 : ATTRIBUTE_UTF8)));
            list.AddBytes(name + '\0');
            offset += static_cast<quint32>(file.size);
        }
    }
    const quint64 listStart = HEADER_SIZE + FOLDER_SIZE * parts.size();
    const auto makeHeader = [&]
    {
        NByteBuilder header;
        header.AddBytes(QByteArrayLiteral("MSCF"));
        header.AddLe(quint32{ 0 });
        header.AddLe(ToField(out.GetCount()));
        header.AddLe(quint32{ 0 });
        header.AddLe(ToField(listStart));
        header.AddLe(quint32{ 0 });
        header.AddLe(VERSION);
        header.AddLe(static_cast<quint16>(parts.size()));
        header.AddLe(static_cast<quint16>(files.size()));
        header.AddLe(quint16{ 0 }); // flags
        header.AddLe(quint16{ 0 }); // number of the set
        header.AddLe(quint16{ 0 });
        for(const NCabPart& part : parts)
        {
            header.AddLe(ToField(part.offset));
            header.AddLe(static_cast<quint16>((part.size + CHUNK_SIZE - 1) / CHUNK_SIZE));
            header.AddLe(METHOD_MSZIP);
        }
        return header.GetBytes();
    };
    out.Write(makeHeader());
    out.Write(list.GetBytes());
    for(NCabPart& part : parts)
    {
        part.offset = out.GetCount();
        NFolderSource source(part.files, input);
        NMsZipEncoder encoder(level);
        encoder.SetMonitor(input.GetMonitor());
        NParallelEncoder::Run(source, encoder, out);
    }
    return makeHeader();
}

}
