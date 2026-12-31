#include "NPbpFormat.h"

#include "NBlockImage.h"
#include "NCdSector.h"
#include "NDiscTracks.h"
#include "NGamePack.h"
#include "NInflateDecoder.h"
#include "NMemorySource.h"
#include "NNestedReader.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 40;

// The disc of a PlayStation game, packed in blocks of 16 sectors. start: in the file
[[nodiscard]] NArchiveReaderPtr OpenDisc(const NFileReaderPtr& file, quint64 start)
{
    constexpr quint64 LIST_START = 0x4000;
    constexpr quint64 LIST_END = 0x100000; // where the data starts
    constexpr quint64 ITEM_SIZE = 32;
    constexpr quint64 SECTORS_IN_BLOCK = 16;
    constexpr quint64 BLOCK_SIZE = SECTORS_IN_BLOCK * NCdSector::SIZE;
    const QByteArray list = file->ReadBlock(start + LIST_START, LIST_END - LIST_START);
    NByteParser parser(list);
    std::vector<NExtent> blocks;
    while(parser.GetLeft() >= ITEM_SIZE)
    {
        const quint32 offset = parser.ReadLe32();
        const quint16 size = parser.ReadLe16();
        parser.Skip(ITEM_SIZE - sizeof(quint32) - sizeof(quint16));
        if(size == 0)
        {
            break;
        }
        blocks.push_back({ start + LIST_END + offset, size });
    }
    const quint64 discSize = blocks.size() * BLOCK_SIZE;
    const NFileReaderPtr disc = NBlockImage::Open(file, discSize, BLOCK_SIZE, [file, blocks](quint64 index)
                                                  {
                                                      const NExtent& place = blocks[static_cast<size_t>(index)];
                                                      const QByteArray packed = file->ReadBlock(place.offset, place.size);
                                                      std::vector<quint8> block(packed.begin(), packed.end());
                                                      if(place.size < BLOCK_SIZE)
                                                      {
                                                          block.assign(BLOCK_SIZE, 0);
                                                          NInflateDecoder(MakeInput(std::make_unique<NMemorySource>(packed))).ReadExact(block.data(), block.size());
                                                      }
                                                      return block;
                                                  });
    if(!NDiscTracks::IsRaw(*disc))
    {
        ThrowUnsupported(QStringLiteral("PBP encryption"));
    }
    NDiscTrack track;
    track.number = 1;
    track.sectorSize = static_cast<quint32>(NCdSector::SIZE);
    track.step = track.sectorSize;
    NDiscTracks::SetEnd(track, discSize);
    NArchiveReaderPtr reader = NDiscTracks::Open(disc, { track });
    return reader;
}

// Where the discs of a game are. Empty for other programs
[[nodiscard]] std::vector<quint64> FindDiscs(const NFileReader& file, quint64 start)
{
    constexpr quint64 LIST_START = 0x200;
    constexpr size_t MAX_DISCS = 5;
    std::vector<quint64> discs;
    if(file.Peek(start, 12) == "PSISOIMG0000")
    {
        discs.push_back(start);
    }
    else if(file.Peek(start, 12) == "PSTITLEIMG00")
    {
        NByteParser list(file.ReadBlock(start + LIST_START, MAX_DISCS * sizeof(quint32)));
        for(size_t index = 0; index < MAX_DISCS; index++)
        {
            const quint32 offset = list.ReadLe32();
            if(offset != 0)
            {
                discs.push_back(start + offset);
            }
        }
    }
    return discs;
}

}

QStringList NPbpFormat::GetSuffixes() const
{
    return { QStringLiteral("pbp") };
}

bool NPbpFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, 4) == QByteArrayLiteral("\0PBP");
    return isMatch;
}

NArchiveReaderPtr NPbpFormat::Open(const NFileReaderPtr& file) const
{
    static constexpr std::array NAMES{ "PARAM.SFO", "ICON0.PNG", "ICON1.PMF", "PIC0.PNG", "PIC1.PNG", "SND0.AT3", "DATA.PSP", "DATA.PSAR" };
    NByteParser header(file->ReadBlock(0, HEADER_SIZE));
    header.Skip(8);
    std::array<quint64, NAMES.size() + 1> places{};
    for(size_t index = 0; index < NAMES.size(); index++)
    {
        places[index] = header.ReadLe32();
    }
    places.back() = file->GetSize();

    auto parts = std::make_unique<NPackedReader>();
    std::vector<NArchiveReaderPtr> discs;
    for(size_t index = 0; index < NAMES.size(); index++)
    {
        if(places[index + 1] < places[index])
        {
            ThrowDamaged();
        }
        const NExtent data{ places[index], places[index + 1] - places[index] };
        if(data.size == 0)
        {
            continue;
        }
        const bool isLast = index + 1 == NAMES.size();
        try
        {
            for(const quint64 start : isLast ? FindDiscs(*file, data.offset) : std::vector<quint64>())
            {
                discs.push_back(OpenDisc(file, start));
            }
        }
        catch(const NArchiveError& error)
        {
            if(error.GetKind() != NArchiveErrorKind::UNSUPPORTED)
            {
                throw;
            }
            discs.clear(); // games from the shop are encrypted
        }
        if(discs.empty())
        {
            NGamePack::AddStored(*parts, file, QLatin1StringView(NAMES[index]), data);
        }
    }
    auto result = std::make_unique<NNestedReader>();
    result->Add(std::move(parts), [](const QString& path)
                {
                    return path;
                });
    for(size_t index = 0; index < discs.size(); index++)
    {
        const QString prefix = QStringLiteral("disc-%1/").arg(index + 1);
        result->Add(std::move(discs[index]), [prefix](const QString& path)
                    {
                        const QString newPath = prefix + path;
                        return newPath;
                    });
    }
    return result;
}

}
