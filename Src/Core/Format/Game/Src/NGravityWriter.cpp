#include "NGravityWriter.h"

#include "NByteBuilder.h"
#include "NFilePool.h"
#include "NGravityFormat.h"
#include "NPackField.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

QStringList NGravityWriter::GetSuffixes() const
{
    return { QStringLiteral("grf"), QStringLiteral("gpf") };
}

bool NGravityWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NGravityWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t ALIGNMENT = 8;
    constexpr quint8 KEY_SIZE = 14;
    const QList<NPackItem> files = job.GetFiles();
    out.Write(std::vector<quint8>(static_cast<size_t>(NGravityFormat::HEAD_SIZE)));
    NByteBuilder list;
    NFilePool::Run(files, input, [level = job.level](std::span<const quint8> data)
                   {
                       // Every file is packed, because equal sizes stand for one that is stored.
                       std::vector<quint8> packed = NZlibEncoder::Pack(data, level);
                       return packed;
                   },
                   [&input, &out, &list](const NPackItem& file, std::span<const quint8> packed)
                   {
                       const quint32 start = NPackField::Fit<quint32>(out.GetPos() - NGravityFormat::HEAD_SIZE);
                       const quint32 size = NPackField::Fit<quint32>(file.size);
                       const quint32 packedSize = packed.empty() ? size : static_cast<quint32>(packed.size());
                       if(packed.empty())
                       {
                           input.Copy(file, out);
                       }
                       else
                       {
                           out.Write(packed);
                       }
                       out.Write(std::vector<quint8>((0 - size_t{ packedSize }) % ALIGNMENT));
                       list.AddBytes(NPackField::GetDosName(QString(file.path).replace(QLatin1Char('/'), QLatin1Char('\\'))));
                       list.AddU8(0);
                       list.AddLe(packedSize);
                       list.AddLe(static_cast<quint32>((packedSize + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT));
                       list.AddLe(size);
                       list.AddU8(NGravityFormat::IS_FILE);
                       list.AddLe(start);
                   });
    const quint32 listPos = NPackField::Fit<quint32>(out.GetPos() - NGravityFormat::HEAD_SIZE);
    const std::vector<quint8> packedList = NZlibEncoder::Pack(list.GetBytes(), job.level);
    NByteBuilder sizes;
    sizes.AddLe(static_cast<quint32>(packedList.size()));
    sizes.AddLe(NPackField::Fit<quint32>(list.GetBytes().size()));
    out.Write(sizes.GetBytes());
    out.Write(packedList);
    NByteBuilder head;
    head.AddBytes(QByteArray(NGravityFormat::MAGIC.data()));
    head.AddU8(0);
    for(quint8 index = 1; index <= KEY_SIZE; index++)
    {
        head.AddU8(index); // this key allows that files are scrambled
    }
    head.AddLe(listPos);
    head.AddLe(quint32{ 0 });
    head.AddLe(NPackField::Fit<quint32>(static_cast<quint64>(files.size()) + NGravityFormat::COUNT_EXTRA));
    head.AddLe(NGravityFormat::VERSION);
    out.WriteAt(0, head.GetBytes());
}

}
