#include "NLzhWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NChecksum.h"
#include "NFilePacker.h"
#include "NLzhEncoder.h"
#include "NNameDecoder.h"
#include "NPackField.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 KIND_HEADER_CRC = 0x00;
constexpr quint8 KIND_NAME = 0x01;
constexpr quint8 KIND_DIRECTORY = 0x02;
constexpr quint8 KIND_LARGE_SIZES = 0x42;
constexpr quint8 KIND_UNICODE_NAME = 0x44;
constexpr quint8 KIND_UNICODE_DIRECTORY = 0x45;
constexpr quint8 KIND_CODE_PAGE = 0x46;
constexpr quint8 KIND_UNIX_MODE = 0x50;
constexpr quint64 LARGE_SIZE = 0xF0000000; // may need more than 32 bits after packing
constexpr unsigned USUAL_WINDOW_BITS = 13;
constexpr unsigned LARGE_WINDOW_BITS = 16;

struct NLzhRecord
{
    NPackItem item;
    QByteArray method;
    quint64 packedSize = 0;
    quint16 crc = 0;
    quint64 offset = 0;
};

// The chain of extended headers. Each one ends with the size of the next.
class NExtensions final
{
public:
    void Add(quint8 kind, const QByteArray& data)
    {
        this->items.push_back(static_cast<char>(kind) + data);
    }

    // Starts with the size of the first one.
    [[nodiscard]] QByteArray GetBytes() const
    {
        QByteArray bytes;
        for(const QByteArray& item : this->items)
        {
            AddSize(bytes, item.size() + static_cast<qsizetype>(sizeof(quint16)));
            bytes += item;
        }
        AddSize(bytes, 0);
        return bytes;
    }

private:
    static void AddSize(QByteArray& bytes, qsizetype size)
    {
        QByteArray field(sizeof(quint16), Qt::Uninitialized);
        qToLittleEndian(NPackField::Fit<quint16>(static_cast<quint64>(size)), field.data());
        bytes += field;
    }

    QList<QByteArray> items;
};

template <typename TNumber>
QByteArray ToBytes(TNumber value)
{
    QByteArray bytes(sizeof(TNumber), Qt::Uninitialized);
    qToLittleEndian(value, bytes.data());
    return bytes;
}

QByteArray ToUtf16(const QString& text, char16_t separator)
{
    QByteArray bytes;
    for(const QChar letter : text)
    {
        bytes += ToBytes(letter == QLatin1Char('/') ? static_cast<quint16>(separator) : static_cast<quint16>(letter.unicode()));
    }
    return bytes;
}

void AddNames(NExtensions& extensions, const NPackItem& item)
{
    constexpr quint32 UTF8 = 65001;
    constexpr char SEPARATOR = '\xFF';
    constexpr char16_t WIDE_SEPARATOR = 0xFFFF;
    const qsizetype slash = item.isDirectory ? item.path.size() : item.path.lastIndexOf(QLatin1Char('/'));
    QString directory = item.path.left(std::max<qsizetype>(slash, 0));
    directory += directory.isEmpty() ? QString() : QStringLiteral("/");
    QString name = item.isDirectory ? QString() : item.path.mid(slash + 1);
    if(item.IsLink())
    {
        name += QLatin1Char('|') + item.linkTarget; // as LHA for Unix does it
    }
    // The format comes from Japan, and so do most programs for it.
    quint32 codePage = NNameDecoder::JAPANESE;
    if(!NNameDecoder::Encode(directory + name, NNameDecoder::JAPANESE))
    {
        codePage = NNameDecoder::Encode(directory + name, NNameDecoder::KOREAN) ? quint32{ NNameDecoder::KOREAN } : UTF8;
    }
    const auto encode = [codePage](const QString& text)
    {
        const QByteArray bytes = codePage == UTF8 ? text.toUtf8() : NNameDecoder::Encode(text, codePage).value_or(QByteArray());
        return bytes;
    };
    QByteArray directoryBytes;
    const QStringList folders = directory.split(QLatin1Char('/'), Qt::SkipEmptyParts);
    for(const QString& folder : folders)
    {
        directoryBytes += encode(folder) + SEPARATOR; // The second byte of a letter could look like a slash.
    }
    extensions.Add(KIND_NAME, encode(name));
    if(!directoryBytes.isEmpty())
    {
        extensions.Add(KIND_DIRECTORY, directoryBytes);
    }
    const bool isAscii = std::ranges::all_of(directory + name, [](QChar letter)
                                             {
                                                 return letter.unicode() < 0x80;
                                             });
    if(!isAscii)
    {
        if(codePage != NNameDecoder::JAPANESE)
        {
            extensions.Add(KIND_CODE_PAGE, ToBytes(codePage));
        }
        if(!name.isEmpty())
        {
            extensions.Add(KIND_UNICODE_NAME, ToUtf16(name, u'/'));
        }
        if(!directory.isEmpty())
        {
            extensions.Add(KIND_UNICODE_DIRECTORY, ToUtf16(directory, WIDE_SEPARATOR));
        }
    }
}

std::vector<quint8> MakeHeader(const NLzhRecord& record)
{
    constexpr quint8 LEVEL = 2;
    constexpr quint8 ATTRIBUTE = 0x20;
    constexpr quint64 FIXED_SIZE = 24; // up to the extensions
    constexpr quint32 MODE_LINK = 0120777;
    constexpr quint32 MODE_FOLDER = 040755;
    constexpr quint32 MODE_PROGRAM = 0100755;
    constexpr quint32 MODE_FILE = 0100644;
    const NPackItem& item = record.item;
    const quint64 size = item.isDirectory || item.IsLink() ? 0 : item.size;
    const quint32 mode = item.IsLink() ? MODE_LINK : item.isDirectory ? MODE_FOLDER
                                                 : item.isExecutable  ? MODE_PROGRAM
                                                                      : MODE_FILE;
    NExtensions extensions;
    extensions.Add(KIND_HEADER_CRC, ToBytes(quint16{ 0 }));
    AddNames(extensions, item);
    extensions.Add(KIND_UNIX_MODE, ToBytes(static_cast<quint16>(mode)));
    if(size >= LARGE_SIZE)
    {
        extensions.Add(KIND_LARGE_SIZES, ToBytes(record.packedSize) + ToBytes(size));
    }
    const QByteArray extensionBytes = extensions.GetBytes();
    quint64 headerSize = FIXED_SIZE + static_cast<quint64>(extensionBytes.size());
    // A zero at the start would be the end of the archive.
    const bool hasPadding = headerSize % 256 == 0;
    headerSize += hasPadding ? 1 : 0;

    NByteBuilder header;
    header.AddLe(NPackField::Fit<quint16>(headerSize));
    header.AddBytes(record.method);
    header.AddLe(static_cast<quint32>(record.packedSize)); // The large sizes replace these.
    header.AddLe(static_cast<quint32>(size));
    header.AddLe(static_cast<quint32>(std::clamp<qint64>(NTimeEncoder::ToUnix(item.modified), 0, std::numeric_limits<quint32>::max())));
    header.AddU8(ATTRIBUTE);
    header.AddU8(LEVEL);
    header.AddLe(record.crc);
    header.AddU8('U');
    header.AddBytes(extensionBytes);
    if(hasPadding)
    {
        header.AddU8(0);
    }
    std::vector<quint8> bytes = header.GetBytes();
    constexpr size_t CRC_POS = FIXED_SIZE + sizeof(quint16) + 1; // the first extension
    qToLittleEndian(NCrc16Checksum::Calculate(0, bytes.data(), bytes.size()), bytes.data() + CRC_POS);
    return bytes;
}

}

QStringList NLzhWriter::GetSuffixes() const
{
    return { QStringLiteral("lzh"), QStringLiteral("lha") };
}

void NLzhWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    // Every program reads lh5. The large window of lh7 is newer.
    const bool isBest = job.level == NPackLevel::BEST;
    const NLzhEncoder::NStyle style = NLzhEncoder::GetStyle(isBest ? LARGE_WINDOW_BITS : USUAL_WINDOW_BITS);
    const QByteArray method = isBest ? QByteArrayLiteral("-lh7-") : QByteArrayLiteral("-lh5-");
    std::vector<NLzhRecord> records(static_cast<size_t>(job.items.size()));
    NFilePacker packer(input, out);
    for(size_t index = 0; index < records.size(); index++)
    {
        NLzhRecord& record = records[index];
        record.item = job.items[static_cast<qsizetype>(index)];
        const bool hasData = !record.item.isDirectory && !record.item.IsLink();
        if(!hasData)
        {
            record.method = QByteArrayLiteral("-lhd-");
            record.item.made = QByteArray();
            record.item.size = 0;
        }
        NFilePacker::NFile file;
        if(hasData)
        {
            file.makeEncoder = [level = job.level, style]
            {
                return std::make_unique<NLzhEncoder>(level, style);
            };
        }
        file.begin = [&record, &out, method, hasData](bool isPacked)
        {
            if(hasData)
            {
                record.method = isPacked ? method : QByteArrayLiteral("-lh0-");
            }
            record.offset = out.GetPos();
            out.Write(MakeHeader(record));
        };
        file.look = [&record](std::span<const quint8> original)
        {
            record.crc = NCrc16Checksum::Calculate(record.crc, original.data(), original.size());
        };
        file.end = [&record, &out](const NFilePacker::NPlace& place)
        {
            record.packedSize = place.size;
            out.WriteAt(record.offset, MakeHeader(record));
        };
        packer.Add(record.item, std::move(file));
    }
    packer.Finish();
    out.Write(std::vector<quint8>{ 0 });
}

}
