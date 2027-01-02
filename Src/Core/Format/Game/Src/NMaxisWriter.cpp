#include "NMaxisWriter.h"

#include <QRegularExpression>

#include "NByteBuilder.h"
#include "NFilePool.h"
#include "NPackField.h"
#include "NPackLayout.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView KIND{ "kind" };
constexpr QLatin1StringView SIMS{ "The Sims 4" };
constexpr QLatin1StringView JAI{ "Jai" };

// The name of a file is its type, its group, and its number, as the reader gives them.
struct NNumbers
{
    quint32 type = 0;
    quint32 group = 0;
    quint64 number = 0;
};

[[nodiscard]] NNumbers ReadNumbers(const NPackItem& file)
{
    static const QRegularExpression PATTERN(QStringLiteral("(?:^|/)([0-9a-fA-F]{8})/([0-9a-fA-F]{8})-([0-9a-fA-F]{16})(?:\\.[^/]*)?$"));
    const QRegularExpressionMatch match = PATTERN.match(file.path);
    if(!match.hasMatch())
    {
        throw NArchiveError(NArchiveErrorKind::NO_SLOT, file.path);
    }
    NNumbers numbers;
    numbers.type = match.captured(1).toUInt(nullptr, 16);
    numbers.group = match.captured(2).toUInt(nullptr, 16);
    numbers.number = match.captured(3).toULongLong(nullptr, 16);
    return numbers;
}

void WriteSims(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr quint64 HEAD_SIZE = 96;
    constexpr size_t COUNT_OFFSET = 36;
    constexpr size_t SIZE_OFFSET = 44;
    constexpr size_t USUAL_OFFSET = 60;
    constexpr quint32 USUAL = 3;
    constexpr quint32 VERSION = 2;
    constexpr quint32 SECOND_VERSION = 1;
    constexpr quint32 HAS_METHOD = 0x80000000;
    constexpr quint16 ZLIB = 0x5A42;
    const QList<NPackItem> files = job.GetFiles();
    std::vector<NNumbers> names;
    for(const NPackItem& file : files)
    {
        names.push_back(ReadNumbers(file));
    }
    out.Write(std::vector<quint8>(HEAD_SIZE));
    NByteBuilder list;
    list.AddLe(quint32{ 0 }); // no numbers that are the same everywhere
    size_t index = 0;
    NFilePool::Run(files, input, [level = job.level](std::span<const quint8> data)
                   {
                       std::vector<quint8> packed = NZlibEncoder::Pack(data, level);
                       return packed;
                   },
                   [&input, &out, &list, &names, &index](const NPackItem& file, std::span<const quint8> packed)
                   {
                       const NNumbers& name = names[index++];
                       const quint32 start = NPackField::Fit<quint32>(out.GetPos());
                       if(packed.empty())
                       {
                           input.Copy(file, out);
                       }
                       else
                       {
                           out.Write(packed);
                       }
                       list.AddLe(name.type);
                       list.AddLe(name.group);
                       list.AddLe(static_cast<quint32>(name.number >> 32));
                       list.AddLe(static_cast<quint32>(name.number));
                       list.AddLe(start);
                       list.AddLe(NPackField::Fit<quint32>((out.GetPos() - start) | HAS_METHOD));
                       list.AddLe(NPackField::Fit<quint32>(file.size));
                       list.AddLe(packed.empty() ? quint16{ 0 } : ZLIB);
                       list.AddLe(quint16{ 1 });
                   });
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("DBPF"));
    head.AddLe(VERSION);
    head.AddLe(SECOND_VERSION);
    head.Pad(COUNT_OFFSET);
    head.AddLe(NPackField::Fit<quint32>(static_cast<quint64>(files.size())));
    head.Pad(SIZE_OFFSET);
    head.AddLe(NPackField::Fit<quint32>(list.GetBytes().size()));
    head.Pad(USUAL_OFFSET);
    head.AddLe(USUAL);
    head.AddLe(out.GetPos());
    head.Pad(HEAD_SIZE);
    out.Write(list.GetBytes());
    out.WriteAt(0, head.GetBytes());
}

void WriteJai(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr quint32 VERSION = 1;
    constexpr size_t HEAD_SIZE = 64;
    const QList<NPackItem> files = job.GetFiles();
    NByteBuilder list;
    list.AddBytes(QByteArrayLiteral("toc!"));
    list.AddLe(quint32{ 0 });
    list.AddLe(static_cast<quint64>(files.size()));
    list.Pad(HEAD_SIZE);
    NPackLayout data;
    for(const NPackItem& file : files)
    {
        const QByteArray name = NPackField::GetPath(file, '/');
        list.AddLe(static_cast<quint32>(name.size()));
        list.AddBytes(name);
        list.AddU8(0);
        list.AddLe(file.size);
        list.AddLe(HEAD_SIZE + data.GetSize());
        data.AddFile(file);
    }
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("simp"));
    head.AddLe(VERSION);
    head.AddLe(quint64{ 0 });
    head.AddLe(HEAD_SIZE + data.GetSize());
    head.Pad(HEAD_SIZE);
    out.Write(head.GetBytes());
    data.Write(input, out);
    out.Write(list.GetBytes());
}

}

QStringList NMaxisWriter::GetSuffixes() const
{
    return { QStringLiteral("package") };
}

QList<NPackSlot> NMaxisWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return {
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
        { KIND, NSlotKind::CHOICE, {}, true, { SIMS, JAI }, SIMS },
    };
}

bool NMaxisWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NMaxisWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    if(job.values.value(KIND) == JAI)
    {
        WriteJai(job, input, out);
    }
    else
    {
        WriteSims(job, input, out);
    }
}

}
