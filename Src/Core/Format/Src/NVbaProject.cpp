#include "NVbaProject.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NNameDecoder.h"
#include "NProgramFile.h"

namespace NoAdZip
{

QByteArray NVbaProject::Unpack(const QByteArray& packed)
{
    constexpr quint8 SIGNATURE = 1;
    constexpr quint16 IS_PACKED = 0x8000;
    constexpr quint16 SIZE_MASK = 0xFFF;
    constexpr qsizetype BLOCK_SIZE = 4096;
    constexpr int FLAG_COUNT = 8;
    constexpr int MIN_OFFSET_BITS = 4;
    constexpr int PAIR_BITS = 16;
    constexpr qsizetype MIN_MATCH = 3;
    NByteParser parser(packed);
    if(parser.ReadU8() != SIGNATURE)
    {
        ThrowDamaged();
    }
    QByteArray out;
    while(parser.GetLeft() >= sizeof(quint16))
    {
        const quint16 header = parser.ReadLe16();
        const quint64 size = std::min<quint64>((header & SIZE_MASK) + 1, parser.GetLeft());
        NByteParser block(parser.ReadBytes(size));
        if(!(header & IS_PACKED))
        {
            out += block.ReadBytes(size);
            continue;
        }
        const qsizetype start = out.size();
        while(block.GetLeft() > 0)
        {
            const quint8 flags = block.ReadU8();
            for(int bit = 0; bit < FLAG_COUNT && block.GetLeft() > 0; bit++)
            {
                if(!(flags >> bit & 1))
                {
                    out += static_cast<char>(block.ReadU8());
                    continue;
                }
                // The further into the block, the more bits belong to the distance.
                const quint16 pair = block.ReadLe16();
                const qsizetype done = out.size() - start;
                const int offsetBits = std::max(MIN_OFFSET_BITS, static_cast<int>(std::bit_width(static_cast<size_t>(std::max<qsizetype>(done, 1) - 1))));
                const int lengthBits = PAIR_BITS - offsetBits;
                const qsizetype distance = (pair >> lengthBits) + 1;
                const qsizetype length = (pair & ((1 << lengthBits) - 1)) + MIN_MATCH;
                if(distance > done || done + length > BLOCK_SIZE)
                {
                    ThrowDamaged();
                }
                for(qsizetype count = 0; count < length; count++)
                {
                    out += out[out.size() - distance];
                }
            }
        }
    }
    return out;
}

void NVbaProject::AddMacros(NPackedReader& reader, const NCompoundStreams& streams, const QString& project, const QString& folder)
{
    enum class NRecord : quint16
    {
        CODE_PAGE = 0x03,
        VERSION = 0x09,
        STREAM_NAME = 0x1A,
        PLAIN_MODULE = 0x21,
        CLASS_MODULE = 0x22,
        MODULE_END = 0x2B,
        OFFSET = 0x31,
        STREAM_NAME_UTF16 = 0x32
    };
    constexpr quint64 VERSION_SIZE = 6; // the size in the record is wrong
    const NFileReaderPtr list = streams.value(project + QStringLiteral("dir"));
    if(!list)
    {
        return;
    }
    NByteParser parser(Unpack(NDocumentFiles::Read(*list)));
    unsigned codePage = NNameDecoder::WESTERN;
    QString name;
    quint32 offset = 0;
    bool isClass = false;
    while(parser.GetLeft() >= sizeof(quint16) + sizeof(quint32))
    {
        const NRecord kind = static_cast<NRecord>(parser.ReadLe16());
        const quint32 size = parser.ReadLe32();
        NByteParser record(parser.ReadBytes(kind == NRecord::VERSION ? VERSION_SIZE : size));
        switch(kind)
        {
        case NRecord::CODE_PAGE:
            codePage = record.ReadLe16();
            break;
        case NRecord::STREAM_NAME:
            name = NDocumentFiles::DecodePage(record.ReadBytes(size), codePage);
            break;
        case NRecord::STREAM_NAME_UTF16:
            name = NNameDecoder::DecodeUtf16(record.ReadBytes(size));
            break;
        case NRecord::OFFSET:
            offset = record.ReadLe32();
            break;
        case NRecord::PLAIN_MODULE:
            isClass = false;
            break;
        case NRecord::CLASS_MODULE:
            isClass = true;
            break;
        case NRecord::MODULE_END:
        {
            const NFileReaderPtr module = streams.value(project + name);
            if(!module || offset > module->GetSize())
            {
                ThrowDamaged();
            }
            QByteArray source;
            try
            {
                source = Unpack(NDocumentFiles::Read(*module).sliced(offset));
            }
            catch(const NArchiveError& error)
            {
                reader.SetListError(error); // The other modules can still be good.
                break;
            }
            NDocumentFiles::AddText(reader, folder + NProgramFile::CleanName(name) + (isClass ? QStringLiteral(".cls") : QStringLiteral(".bas")), NDocumentFiles::DecodePage(source, codePage));
            break;
        }
        default:
            break;
        }
    }
}

}
