#include "NIszFormat.h"

#include <QFileInfo>

#include "NBzip2Decoder.h"
#include "NDiskMap.h"
#include "NGamePack.h"
#include "NMemorySource.h"

namespace NoAdZip
{

namespace
{

constexpr QByteArrayView MAGIC{ "IsZ!" };
constexpr quint64 HEAD_SIZE = 64;

// The lists are mixed with the inverted magic.
QByteArray ReadList(const NFileReader& file, quint64 offset, quint64 size)
{
    QByteArray list = file.ReadBlock(offset, size);
    for(qsizetype index = 0; index < list.size(); index++)
    {
        list[index] = static_cast<char>(list[index] ^ ~MAGIC[index % MAGIC.size()]);
    }
    return list;
}

// The image can be split: name.isz, name.i01, name.i02
void AddParts(NFileReader& file)
{
    constexpr int MAX_PARTS = 99;
    const QString path = file.GetPath();
    bool hasPart = path.endsWith(QStringLiteral(".isz"), Qt::CaseInsensitive) && file.GetPartCount() == 1;
    for(int number = 1; number <= MAX_PARTS && hasPart; number++)
    {
        const QString part = path.chopped(2) + QStringLiteral("%1").arg(number, 2, 10, QLatin1Char('0'));
        hasPart = QFileInfo::exists(part);
        if(hasPart)
        {
            file.AddPart(part, HEAD_SIZE);
        }
    }
}

std::vector<quint8> Unpack(const QByteArray& packed, size_t size)
{
    constexpr int ZLIB_CHECK = 31; // the first two bytes of zlib data are a multiple of this
    constexpr int BYTE_VALUES = 256;
    constexpr int METHOD_MASK = 0x0F;
    constexpr int DEFLATE = 8;
    const int first = packed.isEmpty() ? 0 : static_cast<quint8>(packed[0]);
    const int second = packed.size() < 2 ? 0 : static_cast<quint8>(packed[1]);
    NSourcePtr source;
    if((first & METHOD_MASK) != DEFLATE || (first * BYTE_VALUES + second) % ZLIB_CHECK != 0)
    {
        // The mark of bzip2 was overwritten.
        source = std::make_unique<NBzip2Decoder>(MakeInput(std::make_unique<NMemorySource>("BZh" + packed.mid(3))));
    }
    else
    {
        source = NGamePack::OpenZlib(std::make_unique<NMemorySource>(packed));
    }
    std::vector<quint8> block(size);
    block.resize(source->ReadFully(block.data(), size));
    return block;
}

}

QStringList NIszFormat::GetSuffixes() const
{
    return { QStringLiteral("isz") };
}

bool NIszFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = file.Peek(0, static_cast<size_t>(MAGIC.size())) == MAGIC;
    return isMatch;
}

NArchiveReaderPtr NIszFormat::Open(const NFileReaderPtr& file) const
{
    enum class NKind : quint8
    {
        ZEROS = 0,
        STORED = 1,
        ZLIB = 2,
        BZIP2 = 3
    };
    constexpr quint64 SECTOR_POS = 10;
    constexpr quint64 PART_ITEM = 24;
    constexpr unsigned KIND_BITS = 2;
    constexpr unsigned BYTE_BITS = 8;
    constexpr quint8 MAX_ITEM = 4;
    NByteParser head(file->ReadBlock(0, HEAD_SIZE));
    head.Seek(SECTOR_POS);
    const quint64 sectorSize = head.ReadLe16();
    const quint64 sectorCount = head.ReadLe32();
    const quint8 cipher = head.ReadU8();
    head.Skip(sizeof(quint64)); // size of the parts
    const quint32 blockCount = head.ReadLe32();
    const quint32 blockSize = head.ReadLe32();
    const quint8 itemSize = head.ReadU8();
    head.Skip(sizeof(quint8)); // number of this part
    const quint32 listPos = head.ReadLe32();
    const quint32 partsPos = head.ReadLe32();
    const quint32 dataPos = head.ReadLe32();
    if(cipher != 0)
    {
        ThrowUnsupported(QStringLiteral("ISZ, password"));
    }
    const quint64 size = sectorSize * sectorCount;
    if(blockSize == 0 || itemSize > MAX_ITEM || blockCount != (size + blockSize - 1) / blockSize)
    {
        ThrowDamaged();
    }
    NGamePack::CheckCount(blockCount, std::max<quint64>(itemSize, 1), file->GetSize());
    AddParts(*file);
    if(partsPos != 0)
    {
        // The list of the parts ends with an empty one.
        quint32 count = 0;
        while(NByteParser(ReadList(*file, partsPos + count * PART_ITEM, sizeof(quint64))).ReadLe64() != 0)
        {
            count++;
        }
        if(count > file->GetPartCount())
        {
            throw NArchiveError(NArchiveErrorKind::MISSING_VOLUME);
        }
    }
    const QByteArray list = listPos == 0 ? QByteArray() : ReadList(*file, listPos, quint64{ blockCount } * itemSize);
    NDiskMap map(file, size);
    map.SetUnpack(Unpack);
    quint64 offset = dataPos;
    for(quint32 index = 0; index < blockCount; index++)
    {
        const quint64 wanted = std::min<quint64>(blockSize, size - quint64{ index } * blockSize);
        NKind kind = NKind::STORED;
        quint32 packedSize = static_cast<quint32>(wanted);
        if(!list.isEmpty())
        {
            quint32 item = 0;
            for(quint8 position = 0; position < itemSize; position++)
            {
                item |= quint32{ static_cast<quint8>(list[qsizetype{ index } * itemSize + position]) } << (position * BYTE_BITS);
            }
            const unsigned sizeBits = itemSize * BYTE_BITS - KIND_BITS;
            kind = static_cast<NKind>(item >> sizeBits);
            packedSize = item & ((1U << sizeBits) - 1);
        }
        if(kind == NKind::ZEROS)
        {
            map.AddFill(wanted);
        }
        else if(kind == NKind::STORED)
        {
            map.AddData(offset, wanted);
            offset += packedSize;
        }
        else
        {
            map.AddPacked({ offset, packedSize }, blockSize, wanted);
            offset += packedSize;
        }
    }
    NArchiveReaderPtr reader = map.Finish();
    return reader;
}

}
