#include "NWiiDisc.h"

#include "NAes.h"
#include "NArchiveError.h"
#include "NBlockImage.h"
#include "NByteParser.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SECTOR_SIZE = 0x8000;
constexpr quint64 HASH_SIZE = 0x400; // in front of the data of each sector
constexpr quint64 DATA_SIZE = SECTOR_SIZE - HASH_SIZE;
constexpr qsizetype KEY_SIZE = 16;
constexpr unsigned OFFSET_SHIFT = 2;

[[nodiscard]] QString GetName(quint32 kind)
{
    constexpr quint32 FIRST_LETTERS = 0x20202020;
    static constexpr std::array NAMES{ "game", "update", "channel" };
    QString name;
    if(kind < NAMES.size())
    {
        name = QLatin1StringView(NAMES[kind]);
    }
    else if(kind >= FIRST_LETTERS)
    {
        // Small games on the disc use the letters of their name.
        for(int shift = 24; shift >= 0; shift -= 8)
        {
            const char letter = static_cast<char>(kind >> shift & 0xFF);
            const bool isPlain = (letter >= 'A' && letter <= 'Z') || (letter >= '0' && letter <= '9') || (letter >= 'a' && letter <= 'z');
            name += QLatin1Char(isPlain ? letter : '_');
        }
    }
    else
    {
        name = QStringLiteral("partition-%1").arg(kind);
    }
    return name;
}

// ticket: at the start of the partition
[[nodiscard]] QList<QByteArray> GetTitleKeys(const NFileReader& disc, const QByteArray& ticket)
{
    constexpr quint64 KEY_START = 0x1BF;
    constexpr quint64 TITLE_START = 0x1DC;
    constexpr quint64 TITLE_SIZE = 8;
    constexpr quint64 COMMON_START = 0x1F1;
    NByteParser parser(ticket);
    parser.Seek(KEY_START);
    const QByteArray packedKey = parser.ReadBytes(KEY_SIZE);
    parser.Seek(TITLE_START);
    const QByteArray title = parser.ReadBytes(TITLE_SIZE);
    parser.Seek(COMMON_START);
    const int number = parser.ReadU8();
    // The common key of the console. Consoles in Korea have a second one.
    const QList<QByteArray> commonKeys = disc.GetKeys(number == 0 ? QStringLiteral("wii-common") : QStringLiteral("wii-common-%1").arg(number), KEY_SIZE);
    QList<QByteArray> keys;
    for(const QByteArray& common : commonKeys)
    {
        NBlockCipher::NBlock start{};
        std::ranges::copy(title, start.begin());
        std::array<NBlockCipher::NBlock, 1> block;
        std::ranges::copy(packedKey, block.front().begin());
        NAes(common).DecryptChain(block, start);
        keys.push_back(QByteArray(reinterpret_cast<const char*>(block.front().data()), KEY_SIZE));
    }
    return keys;
}

[[nodiscard]] std::vector<quint8> DecryptSector(const NFileReader& disc, const NAes& aes, quint64 offset)
{
    constexpr size_t CHAIN_START = 0x3D0; // in the encrypted hashes
    std::vector<NBlockCipher::NBlock> blocks(SECTOR_SIZE / NBlockCipher::BLOCK_SIZE);
    const size_t size = disc.ReadAt(offset, blocks.front().data(), SECTOR_SIZE);
    std::vector<quint8> data;
    if(size == SECTOR_SIZE)
    {
        NBlockCipher::NBlock previous = blocks[CHAIN_START / NBlockCipher::BLOCK_SIZE];
        const std::span<NBlockCipher::NBlock> dataBlocks = std::span(blocks).subspan(HASH_SIZE / NBlockCipher::BLOCK_SIZE);
        aes.DecryptChain(dataBlocks, previous);
        data.assign(dataBlocks.front().data(), dataBlocks.front().data() + DATA_SIZE);
    }
    return data;
}

// keys: one of them is right
[[nodiscard]] NFileReaderPtr Decrypt(const NFileReaderPtr& disc, const NExtent& place, const QList<QByteArray>& keys)
{
    constexpr quint64 MAGIC_START = 0x18;
    const quint64 sectorCount = place.size / SECTOR_SIZE;
    for(const QByteArray& key : keys)
    {
        const auto load = [disc, place, aes = std::make_shared<const NAes>(key)](quint64 index)
        {
            std::vector<quint8> block = DecryptSector(*disc, *aes, place.offset + index * SECTOR_SIZE);
            return block;
        };
        NFileReaderPtr data = NBlockImage::Open(disc, sectorCount * DATA_SIZE, DATA_SIZE, load);
        if(data->Peek(MAGIC_START, 4) == NDolphinImage::WII_MAGIC)
        {
            return data;
        }
    }
    ThrowWrongKey(QStringLiteral("wii-common"));
}

}

std::vector<NWiiDisc::NPartition> NWiiDisc::ReadPartitions(const NDolphinImage::NDisc& disc)
{
    constexpr quint64 TABLE_START = 0x40000;
    constexpr quint64 GROUP_COUNT = 4;
    constexpr quint64 ITEM_SIZE = 8;
    constexpr quint32 MAX_PARTITIONS = 256;
    constexpr quint64 HEADER_SIZE = 0x2C0;
    constexpr quint64 DATA_START = 0x2B8;
    constexpr quint64 FLAGS_START = 0x60;
    const NFileReader& file = *disc.data;
    const QByteArray flags = file.ReadBlock(FLAGS_START, 2); // Discs for developers can be without hashes and encryption.
    const bool isPlain = flags.at(0) != 0 && flags.at(1) != 0;
    std::vector<NPartition> partitions;
    QHash<QString, int> names;
    NByteParser groups(file.ReadBlock(TABLE_START, GROUP_COUNT * ITEM_SIZE));
    for(quint64 group = 0; group < GROUP_COUNT; group++)
    {
        const quint32 count = groups.ReadBe32();
        const quint64 tableStart = static_cast<quint64>(groups.ReadBe32()) << OFFSET_SHIFT;
        if(count > MAX_PARTITIONS)
        {
            ThrowDamaged();
        }
        NByteParser table(file.ReadBlock(tableStart, count * ITEM_SIZE));
        for(quint32 index = 0; index < count; index++)
        {
            const quint64 start = static_cast<quint64>(table.ReadBe32()) << OFFSET_SHIFT;
            const quint32 kind = table.ReadBe32();
            const QByteArray headerData = file.ReadBlock(start, HEADER_SIZE);
            NByteParser header(headerData);
            header.Seek(DATA_START);
            NExtent place;
            place.offset = start + (static_cast<quint64>(header.ReadBe32()) << OFFSET_SHIFT);
            place.size = static_cast<quint64>(header.ReadBe32()) << OFFSET_SHIFT;
            if(place.offset > file.GetSize())
            {
                ThrowDamaged();
            }
            place.size = std::min(place.size, file.GetSize() - place.offset); // cut images
            NPartition partition;
            partition.name = GetName(kind);
            const int number = ++names[partition.name];
            partition.name += number > 1 ? QStringLiteral("-%1").arg(number) : QString();
            const auto plain = disc.plainParts.find(place.offset);
            if(plain != disc.plainParts.end())
            {
                partition.data = plain->second;
            }
            else if(isPlain)
            {
                partition.data = std::make_shared<NFileReader>(disc.data, std::vector<NExtent>{ place });
            }
            else
            {
                partition.data = Decrypt(disc.data, place, GetTitleKeys(file, headerData));
            }
            partitions.push_back(std::move(partition));
        }
    }
    return partitions;
}

}
