#include "NAmigaVolume.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NFuzzMode.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype WORD = 4;
constexpr qsizetype TABLE_POS = 24;
constexpr qsizetype SIZE_POS = 324;
constexpr qsizetype TIME_POS = 420;
constexpr qsizetype NAME_POS = 432;
constexpr qsizetype LONG_TIME_POS = 452;
constexpr qsizetype LONG_NAME_POS = 328;
constexpr qsizetype LINK_POS = 468;
constexpr qsizetype NEXT_POS = 496; // with the same hash
constexpr qsizetype MORE_POS = 504;
constexpr qsizetype KIND_POS = 508;
constexpr quint32 TYPE_HEADER = 2;
constexpr quint32 TYPE_LIST = 16;
constexpr qint32 KIND_ROOT = 1;
constexpr qint32 KIND_FOLDER = 2;
constexpr qint32 KIND_SOFT_LINK = 3;
constexpr qint32 KIND_FOLDER_LINK = 4;
constexpr qint32 KIND_FILE = -3;
constexpr qint32 KIND_FILE_LINK = -4;

[[nodiscard]] quint32 GetWord(const QByteArray& block, const qsizetype pos)
{
    return qFromBigEndian<quint32>(block.constData() + pos);
}

[[nodiscard]] qint32 GetKind(const QByteArray& block)
{
    return static_cast<qint32>(GetWord(block, KIND_POS));
}

// All words of a block make 0.
[[nodiscard]] bool HasGoodSum(const QByteArray& block)
{
    quint32 sum = 0;
    for(qsizetype pos = 0; pos < block.size(); pos += WORD)
    {
        sum += GetWord(block, pos);
    }
    return sum == 0 || IS_FUZZING;
}

[[nodiscard]] QString DecodeName(const QByteArray& name)
{
    return QString::fromLatin1(name).replace(QLatin1Char('/'), QLatin1Char('_'));
}

// Two systems use the same number. The newer one has the names where the comments of the other one are.
[[nodiscard]] bool HasLongName(const QByteArray& header)
{
    constexpr quint8 MAX_NAME = 30;
    const quint8 size = static_cast<quint8>(header[NAME_POS]);
    const bool isShort = size > 0 && size <= MAX_NAME && std::ranges::none_of(header.sliced(NAME_POS + 1, size), [](const char letter)
                                                                              {
                                                                                  return static_cast<quint8>(letter) < 0x20;
                                                                              });
    return !isShort;
}

// The block in the middle, after the two blocks for booting
[[nodiscard]] quint64 FindRoot(const NFileReader& file)
{
    return (file.GetSize() / NAmigaVolume::BLOCK_SIZE + 1) / 2;
}

}

NAmigaVolume::NAmigaVolume(NFileReaderPtr newFile)
    : file(std::move(newFile))
    , rootBlock(FindRoot(*this->file))
{
    constexpr int IS_FAST = 1;
    constexpr int LONG_NAMES = 6;
    const QByteArray boot = this->file->Peek(0, WORD);
    if(boot.startsWith("DOS"))
    {
        this->isFast = (boot[WORD - 1] & IS_FAST) != 0;
        this->hasLongNames = boot[WORD - 1] >= LONG_NAMES;
    }
}

bool NAmigaVolume::IsMatch(const NFileReader& file)
{
    constexpr quint64 FLOPPY_SIZE = 1760 * BLOCK_SIZE;
    constexpr char LAST_KIND = 7;
    const QByteArray boot = file.Peek(0, WORD);
    const bool isNamed = boot.size() == WORD && boot.startsWith("DOS") && boot[WORD - 1] >= 0 && boot[WORD - 1] <= LAST_KIND;
    bool isMatch = isNamed || file.GetSize() == FLOPPY_SIZE; // Disks with their own start can still hold files.
    if(isMatch)
    {
        const QByteArray root = file.Peek(FindRoot(file) * BLOCK_SIZE, BLOCK_SIZE);
        isMatch = root.size() == static_cast<qsizetype>(BLOCK_SIZE) && GetWord(root, 0) == TYPE_HEADER && GetKind(root) == KIND_ROOT && HasGoodSum(root);
    }
    return isMatch;
}

quint32 NAmigaVolume::GetHash(const QByteArray& name, const bool isInternational)
{
    constexpr quint32 FACTOR = 13;
    constexpr quint32 MASK = 0x7FF;
    quint32 hash = static_cast<quint32>(name.size());
    for(const char letter : name)
    {
        const quint8 byte = static_cast<quint8>(letter);
        const bool isSmall = (byte >= 'a' && byte <= 'z') || (isInternational && byte >= 0xE0 && byte != 0xF7 && byte != 0xFF);
        hash = (hash * FACTOR + (isSmall ? byte - 0x20U : byte)) & MASK;
    }
    return hash % static_cast<quint32>(TABLE_ITEMS);
}

QDateTime NAmigaVolume::GetFirstDay()
{
    constexpr int FIRST_YEAR = 1978;
    return QDateTime(QDate(FIRST_YEAR, 1, 1), QTime(0, 0));
}

quint64 NAmigaVolume::GetRoot() const
{
    return this->rootBlock;
}

std::optional<NVolume::NNode> NAmigaVolume::ReadNode(const quint64 id)
{
    constexpr int TICKS = 50; // in a second
    constexpr qsizetype TARGET_SIZE = 288;
    constexpr quint32 MINUTES = 24 * 60;
    if(id == this->rootBlock)
    {
        NNode root;
        root.entry.isDirectory = true;
        return root;
    }
    const QByteArray header = ReadHeader(id);
    const qint32 kind = GetKind(header);
    NNode node;
    node.entry.isDirectory = kind == KIND_FOLDER;
    node.hasData = kind == KIND_FILE || kind == KIND_FILE_LINK;
    if(kind == KIND_SOFT_LINK)
    {
        QByteArray target = header.sliced(TABLE_POS, TARGET_SIZE);
        target.truncate(std::max<qsizetype>(target.indexOf('\0'), 0));
        node.entry.linkTarget = QString::fromLatin1(target);
    }
    else if(node.hasData)
    {
        node.entry.size = GetWord(FollowLinks(header), SIZE_POS);
    }
    else if(!node.entry.isDirectory)
    {
        return std::nullopt; // a second name for a folder
    }
    const qsizetype timePos = this->hasLongNames && HasLongName(header) ? LONG_TIME_POS : TIME_POS;
    const quint32 days = GetWord(header, timePos);
    const quint32 minutes = GetWord(header, timePos + WORD);
    const quint32 ticks = GetWord(header, timePos + 2 * WORD);
    constexpr quint32 MAX_DAYS = 200000;
    if(days > 0 && days < MAX_DAYS && minutes < MINUTES && ticks < 60 * TICKS)
    {
        const QDateTime first = GetFirstDay();
        node.entry.modified = QDateTime(first.date().addDays(days), QTime(static_cast<int>(minutes / 60), static_cast<int>(minutes % 60), static_cast<int>(ticks / TICKS)));
    }
    return node;
}

std::vector<NVolume::NName> NAmigaVolume::ReadNames(const quint64 id)
{
    const QByteArray folder = this->file->ReadBlock(id * BLOCK_SIZE, BLOCK_SIZE);
    const quint64 blockCount = this->file->GetSize() / BLOCK_SIZE;
    std::vector<NName> names;
    for(qsizetype index = 0; index < static_cast<qsizetype>(TABLE_ITEMS); index++)
    {
        quint32 block = GetWord(folder, TABLE_POS + index * WORD);
        while(block != 0)
        {
            if(names.size() >= blockCount)
            {
                ThrowDamaged(); // a loop
            }
            const QByteArray header = ReadHeader(block);
            names.push_back({ block, DecodeName(ReadName(header)) });
            block = GetWord(header, NEXT_POS);
        }
    }
    return names;
}

NSourcePtr NAmigaVolume::OpenData(const quint64 id) const
{
    constexpr quint64 OLD_HEADER_SIZE = BLOCK_SIZE - OLD_DATA_SIZE;
    const quint64 blockData = this->isFast ? BLOCK_SIZE : OLD_DATA_SIZE;
    QByteArray list = FollowLinks(ReadHeader(id));
    quint64 left = GetWord(list, SIZE_POS);
    std::vector<NDataRun> runs;
    for(quint64 listCount = 0; left > 0; listCount++)
    {
        // The list of the blocks goes from its end to its start.
        for(qsizetype index = static_cast<qsizetype>(TABLE_ITEMS) - 1; index >= 0 && left > 0; index--)
        {
            const quint64 block = GetWord(list, TABLE_POS + index * WORD);
            if(block == 0 || (block + 1) * BLOCK_SIZE > this->file->GetSize())
            {
                ThrowDamaged();
            }
            const quint64 offset = block * BLOCK_SIZE + (this->isFast ? 0 : OLD_HEADER_SIZE);
            const quint64 size = std::min(left, blockData);
            if(!runs.empty() && *runs.back().offset + runs.back().size == offset)
            {
                runs.back().size += size;
            }
            else
            {
                runs.push_back({ offset, size });
            }
            left -= size;
        }
        if(left > 0)
        {
            const quint32 more = GetWord(list, MORE_POS);
            if(more == 0 || listCount * TABLE_ITEMS * BLOCK_SIZE > this->file->GetSize())
            {
                ThrowDamaged();
            }
            list = this->file->ReadBlock(more * BLOCK_SIZE, BLOCK_SIZE);
            if(GetWord(list, 0) != TYPE_LIST || !HasGoodSum(list))
            {
                ThrowDamaged();
            }
        }
    }
    NSourcePtr source = std::make_unique<NRunSource>(this->file, std::move(runs));
    return source;
}

QByteArray NAmigaVolume::ReadHeader(const quint64 block) const
{
    QByteArray header = this->file->ReadBlock(block * BLOCK_SIZE, BLOCK_SIZE);
    if(GetWord(header, 0) != TYPE_HEADER || !HasGoodSum(header))
    {
        ThrowDamaged();
    }
    return header;
}

QByteArray NAmigaVolume::ReadName(const QByteArray& header) const
{
    constexpr quint8 MAX_LONG_NAME = 107;
    constexpr quint8 MAX_NAME = 30;
    const bool isLong = this->hasLongNames && HasLongName(header);
    const qsizetype pos = isLong ? LONG_NAME_POS : NAME_POS;
    const quint8 size = std::min(static_cast<quint8>(header[pos]), isLong ? MAX_LONG_NAME : MAX_NAME);
    return header.sliced(pos + 1, size);
}

QByteArray NAmigaVolume::FollowLinks(QByteArray header) const
{
    constexpr int MAX_LINKS = 32;
    for(int count = 0; GetKind(header) == KIND_FILE_LINK; count++)
    {
        if(count == MAX_LINKS)
        {
            ThrowDamaged();
        }
        header = ReadHeader(GetWord(header, LINK_POS));
    }
    if(GetKind(header) != KIND_FILE)
    {
        ThrowDamaged();
    }
    return header;
}

}
