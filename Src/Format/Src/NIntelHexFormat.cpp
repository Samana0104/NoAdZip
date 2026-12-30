#include "NIntelHexFormat.h"

#include <QMap>
#include <QtEndian>

#include "NFileSource.h"
#include "NInputBuffer.h"
#include "NMemorySource.h"
#include "NPackedReader.h"

namespace NoAdZip
{

namespace
{

QByteArray Decode(const QByteArray& line)
{
    if(!line.startsWith(':') || line.size() < 11 || line.size() > 521 || line.size() % 2 == 0)
    {
        return {};
    }
    const QByteArray bytes = QByteArray::fromHex(line.sliced(1));
    if(bytes.size() * 2 + 1 != line.size() || bytes.size() < 5 || static_cast<quint8>(bytes.at(0)) + 5 != bytes.size())
    {
        return {};
    }
    const int sum = std::accumulate(bytes.begin(), bytes.end(), 0);
    return (sum & 255) == 0 ? bytes : QByteArray();
}

}

QStringList NIntelHexFormat::GetSuffixes() const
{
    return { QStringLiteral("hex"), QStringLiteral("ihex"), QStringLiteral("ihx") };
}

bool NIntelHexFormat::IsMatch(const NFileReader& file) const
{
    if(file.Peek(0, 1) != ":")
    {
        return false;
    }
    const QByteArray line = file.Peek(0, 524).split('\n').first().trimmed();
    const bool match = !Decode(line).isEmpty();
    return match;
}

NArchiveReaderPtr NIntelHexFormat::Open(const NFileReaderPtr& file) const
{
    // Keep holes as separate binaries named after their load addresses.
    constexpr quint64 MAX_BYTES = 64 * 1024 * 1024;
    constexpr qsizetype MAX_SEGMENTS = 65536;
    QMap<quint64, QByteArray> segments;
    NInputBuffer input(std::make_unique<NFileSource>(file, 0, file->GetSize()));
    quint64 base = 0;
    quint64 total = 0;
    bool ended = false;
    while(!input.IsAtEnd())
    {
        QByteArray line;
        while(!input.IsAtEnd())
        {
            const char ch = static_cast<char>(input.ReadU8());
            if(ch == '\r' || ch == '\n')
            {
                break;
            }
            if(line.size() >= 521)
            {
                ThrowDamaged();
            }
            line += ch;
        }
        if(line.isEmpty())
        {
            continue;
        }
        const QByteArray record = Decode(line);
        if(ended || record.isEmpty())
        {
            ThrowDamaged();
        }
        const quint16 offset = qFromBigEndian<quint16>(record.constData() + 1);
        const quint8 type = static_cast<quint8>(record.at(3));
        const QByteArray data = record.sliced(4, record.size() - 5);
        if(type != 0 && offset != 0)
        {
            ThrowDamaged();
        }
        if(type == 0 && !data.isEmpty())
        {
            const quint64 start = base + offset;
            const quint64 end = start + data.size();
            total += data.size();
            if(end > (1ULL << 32) || total > MAX_BYTES)
            {
                ThrowDamaged();
            }
            auto next = segments.lowerBound(start);
            if(next != segments.end() && end > next.key())
            {
                ThrowDamaged();
            }
            if(next != segments.begin())
            {
                auto prev = next;
                --prev;
                const quint64 tail = prev.key() + prev.value().size();
                if(start < tail)
                {
                    ThrowDamaged();
                }
                if(start == tail)
                {
                    prev.value().append(data);
                    continue;
                }
            }
            if(segments.size() >= MAX_SEGMENTS)
            {
                throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
            }
            segments.insert(start, data);
        }
        else if(type == 1 && data.isEmpty())
        {
            ended = true;
        }
        else if((type == 2 || type == 4) && data.size() == 2)
        {
            base = quint64{ qFromBigEndian<quint16>(data.constData()) } << (type == 2 ? 4 : 16);
        }
        else if(type != 0 && !((type == 3 || type == 5) && data.size() == 4))
        {
            ThrowDamaged();
        }
    }
    if(!ended)
    {
        ThrowDamaged();
    }
    auto reader = std::make_unique<NPackedReader>();
    for(auto it = segments.cbegin(); it != segments.cend();)
    {
        const quint64 start = it.key();
        QByteArray data = it.value();
        ++it;
        while(it != segments.cend() && it.key() == start + data.size())
        {
            data.append(it.value());
            ++it;
        }
        NArchiveEntry entry;
        entry.path = QStringLiteral("%1.bin").arg(start, 8, 16, QLatin1Char('0'));
        entry.size = data.size();
        reader->AddFile(std::move(entry), data.size(), std::nullopt, [data]
                        {
                            auto source = std::make_unique<NMemorySource>(data);
                            return source;
                        });
    }
    return reader;
}

}
