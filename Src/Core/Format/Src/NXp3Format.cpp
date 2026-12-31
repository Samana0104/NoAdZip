#include "NXp3Format.h"

#include "NChecksumSource.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NJoinedSource.h"
#include "NNameDecoder.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

const QByteArray MAGIC = QByteArrayLiteral("XP3\r\n \n\x1A\x8B\x67\x01");
constexpr quint32 METHOD_MASK = 7;
constexpr quint32 METHOD_ZLIB = 1;

// Games can encrypt their files in ways that only their own program knows. The checksum is of the original data, so it shows this.
class NAdler32Checksum final : public NChecksum
{
public:
    explicit NAdler32Checksum(quint32 expected)
        : expected(expected)
    {
    }

    void Update(const quint8* data, size_t size) override
    {
        constexpr quint32 MODULUS = 65521;
        constexpr size_t MAX_STEP = 5552; // the sums fit in 32 bits for this long
        while(size > 0)
        {
            const size_t count = std::min(size, MAX_STEP);
            for(size_t index = 0; index < count; index++)
            {
                this->low += data[index];
                this->high += this->low;
            }
            this->low %= MODULUS;
            this->high %= MODULUS;
            data += count;
            size -= count;
        }
    }

    [[nodiscard]] bool IsMatch() const override
    {
        return ((this->high << 16) | this->low) == this->expected;
    }

private:
    quint32 expected;
    quint32 low = 1;
    quint32 high = 0;
};

[[nodiscard]] std::optional<quint64> FindPack(const NFileReader& file)
{
    std::optional<quint64> start;
    if(file.Peek(0, static_cast<size_t>(MAGIC.size())) == MAGIC)
    {
        start = 0;
    }
    else
    {
        start = NProgramFile::FindArchive(file, MAGIC, [](quint64)
                                          {
                                              return true;
                                          });
    }
    return start;
}

// Reads the lists, which can follow each other.
[[nodiscard]] QByteArray ReadList(const NFileReaderPtr& file, quint64 start)
{
    constexpr quint8 HAS_NEXT = 0x80;
    constexpr quint64 MAX_LIST_SIZE = 256ULL * 1024 * 1024;
    constexpr int MAX_LISTS = 64;
    QByteArray list;
    quint64 position = start + NByteParser(file->ReadBlock(start + static_cast<quint64>(MAGIC.size()), sizeof(quint64))).ReadLe64();
    for(int count = 0; count < MAX_LISTS; count++)
    {
        constexpr quint64 MAX_HEADER = 17;
        const quint8 flags = NByteParser(file->ReadBlock(position, 1)).ReadU8();
        const bool isPacked = (flags & METHOD_MASK) == METHOD_ZLIB;
        NByteParser header(file->ReadBlock(position + 1, isPacked ? MAX_HEADER - 1 : sizeof(quint64)));
        const quint64 packedSize = header.ReadLe64();
        const quint64 size = isPacked ? header.ReadLe64() : packedSize;
        position += 1 + header.GetPos();
        if(size > MAX_LIST_SIZE || position > file->GetSize() || packedSize > file->GetSize() - position)
        {
            ThrowDamaged();
        }
        NSourcePtr source = std::make_unique<NFileSource>(file, position, packedSize);
        if(isPacked)
        {
            source = NGamePack::OpenZlib(std::move(source));
        }
        list += NGamePack::ReadAll(*source, MAX_LIST_SIZE);
        position += packedSize;
        if(!(flags & HAS_NEXT))
        {
            break;
        }
        position = start + NByteParser(file->ReadBlock(position, sizeof(quint64))).ReadLe64();
    }
    return list;
}

void AddItem(NPackedReader& reader, const NFileReaderPtr& file, quint64 start, const QByteArray& item)
{
    constexpr quint64 PIECE_SIZE = 28;
    NByteParser chunks(item);
    QString name;
    quint64 size = 0;
    std::optional<quint32> checksum;
    std::vector<NStreamPart> parts;
    while(chunks.GetLeft() > 0)
    {
        const QByteArray kind = chunks.ReadBytes(4);
        const quint64 chunkSize = chunks.ReadLe64();
        NByteParser chunk(chunks.ReadBytes(chunkSize));
        if(kind == "info")
        {
            chunk.Skip(4);
            size = chunk.ReadLe64();
            chunk.Skip(8);
            const quint16 nameSize = chunk.ReadLe16();
            name = NGamePack::CleanPath(NNameDecoder::DecodeUtf16(chunk.ReadBytes(static_cast<quint64>(nameSize) * 2)));
        }
        else if(kind == "adlr")
        {
            checksum = chunk.ReadLe32();
        }
        else if(kind == "segm")
        {
            while(chunk.GetLeft() >= PIECE_SIZE)
            {
                const bool isPacked = (chunk.ReadLe32() & METHOD_MASK) == METHOD_ZLIB;
                const quint64 offset = start + chunk.ReadLe64();
                const quint64 pieceSize = chunk.ReadLe64();
                const quint64 packedSize = chunk.ReadLe64();
                if(offset > file->GetSize() || packedSize > file->GetSize() - offset || (!isPacked && packedSize != pieceSize))
                {
                    ThrowDamaged();
                }
                parts.push_back({ [file, offset, packedSize, isPacked]
                                  {
                                      NSourcePtr source = std::make_unique<NFileSource>(file, offset, packedSize);
                                      if(isPacked)
                                      {
                                          source = NGamePack::OpenZlib(std::move(source));
                                      }
                                      return source;
                                  },
                                  pieceSize, std::nullopt });
            }
        }
    }
    if(name.isEmpty())
    {
        return;
    }
    NArchiveEntry entry;
    entry.path = name;
    entry.size = static_cast<qint64>(size);
    reader.AddFile(std::move(entry), size, std::nullopt, [parts, size, checksum]
                   {
                       NSourcePtr source = std::make_unique<NJoinedSource>(parts);
                       if(checksum && size > 0)
                       {
                           source = std::make_unique<NChecksumSource>(std::move(source), size, std::make_unique<NAdler32Checksum>(*checksum));
                       }
                       return source;
                   });
}

}

QStringList NXp3Format::GetSuffixes() const
{
    return { QStringLiteral("xp3") };
}

bool NXp3Format::IsMatch(const NFileReader& file) const
{
    const bool isMatch = FindPack(file).has_value();
    return isMatch;
}

NArchiveReaderPtr NXp3Format::Open(const NFileReaderPtr& file) const
{
    const quint64 start = FindPack(*file).value_or(0);
    NByteParser list(ReadList(file, start));
    auto reader = std::make_unique<NPackedReader>();
    while(list.GetLeft() > 0)
    {
        const QByteArray kind = list.ReadBytes(4);
        const quint64 size = list.ReadLe64();
        const QByteArray item = list.ReadBytes(size);
        if(kind == "File")
        {
            AddItem(*reader, file, start, item);
        }
    }
    return reader;
}

}
