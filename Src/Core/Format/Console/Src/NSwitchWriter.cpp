#include "NSwitchWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"

namespace NoAdZip
{

QStringList NSwitchWriter::GetSuffixes() const
{
    return { QStringLiteral("nsp"), QStringLiteral("pfs0") };
}

bool NSwitchWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NSwitchWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t ALIGNMENT = 32;
    constexpr size_t HEAD_SIZE = 16;
    constexpr size_t ITEM_SIZE = 24;
    const QList<NPackItem> files = job.GetFiles();
    NByteBuilder names;
    NByteBuilder items;
    quint64 offset = 0;
    for(const NPackItem& file : files)
    {
        items.AddLe(offset);
        items.AddLe(file.size);
        items.AddLe(NPackField::Fit<quint32>(names.GetBytes().size()));
        items.AddLe(quint32{ 0 });
        names.AddBytes(NPackField::GetPath(file, '/'));
        names.AddU8(0);
        offset += file.size;
    }
    const size_t used = HEAD_SIZE + static_cast<size_t>(files.size()) * ITEM_SIZE + names.GetBytes().size();
    names.AddBytes(std::vector<quint8>((0 - used) % ALIGNMENT));
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("PFS0"));
    head.AddLe(NPackField::Fit<quint32>(static_cast<quint64>(files.size())));
    head.AddLe(NPackField::Fit<quint32>(names.GetBytes().size()));
    head.AddLe(quint32{ 0 });
    head.AddBytes(items.GetBytes());
    head.AddBytes(names.GetBytes());
    out.Write(head.GetBytes());
    for(const NPackItem& file : files)
    {
        input.Copy(file, out);
    }
}

}
