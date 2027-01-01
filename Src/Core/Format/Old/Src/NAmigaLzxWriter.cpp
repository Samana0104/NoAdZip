#include "NAmigaLzxWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCrc32.h"
#include "NPackField.h"
#include "NWatchSink.h"

namespace NoAdZip
{

namespace
{

// The program had several bugs around the year 2000, and all of them are part of the format now.
quint32 EncodeTime(const QDateTime& modified)
{
    constexpr int FIRST_YEAR = 1978;
    constexpr int LAST_YEAR = 2041;
    const QDateTime local = modified.toLocalTime();
    if(!local.isValid() || local.date().year() < FIRST_YEAR || local.date().year() > LAST_YEAR)
    {
        return 1U << 27 | 8U << 17; // the first day
    }
    const int year = local.date().year();
    int code = 0;
    if(year < 2000)
    {
        code = year - 1970;
    }
    else if(year < 2006)
    {
        code = year - 1942;
    }
    else if(year < 2034)
    {
        code = year - 1976;
    }
    else
    {
        code = year - 2034;
    }
    const auto shift = [](int value, unsigned bits)
    {
        return static_cast<quint32>(value) << bits;
    };
    return shift(local.date().day(), 27) | shift(local.date().month() - 1, 23) | shift(code, 17) | shift(local.time().hour(), 12) | shift(local.time().minute(), 6) | shift(local.time().second(), 0);
}

std::vector<quint8> MakeHeader(const NPackItem& item, quint32 size, quint32 crc)
{
    constexpr quint8 RIGHTS = 0x0F; // read, write, delete, start
    constexpr quint8 SYSTEM_AMIGA = 0x0A;
    constexpr quint8 METHOD_STORE = 0;
    constexpr quint8 NEEDED_VERSION = 0x0A;
    constexpr size_t CRC_POS = 26;
    const QByteArray name = item.path.toUtf8() + (item.isDirectory ? QByteArrayLiteral("/") : QByteArray());
    if(name.size() > std::numeric_limits<quint8>::max())
    {
        ThrowUnsupported(item.path);
    }
    NByteBuilder header;
    header.AddU8(RIGHTS);
    header.AddU8(0);
    header.AddLe(size);
    header.AddLe(size);
    header.AddU8(SYSTEM_AMIGA);
    header.AddU8(METHOD_STORE);
    header.AddLe(quint16{ 0 });
    header.AddU8(0); // no comment
    header.AddU8(NEEDED_VERSION);
    header.AddLe(quint16{ 0 });
    header.AddBe(EncodeTime(item.modified));
    header.AddLe(crc);
    header.AddLe(quint32{ 0 });
    header.AddU8(static_cast<quint8>(name.size()));
    header.AddBytes(name);
    std::vector<quint8> bytes = header.GetBytes();
    qToLittleEndian(NCrc32::Update(0, bytes.data(), bytes.size()), bytes.data() + CRC_POS);
    return bytes;
}

}

QStringList NAmigaLzxWriter::GetSuffixes() const
{
    return { QStringLiteral("lzx") };
}

void NAmigaLzxWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    out.Write(std::vector<quint8>{ 'L', 'Z', 'X', 0, 0, 0, 0x0A, 0x04, 0, 0 });
    for(const NPackItem& item : job.items)
    {
        if(item.IsLink())
        {
            ThrowUnsupported(QStringLiteral("LZX: ") + item.path);
        }
        const quint32 size = item.isDirectory ? 0 : NPackField::Fit<quint32>(item.size);
        const quint64 offset = out.GetPos();
        out.Write(MakeHeader(item, size, 0));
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
        out.WriteAt(offset, MakeHeader(item, size, crc));
    }
}

}
