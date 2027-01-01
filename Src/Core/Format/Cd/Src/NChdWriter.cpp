#include "NChdWriter.h"

#include <QCryptographicHash>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCdSector.h"
#include "NChdImage.h"
#include "NChunkPacker.h"
#include "NDeflateEncoder.h"
#include "NDiscInput.h"
#include "NDiskLayout.h"
#include "NHashSource.h"
#include "NHuffmanLengths.h"
#include "NIsoWriter.h"
#include "NLzmaPacker.h"
#include "NMsbBitWriter.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView KIND{ "kind" };
constexpr QLatin1StringView CD{ "CD" };
constexpr QLatin1StringView DREAMCAST{ "Dreamcast" };
constexpr QLatin1StringView DVD{ "DVD" };
constexpr QLatin1StringView HARD_DISK{ "Hard disk" };
constexpr size_t FRAMES_IN_HUNK = 8;
constexpr quint64 TRACK_ALIGNMENT = 4; // sectors
constexpr quint32 PLAIN_HUNK_SIZE = 4096;

struct NNote
{
    QByteArray name;
    QByteArray text; // with a zero at the end
};

// What the file has to say about its content
struct NImage
{
    QList<QByteArray> methods;
    quint32 hunkSize = 0;
    quint32 unitSize = 0;
    quint64 size = 0;
    std::vector<NNote> notes;
    bool isDisc = false; // sectors with room for the subcode
};

// Whole sectors with an empty subcode, and empty sectors behind each track
class NFrameSource final : public NByteSource
{
public:
    struct NPart
    {
        std::function<NSourcePtr()> open; // empty to go on with the source of the part before
        quint64 count = 0;                // of sectors
        quint64 emptyCount = 0;
    };

    explicit NFrameSource(std::vector<NPart> parts)
        : parts(std::move(parts))
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        if(this->position == this->frame.size() && !Fill())
        {
            return 0;
        }
        const size_t count = std::min(size, this->frame.size() - this->position);
        std::copy_n(this->frame.begin() + static_cast<ptrdiff_t>(this->position), count, out);
        this->position += count;
        return count;
    }

private:
    [[nodiscard]] bool Fill()
    {
        while(this->index < this->parts.size() && this->done == this->parts[this->index].count + this->parts[this->index].emptyCount)
        {
            this->index++;
            this->done = 0;
        }
        if(this->index == this->parts.size())
        {
            return false;
        }
        const NPart& part = this->parts[this->index];
        if(this->done == 0 && part.open)
        {
            this->source = part.open();
        }
        this->frame.fill(0);
        if(this->done < part.count)
        {
            this->source->ReadExact(this->frame.data(), NCdSector::SIZE);
        }
        this->done++;
        this->position = 0;
        return true;
    }

    std::vector<NPart> parts;
    size_t index = 0;
    quint64 done = 0; // sectors of this part
    NSourcePtr source;
    std::array<quint8, NChdImage::FRAME_SIZE> frame{};
    size_t position = NChdImage::FRAME_SIZE;
};

[[nodiscard]] QByteArray MakeTrackNote(const NDiscInput::NTrack& track, quint64 count, quint64 emptyCount, bool isDreamcast)
{
    const QString type = track.IsAudio() ? QStringLiteral("AUDIO") : QStringLiteral("MODE%1_RAW").arg(track.mode);
    QString note = QStringLiteral("TRACK:%1 TYPE:%2 SUBTYPE:NONE FRAMES:%3 ").arg(track.number).arg(type).arg(count);
    if(isDreamcast)
    {
        note += QStringLiteral("PAD:%1 PREGAP:0 PGTYPE:%2 PGSUB:NONE POSTGAP:0").arg(emptyCount).arg(type);
    }
    else
    {
        // The V says that the pause is a part of the data.
        note += QStringLiteral("PREGAP:%1 PGTYPE:%2 PGSUB:NONE POSTGAP:0").arg(track.pause).arg(track.pause > 0 ? QLatin1Char('V') + type : type);
    }
    return note.toLatin1() + '\0';
}

[[nodiscard]] NSourcePtr OpenDisc(const NDiscInput& disc, bool isDreamcast, NImage& image)
{
    const std::vector<NDiscInput::NTrack>& tracks = disc.GetTracks();
    std::vector<NFrameSource::NPart> parts;
    quint64 total = 0;
    for(size_t index = 0; index < tracks.size(); index++)
    {
        const NDiscInput::NTrack& track = tracks[index];
        NFrameSource::NPart part;
        quint64 count = track.pause + track.count;
        if(isDreamcast)
        {
            // The sectors up to the next track, as if they were a part of this one
            const quint64 next = index + 1 < tracks.size() ? tracks[index + 1].start : track.start + track.count;
            count = next - track.start;
            part.count = track.count;
            part.open = [&disc, index]
            {
                NSourcePtr source = disc.OpenTrack(index, true);
                return source;
            };
        }
        else
        {
            part.count = count;
            if(index == 0)
            {
                part.open = [&disc]
                {
                    NSourcePtr source = disc.Open(true);
                    return source;
                };
            }
        }
        const quint64 aligned = (count + TRACK_ALIGNMENT - 1) / TRACK_ALIGNMENT * TRACK_ALIGNMENT;
        part.emptyCount = aligned - part.count;
        total += aligned;
        image.notes.push_back({ isDreamcast ? QByteArrayLiteral("CHGD") : QByteArrayLiteral("CHT2"), MakeTrackNote(track, count, count - track.count, isDreamcast) });
        parts.push_back(std::move(part));
    }
    image.methods = { QByteArrayLiteral("cdlz"), QByteArrayLiteral("cdzl") };
    image.unitSize = NChdImage::FRAME_SIZE;
    image.hunkSize = NChdImage::FRAME_SIZE * FRAMES_IN_HUNK;
    image.size = total * NChdImage::FRAME_SIZE;
    image.isDisc = true;
    NSourcePtr source = std::make_unique<NFrameSource>(std::move(parts));
    return source;
}

[[nodiscard]] NPackLayout MakeDvd(const QList<NPackItem>& items, NImage& image)
{
    constexpr quint32 SECTOR = 2048;
    const bool isImage = items.size() == 1 && items.front().path.endsWith(QLatin1StringView(".iso"), Qt::CaseInsensitive);
    NPackLayout layout;
    if(isImage)
    {
        layout.AddFile(items.front());
    }
    else
    {
        layout = NIsoWriter::MakeLayout(items);
    }
    layout.Align(SECTOR);
    image.unitSize = SECTOR;
    image.notes.push_back({ QByteArrayLiteral("DVD "), QByteArray(1, '\0') });
    return layout;
}

[[nodiscard]] NPackLayout MakeHardDisk(const NPackJob& job, NImage& image)
{
    constexpr quint32 SECTOR = 512;
    constexpr quint64 HEADS = 16;
    constexpr quint64 SECTORS = 63;
    constexpr quint64 CYLINDER = HEADS * SECTORS * SECTOR;
    NPackLayout layout = NDiskLayout::Make(job, NDiskTable::MBR, false);
    layout.Align(CYLINDER);
    image.unitSize = SECTOR;
    image.notes.push_back({ QByteArrayLiteral("GDDD"), QStringLiteral("CYLS:%1,HEADS:%2,SECS:%3,BPS:%4").arg(layout.GetSize() / CYLINDER).arg(HEADS).arg(SECTORS).arg(SECTOR).toLatin1() + '\0' });
    return layout;
}

[[nodiscard]] std::vector<quint8> PackLzma(std::span<const quint8> data, NPackLevel level)
{
    NLzmaPacker::NSettings settings = NLzmaPacker::GetSettings(level);
    settings.props = {};
    settings.dictionarySize = static_cast<quint32>(data.size());
    settings.blockSize = data.size();
    const std::vector<quint8> packed = NLzmaPacker(data, settings).PackLzma(false);
    return packed;
}

[[nodiscard]] std::vector<quint8> PackZlib(std::span<const quint8> data, NPackLevel level)
{
    const std::vector<quint8> packed = NDeflateEncoder::Pack(data, 0, true, level);
    return packed;
}

// Packs with the method that gives the smallest result. The first byte is its number.
[[nodiscard]] std::vector<quint8> PackHunk(std::span<const quint8> hunk, NPackLevel level, bool isDisc)
{
    constexpr quint8 LZMA = 0;
    constexpr quint8 ZLIB = 1;
    std::vector<quint8> start;
    std::vector<quint8> sectors;
    std::vector<quint8> extra;
    if(isDisc)
    {
        // What can be calculated from the data is left out.
        const size_t count = hunk.size() / NChdImage::FRAME_SIZE;
        std::vector<quint8> other;
        start.resize((count + 7) / 8);
        for(size_t index = 0; index < count; index++)
        {
            constexpr size_t PARITY_START = 2076;
            const std::span<const quint8> frame = hunk.subspan(index * NChdImage::FRAME_SIZE, NChdImage::FRAME_SIZE);
            std::array<quint8, NCdSector::SIZE> sector{};
            std::copy_n(frame.begin(), sector.size(), sector.begin());
            if(std::ranges::equal(std::span(sector).first<NCdSector::SYNC.size()>(), NCdSector::SYNC))
            {
                NCdSector::Restore(sector);
                const bool isSame = std::ranges::equal(sector, frame.first(sector.size()));
                std::copy_n(frame.begin(), sector.size(), sector.begin());
                if(isSame)
                {
                    start[index / 8] |= static_cast<quint8>(1 << (index % 8));
                    std::fill_n(sector.begin(), NCdSector::SYNC.size(), quint8{ 0 });
                    std::fill(sector.begin() + PARITY_START, sector.end(), quint8{ 0 });
                }
            }
            sectors.insert(sectors.end(), sector.begin(), sector.end());
            other.insert(other.end(), frame.begin() + NCdSector::SIZE, frame.end());
        }
        extra = PackZlib(other, level);
    }
    const std::span<const quint8> data = isDisc ? std::span<const quint8>(sectors) : hunk;
    std::vector<quint8> best = PackZlib(data, level);
    quint8 method = ZLIB;
    if(level != NPackLevel::FAST)
    {
        std::vector<quint8> packed = PackLzma(data, level);
        if(packed.size() < best.size())
        {
            best = std::move(packed);
            method = LZMA;
        }
    }
    NByteBuilder result;
    result.AddU8(method);
    result.AddBytes(start);
    if(isDisc)
    {
        result.AddBe(static_cast<quint16>(best.size()));
    }
    result.AddBytes(best);
    result.AddBytes(extra);
    return result.GetBytes();
}

// Where the hunks are, and how they are packed
class NHunkMap final
{
public:
    // Returns false if a hunk with the same data is there already.
    [[nodiscard]] bool AddHash(const QByteArray& hash)
    {
        const auto [place, isNew] = this->places.try_emplace(hash, this->hunks.size());
        if(!isNew)
        {
            this->hunks.push_back({ SELF, 0, place->second, 0 });
        }
        return isNew;
    }

    void Add(quint8 method, size_t size, quint64 offset, quint16 crc)
    {
        this->hunks.push_back({ method, static_cast<quint32>(size), offset, crc });
    }

    [[nodiscard]] std::vector<quint8> Make(quint64 dataStart) const
    {
        constexpr unsigned MAX_KIND_BITS = 8;
        constexpr unsigned SIZE_BITS = 4;
        constexpr quint8 ESCAPE = 1;
        constexpr unsigned CRC_BITS = 16;
        std::array<quint32, KIND_COUNT> counts{};
        std::vector<quint8> kinds;
        quint64 self = 0;
        quint32 maxSize = 0;
        quint64 maxSelf = 0;
        NByteBuilder plain; // only for the checksum
        for(const NHunk& hunk : this->hunks)
        {
            quint8 kind = hunk.kind;
            if(kind == SELF)
            {
                // These need no number.
                kind = hunk.place == self ? SAME_SELF : hunk.place == self + 1 ? NEXT_SELF
                                                                               : SELF;
                self = hunk.place;
                maxSelf = std::max(maxSelf, kind == SELF ? self : 0);
            }
            else if(kind != STORED)
            {
                maxSize = std::max(maxSize, hunk.size);
            }
            counts[kind]++;
            kinds.push_back(kind);
            plain.AddU8(hunk.kind);
            plain.AddU8(static_cast<quint8>(hunk.size >> 16));
            plain.AddBe(static_cast<quint16>(hunk.size & 0xFFFF));
            plain.AddBe(static_cast<quint16>(hunk.place >> 32));
            plain.AddBe(static_cast<quint32>(hunk.place & 0xFFFFFFFF));
            plain.AddBe(hunk.crc);
        }
        std::array<quint8, KIND_COUNT> lengths{};
        NHuffmanLengths::Make(counts, MAX_KIND_BITS, lengths);
        const std::array<quint32, KIND_COUNT> codes = MakeCodes(lengths);
        const unsigned sizeBits = static_cast<unsigned>(std::bit_width(maxSize));
        const unsigned selfBits = static_cast<unsigned>(std::bit_width(maxSelf));
        NMsbBitWriter bits;
        for(const quint8 length : lengths)
        {
            if(length == ESCAPE)
            {
                bits.Write(ESCAPE, SIZE_BITS);
            }
            bits.Write(length, SIZE_BITS);
        }
        for(const quint8 kind : kinds)
        {
            bits.Write(codes[kind], lengths[kind]);
        }
        for(size_t index = 0; index < kinds.size(); index++)
        {
            const NHunk& hunk = this->hunks[index];
            if(kinds[index] == SELF)
            {
                bits.Write(static_cast<quint32>(hunk.place), selfBits);
            }
            else if(kinds[index] <= STORED)
            {
                bits.Write(kinds[index] == STORED ? 0 : hunk.size, kinds[index] == STORED ? 0 : sizeBits);
                bits.Write(hunk.crc, CRC_BITS);
            }
        }
        bits.Align();
        const std::vector<quint8> packed = bits.TakeBytes();
        NByteBuilder map;
        map.AddBe(static_cast<quint32>(packed.size()));
        map.AddBe(static_cast<quint16>(dataStart >> 32));
        map.AddBe(static_cast<quint32>(dataStart & 0xFFFFFFFF));
        map.AddBe(NChdImage::GetCrc(plain.GetBytes()));
        map.AddU8(static_cast<quint8>(sizeBits));
        map.AddU8(static_cast<quint8>(selfBits));
        map.AddLe(quint16{ 0 }); // nothing from other files
        map.AddBytes(packed);
        return map.GetBytes();
    }

    static constexpr quint8 STORED = 4;

private:
    static constexpr quint8 SELF = 5;
    static constexpr quint8 SAME_SELF = 9;
    static constexpr quint8 NEXT_SELF = 10;
    static constexpr size_t KIND_COUNT = 16;

    struct NHunk
    {
        quint8 kind = 0;
        quint32 size = 0;
        quint64 place = 0; // in the file, or the number of the same hunk
        quint16 crc = 0;
    };

    // The longest codes come first in this format.
    [[nodiscard]] static std::array<quint32, KIND_COUNT> MakeCodes(const std::array<quint8, KIND_COUNT>& lengths)
    {
        std::array<quint32, KIND_COUNT> codes{};
        quint32 next = 0;
        for(quint8 length = std::ranges::max(lengths); length > 0; length--)
        {
            for(size_t kind = 0; kind < KIND_COUNT; kind++)
            {
                if(lengths[kind] == length)
                {
                    codes[kind] = next;
                    next++;
                }
            }
            next >>= 1;
        }
        return codes;
    }

    std::vector<NHunk> hunks;
    std::map<QByteArray, quint64> places;
};

[[nodiscard]] QByteArray GetHash(const QByteArray& data)
{
    const QByteArray hash = QCryptographicHash::hash(data, QCryptographicHash::Sha1);
    return hash;
}

// The hash of the data and of all notes
[[nodiscard]] QByteArray GetWholeHash(const QByteArray& dataHash, const std::vector<NNote>& notes)
{
    QList<QByteArray> hashes;
    for(const NNote& note : notes)
    {
        hashes.push_back(note.name + GetHash(note.text));
    }
    std::ranges::sort(hashes);
    const QByteArray hash = GetHash(dataHash + hashes.join());
    return hash;
}

void WriteImage(NSourcePtr source, const NImage& image, NPackLevel level, NFileWriter& out)
{
    constexpr quint32 HEADER_SIZE = 124;
    constexpr quint32 VERSION = 5;
    constexpr qsizetype MAX_METHODS = 4;
    constexpr qsizetype HASH_SIZE = 20;
    out.Write(std::vector<quint8>(HEADER_SIZE));
    const quint64 notesStart = out.GetPos();
    for(size_t index = 0; index < image.notes.size(); index++)
    {
        constexpr quint32 IS_HASHED = 0x01000000;
        constexpr quint64 HEAD_SIZE = 16;
        const NNote& note = image.notes[index];
        const quint64 size = static_cast<quint64>(note.text.size());
        NByteBuilder part;
        part.AddBytes(note.name);
        part.AddBe(static_cast<quint32>(size) | IS_HASHED);
        part.AddBe(index + 1 < image.notes.size() ? out.GetPos() + HEAD_SIZE + size : quint64{ 0 });
        part.AddBytes(note.text);
        out.Write(part.GetBytes());
    }
    const quint64 dataStart = out.GetPos();
    QCryptographicHash hash(QCryptographicHash::Sha1);
    NHunkMap map;
    const auto pack = [level, &image](std::span<const quint8> hunk)
    {
        std::vector<quint8> whole(hunk.begin(), hunk.end());
        whole.resize(image.hunkSize); // The last one is filled up.
        std::vector<quint8> packed = PackHunk(whole, level, image.isDisc);
        return packed;
    };
    const auto use = [&map, &out, &image](std::span<const quint8> hunk, std::vector<quint8>& packed)
    {
        std::vector<quint8> whole(hunk.begin(), hunk.end());
        whole.resize(image.hunkSize);
        if(!map.AddHash(GetHash(QByteArray::fromRawData(reinterpret_cast<const char*>(whole.data()), static_cast<qsizetype>(whole.size())))))
        {
            return;
        }
        const bool isPacked = !packed.empty();
        const std::span<const quint8> data = isPacked ? std::span<const quint8>(packed).subspan(1) : std::span<const quint8>(whole);
        map.Add(isPacked ? packed.front() : NHunkMap::STORED, data.size(), out.GetPos(), NChdImage::GetCrc(whole));
        out.Write(data);
    };
    NHashSource hashed(std::move(source), hash);
    NChunkPacker::Run(hashed, image.hunkSize, nullptr, pack, use);
    const quint64 mapStart = out.GetPos();
    out.Write(map.Make(dataStart));

    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("MComprHD"));
    header.AddBe(HEADER_SIZE);
    header.AddBe(VERSION);
    for(qsizetype index = 0; index < MAX_METHODS; index++)
    {
        header.AddBytes(image.methods.value(index, QByteArray(4, '\0')));
    }
    header.AddBe(image.size);
    header.AddBe(mapStart);
    header.AddBe(notesStart);
    header.AddBe(image.hunkSize);
    header.AddBe(image.unitSize);
    header.AddBytes(hash.result());
    header.AddBytes(GetWholeHash(hash.result(), image.notes));
    header.AddBytes(QByteArray(HASH_SIZE, '\0')); // no other file
    out.WriteAt(0, header.GetBytes());
}

}

QStringList NChdWriter::GetSuffixes() const
{
    return { QStringLiteral("chd") };
}

QList<NPackSlot> NChdWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    QList<NPackSlot> places = NDiscInput::GetSlots();
    places.push_front({ KIND, NSlotKind::CHOICE, {}, false, { CD, DREAMCAST, DVD, HARD_DISK }, CD });
    places.push_back({ NDiskLayout::SIZE_SLOT, NSlotKind::ONE_TEXT, {}, false, {}, {} });
    return places;
}

void NChdWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint64 MAX_CD_SIZE = 99ULL * 60 * 75 * NCdSector::DATA_SIZE;
    const QString kind = job.values.value(KIND);
    const bool isLarge = job.items.size() == 1 && job.items.front().size > MAX_CD_SIZE;
    NImage image;
    if(kind == DVD || kind == HARD_DISK || isLarge)
    {
        // Sound is a file like all others.
        NPackJob plain = job;
        for(NPackItem& item : plain.items)
        {
            item.slot = NPackSlot::MAIN;
        }
        const NPackLayout layout = kind == HARD_DISK ? MakeHardDisk(plain, image) : MakeDvd(plain.items, image);
        image.methods = { QByteArrayLiteral("lzma"), QByteArrayLiteral("zlib") };
        image.hunkSize = PLAIN_HUNK_SIZE;
        image.size = layout.GetSize();
        WriteImage(layout.Open(input), image, job.level, out);
    }
    else
    {
        const bool isDreamcast = kind == DREAMCAST;
        const NDiscInput disc(job, input, isDreamcast);
        WriteImage(OpenDisc(disc, isDreamcast, image), image, job.level, out);
    }
}

}
