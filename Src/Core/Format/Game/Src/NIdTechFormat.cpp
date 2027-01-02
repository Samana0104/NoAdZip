#include "NIdTechFormat.h"

#include "NGamePack.h"
#include "NMemorySource.h"
#include "NOodleDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView RESOURCES_MAGIC{ "IDCL" };
constexpr QByteArrayView STREAMS_MAGIC{ "\x51\xA5\xC2\x29\x2E\xF3\xC7\x61" };
constexpr quint32 FIRST_VERSION = 12;
constexpr quint32 NEWEST_VERSION = 13;

enum class NMethod : quint8
{
    STORED = 0,
    OODLE = 2,
    OODLE_PARTS = 4 // with a short header in front
};

// The names come behind their places. Everything is counted from the start of this part.
[[nodiscard]] QStringList ReadNames(const QByteArray& data)
{
    NByteParser bytes(data);
    const quint64 count = bytes.ReadLe64();
    NGamePack::CheckCount(count, sizeof(quint64), bytes.GetLeft());
    std::vector<quint64> places;
    for(quint64 index = 0; index < count; index++)
    {
        places.push_back(bytes.ReadLe64());
    }
    const quint64 start = bytes.GetPos();
    QStringList names;
    for(const quint64 place : places)
    {
        if(place > bytes.GetPos() + bytes.GetLeft() - start)
        {
            ThrowDamaged();
        }
        bytes.Seek(start + place);
        names.append(QString::fromUtf8(bytes.ReadCString()));
    }
    return names;
}

constexpr quint64 MAX_SIZE = 2047ULL * 1024 * 1024; // of packed data, which is unpacked in memory

[[nodiscard]] NSourcePtr OpenData(const NFileReaderPtr& file, NExtent data, quint64 size, NMethod method)
{
    constexpr quint64 PARTS_HEADER_SIZE = 12;
    if(size > MAX_SIZE || data.size > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    if(method == NMethod::OODLE_PARTS)
    {
        if(data.size < PARTS_HEADER_SIZE)
        {
            ThrowDamaged();
        }
        data = { data.offset + PARTS_HEADER_SIZE, data.size - PARTS_HEADER_SIZE };
    }
    const QByteArray packed = file->ReadBlock(data.offset, data.size);
    const std::vector<quint8> plain = NOodleDecoder::Unpack({ reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()) }, static_cast<size_t>(size));
    NSourcePtr source = std::make_unique<NMemorySource>(QByteArray(reinterpret_cast<const char*>(plain.data()), static_cast<qsizetype>(plain.size())));
    return source;
}

// Data that is not packed stays as it is.
[[nodiscard]] QByteArray UnpackStream(const NFileReaderPtr& file, const NExtent& data)
{
    if(data.size > MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    QByteArray bytes = file->ReadBlock(data.offset, data.size);
    try
    {
        const std::vector<quint8> plain = NOodleDecoder::UnpackAll({ reinterpret_cast<const quint8*>(bytes.constData()), static_cast<size_t>(bytes.size()) }, MAX_SIZE);
        bytes = QByteArray(reinterpret_cast<const char*>(plain.data()), static_cast<qsizetype>(plain.size()));
    }
    catch(const NArchiveError& error)
    {
        if(error.GetKind() != NArchiveErrorKind::DAMAGED && error.GetKind() != NArchiveErrorKind::UNSUPPORTED)
        {
            throw;
        }
    }
    return bytes;
}

}

QStringList NIdTechFormat::GetSuffixes() const
{
    return { QStringLiteral("resources"), QStringLiteral("pack"), QStringLiteral("streamdb") };
}

bool NIdTechFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, sizeof(quint64));
    const bool isMatch = head == STREAMS_MAGIC || (head.size() == static_cast<qsizetype>(sizeof(quint64)) && head.startsWith(RESOURCES_MAGIC));
    return isMatch;
}

NArchiveReaderPtr NIdTechFormat::Open(const NFileReaderPtr& file) const
{
    const bool isStreams = file->Peek(0, static_cast<size_t>(STREAMS_MAGIC.size())) == STREAMS_MAGIC;
    NArchiveReaderPtr reader = isStreams ? OpenStreams(file) : OpenResources(file);
    return reader;
}

NArchiveReaderPtr NIdTechFormat::OpenResources(const NFileReaderPtr& file)
{
    constexpr quint64 HEADER_SIZE = 0x80;
    constexpr quint64 COUNTS_START = 0x24;
    constexpr quint64 PLACES_START = 0x44;
    constexpr quint64 ITEM_SIZE = 144;
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    header.Skip(static_cast<quint64>(RESOURCES_MAGIC.size()));
    const quint32 version = header.ReadLe32();
    if(version < FIRST_VERSION || version > NEWEST_VERSION)
    {
        ThrowUnsupported(QStringLiteral("IDCL %1").arg(version));
    }
    header.Seek(COUNTS_START);
    const quint32 itemCount = header.ReadLe32();
    header.Skip(sizeof(quint32));
    const quint32 neededCount = header.ReadLe32();
    const quint32 wordCount = header.ReadLe32();
    header.Seek(PLACES_START);
    const quint64 namesStart = header.ReadLe64();
    const quint64 namesEnd = header.ReadLe64();
    const quint64 itemsStart = header.ReadLe64();
    header.Skip(sizeof(quint64));
    const quint64 neededStart = header.ReadLe64();
    NGamePack::CheckCount(itemCount, ITEM_SIZE, file->GetSize());
    NGamePack::CheckCount(neededCount, sizeof(quint32), file->GetSize());
    NGamePack::CheckCount(wordCount, sizeof(quint64), file->GetSize());
    if(namesEnd < namesStart || neededStart > file->GetSize())
    {
        ThrowDamaged();
    }
    const QStringList names = ReadNames(file->ReadBlock(namesStart, namesEnd - namesStart));
    // Two words for each file: its kind and its name
    NByteParser words(file->ReadBlock(neededStart + neededCount * sizeof(quint32), wordCount * sizeof(quint64)));
    const auto getWord = [&words, &names, wordCount](quint64 index)
    {
        if(index >= wordCount)
        {
            ThrowDamaged();
        }
        words.Seek(index * sizeof(quint64));
        const quint64 name = words.ReadLe64();
        if(name >= static_cast<quint64>(names.size()))
        {
            ThrowDamaged();
        }
        return names[static_cast<qsizetype>(name)];
    };

    auto reader = std::make_unique<NPackedReader>();
    NByteParser items(file->ReadBlock(itemsStart, itemCount * ITEM_SIZE));
    for(quint32 index = 0; index < itemCount; index++)
    {
        constexpr quint64 WORDS_START = 32;
        constexpr quint64 DATA_START = 56;
        constexpr quint64 METHOD_START = 112;
        const quint64 start = index * ITEM_SIZE;
        items.Seek(start + WORDS_START);
        const quint64 firstWord = items.ReadLe64();
        items.Seek(start + DATA_START);
        NExtent data;
        data.offset = items.ReadLe64();
        data.size = items.ReadLe64();
        const quint64 size = items.ReadLe64();
        items.Seek(start + METHOD_START);
        const quint8 method = items.ReadU8();
        const QString path = NGamePack::CleanPath(getWord(firstWord) + QLatin1Char('/') + getWord(firstWord + 1));
        if(method == static_cast<quint8>(NMethod::STORED))
        {
            NGamePack::AddStored(*reader, file, path, data);
            continue;
        }
        if(data.offset > file->GetSize() || data.size > file->GetSize() - data.offset)
        {
            ThrowDamaged();
        }
        NArchiveEntry entry;
        entry.path = path;
        entry.size = static_cast<qint64>(size);
        reader->AddFile(std::move(entry), size, std::nullopt, [file, data, size, method]
                        {
                            if(method != static_cast<quint8>(NMethod::OODLE) && method != static_cast<quint8>(NMethod::OODLE_PARTS))
                            {
                                ThrowUnsupported(QStringLiteral("IDCL method %1").arg(method));
                            }
                            NSourcePtr source = OpenData(file, data, size, static_cast<NMethod>(method));
                            return source;
                        });
    }
    return reader;
}

// Parts of pictures and models. Their names and plain sizes are only known to the files that use them, so these get numbers.
NArchiveReaderPtr NIdTechFormat::OpenStreams(const NFileReaderPtr& file)
{
    constexpr quint64 COUNT_START = 24;
    constexpr quint64 HEADER_SIZE = 0x88;
    constexpr quint64 ITEM_SIZE = 12;
    constexpr quint64 ALIGNMENT = 16;
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    header.Seek(COUNT_START);
    const quint64 count = header.ReadLe64();
    NGamePack::CheckCount(count, ITEM_SIZE + sizeof(quint64), file->GetSize());
    NByteParser numbers(file->ReadBlock(HEADER_SIZE, count * sizeof(quint64)));
    NByteParser items(file->ReadBlock(HEADER_SIZE + count * sizeof(quint64), count * ITEM_SIZE));
    auto reader = std::make_unique<NPackedReader>();
    for(quint64 index = 0; index < count; index++)
    {
        const quint64 offset = quint64{ items.ReadLe32() } * ALIGNMENT;
        const quint64 size = items.ReadLe32();
        items.Skip(sizeof(quint32));
        const QString path = QStringLiteral("%1.bin").arg(numbers.ReadLe64(), 16, 16, QLatin1Char('0'));
        if(offset > file->GetSize() || size > file->GetSize() - offset)
        {
            ThrowDamaged();
        }
        NGamePack::AddMade(*reader, path, NArchiveEntry::UNKNOWN_SIZE, [file, offset, size]
                           {
                               QByteArray data = UnpackStream(file, { offset, size });
                               return data;
                           });
    }
    return reader;
}

}
