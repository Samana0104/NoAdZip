#include "NAndroidSparseFormat.h"

#include "NByteParser.h"
#include "NDiskMap.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 MAGIC = 0xED26FF3A;
constexpr quint16 RAW = 0xCAC1;
constexpr quint16 FILL = 0xCAC2;
constexpr quint16 SKIP = 0xCAC3;
constexpr quint16 CRC = 0xCAC4;
constexpr quint16 FILE_HEADER = 28;
constexpr quint16 CHUNK_HEADER = 12;

}

QStringList NAndroidSparseFormat::GetSuffixes() const
{
    return { QStringLiteral("sparse"), QStringLiteral("simg"), QStringLiteral("img") };
}

bool NAndroidSparseFormat::IsMatch(const NFileReader& file) const
{
    const bool match = file.Peek(0, 4) == QByteArrayLiteral("\x3a\xff\x26\xed");
    return match;
}

NArchiveReaderPtr NAndroidSparseFormat::Open(const NFileReaderPtr& file) const
{
    NByteParser header(file->ReadBlock(0, FILE_HEADER));
    if(header.ReadLe32() != MAGIC || header.ReadLe16() != 1)
    {
        ThrowUnsupported(QStringLiteral("Android sparse"));
    }
    header.Skip(2);
    quint64 pos = header.ReadLe16();
    const quint64 chunkHeader = header.ReadLe16();
    const quint64 block = header.ReadLe32();
    const quint64 blocks = header.ReadLe32();
    const quint32 chunks = header.ReadLe32();
    const quint32 checksum = header.ReadLe32();
    if(pos < FILE_HEADER || pos > file->GetSize() || chunkHeader < CHUNK_HEADER || !block || block % 4 ||
       chunks > (file->GetSize() - pos) / chunkHeader)
    {
        ThrowDamaged();
    }
    NDiskMap map(file, blocks * block);
    if(checksum)
    {
        map.SetChecksum(checksum);
    }
    for(quint32 index = 0; index < chunks; ++index)
    {
        NByteParser part(file->ReadBlock(pos, CHUNK_HEADER));
        const quint16 type = part.ReadLe16();
        part.Skip(2);
        const quint64 bytes = part.ReadLe32() * block;
        const quint64 size = part.ReadLe32();
        if(size < chunkHeader || size > file->GetSize() - pos)
        {
            ThrowDamaged();
        }
        const quint64 payload = size - chunkHeader;
        const quint64 offset = pos + chunkHeader;
        if(type == RAW && payload == bytes)
        {
            map.AddData(offset, bytes);
        }
        else if(type == FILL && payload == 4)
        {
            map.AddFill(bytes, NByteParser(file->ReadBlock(offset, 4)).ReadLe32());
        }
        else if(type == SKIP && !payload)
        {
            map.AddFill(bytes);
        }
        else if(type == CRC && !bytes && payload == 4)
        {
            if(map.Remaining())
            {
                ThrowUnsupported(QStringLiteral("Android sparse intermediate CRC"));
            }
            map.SetChecksum(NByteParser(file->ReadBlock(offset, 4)).ReadLe32());
        }
        else
        {
            ThrowDamaged();
        }
        pos += size;
    }
    if(pos != file->GetSize())
    {
        ThrowDamaged();
    }
    NArchiveReaderPtr reader = map.Finish();
    return reader;
}

}
