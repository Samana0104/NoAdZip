#include "NUpdateFormat.h"

#include <QCryptographicHash>

#include "NFileSource.h"
#include "NFuzzMode.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NProtoReader.h"
#include "NStreamPacker.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC{ "CrAU" };

// How a piece is made. An update for one certain version also has pieces that change the old partition.
enum class NMethod : quint32
{
    STORED = 0,
    BZIP2 = 1,
    ZEROS = 6,
    DISCARDED = 7,
    XZ = 8,
    ZSTD = 14
};

struct NPiece
{
    NMethod method = NMethod::STORED;
    NExtent packed;
    QByteArray hash;  // SHA-256 of the packed data
    quint64 size = 0; // unpacked
};

// A part of a piece in the image
struct NRange
{
    quint64 start = 0;
    quint64 size = 0;
    quint64 offset = 0; // in the unpacked piece
    size_t piece = 0;
};

struct NImage
{
    QString name;
    quint64 size = 0;
    QByteArray hash;
    std::vector<NPiece> pieces;
    std::vector<NRange> ranges; // in the order of the image
};

using NImagePtr = std::shared_ptr<const NImage>;

// The image from start to end
class NImageSource final : public NByteSource
{
public:
    NImageSource(NFileReaderPtr file, NImagePtr image)
        : file(std::move(file))
        , image(std::move(image))
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const std::vector<NRange>& ranges = this->image->ranges;
        while(this->next < ranges.size() && this->position >= ranges[this->next].start + ranges[this->next].size)
        {
            this->next++;
        }
        const quint64 left = this->image->size - std::min(this->position, this->image->size);
        size_t count = static_cast<size_t>(std::min<quint64>(size, left));
        if(this->next == ranges.size() || this->position < ranges[this->next].start)
        {
            const quint64 gap = this->next == ranges.size() ? left : ranges[this->next].start - this->position;
            count = static_cast<size_t>(std::min<quint64>(count, gap));
            std::fill_n(out, count, quint8{ 0 });
        }
        else if(count > 0)
        {
            const NRange& range = ranges[this->next];
            const quint64 inside = this->position - range.start;
            Load(range.piece);
            count = static_cast<size_t>(std::min<quint64>(count, range.size - inside));
            const quint64 from = range.offset + inside;
            const quint64 there = std::min<quint64>(count, static_cast<quint64>(this->data.size()) - std::min(from, static_cast<quint64>(this->data.size())));
            std::copy_n(this->data.constData() + from * (there > 0 ? 1 : 0), there, out);
            std::fill(out + there, out + count, quint8{ 0 }); // the last block can be cut off
        }
        this->position += count;
        return count;
    }

private:
    void Load(size_t index)
    {
        if(this->loaded == index)
        {
            return;
        }
        const NPiece& piece = this->image->pieces[index];
        this->data.clear();
        if(piece.method != NMethod::ZEROS && piece.method != NMethod::DISCARDED)
        {
            QByteArray packed = this->file->ReadBlock(piece.packed.offset, piece.packed.size);
            if(!piece.hash.isEmpty() && !IS_FUZZING && QCryptographicHash::hash(packed, QCryptographicHash::Sha256) != piece.hash)
            {
                throw NArchiveError(NArchiveErrorKind::CHECKSUM);
            }
            const NPackerKind kind = piece.method == NMethod::BZIP2 ? NPackerKind::BZIP2 : piece.method == NMethod::XZ ? NPackerKind::XZ
                                                                                       : piece.method == NMethod::ZSTD ? NPackerKind::ZSTD
                                                                                                                       : NPackerKind::NONE;
            if(kind == NPackerKind::NONE)
            {
                this->data = std::move(packed);
            }
            else
            {
                const NSourcePtr source = NStreamPacker::Open(kind, std::make_unique<NMemorySource>(std::move(packed)));
                this->data = NGamePack::ReadAll(*source, piece.size);
            }
        }
        this->loaded = index;
    }

    NFileReaderPtr file;
    NImagePtr image;
    quint64 position = 0;
    size_t next = 0;
    std::optional<size_t> loaded;
    QByteArray data;
};

std::shared_ptr<NImage> ReadImage(const QByteArray& message, quint64 blockSize, quint64 dataStart, quint64 fileSize)
{
    enum NField : quint32
    {
        NAME = 1,
        NEW_INFO = 7,
        OPERATION = 8
    };
    enum NInfoField : quint32
    {
        INFO_SIZE = 1,
        INFO_HASH = 2
    };
    enum NOperationField : quint32
    {
        METHOD = 1,
        DATA_OFFSET = 2,
        DATA_SIZE = 3,
        RANGE = 6,
        DATA_HASH = 8
    };
    constexpr quint64 MAX_PIECE = 1024ULL * 1024 * 1024;
    constexpr quint64 MAX_BLOCKS = 1ULL << 40;
    constexpr std::array<NMethod, 6> KNOWN{ NMethod::STORED, NMethod::BZIP2, NMethod::ZEROS, NMethod::DISCARDED, NMethod::XZ, NMethod::ZSTD };
    auto image = std::make_shared<NImage>();
    NProtoReader fields(message);
    while(const std::optional<NProtoReader::NField> field = fields.Next())
    {
        NProtoReader inner(field->number == NAME ? QByteArray() : field->data);
        if(field->number == NAME)
        {
            image->name = QString::fromUtf8(field->data);
        }
        else if(field->number == NEW_INFO)
        {
            while(const std::optional<NProtoReader::NField> info = inner.Next())
            {
                image->size = info->number == INFO_SIZE ? info->value : image->size;
                image->hash = info->number == INFO_HASH ? info->data : image->hash;
            }
        }
        else if(field->number == OPERATION)
        {
            NPiece piece;
            while(const std::optional<NProtoReader::NField> item = inner.Next())
            {
                if(item->number == METHOD)
                {
                    piece.method = static_cast<NMethod>(item->value);
                }
                else if(item->number == DATA_OFFSET)
                {
                    piece.packed.offset = dataStart + item->value;
                }
                else if(item->number == DATA_SIZE)
                {
                    piece.packed.size = item->value;
                }
                else if(item->number == DATA_HASH)
                {
                    piece.hash = item->data;
                }
                else if(item->number == RANGE)
                {
                    quint64 first = 0;
                    quint64 count = 0;
                    NProtoReader range(item->data);
                    while(const std::optional<NProtoReader::NField> number = range.Next())
                    {
                        first = number->number == 1 ? number->value : first;
                        count = number->number == 2 ? number->value : count;
                    }
                    if(first > MAX_BLOCKS || count > MAX_BLOCKS)
                    {
                        ThrowDamaged();
                    }
                    image->ranges.push_back({ first * blockSize, count * blockSize, piece.size, image->pieces.size() });
                    piece.size += count * blockSize;
                }
            }
            if(std::ranges::find(KNOWN, piece.method) == KNOWN.end())
            {
                ThrowUnsupported(QStringLiteral("incremental OTA"));
            }
            const bool hasData = piece.method != NMethod::ZEROS && piece.method != NMethod::DISCARDED;
            if(hasData && (piece.packed.offset > fileSize || piece.packed.size > fileSize - piece.packed.offset || piece.size > MAX_PIECE || piece.packed.size > MAX_PIECE))
            {
                ThrowDamaged();
            }
            image->pieces.push_back(piece);
        }
    }
    std::ranges::sort(image->ranges, {}, &NRange::start);
    return image;
}

}

QStringList NUpdateFormat::GetSuffixes() const
{
    return { QStringLiteral("payload"), QStringLiteral("bin") };
}

bool NUpdateFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, static_cast<size_t>(MAGIC.size())) == MAGIC;
    return isMatch;
}

NArchiveReaderPtr NUpdateFormat::Open(const NFileReaderPtr& file) const
{
    constexpr quint64 HEAD_SIZE = 24;
    constexpr quint64 VERSION = 2;
    constexpr quint64 USUAL_BLOCK = 4096;
    constexpr quint64 MAX_BLOCK = 1024 * 1024;
    constexpr quint64 MAX_LIST = 256ULL * 1024 * 1024;
    enum NField : quint32
    {
        BLOCK_SIZE = 3,
        PARTITION = 13
    };
    NByteParser head(file->ReadBlock(0, HEAD_SIZE));
    head.Skip(static_cast<quint64>(MAGIC.size()));
    if(head.ReadBe64() != VERSION)
    {
        ThrowUnsupported(QStringLiteral("payload.bin 1")); // before Android 7
    }
    const quint64 listSize = head.ReadBe64();
    const quint32 signatureSize = head.ReadBe32();
    if(listSize > MAX_LIST)
    {
        ThrowDamaged();
    }
    const QByteArray list = file->ReadBlock(HEAD_SIZE, listSize);
    const quint64 dataStart = HEAD_SIZE + listSize + signatureSize;
    quint64 blockSize = USUAL_BLOCK;
    std::vector<QByteArray> partitions;
    NProtoReader fields(list);
    while(const std::optional<NProtoReader::NField> field = fields.Next())
    {
        blockSize = field->number == BLOCK_SIZE ? field->value : blockSize;
        if(field->number == PARTITION)
        {
            partitions.push_back(field->data);
        }
    }
    if(blockSize == 0 || blockSize > MAX_BLOCK)
    {
        ThrowDamaged();
    }
    auto reader = std::make_unique<NPackedReader>();
    for(const QByteArray& partition : partitions)
    {
        const NImagePtr image = ReadImage(partition, blockSize, dataStart, file->GetSize());
        reader->AddStream([file, image]
                          {
                              NSourcePtr source = std::make_unique<NImageSource>(file, image);
                              return source;
                          });
        NArchiveEntry entry;
        entry.path = NGamePack::CleanPath(image->name + QStringLiteral(".img"));
        entry.size = static_cast<qint64>(image->size);
        reader->AddFile(std::move(entry), { .offset = 0, .size = image->size, .crc = std::nullopt, .pieces = {}, .hash = image->hash });
    }
    return reader;
}

}
