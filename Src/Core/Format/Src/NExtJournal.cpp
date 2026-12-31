#include "NExtJournal.h"

#include <QtEndian>

#include "NArchiveError.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC = 0xC03B3998;
constexpr quint32 HEADER_SIZE = 12;

constexpr quint32 REVOKES = 0x1;
constexpr quint32 LONG_BLOCKS = 0x2;
constexpr quint32 CHECKSUM_2 = 0x8;
constexpr quint32 CHECKSUM_3 = 0x10;

enum class NBlockKind : quint32
{
    DESCRIPTOR = 1,
    COMMIT = 2,
    REVOKE = 5,
};

struct NChange
{
    quint64 target; // block in the file system
    quint64 source; // block in the file system that holds the new data
    quint32 number; // of the transaction
    bool isEscaped; // the data starts with MAGIC, which the journal replaced with zeros
};

class NReplay final
{
public:
    NReplay(const NFileReaderPtr& file, const std::vector<quint64>& journalBlocks, quint64 blockSize)
        : file(file)
        , journalBlocks(journalBlocks)
        , blockSize(blockSize)
    {
    }

    NFileReaderPtr Run()
    {
        if(this->journalBlocks.empty())
        {
            ThrowDamaged();
        }
        const QByteArray super = ReadLog(0);
        this->last = GetNumber(super, 16);
        this->first = GetNumber(super, 20);
        const quint32 firstNumber = GetNumber(super, 24);
        const quint32 start = GetNumber(super, 28);
        this->features = GetNumber(super, 40);
        if(GetNumber(super, 0) != MAGIC || GetNumber(super, 12) != this->blockSize || this->last > this->journalBlocks.size())
        {
            ThrowDamaged();
        }
        if(start == 0)
        {
            return this->file; // empty
        }
        if(this->features & ~(REVOKES | LONG_BLOCKS | CHECKSUM_2 | CHECKSUM_3))
        {
            ThrowUnsupported(QStringLiteral("EXT journal"));
        }
        if(this->first == 0 || start < this->first || start >= this->last)
        {
            ThrowDamaged();
        }
        ReadTransactions(start, firstNumber);
        NFileReaderPtr replayed = MakeView();
        return replayed;
    }

private:
    [[nodiscard]] static quint32 GetNumber(const QByteArray& block, quint64 offset)
    {
        const quint32 number = qFromBigEndian<quint32>(block.constData() + offset);
        return number;
    }

    [[nodiscard]] QByteArray ReadLog(quint32 position) const
    {
        const QByteArray block = this->file->ReadBlock(this->journalBlocks[position] * this->blockSize, this->blockSize);
        return block;
    }

    [[nodiscard]] quint32 GetNext(quint32 position) const
    {
        return position + 1 < this->last ? position + 1 : this->first; // the log is a ring
    }

    // A transaction counts only with its commit block. The log ends at the first block that does not continue it.
    void ReadTransactions(quint32 position, quint32 number)
    {
        std::vector<NChange> pending;
        std::vector<quint64> pendingRevokes;
        quint64 left = this->last - this->first;
        while(left > 0)
        {
            const QByteArray block = ReadLog(position);
            if(GetNumber(block, 0) != MAGIC || GetNumber(block, 8) != number)
            {
                break;
            }
            position = GetNext(position);
            left--;
            switch(static_cast<NBlockKind>(GetNumber(block, 4)))
            {
            case NBlockKind::DESCRIPTOR:
                ReadDescriptor(block, number, position, left, pending);
                break;
            case NBlockKind::REVOKE:
                ReadRevokes(block, pendingRevokes);
                break;
            case NBlockKind::COMMIT:
                this->changes.insert(this->changes.end(), pending.begin(), pending.end());
                for(const quint64 revoked : pendingRevokes)
                {
                    this->revokes[revoked] = number;
                }
                pending.clear();
                pendingRevokes.clear();
                number++;
                break;
            default:
                return;
            }
        }
    }

    // Lists the blocks that follow it in the log.
    void ReadDescriptor(const QByteArray& block, quint32 number, quint32& position, quint64& left, std::vector<NChange>& pending) const
    {
        constexpr quint32 ESCAPED = 0x1;
        constexpr quint32 SAME_UUID = 0x2;
        constexpr quint32 LAST_TAG = 0x8;
        constexpr quint64 UUID_SIZE = 16;
        const bool isVersion3 = (this->features & CHECKSUM_3) != 0;
        const bool isLong = (this->features & LONG_BLOCKS) != 0;
        const quint64 tagSize = isVersion3 ? 16 : 8 + (isLong ? 4 : 0) + ((this->features & CHECKSUM_2) ? 2 : 0);
        const quint64 end = this->blockSize - ((this->features & (CHECKSUM_2 | CHECKSUM_3)) ? sizeof(quint32) : 0);
        quint32 flags = 0;
        for(quint64 offset = HEADER_SIZE; offset + tagSize <= end && !(flags & LAST_TAG);)
        {
            if(left == 0)
            {
                ThrowDamaged();
            }
            // Version 3 has 32 bits of flags, the others 16 bits of checksum and 16 bits of flags.
            flags = GetNumber(block, offset + 4) & 0xFFFF;
            quint64 target = GetNumber(block, offset);
            if(isLong)
            {
                target |= quint64{ GetNumber(block, offset + 8) } << 32;
            }
            pending.push_back({ target, this->journalBlocks[position], number, (flags & ESCAPED) != 0 });
            position = GetNext(position);
            left--;
            offset += tagSize + ((flags & SAME_UUID) ? 0 : UUID_SIZE);
        }
    }

    // Lists blocks that were freed. Older changes of them must not overwrite what is there now.
    void ReadRevokes(const QByteArray& block, std::vector<quint64>& pendingRevokes) const
    {
        const quint64 size = (this->features & LONG_BLOCKS) ? sizeof(quint64) : sizeof(quint32);
        const quint64 end = GetNumber(block, HEADER_SIZE);
        if(end > this->blockSize)
        {
            ThrowDamaged();
        }
        for(quint64 offset = HEADER_SIZE + sizeof(quint32); offset + size <= end; offset += size)
        {
            pendingRevokes.push_back(size == sizeof(quint64) ? qFromBigEndian<quint64>(block.constData() + offset) : GetNumber(block, offset));
        }
    }

    [[nodiscard]] NFileReaderPtr MakeView() const
    {
        const quint64 blockCount = this->file->GetSize() / this->blockSize;
        std::map<quint64, NChange> newest;
        for(const NChange& change : this->changes)
        {
            const auto revoke = this->revokes.find(change.target);
            // The numbers can wrap around.
            const bool isRevoked = revoke != this->revokes.end() && static_cast<qint32>(revoke->second - change.number) >= 0;
            if(change.target >= blockCount)
            {
                ThrowDamaged();
            }
            if(!isRevoked)
            {
                newest.insert_or_assign(change.target, change);
            }
        }

        std::vector<NExtent> extents;
        quint64 position = 0;
        for(const auto& [target, change] : newest)
        {
            extents.push_back({ position, target * this->blockSize - position });
            quint64 source = change.source * this->blockSize;
            position = (target + 1) * this->blockSize;
            quint64 size = this->blockSize;
            if(change.isEscaped)
            {
                // The journal itself starts with the missing bytes.
                extents.push_back({ this->journalBlocks.front() * this->blockSize, sizeof(MAGIC) });
                source += sizeof(MAGIC);
                size -= sizeof(MAGIC);
            }
            extents.push_back({ source, size });
        }
        extents.push_back({ position, this->file->GetSize() - position });
        std::erase_if(extents, [](const NExtent& extent)
                      {
                          return extent.size == 0;
                      });
        NFileReaderPtr view = std::make_shared<NFileReader>(this->file, extents);
        return view;
    }

    const NFileReaderPtr& file;
    const std::vector<quint64>& journalBlocks;
    quint64 blockSize = 0;
    quint32 first = 0;
    quint32 last = 0;
    quint32 features = 0;
    std::vector<NChange> changes;       // of finished transactions, from old to new
    std::map<quint64, quint32> revokes; // block → the last transaction that revoked it
};

}

NFileReaderPtr NExtJournal::Replay(const NFileReaderPtr& file, const std::vector<quint64>& journalBlocks, quint64 blockSize)
{
    NFileReaderPtr replayed = NReplay(file, journalBlocks, blockSize).Run();
    return replayed;
}

}
