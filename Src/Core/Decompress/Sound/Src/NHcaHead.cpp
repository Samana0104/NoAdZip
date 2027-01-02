#include "NHcaHead.h"

#include "NArchiveError.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

constexpr char NAME_MASK = 0x7F; // Encrypted files set the highest bit of all names.

[[nodiscard]] QByteArray ReadName(NByteParser& parser)
{
    QByteArray name = parser.ReadBytes(4);
    for(char& letter : name)
    {
        letter = static_cast<char>(letter & NAME_MASK);
    }
    return name;
}

}

size_t NHcaHead::GetSize(const QByteArray& start)
{
    constexpr qsizetype NEEDED = 8;
    if(start.size() < NEEDED)
    {
        return 0;
    }
    NByteParser parser(start);
    const QByteArray name = ReadName(parser);
    const quint16 version = parser.ReadBe16();
    const quint16 size = parser.ReadBe16();
    return name == QByteArrayView("HCA\0", 4) && version >> 8 >= 1 && version >> 8 <= 3 ? size : 0;
}

quint16 NHcaHead::GetChecksum(std::span<const quint8> data)
{
    constexpr quint16 POLYNOMIAL = 0x8005;
    static const std::array<quint16, 256> TABLE = []
    {
        std::array<quint16, 256> table{};
        for(size_t index = 0; index < table.size(); index++)
        {
            quint16 value = static_cast<quint16>(index << 8);
            for(size_t bit = 0; bit < 8; bit++)
            {
                value = static_cast<quint16>(value << 1 ^ ((value & 0x8000) != 0 ? POLYNOMIAL : 0));
            }
            table[index] = value;
        }
        return table;
    }();
    quint16 sum = 0;
    for(const quint8 byte : data)
    {
        sum = static_cast<quint16>(sum << 8 ^ TABLE[sum >> 8 ^ byte]);
    }
    return sum;
}

std::optional<NHcaHead> NHcaHead::Read(const QByteArray& data)
{
    constexpr quint64 CHECKSUM_SIZE = 2;
    constexpr unsigned MAX_CHANNELS = 16;
    constexpr unsigned MAX_STEPS = 15;
    constexpr size_t MIN_FRAME_SIZE = 8;
    const size_t size = GetSize(data);
    if(size == 0 || static_cast<size_t>(data.size()) < size)
    {
        return std::nullopt;
    }
    NHcaHead head;
    head.size = size;
    head.hasCurve = true;
    bool hasCurveMark = false;
    unsigned tracks = 0;
    unsigned layout = 0;
    NByteParser parser(data.first(static_cast<qsizetype>(size)));
    parser.Skip(4);
    head.version = parser.ReadBe16();
    parser.Skip(sizeof(quint16));
    while(parser.GetLeft() >= CHECKSUM_SIZE + 4)
    {
        const QByteArray name = ReadName(parser);
        if(name == QByteArrayView("fmt\0", 4))
        {
            const quint32 both = parser.ReadBe32();
            head.channels = both >> 24;
            head.rate = both & 0xFFFFFF;
            head.frames = parser.ReadBe32();
            head.skip = parser.ReadBe16();
            head.padding = parser.ReadBe16();
        }
        else if(name == "comp")
        {
            head.frameSize = parser.ReadBe16();
            head.minSteps = parser.ReadU8();
            head.maxSteps = parser.ReadU8();
            tracks = parser.ReadU8();
            layout = parser.ReadU8();
            head.totalBands = parser.ReadU8();
            head.baseBands = parser.ReadU8();
            head.stereoBands = parser.ReadU8();
            head.groupSize = parser.ReadU8();
            head.isMixed = parser.ReadU8() != 0;
            parser.Skip(1);
        }
        else if(name == QByteArrayView("dec\0", 4))
        {
            head.frameSize = parser.ReadBe16();
            head.minSteps = parser.ReadU8();
            head.maxSteps = parser.ReadU8();
            head.totalBands = parser.ReadU8() + size_t{ 1 };
            head.baseBands = parser.ReadU8() + size_t{ 1 };
            const quint8 both = parser.ReadU8();
            tracks = both >> 4;
            layout = both & 0xF;
            head.baseBands = parser.ReadU8() == 0 ? head.totalBands : head.baseBands;
            head.stereoBands = head.totalBands - std::min(head.totalBands, head.baseBands);
        }
        else if(name == QByteArrayView("vbr\0", 4))
        {
            parser.Skip(sizeof(quint32));
        }
        else if(name == QByteArrayView("ath\0", 4))
        {
            head.hasCurve = parser.ReadBe16() == 1;
            hasCurveMark = true;
        }
        else if(name == "loop")
        {
            constexpr quint64 LOOP_SIZE = 12;
            parser.Skip(LOOP_SIZE);
        }
        else if(name == "ciph")
        {
            head.cipher = parser.ReadBe16();
        }
        else if(name == QByteArrayView("rva\0", 4))
        {
            parser.Skip(sizeof(quint32)); // the volume, which is already in the sound
        }
        else
        {
            break; // a comment, or the padding
        }
    }
    head.hasCurve = hasCurveMark ? head.hasCurve : head.version < VERSION_2;
    tracks = std::max(tracks, 1U);
    const size_t ownBands = head.baseBands + head.stereoBands;
    const bool isValid = head.channels > 0 && head.channels <= MAX_CHANNELS && head.rate > 0 && head.frames > 0 && head.frameSize >= MIN_FRAME_SIZE && tracks <= head.channels && head.minSteps <= head.maxSteps && head.maxSteps <= MAX_STEPS && head.totalBands > 0 && head.totalBands <= PART_SIZE && ownBands > 0 && ownBands <= head.totalBands && head.stereoBands <= head.baseBands && (head.cipher <= 1 || head.cipher == CIPHER_KEY);
    if(!isValid)
    {
        ThrowDamaged();
    }
    head.groupCount = head.groupSize == 0 ? 0 : (head.totalBands - ownBands + head.groupSize - 1) / head.groupSize;
    head.SetRoles(tracks, layout);
    return head;
}

// Which channels are stored as a pair
void NHcaHead::SetRoles(unsigned tracks, unsigned layout)
{
    constexpr unsigned HAS_BACK = 5; // channels: left, right, center, and two at the back
    constexpr unsigned MAX_PAIRS = 8;
    this->roles.assign(this->channels, NRole::ALONE);
    const unsigned size = this->channels / tracks;
    if(this->stereoBands == 0 || size < 2 || size > MAX_PAIRS)
    {
        return;
    }
    for(unsigned track = 0; track < tracks; track++)
    {
        const auto addPair = [this, start = track * size](unsigned first)
        {
            this->roles[start + first] = NRole::FIRST;
            this->roles[start + first + 1] = NRole::SECOND;
        };
        addPair(0);
        if(size == 4 && layout == 0)
        {
            addPair(2);
        }
        else if(size == HAS_BACK && layout <= 2)
        {
            addPair(3);
        }
        else if(size > HAS_BACK)
        {
            addPair(4);
            if(size == MAX_PAIRS)
            {
                addPair(6);
            }
        }
    }
}

}
