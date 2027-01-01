#include "NNarcWriter.h"

#include "NByteBuilder.h"
#include "NNitroNames.h"
#include "NPackField.h"
#include "NPackLayout.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 ALIGNMENT = 4;
constexpr quint32 PART_HEADER_SIZE = 8;

// Our reader gives files without a name their number, such as "0012.bin". Such packs have no names again.
[[nodiscard]] bool HasOnlyNumbers(const NPackNode& root)
{
    qsizetype number = 0;
    const bool hasOnlyNumbers = std::ranges::all_of(root.children, [&number](const NPackNode* node)
                                                    {
                                                        const QString expected = QStringLiteral("%1").arg(number++, 4, 10, QLatin1Char('0'));
                                                        return !node->IsDirectory() && node->name.section(QLatin1Char('.'), 0, 0) == expected;
                                                    });
    return hasOnlyNumbers;
}

void AddPart(NByteBuilder& bytes, const QByteArray& kind, const std::vector<quint8>& content)
{
    bytes.AddBytes(kind);
    bytes.AddLe(NPackField::Fit<quint32>(PART_HEADER_SIZE + content.size()));
    bytes.AddBytes(content);
}

}

QStringList NNarcWriter::GetSuffixes() const
{
    return { QStringLiteral("narc") };
}

bool NNarcWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NNarcWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint16 ORDER_MARK = 0xFFFE;
    constexpr quint16 VERSION = 0x0100;
    constexpr quint16 HEADER_SIZE = 16;
    constexpr quint16 PART_COUNT = 3;
    const NPackTree tree(job.items);
    const NNitroNames names(tree.GetRoot(), 0);
    NByteBuilder places;
    places.AddLe(static_cast<quint32>(names.GetFiles().size()));
    NPackLayout data;
    for(const NPackItem* file : names.GetFiles())
    {
        places.AddLe(NPackField::Fit<quint32>(data.GetSize()));
        data.AddFile(*file);
        places.AddLe(NPackField::Fit<quint32>(data.GetSize()));
        data.Align(ALIGNMENT);
    }
    NByteBuilder nameTable;
    if(HasOnlyNumbers(tree.GetRoot()))
    {
        nameTable.AddLe(quint32{ 4 }); // The only folder has no list.
        nameTable.AddLe(quint16{ 0 });
        nameTable.AddLe(quint16{ 1 });
    }
    else
    {
        nameTable.AddBytes(names.GetTable());
        nameTable.Pad(ALIGNMENT);
    }
    NByteBuilder parts;
    AddPart(parts, QByteArrayLiteral("BTAF"), places.GetBytes());
    AddPart(parts, QByteArrayLiteral("BTNF"), nameTable.GetBytes());
    parts.AddBytes(QByteArrayLiteral("GMIF"));
    parts.AddLe(NPackField::Fit<quint32>(PART_HEADER_SIZE + data.GetSize()));

    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("NARC"));
    header.AddLe(ORDER_MARK);
    header.AddLe(VERSION);
    header.AddLe(NPackField::Fit<quint32>(HEADER_SIZE + parts.GetBytes().size() + data.GetSize()));
    header.AddLe(HEADER_SIZE);
    header.AddLe(PART_COUNT);
    header.AddBytes(parts.GetBytes());
    out.Write(header.GetBytes());
    data.Write(input, out);
}

}
