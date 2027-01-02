#include "NChromiumWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NPackLayout.h"

namespace NoAdZip
{

void NChromiumWriter::WritePak(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr quint32 VERSION = 5;
    constexpr quint64 HEADER_SIZE = 12;
    constexpr quint64 ITEM_SIZE = 6;
    constexpr quint8 BINARY = 0;
    constexpr quint8 UTF8 = 1;
    std::map<quint16, NPackItem> items; // The program looks for the numbers in their order.
    bool isText = true;
    for(const NPackItem& file : job.GetFiles())
    {
        bool isNumber = false;
        const QString name = file.path.section(QLatin1Char('/'), -1);
        const quint16 number = name.section(QLatin1Char('.'), 0, 0).toUShort(&isNumber);
        if(!isNumber || number == 0 || !items.try_emplace(number, file).second)
        {
            throw NArchiveError(NArchiveErrorKind::NO_SLOT, file.path);
        }
        isText = isText && name.endsWith(QLatin1StringView(".txt"));
    }
    NByteBuilder list;
    list.AddLe(VERSION);
    list.AddU8(isText ? UTF8 : BINARY);
    list.Pad(sizeof(quint32));
    list.AddLe(static_cast<quint16>(items.size()));
    list.AddLe(quint16{ 0 }); // no files with two numbers
    NPackLayout data;
    const quint64 start = HEADER_SIZE + (items.size() + 1) * ITEM_SIZE;
    for(const auto& [number, file] : items)
    {
        list.AddLe(number);
        list.AddLe(NPackField::Fit<quint32>(start + data.GetSize()));
        data.AddFile(file);
    }
    list.AddLe(quint16{ 0 });
    list.AddLe(NPackField::Fit<quint32>(start + data.GetSize()));
    out.Write(list.GetBytes());
    data.Write(input, out);
}

}
