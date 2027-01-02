#include "NSpikeWriter.h"

#include "NByteBuilder.h"
#include "NFilePool.h"
#include "NPackField.h"
#include "NSpikePacker.h"

namespace NoAdZip
{

QStringList NSpikeWriter::GetSuffixes() const
{
    return { QStringLiteral("spc") };
}

QList<NPackSlot> NSpikeWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} } };
}

bool NSpikeWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NSpikeWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t ALIGNMENT = 16;
    constexpr size_t FIRST_REST = 24;
    constexpr quint16 STORED = 1;
    constexpr quint16 PACKED = 2;
    constexpr quint32 USUAL = 4;
    const QList<NPackItem> files = job.GetFiles();
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("CPS."));
    head.AddLe(quint32{ 0 });
    head.AddLe(std::numeric_limits<quint64>::max());
    head.AddBytes(std::vector<quint8>(FIRST_REST));
    head.AddLe(NPackField::Fit<quint32>(static_cast<quint64>(files.size())));
    head.AddLe(USUAL);
    head.AddBytes(std::vector<quint8>(ALIGNMENT));
    head.AddBytes(QByteArrayLiteral("Root"));
    head.Pad(ALIGNMENT);
    out.Write(head.GetBytes());
    NFilePool::Run(files, input, [level = job.level](std::span<const quint8> data)
                   {
                       std::vector<quint8> packed = NSpikePacker::Pack(data, level);
                       return packed;
                   },
                   [&input, &out](const NPackItem& file, std::span<const quint8> packed)
                   {
                       const QByteArray name = NPackField::GetPath(file, '/');
                       const quint32 fullSize = NPackField::Fit<quint32>(file.size);
                       NByteBuilder item;
                       item.AddLe(packed.empty() ? STORED : PACKED);
                       item.AddLe(static_cast<quint16>(USUAL));
                       item.AddLe(packed.empty() ? fullSize : static_cast<quint32>(packed.size()));
                       item.AddLe(fullSize);
                       item.AddLe(static_cast<quint32>(name.size()));
                       item.AddBytes(std::vector<quint8>(ALIGNMENT));
                       item.AddBytes(name);
                       item.AddU8(0);
                       item.Pad(ALIGNMENT);
                       out.Write(item.GetBytes());
                       if(packed.empty())
                       {
                           input.Copy(file, out);
                       }
                       else
                       {
                           out.Write(packed);
                       }
                       out.Write(std::vector<quint8>(static_cast<size_t>((0 - out.GetPos()) % ALIGNMENT)));
                   });
}

}
