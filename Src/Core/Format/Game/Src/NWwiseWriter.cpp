#include "NWwiseWriter.h"

#include <QFileInfo>

#include "NByteBuilder.h"
#include "NPackField.h"
#include "NShortSound.h"
#include "NWwiseSound.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 ALIGNMENT = 16;
constexpr QLatin1StringView PARTS{ "parts" };
constexpr QLatin1StringView BANK{ "bnk" };

// A file in the new pack
class NItem final
{
public:
    NItem(const NPackItem& item, const NPackInput& input)
        : item(item)
        , id(MakeId(QFileInfo(item.path).completeBaseName()))
    {
        QByteArray start(NWwiseSound::START_SIZE, '\0');
        const size_t count = input.Open(item)->ReadFully(reinterpret_cast<quint8*>(start.data()), NWwiseSound::START_SIZE);
        start.truncate(static_cast<qsizetype>(count));
        static const QStringList OTHERS{ QStringLiteral("bnk"), QStringLiteral("bin"), QStringLiteral("wem") };
        if(!NWwiseSound::IsMatch(start) && !OTHERS.contains(QFileInfo(item.path).suffix().toLower()))
        {
            this->sound.emplace(item);
            this->head = MakeHead(*this->sound);
        }
    }

    [[nodiscard]] quint32 GetId() const
    {
        return this->id;
    }

    [[nodiscard]] quint64 GetSize() const
    {
        return this->sound ? static_cast<quint64>(this->head.size()) + this->sound->GetSize() : this->item.size;
    }

    void Write(const NPackInput& input, NFileWriter& out) const
    {
        if(!this->sound)
        {
            input.Copy(this->item, out);
            return;
        }
        out.Write(this->head);
        this->sound->Write(input.GetMonitor(), out);
    }

private:
    // Our names are the numbers. Other names become numbers in the same way as in Wwise.
    [[nodiscard]] static quint32 MakeId(const QString& name)
    {
        constexpr quint32 START = 2166136261;
        constexpr quint32 FACTOR = 16777619;
        bool isNumber = false;
        quint32 id = name.toUInt(&isNumber);
        if(!isNumber)
        {
            id = START;
            for(const char letter : name.toLower().toUtf8())
            {
                id = id * FACTOR ^ static_cast<quint8>(letter);
            }
        }
        return id;
    }

    [[nodiscard]] static QByteArray MakeHead(const NShortSound& sound)
    {
        constexpr quint16 LONG_FORMAT = 0xFFFE;
        constexpr quint32 FORMAT_SIZE = 24;
        constexpr quint16 EXTRA_SIZE = 6;
        constexpr quint32 HEAD_SIZE = 44;
        constexpr quint32 HAS_SPEAKERS = 1 << 8;
        constexpr unsigned SPEAKER_SHIFT = 12;
        constexpr quint32 SAMPLE_SIZE = 2;
        const quint32 channels = sound.GetChannels();
        const quint32 size = NPackField::Fit<quint32>(sound.GetSize());
        NByteBuilder head;
        head.AddBytes(QByteArrayLiteral("RIFF"));
        head.AddLe(NPackField::Fit<quint32>(quint64{ size } + HEAD_SIZE));
        head.AddBytes(QByteArrayLiteral("WAVEfmt "));
        head.AddLe(FORMAT_SIZE);
        head.AddLe(LONG_FORMAT);
        head.AddLe(static_cast<quint16>(channels));
        head.AddLe(sound.GetRate());
        head.AddLe(sound.GetRate() * channels * SAMPLE_SIZE);
        head.AddLe(static_cast<quint16>(channels * SAMPLE_SIZE));
        head.AddLe(static_cast<quint16>(SAMPLE_SIZE * 8));
        head.AddLe(EXTRA_SIZE);
        head.AddLe(quint16{ 0 });
        head.AddLe(channels | HAS_SPEAKERS | sound.GetSpeakers() << SPEAKER_SHIFT);
        head.AddBytes(QByteArrayLiteral("data"));
        head.AddLe(size);
        return { reinterpret_cast<const char*>(head.GetBytes().data()), static_cast<qsizetype>(head.GetBytes().size()) };
    }

    NPackItem item;
    quint32 id;
    std::optional<NShortSound> sound; // empty if the file stays as it is
    QByteArray head;
};

// Programs look for the numbers in their order.
[[nodiscard]] std::vector<NItem> MakeItems(const QList<NPackItem>& files, const NPackInput& input)
{
    std::vector<NItem> items;
    for(const NPackItem& file : files)
    {
        items.emplace_back(file, input);
    }
    std::ranges::stable_sort(items, {}, &NItem::GetId);
    return items;
}

void Align(NFileWriter& out, quint64 start)
{
    out.Write(std::vector<quint8>((0 - (out.GetPos() - start)) % ALIGNMENT));
}

void WritePart(NFileWriter& out, const QByteArray& name, const QByteArray& data)
{
    NByteBuilder head;
    head.AddBytes(name);
    head.AddLe(NPackField::Fit<quint32>(static_cast<quint64>(data.size())));
    out.Write(head.GetBytes());
    out.Write(data);
}

}

QStringList NWwiseWriter::GetSuffixes() const
{
    return { BANK, QStringLiteral("wem") };
}

bool NWwiseWriter::CanPackMany() const
{
    return true;
}

QList<NPackSlot> NWwiseWriter::GetSlots(const QString& suffix) const
{
    if(suffix != BANK)
    {
        return { { NPackSlot::MAIN, NSlotKind::ONE_FILE, {}, true, {}, {} } };
    }
    return {
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
        { PARTS, NSlotKind::FILES, { QStringLiteral("Parts/????.bin") }, false, {}, {} },
    };
}

void NWwiseWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    if(job.suffix == BANK)
    {
        WriteBank(job, input, out);
        return;
    }
    const NItem item(job.GetFile(NPackSlot::MAIN), input);
    item.Write(input, out);
}

void NWwiseWriter::WriteBank(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    static const QByteArray HEAD = QByteArrayLiteral("BKHD");
    constexpr quint32 VERSION = 150;
    std::map<QByteArray, QByteArray> parts;
    for(const NPackItem& file : job.GetFiles(PARTS))
    {
        parts[QFileInfo(file.path).completeBaseName().toLatin1()] = input.Read(file);
    }
    const std::vector<NItem> items = MakeItems(job.GetFiles(), input);
    if(!parts.contains(HEAD))
    {
        NByteBuilder head;
        head.AddLe(VERSION);
        for(size_t index = 0; index < 4; index++)
        {
            head.AddLe(quint32{ 0 }); // the number of the bank, its language, the alignment, and the project
        }
        parts[HEAD] = QByteArray(reinterpret_cast<const char*>(head.GetBytes().data()), static_cast<qsizetype>(head.GetBytes().size()));
    }
    WritePart(out, HEAD, parts[HEAD]);

    NByteBuilder list;
    quint64 size = 0;
    for(const NItem& item : items)
    {
        size = (size + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
        list.AddLe(item.GetId());
        list.AddLe(NPackField::Fit<quint32>(size));
        list.AddLe(NPackField::Fit<quint32>(item.GetSize()));
        size += item.GetSize();
    }
    WritePart(out, QByteArrayLiteral("DIDX"), QByteArray(reinterpret_cast<const char*>(list.GetBytes().data()), static_cast<qsizetype>(list.GetBytes().size())));
    NByteBuilder dataHead;
    dataHead.AddBytes(QByteArrayLiteral("DATA"));
    dataHead.AddLe(NPackField::Fit<quint32>(size));
    out.Write(dataHead.GetBytes());
    const quint64 start = out.GetPos();
    for(const NItem& item : items)
    {
        Align(out, start);
        item.Write(input, out);
    }
    for(const auto& [name, data] : parts)
    {
        if(name != HEAD)
        {
            WritePart(out, name, data);
        }
    }
}

void NWwiseWriter::WritePack(const NPackJob& job, const NPackInput& input, NFileWriter& out)
{
    constexpr quint64 HEAD_SIZE = 28; // without the lists
    constexpr quint64 ITEM_SIZE = 20;
    constexpr quint32 VERSION = 1;
    QList<NPackItem> banks;
    QList<NPackItem> sounds;
    for(const NPackItem& file : job.GetFiles())
    {
        (QFileInfo(file.path).suffix().toLower() == BANK ? banks : sounds).push_back(file);
    }
    NByteBuilder languages;
    languages.AddLe(quint32{ 1 });
    languages.AddLe(quint32{ 12 }); // where the name starts
    languages.AddLe(quint32{ 0 });
    for(const char letter : std::string_view("sfx\0", 4))
    {
        languages.AddLe(quint16{ static_cast<quint8>(letter) });
    }

    const std::array<std::vector<NItem>, 2> lists{ MakeItems(banks, input), MakeItems(sounds, input) };
    const quint64 listsSize = languages.GetBytes().size() + (lists[0].size() + lists[1].size()) * ITEM_SIZE + 3 * sizeof(quint32);
    quint64 pos = HEAD_SIZE + listsSize;
    NByteBuilder head;
    head.AddBytes(QByteArrayLiteral("AKPK"));
    head.AddLe(NPackField::Fit<quint32>(pos - 2 * sizeof(quint32)));
    head.AddLe(VERSION);
    head.AddLe(static_cast<quint32>(languages.GetBytes().size()));
    for(const std::vector<NItem>& list : lists)
    {
        head.AddLe(NPackField::Fit<quint32>(list.size() * ITEM_SIZE + sizeof(quint32)));
    }
    head.AddLe(static_cast<quint32>(sizeof(quint32))); // the list of sounds with long numbers
    head.AddBytes(languages.GetBytes());
    for(const std::vector<NItem>& list : lists)
    {
        head.AddLe(NPackField::Fit<quint32>(list.size()));
        for(const NItem& item : list)
        {
            pos = (pos + ALIGNMENT - 1) / ALIGNMENT * ALIGNMENT;
            head.AddLe(item.GetId());
            head.AddLe(static_cast<quint32>(ALIGNMENT)); // what the offsets count
            head.AddLe(NPackField::Fit<quint32>(item.GetSize()));
            head.AddLe(NPackField::Fit<quint32>(pos / ALIGNMENT));
            head.AddLe(quint32{ 0 }); // the language
            pos += item.GetSize();
        }
    }
    head.AddLe(quint32{ 0 });
    out.Write(head.GetBytes());
    for(const std::vector<NItem>& list : lists)
    {
        for(const NItem& item : list)
        {
            Align(out, 0);
            item.Write(input, out);
        }
    }
}

}
