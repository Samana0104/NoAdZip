#include "NChmWriter.h"

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NLzxBlock.h"
#include "NPackField.h"
#include "NPackLayout.h"
#include "NParallelEncoder.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 LANGUAGE_ENGLISH = 0x409;
constexpr quint32 LANGUAGE_KOREAN = 0x412;
constexpr size_t FRAME_SIZE = NLzxBlock::FRAME_SIZE;
constexpr size_t INTERVAL_SIZE = NLzxBlock::HELP_FRAMES * FRAME_SIZE;
constexpr quint64 DIRECTORY_START = 0x78;
constexpr quint64 DIRECTORY_HEADER_SIZE = 0x54;
constexpr size_t CHUNK_SIZE = 4096;
constexpr quint32 NO_CHUNK = 0xFFFFFFFF;
const QByteArray STORAGE = QByteArrayLiteral("::DataSpace/Storage/MSCompressed/");
const QByteArray CLASS_ID = QByteArrayLiteral("{7FC28940-9D31-11D0-9B27-00A0C91E9C7C}");

struct NChmRecord
{
    QByteArray name;
    quint64 section = 0; // 0 is not packed
    quint64 offset = 0;
    quint64 size = 0;
};

// Packs the files as one stream. The decoder starts over after each interval.
class NHelpEncoder final : public NBlockEncoder
{
public:
    explicit NHelpEncoder(NPackLevel level)
        : level(level)
    {
    }

    [[nodiscard]] size_t GetBlockSize() const override
    {
        constexpr size_t INTERVALS = 8;
        return INTERVALS * INTERVAL_SIZE;
    }

    [[nodiscard]] NOrderedPool::NStep Encode(std::span<const quint8> data, [[maybe_unused]] size_t historySize, [[maybe_unused]] bool isLast, NByteSink& sink) override
    {
        std::vector<std::vector<quint8>> frames;
        for(size_t pos = 0; pos < data.size(); pos += INTERVAL_SIZE)
        {
            const size_t size = std::min(INTERVAL_SIZE, data.size() - pos);
            std::ranges::move(NLzxBlock::PackHelp(data.subspan(pos, size), this->level), std::back_inserter(frames));
            Advance(size);
        }
        return [this, frames = std::move(frames), &sink]
        {
            for(const std::vector<quint8>& frame : frames)
            {
                this->offsets.push_back(this->packedSize);
                this->packedSize += frame.size();
                sink.Write(frame);
            }
        };
    }

    [[nodiscard]] const std::vector<quint64>& GetOffsets() const
    {
        return this->offsets;
    }

    [[nodiscard]] quint64 GetPackedSize() const
    {
        return this->packedSize;
    }

private:
    NPackLevel level;
    std::vector<quint64> offsets; // of the frames
    quint64 packedSize = 0;
};

// Numbers in the directory have 7 bits in each byte, the highest first.
void AddNumber(NByteBuilder& out, quint64 value)
{
    constexpr int BITS = 7;
    const int count = std::max(1, (static_cast<int>(std::bit_width(value)) + BITS - 1) / BITS);
    for(int index = count - 1; index >= 0; index--)
    {
        const quint8 part = static_cast<quint8>(value >> (index * BITS) & 0x7F);
        out.AddU8(static_cast<quint8>(part | (index > 0 ? 0x80 : 0)));
    }
}

// One part of the directory: sorted entries, and at the end the places of some of them for a faster search
class NDirectoryChunk final
{
public:
    explicit NDirectoryChunk(const QByteArray& firstName)
        : firstName(firstName)
    {
    }

    [[nodiscard]] bool TryAdd(const std::vector<quint8>& entry, size_t headerSize)
    {
        constexpr size_t STEP = 5; // every fifth entry has a place
        const size_t placeCount = this->places.size() + (this->count > 0 && this->count % STEP == 0 ? 1 : 0);
        const bool canAdd = headerSize + this->entries.GetBytes().size() + entry.size() + (placeCount + 1) * sizeof(quint16) <= CHUNK_SIZE;
        if(canAdd)
        {
            if(placeCount > this->places.size())
            {
                this->places.push_back(static_cast<quint16>(this->entries.GetBytes().size()));
            }
            this->entries.AddBytes(entry);
            this->count++;
        }
        return canAdd;
    }

    [[nodiscard]] const QByteArray& GetFirstName() const
    {
        return this->firstName;
    }

    // neighbors: what comes after the size of the free part
    void Write(NByteBuilder& out, const QByteArray& magic, const std::vector<quint32>& neighbors) const
    {
        const size_t used = magic.size() + sizeof(quint32) * (neighbors.size() + 1) + this->entries.GetBytes().size();
        const size_t placeSize = (this->places.size() + 1) * sizeof(quint16);
        out.AddBytes(magic);
        out.AddLe(static_cast<quint32>(CHUNK_SIZE - used));
        for(const quint32 neighbor : neighbors)
        {
            out.AddLe(neighbor);
        }
        out.AddBytes(this->entries.GetBytes());
        out.AddBytes(QByteArray(static_cast<qsizetype>(CHUNK_SIZE - used - placeSize), '\0'));
        for(const quint16 place : this->places | std::views::reverse)
        {
            out.AddLe(place);
        }
        out.AddLe(this->count);
    }

private:
    QByteArray firstName;
    NByteBuilder entries;
    std::vector<quint16> places;
    quint16 count = 0;
};

void AddEntry(std::vector<NDirectoryChunk>& chunks, const QByteArray& name, const std::vector<quint8>& entry, size_t headerSize)
{
    if(chunks.empty() || !chunks.back().TryAdd(entry, headerSize))
    {
        chunks.emplace_back(name);
        if(!chunks.back().TryAdd(entry, headerSize))
        {
            ThrowUnsupported(QString::fromUtf8(name));
        }
    }
}

// Entries are sorted without looking at the case.
std::vector<quint8> MakeDirectory(const std::vector<NChmRecord>& records, quint32 language)
{
    constexpr size_t LIST_HEADER = 20;
    constexpr size_t INDEX_HEADER = 8;
    constexpr quint32 VERSION = 1;
    constexpr quint32 UNKNOWN = 10;
    constexpr quint32 DENSITY = 2;
    std::vector<std::vector<NDirectoryChunk>> levels(1);
    for(const NChmRecord& record : records)
    {
        NByteBuilder entry;
        AddNumber(entry, static_cast<quint64>(record.name.size()));
        entry.AddBytes(record.name);
        AddNumber(entry, record.section);
        AddNumber(entry, record.offset);
        AddNumber(entry, record.size);
        AddEntry(levels.front(), record.name, entry.GetBytes(), LIST_HEADER);
    }
    quint32 levelStart = 0;
    while(levels.back().size() > 1)
    {
        std::vector<NDirectoryChunk> index;
        quint32 number = levelStart;
        for(const NDirectoryChunk& chunk : levels.back())
        {
            NByteBuilder entry;
            AddNumber(entry, static_cast<quint64>(chunk.GetFirstName().size()));
            entry.AddBytes(chunk.GetFirstName());
            AddNumber(entry, number++);
            AddEntry(index, chunk.GetFirstName(), entry.GetBytes(), INDEX_HEADER);
        }
        levelStart = number;
        levels.push_back(std::move(index));
    }
    const quint32 listCount = static_cast<quint32>(levels.front().size());
    const quint32 totalCount = levelStart + 1; // The last level is a single chunk.

    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("ITSP"));
    out.AddLe(VERSION);
    out.AddLe(static_cast<quint32>(DIRECTORY_HEADER_SIZE));
    out.AddLe(UNKNOWN);
    out.AddLe(static_cast<quint32>(CHUNK_SIZE));
    out.AddLe(DENSITY);
    out.AddLe(static_cast<quint32>(levels.size()));
    out.AddLe(levels.size() > 1 ? totalCount - 1 : NO_CHUNK);
    out.AddLe(quint32{ 0 }); // the first list
    out.AddLe(listCount - 1);
    out.AddLe(NO_CHUNK);
    out.AddLe(totalCount);
    out.AddLe(language);
    out.AddBytes(QByteArray::fromHex("6a92025d2e21d0119df900a0c922e6ec"));
    out.AddLe(static_cast<quint32>(DIRECTORY_HEADER_SIZE));
    out.AddLe(NO_CHUNK);
    out.AddLe(NO_CHUNK);
    out.AddLe(NO_CHUNK);
    for(quint32 number = 0; number < listCount; number++)
    {
        const quint32 previous = number > 0 ? number - 1 : NO_CHUNK;
        const quint32 next = number + 1 < listCount ? number + 1 : NO_CHUNK;
        levels.front()[number].Write(out, QByteArrayLiteral("PMGL"), { 0, previous, next });
    }
    for(const std::vector<NDirectoryChunk>& level : levels | std::views::drop(1))
    {
        for(const NDirectoryChunk& chunk : level)
        {
            chunk.Write(out, QByteArrayLiteral("PMGI"), {});
        }
    }
    return out.GetBytes();
}

QByteArray ToUtf16(const QString& text)
{
    NByteBuilder out;
    for(const QChar letter : text)
    {
        out.AddLe(quint16{ letter.unicode() });
    }
    const std::vector<quint8>& bytes = out.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

QByteArray MakeSectionNames()
{
    NByteBuilder names;
    const std::array<QString, 2> sections{ QStringLiteral("Uncompressed"), QStringLiteral("MSCompressed") };
    names.AddLe(quint16{ 0 });
    names.AddLe(static_cast<quint16>(sections.size()));
    for(const QString& section : sections)
    {
        names.AddLe(static_cast<quint16>(section.size()));
        names.AddBytes(ToUtf16(section));
        names.AddLe(quint16{ 0 });
    }
    NByteBuilder out;
    out.AddLe(static_cast<quint16>(names.GetBytes().size() / sizeof(quint16)));
    out.AddBytes(std::span(names.GetBytes()).subspan(sizeof(quint16)));
    return QByteArray(reinterpret_cast<const char*>(out.GetBytes().data()), static_cast<qsizetype>(out.GetBytes().size()));
}

QByteArray MakeControl()
{
    constexpr quint32 VERSION = 2;
    constexpr quint32 VALUES = 6;
    constexpr quint32 CACHE_SIZE = 1;
    NByteBuilder out;
    out.AddLe(VALUES);
    out.AddBytes(QByteArrayLiteral("LZXC"));
    out.AddLe(VERSION);
    out.AddLe(static_cast<quint32>(NLzxBlock::HELP_FRAMES)); // until the decoder starts over
    out.AddLe(static_cast<quint32>(NLzxBlock::HELP_FRAMES)); // the window
    out.AddLe(CACHE_SIZE);
    out.AddLe(quint32{ 0 });
    return QByteArray(reinterpret_cast<const char*>(out.GetBytes().data()), static_cast<qsizetype>(out.GetBytes().size()));
}

std::vector<quint8> MakeResetTable(const std::vector<quint64>& offsets, quint64 size, quint64 packedSize)
{
    constexpr quint32 VERSION = 2;
    constexpr quint32 HEADER_SIZE = 0x28;
    NByteBuilder out;
    out.AddLe(VERSION);
    out.AddLe(static_cast<quint32>(offsets.size()));
    out.AddLe(static_cast<quint32>(sizeof(quint64)));
    out.AddLe(HEADER_SIZE);
    out.AddLe(size);
    out.AddLe(packedSize);
    out.AddLe(quint64{ FRAME_SIZE });
    for(const quint64 offset : offsets)
    {
        out.AddLe(offset);
    }
    return out.GetBytes();
}

// What the help window of Windows shows when it opens the file
class NHelpSettings final
{
public:
    explicit NHelpSettings(const NPackJob& job)
        : title(job.values.value(QStringLiteral("title")))
    {
        for(const NPackItem& file : job.GetFiles())
        {
            const QString name = file.path.toLower();
            this->newest = std::max(this->newest, file.modified);
            Choose(this->contents, file.path, name.endsWith(QLatin1StringView(".hhc")), false);
            Choose(this->index, file.path, name.endsWith(QLatin1StringView(".hhk")), false);
            const bool isMain = name.startsWith(QLatin1StringView("index.htm")) || name.startsWith(QLatin1StringView("default.htm"));
            Choose(this->page, file.path, name.endsWith(QLatin1StringView(".htm")) || name.endsWith(QLatin1StringView(".html")), isMain);
        }
    }

    [[nodiscard]] quint32 GetLanguage() const
    {
        const QString all = this->title + this->contents + this->index + this->page;
        const bool isAscii = std::ranges::all_of(all, [](QChar letter)
                                                 {
                                                     return letter.unicode() < 0x80;
                                                 });
        return isAscii ? LANGUAGE_ENGLISH : LANGUAGE_KOREAN;
    }

    [[nodiscard]] QByteArray Make() const
    {
        constexpr quint32 VERSION = 3;
        NByteBuilder out;
        out.AddLe(VERSION);
        NByteBuilder time;
        time.AddLe(static_cast<quint32>(NTimeEncoder::ToUnix(this->newest)));
        AddPart(out, NPart::TIME, time.GetBytes());
        AddText(out, NPart::CONTENTS, this->contents);
        AddText(out, NPart::INDEX, this->index);
        AddText(out, NPart::PAGE, this->page);
        AddText(out, NPart::TITLE, this->title);
        NByteBuilder language;
        language.AddLe(GetLanguage());
        language.AddLe(quint32{ 0 });
        language.AddLe(quint32{ 0 }); // no full text search
        language.AddLe(quint32{ 0 });
        language.AddLe(quint32{ 0 });
        language.AddLe(NTimeEncoder::ToFileTime(this->newest));
        language.AddLe(quint64{ 0 });
        AddPart(out, NPart::LANGUAGE, language.GetBytes());
        return QByteArray(reinterpret_cast<const char*>(out.GetBytes().data()), static_cast<qsizetype>(out.GetBytes().size()));
    }

    [[nodiscard]] bool HasPage() const
    {
        return !this->page.isEmpty();
    }

private:
    enum class NPart : quint16
    {
        CONTENTS = 0,
        INDEX = 1,
        PAGE = 2,
        TITLE = 3,
        LANGUAGE = 4,
        TIME = 10
    };

    static void Choose(QString& choice, const QString& path, bool canBe, bool isBetter)
    {
        if(canBe && (choice.isEmpty() || isBetter))
        {
            choice = path;
        }
    }

    static void AddPart(NByteBuilder& out, NPart part, const std::vector<quint8>& data)
    {
        out.AddLe(static_cast<quint16>(part));
        out.AddLe(NPackField::Fit<quint16>(data.size()));
        out.AddBytes(data);
    }

    static void AddText(NByteBuilder& out, NPart part, const QString& text)
    {
        if(!text.isEmpty())
        {
            NByteBuilder data;
            data.AddBytes(NPackField::GetDosName(text) + '\0');
            AddPart(out, part, data.GetBytes());
        }
    }

    QString title;
    QString contents;
    QString index;
    QString page;
    QDateTime newest;
};

std::vector<quint8> MakeHeader(quint64 directorySize, quint64 dataStart, quint64 fileSize, quint32 language, const QDateTime& time)
{
    constexpr quint32 VERSION = 3;
    constexpr quint32 HEADER_SIZE = 0x60;
    constexpr quint64 SIZE_PART = 0x18;
    constexpr quint32 SIZE_MAGIC = 0x1FE;
    NByteBuilder out;
    out.AddBytes(QByteArrayLiteral("ITSF"));
    out.AddLe(VERSION);
    out.AddLe(HEADER_SIZE);
    out.AddLe(quint32{ 1 });
    out.AddBe(static_cast<quint32>(NTimeEncoder::ToUnix(time)));
    out.AddLe(language);
    out.AddBytes(QByteArray::fromHex("10fd017caa7bd0119e0c00a0c922e6ec"));
    out.AddBytes(QByteArray::fromHex("11fd017caa7bd0119e0c00a0c922e6ec"));
    out.AddLe(quint64{ HEADER_SIZE });
    out.AddLe(SIZE_PART);
    out.AddLe(DIRECTORY_START);
    out.AddLe(directorySize);
    out.AddLe(dataStart);
    out.AddLe(SIZE_MAGIC);
    out.AddLe(quint32{ 0 });
    out.AddLe(fileSize);
    out.AddLe(quint64{ 0 });
    return out.GetBytes();
}

}

QStringList NChmWriter::GetSuffixes() const
{
    return { QStringLiteral("chm") };
}

QList<NPackSlot> NChmWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return {
        { .key = NPackSlot::MAIN, .patterns = {}, .choices = {}, .value = {} },
        { .key = QStringLiteral("title"), .kind = NSlotKind::ONE_TEXT, .patterns = {}, .choices = {}, .value = {} },
    };
}

void NChmWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const QString settingsName = QStringLiteral("#SYSTEM");
    const NHelpSettings settings(job);
    std::vector<NChmRecord> records;
    NPackLayout stored;
    const auto addStored = [&](const QByteArray& name, const QByteArray& data)
    {
        records.push_back({ name, 0, stored.GetSize(), static_cast<quint64>(data.size()) });
        stored.AddData(data);
    };

    NPackLayout content;
    QDateTime newest;
    bool hasSettings = false;
    records.push_back({ QByteArrayLiteral("/") });
    for(const NPackItem& item : job.items)
    {
        if(item.slot != NPackSlot::MAIN)
        {
            continue;
        }
        if(item.IsLink())
        {
            ThrowUnsupported(item.path);
        }
        const QByteArray name = '/' + NPackField::GetPath(item, '/');
        newest = std::max(newest, item.modified);
        hasSettings = hasSettings || item.path == settingsName;
        if(item.isDirectory)
        {
            records.push_back({ name + '/' });
        }
        else if(item.path == settingsName)
        {
            addStored(name, input.Read(item)); // The help window reads this one before it can unpack anything.
        }
        else
        {
            records.push_back({ name, 1, content.GetSize(), item.size });
            content.AddFile(item);
        }
    }
    if(!hasSettings && settings.HasPage())
    {
        addStored('/' + settingsName.toUtf8(), settings.Make());
    }

    const quint64 realSize = content.GetSize();
    content.Align(FRAME_SIZE); // Decoders always read whole frames.
    NByteBuilder contentSize;
    contentSize.AddLe(realSize);
    addStored(QByteArrayLiteral("::DataSpace/NameList"), MakeSectionNames());
    addStored(STORAGE + "ControlData", MakeControl());
    addStored(STORAGE + "SpanInfo", QByteArray(reinterpret_cast<const char*>(contentSize.GetBytes().data()), sizeof(quint64)));
    // Only half of the name is there in all help files, since its size was counted in letters.
    addStored(STORAGE + "Transform/List", ToUtf16(QString::fromLatin1(CLASS_ID)).first(CLASS_ID.size()));
    records.push_back({ STORAGE + "Transform/" + CLASS_ID + "/InstanceData/" });
    const quint64 frameCount = content.GetSize() / FRAME_SIZE;
    const quint64 tableStart = stored.GetSize();
    const quint64 tableSize = MakeResetTable({}, 0, 0).size() + frameCount * sizeof(quint64);
    records.push_back({ STORAGE + "Transform/" + CLASS_ID + "/InstanceData/ResetTable", 0, tableStart, tableSize });
    stored.AddZeros(tableSize);
    const QByteArray contentName = STORAGE + "Content";
    records.push_back({ contentName, 0, stored.GetSize(), content.GetSize() * 2 + FRAME_SIZE }); // more than it can be
    std::ranges::stable_sort(records, {}, [](const NChmRecord& record)
                             {
                                 return record.name.toLower();
                             });

    // The directory comes first, and only the size of the packed data is missing in it.
    const quint32 language = settings.GetLanguage();
    const quint64 directorySize = MakeDirectory(records, language).size();
    const quint64 dataStart = DIRECTORY_START + directorySize;
    out.Write(std::vector<quint8>(static_cast<size_t>(dataStart), 0));
    stored.Write(input, out);
    const NSourcePtr source = content.Open(input);
    NHelpEncoder encoder(job.level);
    NParallelEncoder::Run(*source, encoder, out);

    const auto found = std::ranges::find(records, contentName, &NChmRecord::name);
    found->size = encoder.GetPackedSize();
    const std::vector<quint8> directory = MakeDirectory(records, language);
    out.WriteAt(dataStart + tableStart, MakeResetTable(encoder.GetOffsets(), realSize, encoder.GetPackedSize()));
    out.WriteAt(0, MakeHeader(directory.size(), dataStart, out.GetPos(), language, newest));
    out.WriteAt(DIRECTORY_START, directory);
}

}
