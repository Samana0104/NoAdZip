#include "NGodotWriter.h"

#include "NByteBuilder.h"
#include "NHashSink.h"
#include "NPackField.h"
#include "NWwiseWriter.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView KIND{ "kind" };
constexpr QLatin1StringView GODOT_4{ "Godot 4" };
constexpr QLatin1StringView GODOT_3{ "Godot 3" };
constexpr QLatin1StringView WWISE{ "Wwise" }; // sounds in a pack with the same suffix

}

QStringList NGodotWriter::GetSuffixes() const
{
    return { QStringLiteral("pck") };
}

QList<NPackSlot> NGodotWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return {
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
        { KIND, NSlotKind::CHOICE, {}, true, { GODOT_4, GODOT_3, WWISE }, GODOT_4 },
    };
}

bool NGodotWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NGodotWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr quint64 ALIGNMENT = 32;
    constexpr size_t NAME_ALIGNMENT = 4;
    constexpr size_t RESERVED_SIZE = 64;
    constexpr size_t HASH_SIZE = 16;
    if(job.values.value(KIND) == WWISE)
    {
        NWwiseWriter::WritePack(job, input, out);
        return;
    }
    const bool isNew = job.values.value(KIND) == GODOT_4;
    const QList<NPackItem> files = job.GetFiles();
    std::vector<std::vector<quint8>> names;
    quint64 dataStart = (isNew ? 32 : 20) + RESERVED_SIZE + sizeof(quint32); // First, the size of the header.
    for(const NPackItem& file : files)
    {
        NByteBuilder name;
        name.AddBytes("res://" + NPackField::GetPath(file, '/'));
        name.Pad(NAME_ALIGNMENT);
        names.push_back(name.GetBytes());
        dataStart += sizeof(quint32) + name.GetBytes().size() + 2 * sizeof(quint64) + HASH_SIZE + (isNew ? sizeof(quint32) : 0);
    }
    const auto align = [](quint64 position)
    {
        return (position + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
    };
    dataStart = align(dataStart);

    NByteBuilder header;
    header.AddBytes(QByteArrayLiteral("GDPC"));
    header.AddLe(quint32{ isNew ? 2U : 1U });
    header.AddLe(quint32{ isNew ? 4U : 3U }); // the version of the engine
    header.AddLe(quint32{ 0 });
    header.AddLe(quint32{ 0 });
    if(isNew)
    {
        header.AddLe(quint32{ 0 }); // flags
        header.AddLe(dataStart);
    }
    header.AddBytes(QByteArray(RESERVED_SIZE, '\0'));
    header.AddLe(static_cast<quint32>(files.size()));
    std::vector<quint64> hashPlaces;
    quint64 position = 0;
    for(qsizetype index = 0; index < files.size(); index++)
    {
        const std::vector<quint8>& name = names[static_cast<size_t>(index)];
        header.AddLe(static_cast<quint32>(name.size()));
        header.AddBytes(name);
        header.AddLe(position + (isNew ? 0 : dataStart));
        header.AddLe(files[index].size);
        hashPlaces.push_back(header.GetBytes().size());
        header.AddBytes(QByteArray(HASH_SIZE, '\0'));
        if(isNew)
        {
            header.AddLe(quint32{ 0 });
        }
        position = align(position + files[index].size);
    }
    out.Write(header.GetBytes());
    for(qsizetype index = 0; index < files.size(); index++)
    {
        out.Write(std::vector<quint8>(static_cast<size_t>(align(out.GetPos()) - out.GetPos())));
        NHashSink sink(out, QCryptographicHash::Md5);
        input.Copy(files[index], sink);
        const QByteArray hash = sink.GetHash();
        out.WriteAt(hashPlaces[static_cast<size_t>(index)], std::span(reinterpret_cast<const quint8*>(hash.constData()), HASH_SIZE));
    }
}

}
