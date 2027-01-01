#include "NUfsVolume.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NNameDecoder.h"
#include "NUnixMode.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 SUPER_SIZE = 1376;
constexpr quint64 MAGIC_PLACE = 1372;
constexpr quint32 MAGIC_1 = 0x00011954;
constexpr quint32 MAGIC_2 = 0x19540119;
constexpr quint64 ROOT = 2;
constexpr quint64 DIRECT_COUNT = 12;
constexpr int LEVELS = 3;
constexpr quint64 MAX_DIRECTORY = 1ULL << 30;
constexpr size_t MAX_RUNS = 50'000'000;

}

std::optional<NUfsVolume::NSuper> NUfsVolume::FindSuper(const NFileReader& file)
{
    constexpr std::array<quint64, 4> PLACES{ 8192, 65536, 0, 262144 };
    for(const quint64 place : PLACES)
    {
        const QByteArray bytes = file.Peek(place + MAGIC_PLACE, sizeof(quint32));
        if(bytes.size() < static_cast<qsizetype>(sizeof(quint32)))
        {
            continue;
        }
        const quint32 little = qFromLittleEndian<quint32>(bytes.constData());
        const quint32 big = qFromBigEndian<quint32>(bytes.constData());
        if(little == MAGIC_1 || little == MAGIC_2)
        {
            return NSuper{ place, false, little == MAGIC_2 };
        }
        if(big == MAGIC_1 || big == MAGIC_2)
        {
            return NSuper{ place, true, big == MAGIC_2 };
        }
    }
    return std::nullopt;
}

NUfsVolume::NUfsVolume(NFileReaderPtr newFile)
    : file(std::move(newFile))
{
    constexpr quint32 MIN_BLOCK = 4096;
    constexpr quint32 MAX_BLOCK = 65536;
    constexpr quint32 MIN_FRAGMENT = 512;
    constexpr quint32 MAX_FRAGMENTS = 8;
    constexpr qint32 NEW_INODES = 2;
    const std::optional<NSuper> found = FindSuper(*this->file);
    if(!found)
    {
        ThrowDamaged();
    }
    this->super = *found;
    const QByteArray data = this->file->ReadBlock(this->super.offset, SUPER_SIZE);
    this->inodeStart = Read32(data, 16);
    this->groupStep = this->super.isVersion2 ? 0 : Read32(data, 24);
    this->groupMask = Read32(data, 28);
    this->groupCount = Read32(data, 44);
    this->blockSize = Read32(data, 48);
    this->fragmentSize = Read32(data, 52);
    this->groupInodes = Read32(data, 184);
    this->groupFragments = Read32(data, 188);
    this->maxShortLink = Read32(data, 1320);
    this->hasShortNames = this->super.isVersion2 || static_cast<qint32>(Read32(data, 1324)) >= NEW_INODES;
    const bool isValid = std::has_single_bit(this->blockSize) && this->blockSize >= MIN_BLOCK && this->blockSize <= MAX_BLOCK && std::has_single_bit(this->fragmentSize) && this->fragmentSize >= MIN_FRAGMENT && this->fragmentSize <= this->blockSize && this->blockSize / this->fragmentSize <= MAX_FRAGMENTS && this->groupCount > 0 && this->groupInodes > 0 && this->groupFragments > 0;
    if(!isValid)
    {
        ThrowDamaged();
    }
}

bool NUfsVolume::IsMatch(const NFileReader& file)
{
    const bool isMatch = FindSuper(file).has_value();
    return isMatch;
}

quint32 NUfsVolume::Read32(const QByteArray& data, quint64 position) const
{
    const char* const place = data.constData() + position;
    return this->super.isBigEndian ? qFromBigEndian<quint32>(place) : qFromLittleEndian<quint32>(place);
}

quint64 NUfsVolume::Read64(const QByteArray& data, quint64 position) const
{
    const char* const place = data.constData() + position;
    return this->super.isBigEndian ? qFromBigEndian<quint64>(place) : qFromLittleEndian<quint64>(place);
}

quint64 NUfsVolume::ReadAddress(const QByteArray& data, quint64 index) const
{
    return this->super.isVersion2 ? Read64(data, index * sizeof(quint64)) : Read32(data, index * sizeof(quint32));
}

quint64 NUfsVolume::GetRoot() const
{
    return ROOT;
}

NUfsVolume::NInode NUfsVolume::ReadInode(quint64 number) const
{
    constexpr quint64 SIZE_1 = 128;
    constexpr quint64 SIZE_2 = 256;
    constexpr quint64 ADDRESSES_1 = 40;
    constexpr quint64 ADDRESSES_2 = 112;
    constexpr quint64 ADDRESS_COUNT = DIRECT_COUNT + LEVELS;
    const quint64 group = number / this->groupInodes;
    if(group >= this->groupCount)
    {
        ThrowDamaged();
    }
    const bool isVersion2 = this->super.isVersion2;
    const quint64 inodeSize = isVersion2 ? SIZE_2 : SIZE_1;
    const quint64 start = group * this->groupFragments + this->groupStep * (group & ~quint64{ this->groupMask }) + this->inodeStart;
    const QByteArray data = this->file->ReadBlock(start * this->fragmentSize + number % this->groupInodes * inodeSize, inodeSize);
    const quint32 head = Read32(data, 0); // two numbers with 16 bits
    NInode inode;
    inode.mode = this->super.isBigEndian ? head >> 16 : head & 0xFFFF;
    inode.linkCount = this->super.isBigEndian ? head & 0xFFFF : head >> 16;
    inode.size = Read64(data, isVersion2 ? 16 : 8);
    inode.seconds = isVersion2 ? static_cast<qint64>(Read64(data, 40)) : static_cast<qint32>(Read32(data, 24));
    inode.addresses = data.sliced(static_cast<qsizetype>(isVersion2 ? ADDRESSES_2 : ADDRESSES_1), static_cast<qsizetype>(ADDRESS_COUNT * (isVersion2 ? sizeof(quint64) : sizeof(quint32))));
    return inode;
}

std::optional<NVolume::NNode> NUfsVolume::ReadNode(quint64 id)
{
    const NInode inode = ReadInode(id);
    std::optional<NNode> node = MakeNode(inode.mode, inode.size, inode.seconds, inode.linkCount);
    if(node && node->entry.isLinkData && inode.size < this->maxShortLink && inode.size <= static_cast<quint64>(inode.addresses.size()))
    {
        node->entry.linkTarget = NNameDecoder::Decode(inode.addresses.left(static_cast<qsizetype>(inode.size)));
        node->entry.isLinkData = false;
        node->entry.size = 0;
        node->hasData = false;
    }
    return node;
}

std::vector<NVolume::NName> NUfsVolume::ReadNames(quint64 id)
{
    constexpr quint64 HEADER_SIZE = 8;
    constexpr quint64 ALIGNMENT = 4;
    const NInode inode = ReadInode(id);
    if(!NUnixMode(inode.mode).IsDirectory() || inode.size > MAX_DIRECTORY)
    {
        ThrowDamaged();
    }
    const QByteArray data = NRunSource::ReadAll(this->file, ReadRuns(inode), MAX_DIRECTORY);
    std::vector<NName> names;
    NByteParser parser(data);
    quint64 position = 0;
    while(position + HEADER_SIZE <= static_cast<quint64>(data.size()))
    {
        const quint32 child = Read32(data, position);
        parser.Seek(position + sizeof(quint32));
        const quint16 size = this->super.isBigEndian ? parser.ReadBe16() : parser.ReadLe16();
        quint16 nameSize = 0;
        if(this->hasShortNames)
        {
            parser.Skip(1);
            nameSize = parser.ReadU8();
        }
        else
        {
            nameSize = this->super.isBigEndian ? parser.ReadBe16() : parser.ReadLe16();
        }
        if(size < HEADER_SIZE || size % ALIGNMENT != 0 || nameSize > size - HEADER_SIZE)
        {
            ThrowDamaged();
        }
        if(child != 0)
        {
            names.push_back({ child, NNameDecoder::Decode(parser.ReadBytes(nameSize)) });
        }
        position += size;
    }
    return names;
}

NSourcePtr NUfsVolume::OpenData(quint64 id) const
{
    NSourcePtr source = std::make_unique<NRunSource>(this->file, ReadRuns(ReadInode(id)));
    return source;
}

std::vector<NDataRun> NUfsVolume::ReadRuns(const NInode& inode) const
{
    std::vector<NDataRun> runs;
    quint64 left = inode.size;
    for(quint64 index = 0; index < DIRECT_COUNT && left > 0; index++)
    {
        AddRun(runs, left, ReadAddress(inode.addresses, index), this->blockSize);
    }
    for(int level = 0; level < LEVELS && left > 0; level++)
    {
        AddBlocks(runs, left, ReadAddress(inode.addresses, DIRECT_COUNT + static_cast<quint64>(level)), level);
    }
    if(left > 0)
    {
        ThrowDamaged();
    }
    return runs;
}

void NUfsVolume::AddBlocks(std::vector<NDataRun>& runs, quint64& left, quint64 address, int level) const
{
    const quint64 count = this->blockSize / (this->super.isVersion2 ? sizeof(quint64) : sizeof(quint32));
    if(address == 0)
    {
        quint64 span = this->blockSize * count;
        for(int index = 0; index < level; index++)
        {
            span *= count;
        }
        AddRun(runs, left, 0, span);
        return;
    }
    const QByteArray table = this->file->ReadBlock(address * this->fragmentSize, this->blockSize);
    for(quint64 index = 0; index < count && left > 0; index++)
    {
        const quint64 child = ReadAddress(table, index);
        if(level == 0)
        {
            AddRun(runs, left, child, this->blockSize);
        }
        else
        {
            AddBlocks(runs, left, child, level - 1);
        }
    }
}

// An address of 0 is a hole.
void NUfsVolume::AddRun(std::vector<NDataRun>& runs, quint64& left, quint64 address, quint64 size) const
{
    const quint64 used = std::min(left, size);
    const quint64 offset = address * this->fragmentSize;
    left -= used;
    if(address > this->file->GetSize() / this->fragmentSize || runs.size() > MAX_RUNS)
    {
        ThrowDamaged();
    }
    if(!runs.empty())
    {
        NDataRun& last = runs.back();
        if(address == 0 ? !last.offset : last.offset && *last.offset + last.size == offset)
        {
            last.size += used;
            return;
        }
    }
    runs.push_back({ address == 0 ? std::nullopt : std::optional(offset), used });
}

}
