#include "NIntelHexWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 MAX_ADDRESS = quint64{ 1 } << 32;
constexpr quint64 PAGE_BYTES = 0x10000; // addresses in a line have 16 bits

enum class NRecordType : quint8
{
    DATA = 0,
    END = 1,
    HIGH_ADDRESS = 4
};

QByteArray MakeLine(NRecordType type, quint16 address, const QByteArray& data)
{
    NByteBuilder line;
    line.AddU8(static_cast<quint8>(data.size()));
    line.AddBe(address);
    line.AddU8(static_cast<quint8>(type));
    line.AddBytes(data);
    const quint8 sum = static_cast<quint8>(std::accumulate(line.GetBytes().begin(), line.GetBytes().end(), 0U));
    line.AddU8(static_cast<quint8>(0 - sum));
    return ':' + QByteArray(reinterpret_cast<const char*>(line.GetBytes().data()), static_cast<qsizetype>(line.GetBytes().size())).toHex().toUpper() + "\r\n";
}

std::optional<quint64> ParseAddress(QString text)
{
    text = text.trimmed();
    if(text.startsWith(QLatin1StringView("0x"), Qt::CaseInsensitive))
    {
        text.remove(0, 2);
    }
    bool isNumber = false;
    const quint64 address = text.toULongLong(&isNumber, 16);
    return isNumber && address < MAX_ADDRESS ? std::optional(address) : std::nullopt;
}

}

QStringList NIntelHexWriter::GetSuffixes() const
{
    return { QStringLiteral("hex"), QStringLiteral("ihex"), QStringLiteral("ihx") };
}

QList<NPackSlot> NIntelHexWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return {
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
        { QStringLiteral("address"), NSlotKind::ONE_TEXT, {}, false, {}, QStringLiteral("0x00000000") },
    };
}

void NIntelHexWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint64 MAX_SIZE = 64 * 1024 * 1024;
    constexpr qsizetype LINE_SIZE = 16;
    const std::optional<quint64> firstAddress = ParseAddress(job.values.value(QStringLiteral("address")));
    if(!firstAddress)
    {
        throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, QStringLiteral("address"));
    }
    std::map<quint64, NPackItem> places;
    quint64 next = *firstAddress;
    for(const NPackItem& file : job.GetFiles())
    {
        const QString name = file.path.section(QLatin1Char('/'), -1).section(QLatin1Char('.'), 0, 0);
        constexpr qsizetype ADDRESS_DIGITS = 8;
        const std::optional<quint64> address = name.size() == ADDRESS_DIGITS ? ParseAddress(name) : std::nullopt;
        const quint64 start = address.value_or(next);
        if(file.size > 0 && !places.emplace(start, file).second)
        {
            ThrowUnsupported(file.path);
        }
        next = start + file.size;
    }
    quint64 end = 0;
    quint64 highAddress = 0;
    for(const auto& [start, file] : places)
    {
        if(start < end || start + file.size > MAX_ADDRESS)
        {
            ThrowUnsupported(file.path); // the files overlap
        }
        const QByteArray data = input.Read(file, MAX_SIZE);
        end = start + file.size;
        QByteArray text;
        quint64 address = start;
        while(address < end)
        {
            if(address / PAGE_BYTES != highAddress)
            {
                highAddress = address / PAGE_BYTES;
                const std::array<char, 2> high{ static_cast<char>(highAddress >> 8), static_cast<char>(highAddress) };
                text += MakeLine(NRecordType::HIGH_ADDRESS, 0, QByteArray(high.data(), high.size()));
            }
            // Lines end at multiples of their size, so they never cross a page.
            const qsizetype size = static_cast<qsizetype>(std::min(LINE_SIZE - address % LINE_SIZE, end - address));
            text += MakeLine(NRecordType::DATA, static_cast<quint16>(address), data.sliced(static_cast<qsizetype>(address - start), size));
            address += static_cast<quint64>(size);
        }
        out.Write(text);
    }
    out.Write(MakeLine(NRecordType::END, 0, {}));
}

}
