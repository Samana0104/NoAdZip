#include "NMacFile.h"

#include <QtEndian>

#include "NByteBuilder.h"
#include "NByteParser.h"
#include "NJoinedSource.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NTimeDecoder.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 RESOURCE_FILE = 0x00051607; // AppleDouble
constexpr quint32 VERSION = 0x00020000;
constexpr qsizetype FILLER_SIZE = 16;
constexpr quint32 PART_RESOURCE = 2;
constexpr quint32 PART_KIND = 9;
constexpr quint32 KIND_SIZE = 32;
constexpr qint64 EPOCH = 2082844800; // from 1904 to 1970

QByteArray ToBytes(const NByteBuilder& builder)
{
    const std::vector<quint8>& bytes = builder.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

}

QString NMacFile::GetResourcePath(const QString& path)
{
    const qsizetype start = path.lastIndexOf(QLatin1Char('/')) + 1;
    return path.first(start) + QStringLiteral("._") + path.sliced(start);
}

bool NMacFile::IsResourceFile(NByteSource& source)
{
    std::array<quint8, sizeof(RESOURCE_FILE)> mark{};
    const bool isMatch = source.ReadFully(mark.data(), mark.size()) == mark.size() && qFromBigEndian<quint32>(mark.data()) == RESOURCE_FILE;
    return isMatch;
}

std::optional<NMacFile> NMacFile::ReadResourceFile(const QByteArray& data, NExtent& resource)
{
    constexpr qsizetype HEADER_SIZE = 26;
    if(data.size() < HEADER_SIZE || qFromBigEndian<quint32>(data.constData()) != RESOURCE_FILE)
    {
        return std::nullopt;
    }
    NByteParser parser(data);
    parser.Skip(sizeof(RESOURCE_FILE) + sizeof(VERSION) + FILLER_SIZE);
    NMacFile file;
    resource = {};
    for(quint16 count = parser.ReadBe16(); count > 0; count--)
    {
        const quint32 kind = parser.ReadBe32();
        const quint32 offset = parser.ReadBe32();
        const quint32 size = parser.ReadBe32();
        if(offset > static_cast<quint64>(data.size()) || size > static_cast<quint64>(data.size()) - offset)
        {
            ThrowDamaged();
        }
        if(kind == PART_RESOURCE)
        {
            resource = { offset, size };
        }
        else if(kind == PART_KIND && size >= sizeof(quint16) + static_cast<quint32>(file.kind.size()))
        {
            file.kind = data.sliced(offset, file.kind.size());
            file.flags = qFromBigEndian<quint16>(data.constData() + offset + file.kind.size());
        }
    }
    return file;
}

QByteArray NMacFile::MakeResourceHead(const quint32 resourceSize) const
{
    constexpr quint32 PART_COUNT = 2;
    constexpr quint32 LIST_SIZE = PART_COUNT * 12;
    constexpr quint32 START = 26 + LIST_SIZE;
    NByteBuilder head;
    head.AddBe(RESOURCE_FILE);
    head.AddBe(VERSION);
    head.AddBytes(QByteArrayLiteral("Mac OS X        "));
    head.AddBe(static_cast<quint16>(PART_COUNT));
    head.AddBe(PART_KIND);
    head.AddBe(START);
    head.AddBe(KIND_SIZE);
    head.AddBe(PART_RESOURCE);
    head.AddBe(START + KIND_SIZE);
    head.AddBe(resourceSize);
    head.AddBytes(this->kind);
    head.AddBe(this->flags);
    head.AddBytes(QByteArray(static_cast<qsizetype>(KIND_SIZE - sizeof(quint16)) - this->kind.size(), '\0'));
    const QByteArray bytes = ToBytes(head);
    return bytes;
}

QString NMacFile::DecodeName(const QByteArray& name)
{
    // Letters of other countries have two bytes. A single one is a western letter or a sign.
    bool hasPairs = true;
    for(qsizetype pos = 0; pos < name.size();)
    {
        const qsizetype start = pos;
        while(pos < name.size() && static_cast<quint8>(name[pos]) >= 0x80)
        {
            pos++;
        }
        hasPairs = hasPairs && (pos - start) % 2 == 0;
        pos += pos == start ? 1 : 0;
    }
    QString text = hasPairs ? NNameDecoder::Decode(name, 0, NNameDecoder::MAC) : NNameDecoder::Convert(name, NNameDecoder::MAC).value_or(QString::fromLatin1(name));
    text.replace(QLatin1Char('/'), QLatin1Char('_')); // Macs allow it in names.
    for(QChar& letter : text)
    {
        letter = letter < QLatin1Char(' ') ? QLatin1Char('_') : letter;
    }
    return text;
}

QByteArray NMacFile::EncodeName(const QString& name, const qsizetype maxSize)
{
    QByteArray bytes;
    const std::optional<QByteArray> whole = NNameDecoder::Encode(name, NNameDecoder::MAC);
    if(whole)
    {
        bytes = *whole;
    }
    else
    {
        // Programs for Macs in other countries used the code pages of these countries.
        bytes = NNameDecoder::Encode(name, NNameDecoder::KOREAN).value_or(name.toLatin1().replace('?', '_'));
    }
    bytes.truncate(maxSize);
    bytes.replace(':', '-');
    return bytes;
}

QDateTime NMacFile::DecodeTime(const quint32 time)
{
    // Old Macs knew only the local time.
    const QDateTime local = time > EPOCH ? QDateTime::fromSecsSinceEpoch(static_cast<qint64>(time) - EPOCH, QTimeZone::UTC) : QDateTime();
    const QDateTime result = local.isValid() ? QDateTime(local.date(), local.time()) : QDateTime();
    return result;
}

quint32 NMacFile::EncodeTime(const QDateTime& time)
{
    const QDateTime local = time.toLocalTime();
    const qint64 seconds = time.isValid() ? QDateTime(local.date(), local.time(), QTimeZone::UTC).toSecsSinceEpoch() + EPOCH : 0;
    return static_cast<quint32>(std::clamp<qint64>(seconds, 0, std::numeric_limits<quint32>::max()));
}

quint16 NMacFile::GetCrc(quint16 crc, const std::span<const quint8> data)
{
    constexpr quint16 POLYNOMIAL = 0x1021;
    for(const quint8 byte : data)
    {
        crc = static_cast<quint16>(crc ^ byte << 8);
        for(int bit = 0; bit < 8; bit++)
        {
            crc = static_cast<quint16>(crc << 1 ^ ((crc & 0x8000) != 0 ? POLYNOMIAL : 0));
        }
    }
    return crc;
}

void NMacFile::AddTo(NPackedReader& reader, const QString& path, const quint64 dataSize, NPackedReader::NOpenStream openData, const quint32 resourceSize, NPackedReader::NOpenStream openResource, const bool isEncrypted) const
{
    NArchiveEntry entry;
    entry.path = path;
    entry.size = static_cast<qint64>(dataSize);
    entry.modified = DecodeTime(this->modified);
    entry.isEncrypted = isEncrypted;
    reader.AddFile(entry, dataSize, std::nullopt, std::move(openData));
    if(resourceSize > 0)
    {
        const QByteArray head = MakeResourceHead(resourceSize);
        const quint64 size = static_cast<quint64>(head.size()) + resourceSize;
        entry.path = GetResourcePath(path);
        entry.size = static_cast<qint64>(size);
        reader.AddFile(entry, size, std::nullopt, [head, resourceSize, openResource = std::move(openResource)]
                       {
                           std::vector<NStreamPart> parts;
                           parts.push_back({ [head]
                                             {
                                                 NSourcePtr source = std::make_unique<NMemorySource>(head);
                                                 return source;
                                             },
                                             static_cast<quint64>(head.size()), std::nullopt });
                           parts.push_back({ openResource, resourceSize, std::nullopt });
                           NSourcePtr source = std::make_unique<NJoinedSource>(std::move(parts));
                           return source;
                       });
    }
}

}
