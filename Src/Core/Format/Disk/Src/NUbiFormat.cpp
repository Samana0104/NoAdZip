#include "NUbiFormat.h"

#include "NByteParser.h"
#include "NCrc32.h"
#include "NDiskVolumes.h"
#include "NFuzzMode.h"
#include "NGamePack.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 64;
constexpr quint64 HEADER_CHECKED = 60;
constexpr quint32 TABLE_VOLUME = 0x7FFFEFFF; // the volume with the list of volumes
constexpr quint32 MAX_VOLUMES = 128;

// A piece of a volume in an erase block
struct NPiece
{
    quint64 offset = 0;
    quint64 number = 0; // newer pieces have larger numbers
    quint32 dataSize = 0;
    bool isStatic = false;
};

using NPieces = std::map<quint32, NPiece>; // by the place in the volume

[[nodiscard]] quint32 GetCrc(const QByteArray& data, quint64 size)
{
    return ~NCrc32::Update(0, reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(size));
}

[[nodiscard]] bool IsHeader(const QByteArray& header, const QByteArray& magic)
{
    if(static_cast<quint64>(header.size()) < HEADER_SIZE || !header.startsWith(magic))
    {
        return false;
    }
    NByteParser parser(header);
    parser.Seek(HEADER_CHECKED);
    const bool isValid = parser.ReadBe32() == GetCrc(header, HEADER_CHECKED) || IS_FUZZING;
    return isValid;
}

// The header is at the start of each erase block, so the distance of two headers is the size of a block.
[[nodiscard]] quint64 FindBlockSize(const NFileReader& file)
{
    constexpr quint64 MIN_SIZE = 2048;
    constexpr quint64 MAX_SIZE = 16ULL * 1024 * 1024;
    for(quint64 size = MIN_SIZE; size <= MAX_SIZE && size < file.GetSize(); size *= 2)
    {
        if(IsHeader(file.Peek(size, HEADER_SIZE), QByteArrayLiteral("UBI#")))
        {
            return size;
        }
    }
    return file.GetSize();
}

[[nodiscard]] NFileReaderPtr MakeVolume(const NFileReaderPtr& file, const NPieces& pieces, quint64 pieceSize)
{
    const quint64 count = quint64{ pieces.rbegin()->first } + 1;
    const NPiece& last = pieces.rbegin()->second;
    const quint64 size = (count - 1) * pieceSize + (last.isStatic ? std::min<quint64>(last.dataSize, pieceSize) : pieceSize);
    auto volume = std::make_shared<NFileReader>(file, size, [file, pieces, pieceSize, volumeSize = size](quint64 offset, quint8* out, size_t size)
                                                {
                                                    size_t done = 0;
                                                    while(done < size && offset + done < volumeSize)
                                                    {
                                                        const quint64 position = offset + done;
                                                        const quint64 start = position % pieceSize;
                                                        const size_t part = static_cast<size_t>(std::min({ quint64{ size - done }, pieceSize - start, volumeSize - position }));
                                                        const auto piece = pieces.find(static_cast<quint32>(position / pieceSize));
                                                        if(piece == pieces.end())
                                                        {
                                                            std::memset(out + done, 0xFF, part); // like empty flash memory
                                                        }
                                                        else if(file->ReadAt(piece->second.offset + start, out + done, part) != part)
                                                        {
                                                            ThrowDamaged();
                                                        }
                                                        done += part;
                                                    }
                                                    return done;
                                                });
    return volume;
}

[[nodiscard]] std::map<quint32, QString> ReadNames(const NFileReader& table)
{
    constexpr quint64 ITEM_SIZE = 172;
    constexpr quint64 ITEM_CHECKED = 168;
    constexpr quint64 NAME_SIZE = 128;
    std::map<quint32, QString> names;
    for(quint32 index = 0; index < MAX_VOLUMES; index++)
    {
        const QByteArray item = table.Peek(index * ITEM_SIZE, ITEM_SIZE);
        if(static_cast<quint64>(item.size()) < ITEM_SIZE)
        {
            break;
        }
        NByteParser parser(item);
        const quint32 reserved = parser.ReadBe32();
        parser.Seek(14);
        const quint16 size = parser.ReadBe16();
        const QByteArray name = parser.ReadBytes(NAME_SIZE).left(size);
        parser.Seek(ITEM_CHECKED);
        if(reserved > 0 && (parser.ReadBe32() == GetCrc(item, ITEM_CHECKED) || IS_FUZZING))
        {
            names.emplace(index, NNameDecoder::Decode(name).replace(QLatin1Char('/'), QLatin1Char('_')));
        }
    }
    return names;
}

}

QStringList NUbiFormat::GetSuffixes() const
{
    return { QStringLiteral("ubi"), QStringLiteral("img"), QStringLiteral("bin") };
}

bool NUbiFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = IsHeader(file.Peek(0, HEADER_SIZE), QByteArrayLiteral("UBI#"));
    return isMatch;
}

NArchiveReaderPtr NUbiFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint8 STATIC_TYPE = 2;
    const quint64 blockSize = FindBlockSize(*file);
    std::map<quint32, NPieces> volumes;
    quint64 pieceSize = 0;
    for(quint64 offset = 0; offset < file->GetSize(); offset += blockSize)
    {
        const QByteArray header = file->Peek(offset, HEADER_SIZE);
        if(!IsHeader(header, QByteArrayLiteral("UBI#")))
        {
            continue; // a bad block
        }
        NByteParser parser(header);
        parser.Seek(16);
        const quint32 secondHeader = parser.ReadBe32();
        const quint32 dataOffset = parser.ReadBe32();
        if(secondHeader >= blockSize || dataOffset >= blockSize)
        {
            ThrowDamaged();
        }
        const QByteArray second = file->Peek(offset + secondHeader, HEADER_SIZE);
        if(!IsHeader(second, QByteArrayLiteral("UBI!")))
        {
            continue; // empty
        }
        pieceSize = pieceSize == 0 ? blockSize - dataOffset : pieceSize;
        if(pieceSize != blockSize - dataOffset)
        {
            ThrowDamaged();
        }
        NByteParser volume(second);
        volume.Seek(5);
        NPiece piece;
        piece.isStatic = volume.ReadU8() == STATIC_TYPE;
        volume.Seek(8);
        const quint32 id = volume.ReadBe32();
        const quint32 place = volume.ReadBe32();
        volume.Seek(20);
        piece.dataSize = volume.ReadBe32();
        volume.Seek(40);
        piece.number = volume.ReadBe64();
        piece.offset = offset + dataOffset;
        if(place > file->GetSize() / blockSize * 64) // empty places are not stored
        {
            ThrowDamaged();
        }
        const auto [known, isNew] = volumes[id].emplace(place, piece);
        if(!isNew && known->second.number <= piece.number)
        {
            known->second = piece;
        }
    }

    std::map<quint32, QString> names;
    const auto table = volumes.find(TABLE_VOLUME);
    if(table != volumes.end())
    {
        names = ReadNames(*MakeVolume(file, table->second, pieceSize));
    }
    std::vector<NDiskVolumes::NNamedVolume> found;
    for(const auto& [id, pieces] : volumes)
    {
        if(id >= MAX_VOLUMES)
        {
            continue;
        }
        const auto name = names.find(id);
        found.push_back({ name == names.end() || name->second.isEmpty() ? QStringLiteral("volume-%1").arg(id) : NGamePack::CleanPath(name->second), MakeVolume(file, pieces, pieceSize), std::nullopt });
    }
    if(found.empty())
    {
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = NDiskVolumes::OpenVolumes(found);
    return reader;
}

}
