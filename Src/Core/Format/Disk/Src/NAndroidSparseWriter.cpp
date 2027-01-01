#include "NAndroidSparseWriter.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NDiskLayout.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 BLOCK_SIZE = 4096;

enum class NChunkKind : quint16
{
    RAW = 0xCAC1,
    FILL = 0xCAC2, // one number, again and again
    SKIP = 0xCAC3  // zeros
};

// Joins blocks of the same kind to chunks.
class NSparseWriter final
{
public:
    explicit NSparseWriter(NFileWriter& out)
        : out(out)
    {
    }

    void Add(std::span<const quint8> block)
    {
        const quint32 value = qFromLittleEndian<quint32>(block.data());
        const bool isSame = std::memcmp(block.data(), block.data() + sizeof(quint32), block.size() - sizeof(quint32)) == 0;
        const NChunkKind newKind = !isSame ? NChunkKind::RAW : value == 0 ? NChunkKind::SKIP
                                                                          : NChunkKind::FILL;
        if(this->count > 0 && (newKind != this->kind || value != this->fill) && !(newKind == this->kind && newKind == NChunkKind::RAW))
        {
            Finish();
        }
        if(this->count == 0)
        {
            this->kind = newKind;
            this->fill = value;
            this->start = this->out.GetPos();
            this->out.Write(MakeHeader());
            if(newKind == NChunkKind::FILL)
            {
                NByteBuilder number;
                number.AddLe(value);
                this->out.Write(number.GetBytes());
            }
        }
        if(newKind == NChunkKind::RAW)
        {
            this->out.Write(block);
        }
        this->count++;
    }

    void Finish()
    {
        if(this->count > 0)
        {
            this->out.WriteAt(this->start, MakeHeader());
            this->count = 0;
            this->chunkCount++;
        }
    }

    [[nodiscard]] quint32 GetChunkCount() const
    {
        return this->chunkCount;
    }

private:
    [[nodiscard]] std::vector<quint8> MakeHeader() const
    {
        const quint64 size = this->out.GetPos() - this->start;
        if(size > std::numeric_limits<quint32>::max())
        {
            throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
        }
        NByteBuilder header;
        header.AddLe(static_cast<quint16>(this->kind));
        header.AddLe(quint16{ 0 });
        header.AddLe(this->count);
        header.AddLe(static_cast<quint32>(size));
        return header.GetBytes();
    }

    NFileWriter& out;
    NChunkKind kind = NChunkKind::RAW;
    quint32 fill = 0;
    quint32 count = 0; // of blocks
    quint64 start = 0;
    quint32 chunkCount = 0;
};

}

QStringList NAndroidSparseWriter::GetSuffixes() const
{
    return { QStringLiteral("simg"), QStringLiteral("sparse") };
}

QList<NPackSlot> NAndroidSparseWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NDiskLayout::GetSlots();
    return places;
}

bool NAndroidSparseWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NAndroidSparseWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint32 MAGIC = 0xED26FF3A;
    constexpr quint16 HEADER_SIZE = 28;
    constexpr quint16 CHUNK_HEADER_SIZE = 12;
    constexpr quint32 MAX_CHUNK_BLOCKS = 64 * 1024; // devices load one chunk at a time
    NPackLayout disk = NDiskLayout::Make(job, NDiskTable::NONE, false);
    disk.Align(BLOCK_SIZE);
    out.Write(std::vector<quint8>(HEADER_SIZE));
    NSparseWriter chunks(out);
    std::vector<quint8> block(BLOCK_SIZE);
    const NSourcePtr source = disk.Open(input);
    const quint64 blockCount = disk.GetSize() / BLOCK_SIZE;
    for(quint64 index = 0; index < blockCount; index++)
    {
        source->ReadExact(block.data(), block.size());
        if(index % MAX_CHUNK_BLOCKS == 0)
        {
            chunks.Finish();
        }
        chunks.Add(block);
    }
    chunks.Finish();
    if(blockCount > std::numeric_limits<quint32>::max())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    NByteBuilder header;
    header.AddLe(MAGIC);
    header.AddLe(quint16{ 1 }); // version
    header.AddLe(quint16{ 0 });
    header.AddLe(HEADER_SIZE);
    header.AddLe(CHUNK_HEADER_SIZE);
    header.AddLe(BLOCK_SIZE);
    header.AddLe(static_cast<quint32>(blockCount));
    header.AddLe(chunks.GetChunkCount());
    header.AddLe(quint32{ 0 }); // no checksum
    out.WriteAt(0, header.GetBytes());
}

}
