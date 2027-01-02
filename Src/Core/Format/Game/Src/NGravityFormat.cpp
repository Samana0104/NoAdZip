#include "NGravityFormat.h"

#include <QtEndian>

#include "NFileSource.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NTripleDes.h"
#include "NUniquePaths.h"

namespace NoAdZip
{

namespace
{

constexpr quint8 MIXED_FLAG = 2; // the start and some later blocks are scrambled
constexpr quint8 START_FLAG = 4; // only the start
constexpr quint64 MAX_SIZE = 1024ULL * 1024 * 1024;

// Swaps the bytes of a block, and replaces the last one.
void Unshuffle(std::span<char> block)
{
    constexpr std::array<size_t, 8> ORDER{ 3, 4, 6, 0, 1, 2, 5, 7 };
    constexpr std::array<std::array<quint8, 2>, 7> PAIRS{ { { 0x00, 0x2B }, { 0x6C, 0x80 }, { 0x01, 0x68 }, { 0x48, 0x77 }, { 0x60, 0xFF }, { 0xB9, 0xC0 }, { 0xFE, 0xEB } } };
    std::array<char, ORDER.size()> old{};
    std::ranges::copy(block, old.begin());
    for(size_t index = 0; index < ORDER.size(); index++)
    {
        block[index] = old[ORDER[index]];
    }
    const quint8 last = static_cast<quint8>(block.back());
    for(const std::array<quint8, 2>& pair : PAIRS)
    {
        if(last == pair[0] || last == pair[1])
        {
            block.back() = static_cast<char>(last == pair[0] ? pair[1] : pair[0]);
        }
    }
}

// packedSize: how often blocks are scrambled depends on its number of digits
void Unscramble(QByteArray& data, quint8 flags, quint32 packedSize)
{
    constexpr qsizetype BLOCK_SIZE = 8;
    constexpr qsizetype START_BLOCKS = 20;
    constexpr qsizetype SHUFFLE_STEP = 7;
    const auto decode = [&data](qsizetype block)
    {
        char* const place = data.data() + block * BLOCK_SIZE;
        qToBigEndian(NTripleDes::RunOnce(qFromBigEndian<quint64>(place)), place);
    };
    const qsizetype count = data.size() / BLOCK_SIZE;
    for(qsizetype block = 0; block < std::min(count, START_BLOCKS); block++)
    {
        decode(block);
    }
    if((flags & MIXED_FLAG) == 0)
    {
        return;
    }
    const qsizetype digits = QByteArray::number(packedSize).size();
    const qsizetype step = digits < 3 ? 3 : digits < 5 ? digits + 1
                                        : digits < 7   ? digits + 9
                                                       : digits + 15;
    qsizetype plainBlocks = 0;
    for(qsizetype block = START_BLOCKS; block < count; block++)
    {
        if(block % step == 0)
        {
            decode(block);
            continue;
        }
        if(plainBlocks > 0 && plainBlocks % SHUFFLE_STEP == 0)
        {
            Unshuffle(std::span(data.data() + block * BLOCK_SIZE, static_cast<size_t>(BLOCK_SIZE)));
        }
        plainBlocks++;
    }
}

}

QStringList NGravityFormat::GetSuffixes() const
{
    return { QStringLiteral("grf"), QStringLiteral("gpf") };
}

bool NGravityFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, static_cast<size_t>(MAGIC.size())) == MAGIC;
    return isMatch;
}

NArchiveReaderPtr NGravityFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 LIST_POS = 30;
    constexpr quint64 ITEM_SIZE = 18;
    NByteParser head(file->ReadBlock(0, HEAD_SIZE));
    head.Seek(LIST_POS);
    const quint64 listPos = HEAD_SIZE + head.ReadLe32();
    const quint32 extra = head.ReadLe32();
    const quint32 count = head.ReadLe32() - extra - COUNT_EXTRA;
    const quint32 version = head.ReadLe32();
    if(version != VERSION)
    {
        ThrowUnsupported(QStringLiteral("GRF 0x%1").arg(version, 0, 16));
    }
    NByteParser sizes(file->ReadBlock(listPos, 2 * sizeof(quint32)));
    const quint32 packedSize = sizes.ReadLe32();
    const quint32 listSize = sizes.ReadLe32();
    NGamePack::CheckCount(count, ITEM_SIZE, listSize);
    const NSourcePtr packed = NGamePack::OpenZlib(std::make_unique<NFileSource>(file, listPos + 2 * sizeof(quint32), packedSize));
    NByteParser list(NGamePack::ReadAll(*packed, listSize));
    auto reader = std::make_unique<NPackedReader>();
    NUniquePaths paths;
    for(quint32 index = 0; index < count; index++)
    {
        const QString path = NGamePack::CleanPath(NNameDecoder::Decode(list.ReadCString()));
        const quint32 itemPacked = list.ReadLe32();
        const quint32 stored = list.ReadLe32();
        const quint64 size = list.ReadLe32();
        const quint8 flags = list.ReadU8();
        const quint64 offset = HEAD_SIZE + list.ReadLe32();
        if((flags & IS_FILE) == 0)
        {
            continue; // a folder, or a file that was deleted
        }
        if(offset > file->GetSize() || stored > file->GetSize() - offset || itemPacked > stored || size > MAX_SIZE)
        {
            ThrowDamaged();
        }
        NArchiveEntry entry;
        entry.path = paths.Make(path);
        entry.size = static_cast<qint64>(size);
        reader->AddFile(std::move(entry), size, std::nullopt, [file, offset, stored, itemPacked, size, flags]
                        {
                            NSourcePtr source;
                            if((flags & (MIXED_FLAG | START_FLAG)) != 0)
                            {
                                QByteArray data = file->ReadBlock(offset, stored);
                                Unscramble(data, flags, itemPacked);
                                source = std::make_unique<NMemorySource>(data.left(itemPacked));
                            }
                            else
                            {
                                source = std::make_unique<NFileSource>(file, offset, itemPacked);
                            }
                            source = itemPacked == size ? std::move(source) : NGamePack::OpenZlib(std::move(source));
                            return source;
                        });
    }
    return reader;
}

}
