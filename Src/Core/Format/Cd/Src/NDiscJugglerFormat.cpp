#include "NDiscJugglerFormat.h"

#include "NByteParser.h"
#include "NDiscTracks.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 FOOTER_SIZE = 8;
constexpr quint32 OLDEST_VERSION = 0x80000004;
constexpr quint32 NEWEST_VERSION = 0x80000006;
constexpr quint64 MAX_LIST_SIZE = 16ULL * 1024 * 1024;

struct NFooter
{
    quint32 version = 0;
    quint64 listStart = 0;
};

[[nodiscard]] std::optional<NFooter> ReadFooter(const NFileReader& file)
{
    const quint64 size = file.GetSize();
    if(size < FOOTER_SIZE)
    {
        return std::nullopt;
    }
    NByteParser parser(file.ReadBlock(size - FOOTER_SIZE, FOOTER_SIZE));
    NFooter footer;
    footer.version = parser.ReadLe32();
    const quint64 offset = parser.ReadLe32();
    // The newest version counts from the end.
    const bool isFromEnd = footer.version == NEWEST_VERSION;
    footer.listStart = isFromEnd ? size - std::min(offset, size) : offset;
    const bool isRight = footer.version >= OLDEST_VERSION && footer.version <= NEWEST_VERSION && offset != 0 && footer.listStart < size - FOOTER_SIZE && size - footer.listStart <= MAX_LIST_SIZE;
    return isRight ? std::optional(footer) : std::nullopt;
}

class NJugglerParser final
{
public:
    NJugglerParser(const NFileReader& file, const NFooter& footer)
        : list(file.ReadBlock(footer.listStart, file.GetSize() - footer.listStart))
        , version(footer.version)
        , imageEnd(footer.listStart)
    {
    }

    [[nodiscard]] std::vector<NDiscTrack> Parse()
    {
        constexpr quint64 SESSION_END_SIZE = 12;
        for(quint16 session = this->list.ReadLe16(); session > 0; session--)
        {
            for(quint16 left = this->list.ReadLe16(); left > 0; left--)
            {
                ReadTrack();
            }
            this->list.Skip(SESSION_END_SIZE + (this->version == OLDEST_VERSION ? 0 : 1));
        }
        return std::move(this->tracks);
    }

private:
    void ReadTrack()
    {
        // The meaning of most fields is not known.
        constexpr quint64 EXTRA_SIZE = 8;
        constexpr quint64 PATH_END_SIZE = 19;
        constexpr quint32 NEW_MARK = 0x80000000;
        constexpr quint64 REST_SIZE = 29;
        constexpr quint64 NEW_REST_SIZE = 5;
        constexpr quint64 LONG_REST_SIZE = 78;
        constexpr quint32 LONG_MARK = 0xFFFFFFFF;
        constexpr quint32 AUDIO = 0;
        static constexpr std::array<std::pair<quint32, quint32>, 5> SIZES{ { { 2048, 2048 }, { 2336, 2336 }, { 2352, 2352 }, { 2352, 2368 }, { 2352, 2448 } } }; // of a sector, and up to the next one
        static const QByteArray MARK = QByteArray::fromHex("000001000000ffffffff");
        if(this->list.ReadLe32() != 0)
        {
            this->list.Skip(EXTRA_SIZE);
        }
        const quint64 markSize = static_cast<quint64>(MARK.size());
        if(this->list.ReadBytes(markSize) != MARK || this->list.ReadBytes(markSize) != MARK)
        {
            ThrowDamaged();
        }
        this->list.Skip(4);
        this->list.Skip(this->list.ReadU8()); // the path of the file on the computer that made it
        this->list.Skip(PATH_END_SIZE);
        if(this->list.ReadLe32() == NEW_MARK)
        {
            this->list.Skip(EXTRA_SIZE);
        }
        this->list.Skip(2);
        const quint64 pauseCount = this->list.ReadLe32();
        const quint64 count = this->list.ReadLe32();
        this->list.Skip(6);
        const quint32 mode = this->list.ReadLe32();
        this->list.Skip(12);
        const quint32 start = this->list.ReadLe32();
        const quint64 totalCount = this->list.ReadLe32();
        this->list.Skip(16);
        const quint32 size = this->list.ReadLe32();
        this->list.Skip(REST_SIZE);
        if(this->version != OLDEST_VERSION)
        {
            this->list.Skip(NEW_REST_SIZE);
            if(this->list.ReadLe32() == LONG_MARK)
            {
                this->list.Skip(LONG_REST_SIZE);
            }
        }
        if(size >= SIZES.size())
        {
            ThrowUnsupported(QStringLiteral("CDI"));
        }
        NDiscTrack track;
        track.number = static_cast<int>(this->tracks.size()) + 1;
        track.isAudio = mode == AUDIO;
        track.sectorSize = SIZES[size].first;
        track.step = SIZES[size].second;
        track.start = this->tracks.empty() ? 0 : start + pauseCount; // The pause of the first one comes before the disc.
        track.offset = this->position + pauseCount * track.step;
        this->position += totalCount * track.step;
        if(track.offset + count * track.step > this->imageEnd)
        {
            ThrowDamaged();
        }
        NDiscTracks::SetEnd(track, track.offset + count * track.step);
        this->tracks.push_back(track);
    }

    NByteParser list;
    quint32 version;
    quint64 imageEnd;
    quint64 position = 0; // of the next track in the file
    std::vector<NDiscTrack> tracks;
};

}

QStringList NDiscJugglerFormat::GetSuffixes() const
{
    return { QStringLiteral("cdi") };
}

bool NDiscJugglerFormat::IsMatch(const NFileReader& file) const
{
    const std::optional<NFooter> footer = ReadFooter(file);
    bool isMatch = false;
    try
    {
        isMatch = footer && !NJugglerParser(file, *footer).Parse().empty();
    }
    catch(const NArchiveError& error)
    {
        isMatch = error.GetKind() == NArchiveErrorKind::UNSUPPORTED;
    }
    return isMatch;
}

NArchiveReaderPtr NDiscJugglerFormat::Open(const NFileReaderPtr& file) const
{
    const std::optional<NFooter> footer = ReadFooter(*file);
    if(!footer)
    {
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = NDiscTracks::Open(file, NJugglerParser(*file, *footer).Parse());
    return reader;
}

}
