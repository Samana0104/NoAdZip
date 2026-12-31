#include "NRpgMakerFormat.h"

#include "NFileSource.h"
#include "NGamePack.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 8;
constexpr quint8 NEWEST_VERSION = 3;

// The numbers that everything is mixed with. Each one is made from the one before.
class NPackKey final
{
public:
    explicit NPackKey(quint32 start)
        : value(start)
    {
    }

    [[nodiscard]] quint32 Next()
    {
        const quint32 result = this->value;
        this->value = this->value * 7 + 3;
        return result;
    }

    [[nodiscard]] quint32 Get() const
    {
        return this->value;
    }

private:
    quint32 value;
};

class NKeySource final : public NByteSource
{
public:
    NKeySource(NSourcePtr source, quint32 key)
        : source(std::move(source))
        , key(key)
    {
    }

    [[nodiscard]] size_t Read(quint8* out, size_t size) override
    {
        const size_t count = this->source->Read(out, size);
        for(size_t index = 0; index < count; index++)
        {
            if(this->position % sizeof(quint32) == 0)
            {
                this->word = this->key.Next();
            }
            out[index] ^= static_cast<quint8>(this->word >> (8 * (this->position % sizeof(quint32))));
            this->position++;
        }
        return count;
    }

private:
    NSourcePtr source;
    NPackKey key;
    quint32 word = 0;
    quint64 position = 0;
};

void AddItem(NPackedReader& reader, const NFileReaderPtr& file, const QByteArray& name, const NExtent& data, quint32 key)
{
    if(data.offset > file->GetSize() || data.size > file->GetSize() - data.offset)
    {
        ThrowDamaged();
    }
    NArchiveEntry entry;
    entry.path = NGamePack::CleanPath(name);
    entry.size = static_cast<qint64>(data.size);
    reader.AddFile(std::move(entry), data.size, std::nullopt, [file, data, key]
                   {
                       NSourcePtr source = std::make_unique<NKeySource>(std::make_unique<NFileSource>(file, data.offset, data.size), key);
                       return source;
                   });
}

// RPG Maker XP and VX: each file follows its name.
void ReadOldPack(NPackedReader& reader, const NFileReaderPtr& file)
{
    constexpr quint32 START_KEY = 0xDEADCAFE;
    constexpr quint32 MAX_NAME_SIZE = 4096;
    NPackKey key(START_KEY);
    quint64 position = HEADER_SIZE;
    while(position < file->GetSize())
    {
        const quint32 nameSize = NByteParser(file->ReadBlock(position, sizeof(quint32))).ReadLe32() ^ key.Next();
        if(nameSize > MAX_NAME_SIZE)
        {
            ThrowDamaged();
        }
        NByteParser fields(file->ReadBlock(position + sizeof(quint32), nameSize + sizeof(quint32)));
        QByteArray name = fields.ReadBytes(nameSize);
        for(char& letter : name)
        {
            letter = static_cast<char>(static_cast<quint8>(letter) ^ static_cast<quint8>(key.Next()));
        }
        const quint64 size = fields.ReadLe32() ^ key.Next();
        position += nameSize + 2 * sizeof(quint32);
        AddItem(reader, file, name, { position, size }, key.Get());
        position += size;
    }
}

// RPG Maker VX Ace: a list comes first, and each file has its own key.
void ReadNewPack(NPackedReader& reader, const NFileReaderPtr& file)
{
    constexpr quint64 ITEM_SIZE = 16;
    constexpr quint32 MAX_NAME_SIZE = 4096;
    const quint32 key = NByteParser(file->ReadBlock(HEADER_SIZE, sizeof(quint32))).ReadLe32() * 9 + 3;
    quint64 position = HEADER_SIZE + sizeof(quint32);
    while(true)
    {
        const quint64 offset = NByteParser(file->ReadBlock(position, sizeof(quint32))).ReadLe32() ^ key;
        if(offset == 0)
        {
            break;
        }
        NByteParser fields(file->ReadBlock(position, ITEM_SIZE));
        fields.Skip(sizeof(quint32));
        const quint64 size = fields.ReadLe32() ^ key;
        const quint32 fileKey = fields.ReadLe32() ^ key;
        const quint32 nameSize = fields.ReadLe32() ^ key;
        if(nameSize > MAX_NAME_SIZE)
        {
            ThrowDamaged();
        }
        QByteArray name = file->ReadBlock(position + ITEM_SIZE, nameSize);
        for(qsizetype index = 0; index < name.size(); index++)
        {
            name[index] = static_cast<char>(static_cast<quint8>(name.at(index)) ^ static_cast<quint8>(key >> (8 * (index % 4))));
        }
        AddItem(reader, file, name, { offset, size }, fileKey);
        position += ITEM_SIZE + nameSize;
    }
}

}

QStringList NRpgMakerFormat::GetSuffixes() const
{
    return { QStringLiteral("rgssad"), QStringLiteral("rgss2a"), QStringLiteral("rgss3a") };
}

bool NRpgMakerFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, HEADER_SIZE);
    const bool isMatch = head.startsWith(QByteArrayLiteral("RGSSAD\0")) && (head.endsWith('\x01') || head.endsWith(static_cast<char>(NEWEST_VERSION)));
    return isMatch;
}

NArchiveReaderPtr NRpgMakerFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    if(file->Peek(0, HEADER_SIZE).endsWith(static_cast<char>(NEWEST_VERSION)))
    {
        ReadNewPack(*reader, file);
    }
    else
    {
        ReadOldPack(*reader, file);
    }
    return reader;
}

}
