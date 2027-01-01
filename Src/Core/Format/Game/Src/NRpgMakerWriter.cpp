#include "NRpgMakerWriter.h"

#include "NByteBuilder.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype MAX_NAME_SIZE = 260;

[[nodiscard]] quint32 GetNextKey(quint32 key)
{
    return key * 7 + 3;
}

// Mixes the data with numbers that are each made from the one before.
class NKeySink final : public NByteSink
{
public:
    NKeySink(NByteSink& sink, quint32 key)
        : sink(sink)
        , key(key)
    {
    }

    using NByteSink::Write;
    void Write(const quint8* data, size_t size) override
    {
        this->buffer.assign(data, data + size);
        for(quint8& value : this->buffer)
        {
            value ^= static_cast<quint8>(this->key >> (8 * this->place));
            this->place = (this->place + 1) % sizeof(quint32);
            this->key = this->place == 0 ? GetNextKey(this->key) : this->key;
        }
        this->sink.Write(this->buffer);
    }

private:
    NByteSink& sink;
    quint32 key;
    size_t place = 0; // in the number
    std::vector<quint8> buffer;
};

[[nodiscard]] QByteArray MakeMagic(quint8 version)
{
    return QByteArrayLiteral("RGSSAD\0") + static_cast<char>(version);
}

// RPG Maker XP and VX: each file follows its name.
void WriteOldPack(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    quint32 key = 0xDEADCAFE;
    const auto mix = [&key](quint32 value)
    {
        const quint32 mixed = value ^ key;
        key = GetNextKey(key);
        return mixed;
    };
    out.Write(MakeMagic(1));
    for(const NPackItem& file : job.GetFiles())
    {
        const QByteArray name = NPackField::GetPath(file, '\\', MAX_NAME_SIZE);
        NByteBuilder header;
        header.AddLe(mix(static_cast<quint32>(name.size())));
        for(const char letter : name)
        {
            header.AddU8(static_cast<quint8>(mix(static_cast<quint8>(letter))));
        }
        header.AddLe(mix(NPackField::Fit<quint32>(file.size)));
        out.Write(header.GetBytes());
        NKeySink sink(out, key);
        input.Copy(file, sink);
    }
}

// RPG Maker VX Ace: a list comes first, and each file has its own key.
void WriteNewPack(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr quint8 VERSION = 3;
    constexpr quint32 START_KEY = 0x1234;
    constexpr quint32 LIST_KEY = START_KEY * 9 + 3;
    constexpr quint64 ITEM_SIZE = 16;
    const QList<NPackItem> files = job.GetFiles();
    std::vector<QByteArray> names;
    NByteBuilder header;
    header.AddBytes(MakeMagic(VERSION));
    header.AddLe(START_KEY);
    quint64 position = header.GetBytes().size() + ITEM_SIZE;
    for(const NPackItem& file : files)
    {
        names.push_back(NPackField::GetPath(file, '\\', MAX_NAME_SIZE));
        position += ITEM_SIZE + static_cast<quint64>(names.back().size());
    }
    quint32 fileKey = START_KEY;
    std::vector<quint32> fileKeys;
    for(qsizetype index = 0; index < files.size(); index++)
    {
        const QByteArray& name = names[static_cast<size_t>(index)];
        header.AddLe(NPackField::Fit<quint32>(position) ^ LIST_KEY);
        header.AddLe(NPackField::Fit<quint32>(files[index].size) ^ LIST_KEY);
        header.AddLe(fileKey ^ LIST_KEY);
        header.AddLe(static_cast<quint32>(name.size()) ^ LIST_KEY);
        for(qsizetype place = 0; place < name.size(); place++)
        {
            header.AddU8(static_cast<quint8>(static_cast<quint8>(name.at(place)) ^ (LIST_KEY >> (8 * (place % 4)))));
        }
        position += files[index].size;
        fileKeys.push_back(fileKey);
        fileKey = GetNextKey(fileKey);
    }
    for(quint64 place = 0; place < ITEM_SIZE; place += sizeof(quint32))
    {
        header.AddLe(LIST_KEY); // the end of the list
    }
    out.Write(header.GetBytes());
    for(qsizetype index = 0; index < files.size(); index++)
    {
        NKeySink sink(out, fileKeys[static_cast<size_t>(index)]);
        input.Copy(files[index], sink);
    }
}

}

QStringList NRpgMakerWriter::GetSuffixes() const
{
    return { QStringLiteral("rgssad"), QStringLiteral("rgss2a"), QStringLiteral("rgss3a") };
}

bool NRpgMakerWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NRpgMakerWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    if(job.suffix == QLatin1StringView("rgss3a"))
    {
        WriteNewPack(job, input, out);
    }
    else
    {
        WriteOldPack(job, input, out);
    }
}

}
