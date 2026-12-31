#include "NChdImage.h"

#include "NBlockImage.h"
#include "NByteParser.h"
#include "NCdSector.h"
#include "NChdHuffman.h"
#include "NFlacBlock.h"
#include "NGamePack.h"
#include "NInflateDecoder.h"
#include "NLzmaDecoder.h"
#include "NMemorySource.h"
#include "NZstdDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAX_HUNK_SIZE = 16 * 1024 * 1024;

// What a block of the map says. The first four are the methods of the file.
enum NHunkKind : quint8
{
    HUNK_STORED = 4,
    HUNK_SELF = 5,
    HUNK_PARENT = 6,
    // These only save space in the map.
    HUNK_REPEAT_SHORT = 7,
    HUNK_REPEAT_LONG = 8,
    HUNK_SAME_SELF = 9,
    HUNK_NEXT_SELF = 10,
    HUNK_PARENT_SELF = 11,
    HUNK_SAME_PARENT = 12,
    HUNK_NEXT_PARENT = 13,
    HUNK_ZERO = 14 // only used here
};

// CRC-16 with the polynomial 0x1021, starting at the highest bit
[[nodiscard]] quint16 GetCrc(std::span<const quint8> data)
{
    static constexpr std::array<quint16, 256> TABLE = []
    {
        constexpr unsigned POLYNOMIAL = 0x1021;
        std::array<quint16, 256> table{};
        for(unsigned index = 0; index < table.size(); index++)
        {
            unsigned crc = index << 8;
            for(int bit = 0; bit < 8; bit++)
            {
                crc = crc << 1 ^ (crc & 0x8000 ? POLYNOMIAL : 0);
            }
            table[index] = static_cast<quint16>(crc);
        }
        return table;
    }();
    quint16 crc = 0xFFFF;
    for(const quint8 value : data)
    {
        crc = static_cast<quint16>(crc << 8 ^ TABLE[(crc >> 8 ^ value) & 0xFF]);
    }
    return crc;
}

[[nodiscard]] std::span<const quint8> ToSpan(const QByteArray& data)
{
    return { reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size()) };
}

void AppendSound(std::vector<quint8>& out, const std::vector<qint32>& samples, bool isBigEndian)
{
    for(const qint32 sample : samples)
    {
        const quint8 low = static_cast<quint8>(sample);
        const quint8 high = static_cast<quint8>(sample >> 8);
        out.push_back(isBigEndian ? high : low);
        out.push_back(isBigEndian ? low : high);
    }
}

}

NChdImage::NChdImage(NFileReaderPtr file)
    : file(std::move(file))
{
    constexpr quint64 HEADER_SIZE = 124;
    constexpr quint64 VERSION_START = 12;
    constexpr quint64 METHODS_START = 16;
    constexpr quint64 PARENT_START = 104;
    constexpr quint64 HASH_SIZE = 20;
    constexpr quint32 VERSION = 5;
    NByteParser start(this->file->ReadBlock(VERSION_START, sizeof(quint32)));
    const quint32 version = start.ReadBe32();
    if(version != VERSION)
    {
        ThrowUnsupported(QStringLiteral("CHD version %1").arg(version));
    }
    NByteParser header(this->file->ReadBlock(0, HEADER_SIZE));
    header.Seek(METHODS_START);
    std::ranges::generate(this->methods, [&header]
                          {
                              const QByteArray code = header.ReadBytes(4);
                              return code;
                          });
    this->size = header.ReadBe64();
    const quint64 mapStart = header.ReadBe64();
    const quint64 notesStart = header.ReadBe64();
    this->hunkSize = header.ReadBe32();
    this->unitSize = header.ReadBe32();
    header.Seek(PARENT_START);
    if(header.ReadBytes(HASH_SIZE) != QByteArray(HASH_SIZE, '\0'))
    {
        ThrowUnsupported(QStringLiteral("CHD parent"));
    }
    if(this->hunkSize == 0 || this->hunkSize > MAX_HUNK_SIZE || this->unitSize == 0)
    {
        ThrowDamaged();
    }
    const quint64 hunkCount = this->size / this->hunkSize + (this->size % this->hunkSize > 0 ? 1 : 0);
    // Even the smallest map has room for eight blocks in a byte, if most of them repeat others.
    constexpr quint64 MAX_REPEATS = 512;
    if(hunkCount > this->file->GetSize() * MAX_REPEATS || hunkCount > NGamePack::MAX_FILES * 10ULL)
    {
        ThrowDamaged();
    }
    this->hunks.resize(static_cast<size_t>(hunkCount));
    if(this->methods[0] == QByteArray(4, '\0'))
    {
        ReadPlainMap(mapStart);
    }
    else
    {
        ReadPackedMap(mapStart);
    }
    ReadNotes(notesStart);
}

void NChdImage::ReadPlainMap(quint64 start)
{
    NByteParser map(this->file->ReadBlock(start, this->hunks.size() * sizeof(quint32)));
    for(NHunk& hunk : this->hunks)
    {
        const quint64 offset = map.ReadBe32();
        hunk.kind = offset == 0 ? HUNK_ZERO : HUNK_STORED;
        hunk.offset = offset * this->hunkSize;
        hunk.size = this->hunkSize;
    }
}

void NChdImage::ReadPackedMap(quint64 start)
{
    constexpr quint64 HEADER_SIZE = 16;
    constexpr size_t KIND_COUNT = 16;
    constexpr unsigned MAX_KIND_BITS = 8;
    constexpr quint32 MIN_REPEATS = 2;
    constexpr quint32 MIN_LONG_REPEATS = 18;
    constexpr unsigned MAX_FIELD_BITS = 32;
    NByteParser header(this->file->ReadBlock(start, HEADER_SIZE));
    const quint32 mapSize = header.ReadBe32();
    quint64 offset = static_cast<quint64>(header.ReadBe16()) << 32;
    offset |= header.ReadBe32();
    header.Skip(2);
    const unsigned sizeBits = header.ReadU8();
    const unsigned selfBits = header.ReadU8();
    if(sizeBits > MAX_FIELD_BITS || selfBits > MAX_FIELD_BITS)
    {
        ThrowDamaged();
    }
    const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(this->file->ReadBlock(start + HEADER_SIZE, mapSize)));
    NMsbBitReader bits(*input);
    NChdHuffman kinds(KIND_COUNT, MAX_KIND_BITS);
    kinds.ReadShortTable(bits);
    quint32 repeats = 0;
    quint8 last = 0;
    for(NHunk& hunk : this->hunks)
    {
        if(repeats > 0)
        {
            hunk.kind = last;
            repeats--;
            continue;
        }
        const quint32 kind = kinds.Read(bits);
        if(kind == HUNK_REPEAT_SHORT)
        {
            repeats = MIN_REPEATS + kinds.Read(bits);
        }
        else if(kind == HUNK_REPEAT_LONG)
        {
            repeats = MIN_LONG_REPEATS + (kinds.Read(bits) << 4);
            repeats += kinds.Read(bits);
        }
        else
        {
            last = static_cast<quint8>(kind);
        }
        hunk.kind = last;
    }

    quint64 self = 0;
    for(size_t index = 0; index < this->hunks.size(); index++)
    {
        NHunk& hunk = this->hunks[index];
        switch(hunk.kind)
        {
        case HUNK_SELF:
            self = bits.Read(selfBits);
            break;
        case HUNK_NEXT_SELF:
            self++;
            break;
        case HUNK_SAME_SELF:
            break;
        case HUNK_PARENT:
        case HUNK_PARENT_SELF:
        case HUNK_SAME_PARENT:
        case HUNK_NEXT_PARENT:
            ThrowUnsupported(QStringLiteral("CHD parent"));
        default:
            if(hunk.kind > HUNK_STORED)
            {
                ThrowDamaged();
            }
            hunk.size = hunk.kind == HUNK_STORED ? this->hunkSize : bits.Read(sizeBits);
            hunk.crc = static_cast<quint16>(bits.Read(16));
            hunk.offset = offset;
            offset += hunk.size;
            continue;
        }
        // The same data as in an earlier block, which is already known
        if(self >= index)
        {
            ThrowDamaged();
        }
        hunk = this->hunks[static_cast<size_t>(self)];
    }
    bits.CheckEnd();
}

void NChdImage::ReadNotes(quint64 start)
{
    constexpr quint64 HEADER_SIZE = 16;
    constexpr quint32 SIZE_MASK = 0xFFFFFF;
    constexpr quint32 MAX_NOTE_SIZE = 64 * 1024;
    constexpr size_t MAX_NOTES = 1000;
    while(start != 0 && this->notes.size() < MAX_NOTES)
    {
        NByteParser header(this->file->ReadBlock(start, HEADER_SIZE));
        const QByteArray name = header.ReadBytes(4);
        const quint32 noteSize = header.ReadBe32() & SIZE_MASK;
        if(noteSize <= MAX_NOTE_SIZE)
        {
            this->notes.emplace_back(name, this->file->ReadBlock(start + HEADER_SIZE, noteSize));
        }
        start = header.ReadBe64();
    }
}

NFileReaderPtr NChdImage::Open(const std::shared_ptr<const NChdImage>& image)
{
    NFileReaderPtr data = NBlockImage::Open(image->file, image->size, image->hunkSize, [image](quint64 index)
                                            {
                                                std::vector<quint8> hunk = image->LoadHunk(index);
                                                return hunk;
                                            });
    return data;
}

const std::vector<std::pair<QByteArray, QByteArray>>& NChdImage::GetNotes() const
{
    return this->notes;
}

std::vector<quint8> NChdImage::LoadHunk(quint64 index) const
{
    if(index >= this->hunks.size())
    {
        ThrowDamaged();
    }
    const NHunk& hunk = this->hunks[static_cast<size_t>(index)];
    std::vector<quint8> data;
    if(hunk.kind == HUNK_ZERO)
    {
        data.resize(this->hunkSize);
        return data;
    }
    if(hunk.size > this->hunkSize)
    {
        ThrowDamaged();
    }
    const QByteArray packed = this->file->ReadBlock(hunk.offset, hunk.size);
    if(hunk.kind == HUNK_STORED)
    {
        data.assign(packed.begin(), packed.end());
    }
    else
    {
        data = Unpack(this->methods[hunk.kind], packed);
    }
    if(data.size() < this->hunkSize)
    {
        ThrowDamaged();
    }
    if(hunk.crc && GetCrc(data) != *hunk.crc)
    {
        throw NArchiveError(NArchiveErrorKind::CHECKSUM);
    }
    return data;
}

std::vector<quint8> NChdImage::Unpack(const QByteArray& method, const QByteArray& packed) const
{
    static const std::map<QByteArray, char> PLAIN_METHODS{ { "zlib", 'z' }, { "lzma", 'l' }, { "zstd", 's' }, { "huff", 'h' } };
    std::vector<quint8> data;
    const auto plain = PLAIN_METHODS.find(method);
    if(plain != PLAIN_METHODS.end())
    {
        data = UnpackPlain(plain->second, packed, this->hunkSize);
    }
    else if(method == "flac")
    {
        constexpr char LITTLE_ENDIAN_MARK = 'L';
        if(packed.isEmpty())
        {
            ThrowDamaged();
        }
        AppendSound(data, NFlacBlock::Unpack(ToSpan(packed).subspan(1), this->hunkSize / 2).samples, packed.at(0) != LITTLE_ENDIAN_MARK);
    }
    else if(method.startsWith("cd") && this->hunkSize % FRAME_SIZE == 0)
    {
        data = UnpackDisc(method, packed);
    }
    else
    {
        ThrowUnsupported(QStringLiteral("CHD ") + QString::fromLatin1(method));
    }
    return data;
}

std::vector<quint8> NChdImage::UnpackPlain(char method, const QByteArray& packed, size_t size)
{
    const NInputPtr input = MakeInput(std::make_unique<NMemorySource>(packed));
    std::vector<quint8> data(size);
    switch(method)
    {
    case 'l':
        NLzmaDecoder(input, NLzmaProps{}, std::max(static_cast<quint32>(size), NLzmaDecoder::MIN_DICTIONARY_SIZE), size).ReadExact(data.data(), size);
        break;
    case 's':
        NZstdDecoder(input).ReadExact(data.data(), size);
        break;
    case 'h':
        data = NChdHuffman::Unpack(input, size);
        break;
    default:
        NInflateDecoder(input).ReadExact(data.data(), size);
        break;
    }
    return data;
}

// The sectors and the data between them are packed on their own.
std::vector<quint8> NChdImage::UnpackDisc(const QByteArray& method, const QByteArray& packed) const
{
    constexpr size_t EXTRA_SIZE = FRAME_SIZE - NCdSector::SIZE;
    constexpr quint32 SHORT_LIMIT = 65536; // hunks from this size on have a longer size field
    const size_t count = this->hunkSize / FRAME_SIZE;
    std::vector<quint8> sectors;
    std::vector<quint8> extra;
    QByteArray isRestored;
    if(method == "cdfl")
    {
        const NFlacBlock::NSound sound = NFlacBlock::Unpack(ToSpan(packed), count * NCdSector::SIZE / 2);
        AppendSound(sectors, sound.samples, true);
        extra = UnpackPlain('z', packed.sliced(static_cast<qsizetype>(sound.packedSize)), count * EXTRA_SIZE);
    }
    else
    {
        const char kind = method == "cdlz" ? 'l' : method == "cdzl" ? 'z'
                                               : method == "cdzs"   ? 's'
                                                                    : '\0';
        if(kind == '\0')
        {
            ThrowUnsupported(QStringLiteral("CHD ") + QString::fromLatin1(method));
        }
        NByteParser parser(packed);
        isRestored = parser.ReadBytes((count + 7) / 8);
        quint32 size = 0;
        for(int index = 0; index < (this->hunkSize < SHORT_LIMIT ? 2 : 3); index++)
        {
            size = size << 8 | parser.ReadU8();
        }
        sectors = UnpackPlain(kind, parser.ReadBytes(size), count * NCdSector::SIZE);
        extra = UnpackPlain(kind == 's' ? 's' : 'z', parser.ReadBytes(parser.GetLeft()), count * EXTRA_SIZE);
    }
    std::vector<quint8> data(this->hunkSize);
    for(size_t index = 0; index < count; index++)
    {
        const std::span<quint8, NCdSector::SIZE> sector = std::span(data).subspan(index * FRAME_SIZE).first<NCdSector::SIZE>();
        std::copy_n(sectors.begin() + static_cast<ptrdiff_t>(index * NCdSector::SIZE), NCdSector::SIZE, sector.begin());
        std::copy_n(extra.begin() + static_cast<ptrdiff_t>(index * EXTRA_SIZE), EXTRA_SIZE, sector.end());
        if(!isRestored.isEmpty() && (static_cast<quint8>(isRestored.at(static_cast<qsizetype>(index / 8))) >> (index % 8) & 1))
        {
            NCdSector::Restore(sector);
        }
    }
    return data;
}

}
