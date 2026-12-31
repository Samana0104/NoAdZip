#include "NEggWriter.h"

#include <QRandomGenerator>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NDeflateEncoder.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC_ARCHIVE = 0x41474745; // "EGGA"
constexpr quint32 MAGIC_FILE = 0x0A8590E3;
constexpr quint32 MAGIC_NAME = 0x0A8591AC;
constexpr quint32 MAGIC_WINDOWS = 0x2C86950B;
constexpr quint32 MAGIC_POSIX = 0x1EE922E5;
constexpr quint32 MAGIC_BLOCK = 0x02B50C13;
constexpr quint32 MAGIC_END = 0x08E28222;
constexpr quint16 VERSION = 0x0100;
constexpr quint8 WINDOWS_DIRECTORY = 0x80;
constexpr quint32 MODE_EXECUTABLE = 0100755;
constexpr quint32 MODE_LINK = 0120777;
constexpr quint8 METHOD_STORE = 0;
constexpr quint8 METHOD_DEFLATE = 1;
constexpr quint64 BLOCK_SIZE = 4 * 1024 * 1024; // the blocks do not depend on each other

std::vector<quint8> MakeFileHeader(const NPackItem& item, quint32 id)
{
    const QByteArray name = item.path.toUtf8();
    if(name.size() > std::numeric_limits<quint16>::max())
    {
        ThrowUnsupported(item.path);
    }
    NByteBuilder header;
    header.AddLe(MAGIC_FILE);
    header.AddLe(id);
    header.AddLe(NPackInput::GetSize(item));
    header.AddLe(MAGIC_NAME);
    header.AddU8(0);
    header.AddLe(static_cast<quint16>(name.size()));
    header.AddBytes(name);
    if(item.isExecutable || item.IsLink())
    {
        header.AddLe(MAGIC_POSIX);
        header.AddU8(0);
        header.AddLe(quint16{ 20 });
        header.AddLe(item.IsLink() ? MODE_LINK : MODE_EXECUTABLE);
        header.AddLe(quint64{ 0 }); // owner
        header.AddLe(static_cast<quint64>(NTimeEncoder::ToUnix(item.modified)));
    }
    else
    {
        header.AddLe(MAGIC_WINDOWS);
        header.AddU8(0);
        header.AddLe(quint16{ 9 });
        header.AddLe(NTimeEncoder::ToFileTime(item.modified));
        header.AddU8(item.isDirectory ? WINDOWS_DIRECTORY : 0);
    }
    header.AddLe(MAGIC_END);
    const std::vector<quint8> bytes = header.GetBytes();
    return bytes;
}

}

QStringList NEggWriter::GetSuffixes() const
{
    return { QStringLiteral("egg") };
}

bool NEggWriter::CanPackMany() const
{
    return true;
}

bool NEggWriter::CanEncrypt() const
{
    return false;
}

void NEggWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    NByteBuilder start;
    start.AddLe(MAGIC_ARCHIVE);
    start.AddLe(VERSION);
    start.AddLe(QRandomGenerator::global()->generate());
    start.AddLe(quint32{ 0 });
    start.AddLe(MAGIC_END);
    out.Write(start.GetBytes());

    NOrderedPool pool(std::max(1U, std::thread::hardware_concurrency()));
    quint32 id = 0;
    for(const NPackItem& item : job.items)
    {
        pool.AddStep([header = MakeFileHeader(item, id++), &out]
                     {
                         out.Write(header);
                     });
        quint64 left = NPackInput::GetSize(item);
        const NSourcePtr source = left > 0 ? input.Open(item) : nullptr;
        while(left > 0)
        {
            const auto data = std::make_shared<std::vector<quint8>>(static_cast<size_t>(std::min(left, BLOCK_SIZE)));
            source->ReadExact(data->data(), data->size());
            left -= data->size();
            pool.Add([data, level = job.level, &input, &out]() -> NOrderedPool::NStep
                     {
                         std::vector<quint8> packed = NDeflateEncoder::Pack(*data, 0, true, level);
                         const bool isSmaller = packed.size() < data->size();
                         const quint32 crc = NCrc32::Update(0, data->data(), data->size());
                         NByteBuilder header;
                         header.AddLe(MAGIC_BLOCK);
                         header.AddU8(isSmaller ? METHOD_DEFLATE : METHOD_STORE);
                         header.AddU8(0);
                         header.AddLe(static_cast<quint32>(data->size()));
                         header.AddLe(static_cast<quint32>(isSmaller ? packed.size() : data->size()));
                         header.AddLe(crc);
                         header.AddLe(MAGIC_END);
                         input.GetMonitor().Advance(data->size());
                         return [header = header.GetBytes(), bytes = isSmaller ? std::move(packed) : std::move(*data), &out]
                         {
                             out.Write(header);
                             out.Write(bytes);
                         };
                     });
        }
    }
    pool.Finish();

    NByteBuilder end;
    end.AddLe(MAGIC_END);
    out.Write(end.GetBytes());
}

}
