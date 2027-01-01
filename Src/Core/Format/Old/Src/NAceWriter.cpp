#include "NAceWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NPackField.h"
#include "NTimeEncoder.h"
#include "NWatchSink.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 TYPE_MAIN = 0;
constexpr quint8 TYPE_FILE = 1;
constexpr quint8 VERSION = 20;

// Every header starts with a checksum and its size.
std::vector<quint8> Finish(const NByteBuilder& body)
{
    const std::vector<quint8>& bytes = body.GetBytes();
    NByteBuilder header;
    header.AddLe(static_cast<quint16>(~NCrc32::Update(0, bytes.data(), bytes.size())));
    header.AddLe(NPackField::Fit<quint16>(bytes.size()));
    header.AddBytes(bytes);
    std::vector<quint8> result = header.GetBytes();
    return result;
}

std::vector<quint8> MakeMainHeader()
{
    constexpr quint8 HOST_DOS = 0;
    constexpr quint64 RESERVED = 0;
    NByteBuilder body;
    body.AddU8(TYPE_MAIN);
    body.AddLe(quint16{ 0 });
    body.AddBytes(QByteArrayLiteral("**ACE**"));
    body.AddU8(VERSION); // needed to unpack
    body.AddU8(VERSION);
    body.AddU8(HOST_DOS);
    body.AddU8(0); // the first volume
    body.AddLe(NTimeEncoder::ToDos(QDateTime::currentDateTime()));
    body.AddLe(RESERVED);
    body.AddU8(0); // no text about the author
    std::vector<quint8> header = Finish(body);
    return header;
}

std::vector<quint8> MakeFileHeader(const NPackItem& item, quint32 size, quint32 crc)
{
    constexpr quint16 FLAG_DATA = 0x0001;
    constexpr quint32 ATTRIBUTE_FOLDER = 0x10;
    constexpr quint32 ATTRIBUTE_FILE = 0x20;
    constexpr quint8 METHOD_STORE = 0;
    constexpr quint8 USUAL_QUALITY = 3;
    constexpr quint16 USUAL_WINDOW = 10;
    const QByteArray name = NPackField::GetDosName(QString(item.path).replace(QLatin1Char('/'), QLatin1Char('\\')));
    NByteBuilder body;
    body.AddU8(TYPE_FILE);
    body.AddLe(FLAG_DATA);
    body.AddLe(size);
    body.AddLe(size);
    body.AddLe(NTimeEncoder::ToDos(item.modified));
    body.AddLe(item.isDirectory ? ATTRIBUTE_FOLDER : ATTRIBUTE_FILE);
    body.AddLe(~crc);
    body.AddU8(METHOD_STORE);
    body.AddU8(USUAL_QUALITY);
    body.AddLe(USUAL_WINDOW);
    body.AddLe(quint16{ 0 });
    body.AddLe(NPackField::Fit<quint16>(static_cast<quint64>(name.size())));
    body.AddBytes(name);
    std::vector<quint8> header = Finish(body);
    return header;
}

}

QStringList NAceWriter::GetSuffixes() const
{
    return { QStringLiteral("ace") };
}

void NAceWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    out.Write(MakeMainHeader());
    for(const NPackItem& item : job.items)
    {
        if(item.IsLink())
        {
            ThrowUnsupported(QStringLiteral("ACE: ") + item.path);
        }
        const quint32 size = item.isDirectory ? 0 : NPackField::Fit<quint32>(item.size);
        const quint64 offset = out.GetPos();
        out.Write(MakeFileHeader(item, size, 0));
        if(size == 0)
        {
            continue;
        }
        quint32 crc = 0;
        NWatchSink sink(out, [&crc](std::span<const quint8> data)
                        {
                            crc = NCrc32::Update(crc, data.data(), data.size());
                        });
        input.Copy(item, sink);
        out.WriteAt(offset, MakeFileHeader(item, size, crc));
    }
}

}
