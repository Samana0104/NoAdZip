#include "NWwiseBankFormat.h"

#include <QtEndian>

#include "NGamePack.h"
#include "NProgramFile.h"
#include "NWwiseSound.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 PART_HEAD_SIZE = 8;

// Adds a sound in a form that other programs can play. Other data stays as it is.
void AddSound(NPackedReader& reader, const NFileReaderPtr& file, const QString& path, const NExtent& data)
{
    constexpr quint64 RIFF_HEAD_SIZE = 8;
    constexpr quint64 MAX_SOUND_SIZE = 512ULL * 1024 * 1024;
    const QByteArray start = file->Peek(data.offset, static_cast<size_t>(std::min<quint64>(data.size, NWwiseSound::START_SIZE)));
    if(!start.startsWith("RIFF") || data.size < NWwiseSound::START_SIZE || data.size > MAX_SOUND_SIZE)
    {
        const QString suffix = start.startsWith("MIDI") ? QStringLiteral("mid.bin") : start.startsWith("BKHD") ? QStringLiteral("bnk")
                                                                                                               : NProgramFile::GuessSuffix(start);
        NGamePack::AddStored(reader, file, path + QLatin1Char('.') + suffix, data);
        return;
    }
    // A bank can have only the start of a sound. The whole one is in a file of its own.
    const bool isCut = qFromLittleEndian<quint32>(start.constData() + sizeof(quint32)) > data.size - RIFF_HEAD_SIZE;
    const QString name = (isCut ? QStringLiteral("Starts/") : QString()) + path + QLatin1Char('.') + NWwiseSound::GetSuffix(start);
    NGamePack::AddMade(reader, name, NArchiveEntry::UNKNOWN_SIZE, [file, data]
                       {
                           const NWwiseSound sound(file->ReadBlock(data.offset, data.size));
                           const QByteArray made = sound.MakeFile();
                           return made;
                       });
}

[[nodiscard]] NArchiveReaderPtr OpenBank(const NFileReaderPtr& file)
{
    constexpr quint64 ITEM_SIZE = 12;
    auto reader = std::make_unique<NPackedReader>();
    QByteArray list;
    NExtent sounds;
    std::vector<std::pair<QByteArray, NExtent>> others;
    for(quint64 pos = 0; pos + PART_HEAD_SIZE <= file->GetSize();)
    {
        NByteParser head(file->ReadBlock(pos, PART_HEAD_SIZE));
        const QByteArray name = head.ReadBytes(4);
        const NExtent part{ pos + PART_HEAD_SIZE, head.ReadLe32() };
        if(part.size > file->GetSize() - part.offset)
        {
            ThrowDamaged();
        }
        if(name == "DIDX")
        {
            list = file->ReadBlock(part.offset, part.size);
        }
        else if(name == "DATA")
        {
            sounds = part;
        }
        else
        {
            others.emplace_back(name, part);
        }
        pos = part.offset + part.size;
    }
    for(NByteParser items(list); items.GetLeft() >= ITEM_SIZE;)
    {
        const quint32 id = items.ReadLe32();
        const quint64 offset = items.ReadLe32();
        const quint64 size = items.ReadLe32();
        if(offset > sounds.size || size > sounds.size - offset)
        {
            ThrowDamaged();
        }
        AddSound(*reader, file, QString::number(id), { sounds.offset + offset, size });
    }
    for(const auto& [name, part] : others)
    {
        NGamePack::AddStored(*reader, file, QStringLiteral("Parts/") + NProgramFile::CleanName(QString::fromLatin1(name)) + QStringLiteral(".bin"), part);
    }
    return reader;
}

class NPackParser final
{
public:
    explicit NPackParser(NFileReaderPtr file)
        : file(std::move(file))
    {
    }

    [[nodiscard]] NArchiveReaderPtr Parse()
    {
        constexpr quint64 PART_COUNT = 4; // languages, banks, sounds, and sounds with long numbers
        constexpr quint64 SHORT_HEAD_SIZE = 16;
        constexpr quint64 MAX_HEAD_SIZE = 256ULL * 1024 * 1024;
        NByteParser start(this->file->ReadBlock(0, PART_HEAD_SIZE));
        start.Skip(4);
        const quint64 headSize = start.ReadLe32();
        if(headSize > MAX_HEAD_SIZE)
        {
            ThrowDamaged();
        }
        NByteParser head(this->file->ReadBlock(PART_HEAD_SIZE, headSize));
        head.Skip(sizeof(quint32)); // the version
        std::array<quint64, PART_COUNT> sizes{};
        quint64 sum = SHORT_HEAD_SIZE;
        for(size_t index = 0; index < sizes.size(); index++)
        {
            if(index + 1 == sizes.size() && sum == headSize)
            {
                break; // Old packs do not have the last part.
            }
            sizes[index] = head.ReadLe32();
            sum += sizes[index];
        }
        ReadLanguages(head.ReadBytes(sizes[0]));
        for(size_t index = 1; index < sizes.size(); index++)
        {
            ReadFiles(head.ReadBytes(sizes[index]), index + 1 == sizes.size());
        }
        return std::move(this->reader);
    }

private:
    void ReadLanguages(const QByteArray& data)
    {
        constexpr quint64 ITEM_SIZE = 8;
        NByteParser list(data);
        const quint32 count = list.GetLeft() == 0 ? 0 : list.ReadLe32();
        NGamePack::CheckCount(count, ITEM_SIZE, list.GetLeft());
        for(quint32 index = 0; index < count; index++)
        {
            const quint64 offset = list.ReadLe32();
            const quint32 id = list.ReadLe32();
            NByteParser text(data);
            text.Seek(offset);
            QString name;
            const bool isWide = text.GetLeft() >= 2 && data[static_cast<qsizetype>(offset) + 1] == '\0';
            if(isWide)
            {
                for(quint16 letter = text.ReadLe16(); letter != 0; letter = text.ReadLe16())
                {
                    name += QChar(letter);
                }
            }
            else
            {
                name = QString::fromUtf8(text.ReadCString());
            }
            this->languages[id] = name;
        }
    }

    void ReadFiles(const QByteArray& data, bool hasLongIds)
    {
        static constexpr QLatin1StringView ALL_LANGUAGES{ "sfx" };
        const quint64 itemSize = hasLongIds ? 24 : 20;
        NByteParser list(data);
        const quint32 count = list.GetLeft() == 0 ? 0 : list.ReadLe32();
        NGamePack::CheckCount(count, itemSize, list.GetLeft());
        for(quint32 index = 0; index < count; index++)
        {
            const quint64 id = hasLongIds ? list.ReadLe64() : list.ReadLe32();
            const quint64 unit = list.ReadLe32();
            const quint64 size = list.ReadLe32();
            const quint64 offset = list.ReadLe32() * std::max<quint64>(unit, 1);
            const QString language = this->languages.value(list.ReadLe32());
            const QString folder = language.isEmpty() || language == ALL_LANGUAGES ? QString() : NGamePack::CleanPath(language) + QLatin1Char('/');
            if(offset > this->file->GetSize() || size > this->file->GetSize() - offset)
            {
                ThrowDamaged();
            }
            AddSound(*this->reader, this->file, folder + QString::number(id), { offset, size });
        }
    }

    NFileReaderPtr file;
    QHash<quint32, QString> languages;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
};

}

QStringList NWwiseBankFormat::GetSuffixes() const
{
    return { QStringLiteral("bnk"), QStringLiteral("pck") };
}

bool NWwiseBankFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray start = file.Peek(0, PART_HEAD_SIZE);
    const bool isMatch = static_cast<quint64>(start.size()) == PART_HEAD_SIZE && (start.startsWith("BKHD") || start.startsWith("AKPK")) && qFromLittleEndian<quint32>(start.constData() + 4) <= file.GetSize() - PART_HEAD_SIZE;
    return isMatch;
}

NArchiveReaderPtr NWwiseBankFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = file->Peek(0, 4) == "AKPK" ? NPackParser(file).Parse() : OpenBank(file);
    return reader;
}

}
