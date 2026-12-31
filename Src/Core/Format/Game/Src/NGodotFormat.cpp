#include "NGodotFormat.h"

#include "NChecksumSource.h"
#include "NFileSource.h"
#include "NGamePack.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC{ "GDPC" };

// Returns where the pack starts. Exported games can have it behind the program, followed by its size and the magic bytes.
[[nodiscard]] std::optional<quint64> FindPack(const NFileReader& file)
{
    constexpr quint64 TRAILER_SIZE = 12;
    std::optional<quint64> start;
    if(file.Peek(0, 4) == MAGIC)
    {
        start = 0;
    }
    else if(file.GetSize() > TRAILER_SIZE)
    {
        const QByteArray trailer = file.Peek(file.GetSize() - TRAILER_SIZE, TRAILER_SIZE);
        const quint64 end = file.GetSize() - TRAILER_SIZE;
        if(trailer.endsWith(MAGIC))
        {
            const quint64 size = NByteParser(trailer).ReadLe64();
            if(size <= end && file.Peek(end - size, 4) == MAGIC)
            {
                start = end - size;
            }
        }
    }
    return start;
}

}

QStringList NGodotFormat::GetSuffixes() const
{
    return { QStringLiteral("pck") };
}

bool NGodotFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindPack(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NGodotFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint32 LIST_ENCRYPTED = 1;
    constexpr quint32 RELATIVE_OFFSETS = 2;
    constexpr quint32 FILE_ENCRYPTED = 1;
    constexpr quint32 FILE_REMOVED = 2;
    constexpr quint64 RESERVED_SIZE = 64;
    constexpr quint64 HASH_SIZE = 16;
    constexpr quint64 MIN_ITEM_SIZE = 36;
    constexpr quint64 MAX_LIST_SIZE = 256ULL * 1024 * 1024;
    const quint64 start = FindPack(*file).value_or(0);
    constexpr quint64 HEADER_SIZE = 40;
    NByteParser header(file->ReadBlock(start, HEADER_SIZE));
    header.Skip(4);
    const quint32 version = header.ReadLe32();
    header.Skip(12);
    if(version < 1 || version > 3)
    {
        ThrowUnsupported(QStringLiteral("PCK %1").arg(version));
    }
    quint32 flags = 0;
    quint64 base = 0;
    quint64 listStart = start + header.GetPos() + RESERVED_SIZE;
    if(version > 1)
    {
        flags = header.ReadLe32();
        base = header.ReadLe64();
        listStart = version == 3 ? start + header.ReadLe64() : start + header.GetPos() + RESERVED_SIZE;
        base += version == 3 || (flags & RELATIVE_OFFSETS) ? start : 0;
    }
    if(flags & LIST_ENCRYPTED)
    {
        ThrowUnsupported(QStringLiteral("encrypted PCK"));
    }
    if(listStart >= file->GetSize())
    {
        ThrowDamaged();
    }
    NByteParser list(file->ReadBlock(listStart, std::min(file->GetSize() - listStart, MAX_LIST_SIZE)));
    const quint32 count = list.ReadLe32();
    NGamePack::CheckCount(count, MIN_ITEM_SIZE, file->GetSize());
    auto reader = std::make_unique<NPackedReader>();
    for(quint32 index = 0; index < count; index++)
    {
        const quint32 nameSize = list.ReadLe32();
        QByteArray name = NGamePack::ReadName(list, nameSize);
        for(const QByteArrayView prefix : { QByteArrayView("res://"), QByteArrayView("user://") })
        {
            name = name.startsWith(prefix) ? name.sliced(prefix.size()) : name;
        }
        const quint64 offset = base + list.ReadLe64();
        const quint64 size = list.ReadLe64();
        const QByteArray hash = list.ReadBytes(HASH_SIZE);
        const quint32 fileFlags = version > 1 ? list.ReadLe32() : 0;
        if(fileFlags & FILE_REMOVED)
        {
            continue;
        }
        if(fileFlags & FILE_ENCRYPTED)
        {
            reader->SetListError(NArchiveError(NArchiveErrorKind::UNSUPPORTED, QStringLiteral("encrypted PCK")));
            continue;
        }
        if(offset > file->GetSize() || size > file->GetSize() - offset)
        {
            ThrowDamaged();
        }
        NArchiveEntry entry;
        entry.path = NGamePack::CleanPath(name);
        entry.size = static_cast<qint64>(size);
        const bool hasHash = size > 0 && hash != QByteArray(static_cast<qsizetype>(HASH_SIZE), '\0');
        reader->AddFile(std::move(entry), size, std::nullopt, [file, offset, size, hash, hasHash]
                        {
                            NSourcePtr source = std::make_unique<NFileSource>(file, offset, size);
                            if(hasHash)
                            {
                                source = std::make_unique<NChecksumSource>(std::move(source), size, std::make_unique<NHashChecksum>(QCryptographicHash::Md5, hash));
                            }
                            return source;
                        });
    }
    return reader;
}

}
