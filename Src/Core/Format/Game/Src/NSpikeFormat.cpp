#include "NSpikeFormat.h"

#include "NGamePack.h"
#include "NNameDecoder.h"
#include "NSpikeBlock.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView MARK{ "CPS." };
constexpr quint64 HEAD_SIZE = 80;
constexpr quint64 ITEM_SIZE = 32;

}

QStringList NSpikeFormat::GetSuffixes() const
{
    return { QStringLiteral("spc") };
}

bool NSpikeFormat::IsMatch(const NFileReader& file) const
{
    constexpr quint64 ROOT_OFFSET = 64;
    const bool isMatch = file.Peek(0, static_cast<size_t>(MARK.size())) == MARK && file.Peek(ROOT_OFFSET, 4) == "Root";
    return isMatch;
}

NArchiveReaderPtr NSpikeFormat::Open(const NFileReaderPtr& file) const
{
    enum class NMethod : quint16
    {
        STORED = 1,
        PACKED = 2
    };
    constexpr quint64 COUNT_OFFSET = 40;
    constexpr quint64 ALIGNMENT = 16;
    constexpr quint64 MAX_SIZE = 1024ULL * 1024 * 1024;
    NByteParser head(file->ReadBlock(0, HEAD_SIZE));
    head.Seek(COUNT_OFFSET);
    const quint32 count = head.ReadLe32();
    NGamePack::CheckCount(count, ITEM_SIZE, file->GetSize());
    const auto align = [](quint64 size)
    {
        return (size + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    };
    auto reader = std::make_unique<NPackedReader>();
    quint64 pos = HEAD_SIZE;
    for(quint32 index = 0; index < count; index++)
    {
        NByteParser item(file->ReadBlock(pos, ITEM_SIZE));
        const NMethod method = static_cast<NMethod>(item.ReadLe16());
        item.Skip(sizeof(quint16));
        const quint64 packedSize = item.ReadLe32();
        const quint64 size = item.ReadLe32();
        const quint64 nameSize = item.ReadLe32();
        pos += ITEM_SIZE;
        const QString path = NGamePack::CleanPath(NNameDecoder::Decode(file->ReadBlock(pos, nameSize)));
        pos += align(nameSize + 1);
        const NExtent data{ pos, packedSize };
        pos += align(packedSize);
        if(size > MAX_SIZE || data.offset > file->GetSize() || packedSize > file->GetSize() - data.offset)
        {
            ThrowDamaged();
        }
        if(method == NMethod::STORED)
        {
            NGamePack::AddStored(*reader, file, path, data);
        }
        else if(method == NMethod::PACKED)
        {
            NGamePack::AddMade(*reader, path, static_cast<qint64>(size), [file, data, size]
                               {
                                   const QByteArray packed = file->ReadBlock(data.offset, data.size);
                                   const std::vector<quint8> made = NSpikeBlock::Unpack({ reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()) }, static_cast<size_t>(size));
                                   return QByteArray(reinterpret_cast<const char*>(made.data()), static_cast<qsizetype>(made.size()));
                               });
        }
        else
        {
            ThrowUnsupported(path + QStringLiteral(" (%1)").arg(static_cast<int>(method))); // the file is in another pack
        }
    }
    return reader;
}

}
