#include "NIcuWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPackLayout.h"

namespace NoAdZip
{

void NIcuWriter::WriteDat(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr quint16 HEADER_SIZE = 32;
    constexpr quint16 INFO_SIZE = 20;
    constexpr quint64 ITEM_SIZE = 8;
    constexpr quint64 ALIGNMENT = 16;
    std::map<QByteArray, NPackItem> items; // The library looks for the names in their order.
    quint64 namesSize = 0;
    for(const NPackItem& file : job.GetFiles())
    {
        const QByteArray name = NPackField::GetPath(file, '/');
        namesSize += static_cast<quint64>(name.size()) + 1;
        items.emplace(name, file);
    }
    NByteBuilder header;
    header.AddLe(HEADER_SIZE);
    header.AddBytes(QByteArray::fromHex("DA27"));
    header.AddLe(INFO_SIZE);
    header.AddLe(quint16{ 0 });
    header.AddBytes(QByteArray::fromHex("00000200")); // lowest byte first, ASCII, UTF-16
    header.AddBytes(QByteArrayLiteral("CmnD"));
    header.AddBytes(QByteArray::fromHex("0100000000000000")); // version of the format, and of the data
    header.Pad(HEADER_SIZE);

    const quint64 namesStart = sizeof(quint32) + items.size() * ITEM_SIZE;
    const quint64 dataStart = (namesStart + namesSize + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    NByteBuilder list;
    QByteArray names;
    NPackLayout data;
    list.AddLe(NPackField::Fit<quint32>(items.size()));
    for(const auto& [name, file] : items)
    {
        data.Align(ALIGNMENT);
        list.AddLe(NPackField::Fit<quint32>(namesStart + static_cast<quint64>(names.size())));
        list.AddLe(NPackField::Fit<quint32>(dataStart + data.GetSize()));
        names += name + '\0';
        data.AddFile(file);
    }
    list.AddBytes(names);
    list.Pad(ALIGNMENT);
    out.Write(header.GetBytes());
    out.Write(list.GetBytes());
    data.Write(input, out);
}

}
