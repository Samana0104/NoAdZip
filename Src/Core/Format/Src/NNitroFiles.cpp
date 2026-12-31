#include "NNitroFiles.h"

#include <QSet>

#include "NGamePack.h"
#include "NNintendoBlock.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 PLACE_SIZE = 8;

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArray& data)
{
    return { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) };
}

[[nodiscard]] QByteArray ToBytes(const std::vector<quint8>& data)
{
    return QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(data.size()));
}

// The kinds of files that the tools of the DS make. Their magic numbers are often written backwards.
[[nodiscard]] QString GuessNitroSuffix(const QByteArray& head)
{
    struct NMagic
    {
        QByteArrayView bytes;
        QLatin1StringView suffix;
    };
    static constexpr std::array MAGICS{
        NMagic{ "RGCN", QLatin1StringView("ncgr") },
        NMagic{ "RLCN", QLatin1StringView("nclr") },
        NMagic{ "RECN", QLatin1StringView("ncer") },
        NMagic{ "RNAN", QLatin1StringView("nanr") },
        NMagic{ "RCSN", QLatin1StringView("nscr") },
        NMagic{ "RTFN", QLatin1StringView("nftr") },
        NMagic{ "RCMN", QLatin1StringView("nmcr") },
        NMagic{ "RAMN", QLatin1StringView("nmar") },
        NMagic{ "BMD0", QLatin1StringView("nsbmd") },
        NMagic{ "BTX0", QLatin1StringView("nsbtx") },
        NMagic{ "BCA0", QLatin1StringView("nsbca") },
        NMagic{ "BTA0", QLatin1StringView("nsbta") },
        NMagic{ "BTP0", QLatin1StringView("nsbtp") },
        NMagic{ "BMA0", QLatin1StringView("nsbma") },
        NMagic{ "BVA0", QLatin1StringView("nsbva") },
        NMagic{ " APS", QLatin1StringView("spa") },
        NMagic{ "SDAT", QLatin1StringView("sdat") },
        NMagic{ "MESG", QLatin1StringView("bmg") },
    };
    const auto magic = std::ranges::find_if(MAGICS, [&head](const NMagic& candidate)
                                            {
                                                const bool isMatch = head.startsWith(candidate.bytes);
                                                return isMatch;
                                            });
    const QString suffix = magic == MAGICS.end() ? QString() : QString(magic->suffix);
    return suffix;
}

}

NNitroFiles::NNitroFiles(NPackedReader& reader)
    : reader(&reader)
{
}

bool NNitroFiles::IsNarc(const NFileReader& file)
{
    const QByteArray head = file.Peek(0, 6);
    const bool isNarc = head.startsWith(QByteArrayLiteral("NARC\xFE\xFF")) || head.startsWith(QByteArrayLiteral("NARC\xFF\xFE"));
    return isNarc;
}

std::vector<bool> NNitroFiles::AddTree(const NFileReaderPtr& file, const QByteArray& names, const QByteArray& places, quint64 base, const QString& prefix)
{
    constexpr quint64 FOLDER_SIZE = 8;
    constexpr quint32 FOLDER_START = 0xF000; // numbers of folders
    constexpr quint8 IS_FOLDER = 0x80;
    struct NFolder
    {
        quint32 number;
        QString path;
    };
    NByteParser placeParser(places);
    std::vector<bool> isNamed(static_cast<size_t>(places.size()) / PLACE_SIZE);
    std::vector<NFolder> folders{ { 0, prefix } };
    QSet<quint32> visited;
    while(!folders.empty())
    {
        const NFolder folder = folders.back();
        folders.pop_back();
        if(visited.contains(folder.number))
        {
            ThrowDamaged();
        }
        visited.insert(folder.number);
        NByteParser parser(names);
        parser.Seek(folder.number * FOLDER_SIZE);
        const quint32 start = parser.ReadLe32();
        quint32 fileNumber = parser.ReadLe16();
        parser.Seek(start);
        for(quint8 kind = parser.ReadU8(); kind != 0; kind = parser.ReadU8())
        {
            const QString path = folder.path + NProgramFile::CleanName(NGamePack::CleanPath(parser.ReadBytes(kind & ~IS_FOLDER)));
            if(kind & IS_FOLDER)
            {
                const quint32 number = parser.ReadLe16();
                if(number < FOLDER_START)
                {
                    ThrowDamaged();
                }
                NArchiveEntry entry;
                entry.path = path;
                entry.isDirectory = true;
                this->reader->AddEntry(std::move(entry));
                folders.push_back({ number - FOLDER_START, path + QLatin1Char('/') });
                continue;
            }
            if(fileNumber >= isNamed.size())
            {
                ThrowDamaged();
            }
            isNamed[fileNumber] = true;
            AddNamed(file, placeParser, base, fileNumber, path, true);
            fileNumber++;
        }
    }
    return isNamed;
}

void NNitroFiles::AddNamed(const NFileReaderPtr& file, NByteParser& places, quint64 base, quint32 number, const QString& path, bool hasSuffix)
{
    places.Seek(number * PLACE_SIZE);
    const quint64 start = places.ReadLe32();
    const quint64 end = places.ReadLe32();
    if(end < start)
    {
        ThrowDamaged();
    }
    AddData(file, path, { base + start, end - start }, hasSuffix);
}

void NNitroFiles::AddNarc(const NFileReaderPtr& file, const QString& prefix)
{
    constexpr quint64 HEADER_SIZE = 16;
    constexpr quint64 PART_HEADER_SIZE = 8;
    constexpr quint64 PLACES_HEADER_SIZE = 4;
    constexpr quint64 FOLDER_SIZE = 8;
    const auto readPart = [&file](quint64 offset, const QByteArray& name, quint32& size)
    {
        NByteParser header(file->ReadBlock(offset, PART_HEADER_SIZE));
        const bool isExpected = header.ReadBytes(4) == name;
        size = header.ReadLe32();
        if(!isExpected || size < PART_HEADER_SIZE)
        {
            ThrowDamaged();
        }
        return offset + PART_HEADER_SIZE;
    };
    quint32 placesSize = 0;
    quint32 namesSize = 0;
    quint32 dataSize = 0;
    const quint64 placesStart = readPart(HEADER_SIZE, QByteArrayLiteral("BTAF"), placesSize);
    const quint64 namesStart = readPart(HEADER_SIZE + placesSize, QByteArrayLiteral("BTNF"), namesSize);
    const quint64 dataStart = readPart(HEADER_SIZE + placesSize + namesSize, QByteArrayLiteral("GMIF"), dataSize);
    NByteParser header(file->ReadBlock(placesStart, PLACES_HEADER_SIZE));
    const quint32 count = header.ReadLe16();
    const QByteArray places = file->ReadBlock(placesStart + PLACES_HEADER_SIZE, count * PLACE_SIZE);
    const QByteArray names = file->ReadBlock(namesStart, namesSize - PART_HEADER_SIZE);

    // Most packs have an empty table without names.
    NByteParser nameParser(names);
    const quint32 firstName = names.size() >= static_cast<qsizetype>(FOLDER_SIZE) ? nameParser.ReadLe32() : 0;
    std::vector<bool> isNamed(count);
    if(firstName >= FOLDER_SIZE)
    {
        isNamed = AddTree(file, names, places, dataStart, prefix);
    }
    NByteParser placeParser(places);
    for(quint32 number = 0; number < count; number++)
    {
        if(!isNamed[number])
        {
            AddNamed(file, placeParser, dataStart, number, prefix + QStringLiteral("%1").arg(number, 4, 10, QLatin1Char('0')), false);
        }
    }
}

void NNitroFiles::AddData(const NFileReaderPtr& file, QString path, const NExtent& data, bool hasSuffix)
{
    constexpr quint64 MAX_PACKED_SIZE = 64ULL * 1024 * 1024;
    constexpr quint64 MAX_KEPT_SIZE = 256ULL * 1024 * 1024;
    constexpr int MAX_DEPTH = 4;
    constexpr size_t HEAD_SIZE = 16;
    QByteArray head = file->Peek(data.offset, static_cast<size_t>(std::min<quint64>(data.size, HEAD_SIZE)));
    NFileReaderPtr view = std::make_shared<NFileReader>(file, std::vector<NExtent>{ data });
    std::optional<size_t> size = NNintendoBlock::GetSize(ToSpan(head));
    if(size && data.size <= MAX_PACKED_SIZE && data.offset + data.size <= file->GetSize())
    {
        const QByteArray packed = view->ReadBlock(0, data.size);
        if(NNintendoBlock::IsPacked(ToSpan(packed)))
        {
            head = ToBytes(NNintendoBlock::Unpack(ToSpan(packed), HEAD_SIZE));
        }
        else
        {
            size.reset();
        }
    }
    else
    {
        size.reset();
    }

    const bool canKeep = !size || this->keptSize + *size <= MAX_KEPT_SIZE;
    if(this->depth < MAX_DEPTH && canKeep && head.startsWith("NARC"))
    {
        if(size)
        {
            this->keptSize += *size;
            const auto unpacked = std::make_shared<const QByteArray>(ToBytes(NNintendoBlock::Unpack(ToSpan(view->ReadBlock(0, data.size)), *size)));
            view = std::make_shared<NFileReader>(file, *size, [unpacked](quint64 offset, quint8* out, size_t wanted)
                                                 {
                                                     const size_t total = static_cast<size_t>(unpacked->size());
                                                     const size_t count = std::min(wanted, total - static_cast<size_t>(std::min<quint64>(offset, total)));
                                                     std::copy_n(unpacked->constData() + offset, count, reinterpret_cast<char*>(out));
                                                     return count;
                                                 });
        }
        if(IsNarc(*view))
        {
            const int outerDepth = this->depth;
            this->depth++;
            try
            {
                AddNarc(view, path + QLatin1Char('/'));
                this->depth = outerDepth;
                return;
            }
            catch(const NArchiveError& error)
            {
                if(error.GetKind() != NArchiveErrorKind::DAMAGED)
                {
                    throw;
                }
                this->depth = outerDepth; // keep it as a file
            }
        }
    }
    if(!hasSuffix)
    {
        const QString suffix = GuessNitroSuffix(head);
        path += QLatin1Char('.') + (suffix.isEmpty() ? NProgramFile::GuessSuffix(*view, { 0, view->GetSize() }) : suffix);
    }
    if(size)
    {
        NGamePack::AddMade(*this->reader, path, static_cast<qint64>(*size), [file, data, size = *size]
                           {
                               const QByteArray unpacked = ToBytes(NNintendoBlock::Unpack(ToSpan(file->ReadBlock(data.offset, data.size)), size));
                               return unpacked;
                           });
        return;
    }
    NGamePack::AddStored(*this->reader, file, path, data);
}

void NNitroFiles::AddProgram(const NFileReaderPtr& file, const QString& path, const NExtent& data)
{
    constexpr quint64 MAX_PROGRAM_SIZE = 64ULL * 1024 * 1024;
    const quint64 footerSize = std::min<quint64>(data.size, NNintendoBlock::FOOTER_SIZE);
    const QByteArray footer = file->Peek(data.offset + data.size - footerSize, static_cast<size_t>(footerSize));
    if(data.size <= MAX_PROGRAM_SIZE && NNintendoBlock::GetBackwardSize(ToSpan(footer), static_cast<size_t>(data.size)))
    {
        try
        {
            NGamePack::AddText(*this->reader, path, ToBytes(NNintendoBlock::UnpackBackward(ToSpan(file->ReadBlock(data.offset, data.size)))));
            return;
        }
        catch(const NArchiveError& error)
        {
            if(error.GetKind() != NArchiveErrorKind::DAMAGED)
            {
                throw;
            }
            // It only looked packed.
        }
    }
    NGamePack::AddStored(*this->reader, file, path, data);
}

}
