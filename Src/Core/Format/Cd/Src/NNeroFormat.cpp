#include "NNeroFormat.h"

#include <QMap>

#include "NByteParser.h"
#include "NCdText.h"
#include "NDiscTracks.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 NEW_FOOTER_SIZE = 12;
constexpr quint64 OLD_FOOTER_SIZE = 8;
constexpr quint64 MAX_LIST_SIZE = 16ULL * 1024 * 1024;

struct NFooter
{
    quint64 listStart = 0;
    quint64 listEnd = 0;
    bool isNew = false; // numbers of 64 bits
};

[[nodiscard]] std::optional<NFooter> ReadFooter(const NFileReader& file)
{
    const quint64 size = file.GetSize();
    if(size < NEW_FOOTER_SIZE)
    {
        return std::nullopt;
    }
    NByteParser parser(file.ReadBlock(size - NEW_FOOTER_SIZE, NEW_FOOTER_SIZE));
    NFooter footer;
    const QByteArray start = parser.ReadBytes(4);
    const QByteArray next = parser.ReadBytes(4);
    if(start == "NER5")
    {
        parser.Seek(4);
        footer = { parser.ReadBe64(), size - NEW_FOOTER_SIZE, true };
    }
    else if(next == "NERO")
    {
        footer = { parser.ReadBe32(), size - OLD_FOOTER_SIZE, false };
    }
    const bool isRight = footer.listEnd > 0 && footer.listStart < footer.listEnd && footer.listEnd - footer.listStart <= MAX_LIST_SIZE;
    return isRight ? std::optional(footer) : std::nullopt;
}

// How the image stores the sectors of a track
void SetMode(NDiscTrack& track, quint32 mode, quint32 step)
{
    constexpr quint32 SUB_SIZE = 96;
    constexpr quint32 WHOLE = 2352;
    constexpr quint32 DATA = 2048;
    constexpr quint32 SHORT = 2336;
    static const QMap<quint32, quint32> SIZES{ { 0x00, DATA }, { 0x02, DATA }, { 0x03, SHORT }, { 0x05, WHOLE }, { 0x06, WHOLE }, { 0x07, WHOLE }, { 0x0F, WHOLE }, { 0x10, WHOLE }, { 0x11, WHOLE } };
    constexpr quint32 AUDIO = 0x07;
    constexpr quint32 WITH_SUB = 0x0F; // and all above
    constexpr quint32 AUDIO_WITH_SUB = 0x10;
    track.isAudio = mode == AUDIO || mode == AUDIO_WITH_SUB;
    track.sectorSize = SIZES.value(mode, 0);
    track.step = step != 0 ? step : track.sectorSize + (mode >= WITH_SUB ? SUB_SIZE : 0);
}

class NNeroParser final
{
public:
    NNeroParser(const NFileReader& file, const NFooter& footer)
        : list(file.ReadBlock(footer.listStart, footer.listEnd - footer.listStart))
        , isNew(footer.isNew)
    {
    }

    [[nodiscard]] std::vector<NDiscTrack> Parse()
    {
        constexpr quint64 HEAD_SIZE = 8;
        while(this->list.GetLeft() >= HEAD_SIZE)
        {
            const QByteArray name = this->list.ReadBytes(4);
            const quint32 size = this->list.ReadBe32();
            if(name == "END!")
            {
                break;
            }
            const QByteArray data = this->list.ReadBytes(size);
            NByteParser part(data);
            if(name == "CUEX")
            {
                ReadStarts(part);
            }
            else if(name == "DAOX" || name == "DAOI")
            {
                ReadWholeDisc(part);
            }
            else if(name == "ETN2" || name == "ETNF")
            {
                ReadSingleTracks(part);
            }
            else if(name == "CDTX")
            {
                this->titles = NCdText::ReadTitles(data);
            }
        }
        for(NDiscTrack& track : this->tracks)
        {
            track.title = this->titles.value(track.number);
            const std::optional<quint64> start = this->starts.contains(track.number) ? std::optional(this->starts.value(track.number)) : std::nullopt;
            track.start = start.value_or(track.start);
        }
        return std::move(this->tracks);
    }

private:
    [[nodiscard]] quint64 ReadOffset(NByteParser& parser) const
    {
        const quint64 offset = this->isNew ? parser.ReadBe64() : parser.ReadBe32();
        return offset;
    }

    // Where the tracks start on the disc
    void ReadStarts(NByteParser& parser)
    {
        constexpr quint64 ITEM_SIZE = 8;
        constexpr quint8 END = 0xAA;
        while(parser.GetLeft() >= ITEM_SIZE)
        {
            parser.Skip(1);
            const quint8 stored = parser.ReadU8(); // a digit in each half
            const quint8 index = parser.ReadU8();
            parser.Skip(1);
            const qint32 sector = static_cast<qint32>(parser.ReadBe32());
            if(stored != END && index == 1 && sector >= 0)
            {
                this->starts.insert((stored >> 4) * 10 + (stored & 0x0F), static_cast<quint64>(sector));
            }
        }
    }

    // Discs that were written in one piece
    void ReadWholeDisc(NByteParser& parser)
    {
        constexpr quint64 HEAD_SIZE = 20; // the number of the disc in shops, and more
        constexpr quint64 ID_SIZE = 12;
        constexpr quint64 REST_SIZE = 3;
        parser.Skip(HEAD_SIZE);
        const quint8 first = parser.ReadU8();
        const quint8 last = parser.ReadU8();
        for(int number = first; number <= last; number++)
        {
            parser.Skip(ID_SIZE);
            const quint32 step = parser.ReadBe16();
            const quint8 mode = parser.ReadU8();
            parser.Skip(REST_SIZE);
            static_cast<void>(ReadOffset(parser)); // the pause
            NDiscTrack track;
            track.number = number;
            track.offset = ReadOffset(parser);
            SetMode(track, mode, step);
            Add(track, ReadOffset(parser));
        }
    }

    void ReadSingleTracks(NByteParser& parser)
    {
        const quint64 itemSize = this->isNew ? 32 : 20;
        while(parser.GetLeft() >= itemSize)
        {
            NDiscTrack track;
            track.number = static_cast<int>(this->tracks.size()) + 1;
            track.offset = ReadOffset(parser);
            const quint64 size = ReadOffset(parser);
            SetMode(track, parser.ReadBe32(), 0);
            const quint32 start = parser.ReadBe32();
            static_cast<void>(ReadOffset(parser));
            Add(track, track.offset + size);
            this->tracks.back().start = start;
        }
    }

    void Add(NDiscTrack track, quint64 end)
    {
        constexpr size_t MAX_TRACKS = 1000;
        if(this->tracks.size() >= MAX_TRACKS)
        {
            ThrowDamaged();
        }
        if(track.sectorSize == 0)
        {
            ThrowUnsupported(QStringLiteral("NRG"));
        }
        track.start = this->tracks.empty() ? 0 : this->tracks.back().start + this->tracks.back().count;
        NDiscTracks::SetEnd(track, end);
        this->tracks.push_back(track);
    }

    NByteParser list;
    bool isNew;
    std::vector<NDiscTrack> tracks;
    QMap<int, quint64> starts;
    QMap<int, QString> titles;
};

}

QStringList NNeroFormat::GetSuffixes() const
{
    return { QStringLiteral("nrg") };
}

bool NNeroFormat::IsMatch(const NFileReader& file) const
{
    const std::optional<NFooter> footer = ReadFooter(file);
    static const std::array<QByteArray, 6> NAMES{ "CUEX", "CUES", "ETN2", "ETNF", "DAOX", "DAOI" };
    const bool isMatch = footer && std::ranges::find(NAMES, file.Peek(footer->listStart, 4)) != NAMES.end();
    return isMatch;
}

NArchiveReaderPtr NNeroFormat::Open(const NFileReaderPtr& file) const
{
    const std::optional<NFooter> footer = ReadFooter(*file);
    if(!footer)
    {
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = NDiscTracks::Open(file, NNeroParser(*file, *footer).Parse());
    return reader;
}

}
