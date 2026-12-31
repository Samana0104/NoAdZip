#include "NPowerPointShow.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NMemorySource.h"
#include "NNameDecoder.h"
#include "NOfficeArt.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 HEADER_SIZE = 8;

// The kinds of records
constexpr quint16 DOCUMENT = 0x3E8;
constexpr quint16 SLIDE_PLACE = 0x3F3;
constexpr quint16 NOTES_INFO = 0x3F1;
constexpr quint16 MACROS = 0x3FF;
constexpr quint16 MACROS_INFO = 0x400;
constexpr quint16 SOUNDS = 0x7E4;
constexpr quint16 SOUND = 0x7E6;
constexpr quint16 SOUND_DATA = 0x7E7;
constexpr quint16 WIDE_TEXT = 0xFA0;
constexpr quint16 NARROW_TEXT = 0xFA8;
constexpr quint16 NAME = 0xFBA;
constexpr quint16 SLIDE_LIST = 0xFF0;
constexpr quint16 EDIT = 0xFF5;
constexpr quint16 OBJECT = 0x1011;
constexpr quint16 PLACES = 0x1772;

}

NPowerPointShow::NPowerPointShow(const NCompoundStreams& streams, const QString& source)
    : user(streams.value(source + QStringLiteral("Current User")))
    , document(streams.value(source + QStringLiteral("PowerPoint Document")))
    , pictures(streams.value(source + QStringLiteral("Pictures")))
{
    ReadPlaces();
    const auto found = std::ranges::find_if(this->places, [this](const std::pair<const quint32, quint32>& place)
                                            {
                                                const bool isDocument = ReadNumbered(place.first).kind == DOCUMENT;
                                                return isDocument;
                                            });
    if(found == this->places.end())
    {
        ThrowDamaged();
    }
    this->main = Split(ReadNumbered(found->first).data);
}

NPowerPointShow::NRecord NPowerPointShow::ReadHeader(const QByteArray& bytes, quint32& size)
{
    constexpr quint16 CONTAINER = 0xF;
    NByteParser parser(bytes);
    const quint16 options = parser.ReadLe16();
    NRecord record;
    record.isContainer = (options & 0xF) == CONTAINER;
    record.instance = options >> 4;
    record.kind = parser.ReadLe16();
    size = parser.ReadLe32();
    return record;
}

std::vector<NPowerPointShow::NRecord> NPowerPointShow::Split(const QByteArray& data)
{
    std::vector<NRecord> records;
    NByteParser parser(data);
    while(parser.GetLeft() >= HEADER_SIZE)
    {
        quint32 size = 0;
        NRecord record = ReadHeader(parser.ReadBytes(HEADER_SIZE), size);
        record.data = parser.ReadBytes(std::min<quint64>(size, parser.GetLeft()));
        records.push_back(std::move(record));
    }
    return records;
}

NPowerPointShow::NRecord NPowerPointShow::ReadPlain(quint64 offset) const
{
    quint32 size = 0;
    NRecord record = ReadHeader(this->document->ReadBlock(offset, HEADER_SIZE), size);
    record.data = this->document->ReadBlock(offset + HEADER_SIZE, size);
    return record;
}

NPowerPointShow::NRecord NPowerPointShow::ReadNumbered(quint32 number) const
{
    const auto place = this->places.find(number);
    if(place == this->places.end())
    {
        ThrowDamaged();
    }
    if(!this->cipher)
    {
        NRecord record = ReadPlain(place->second);
        return record;
    }
    const auto toSpan = [](QByteArray& bytes)
    {
        return std::span(reinterpret_cast<quint8*>(bytes.data()), static_cast<size_t>(bytes.size()));
    };
    NRc4 stream = this->cipher->MakeCipher(number);
    QByteArray header = this->document->ReadBlock(place->second, HEADER_SIZE);
    stream.Apply(toSpan(header));
    quint32 size = 0;
    NRecord record = ReadHeader(header, size);
    record.data = this->document->ReadBlock(place->second + HEADER_SIZE, size);
    stream.Apply(toSpan(record.data));
    return record;
}

void NPowerPointShow::ReadPlaces()
{
    constexpr quint64 EDIT_OFFSET = 16;
    constexpr quint64 PREVIOUS_OFFSET = 8;
    constexpr quint64 CIPHER_OFFSET = 28;
    constexpr quint32 COUNT_SHIFT = 20;
    constexpr int MAX_EDITS = 10000;
    if(!this->user)
    {
        ThrowDamaged();
    }
    quint32 offset = NByteParser(this->user->ReadBlock(EDIT_OFFSET, sizeof(quint32))).ReadLe32();
    std::optional<quint32> cipherNumber;
    for(int count = 0; offset != 0; count++)
    {
        const NRecord edit = ReadPlain(offset);
        if(edit.kind != EDIT || count > MAX_EDITS)
        {
            ThrowDamaged();
        }
        NByteParser parser(edit.data);
        parser.Seek(PREVIOUS_OFFSET);
        const quint32 previous = parser.ReadLe32();
        const NRecord list = ReadPlain(parser.ReadLe32());
        if(static_cast<quint64>(edit.data.size()) >= CIPHER_OFFSET + sizeof(quint32) && !cipherNumber)
        {
            parser.Seek(CIPHER_OFFSET);
            cipherNumber = parser.ReadLe32();
        }
        if(list.kind != PLACES)
        {
            ThrowDamaged();
        }
        NByteParser places(list.data);
        while(places.GetLeft() >= sizeof(quint32))
        {
            const quint32 range = places.ReadLe32();
            const quint32 first = range & ((1U << COUNT_SHIFT) - 1);
            for(quint32 index = 0; index < range >> COUNT_SHIFT; index++)
            {
                this->places.try_emplace(first + index, places.ReadLe32()); // The newest list comes first.
            }
        }
        offset = previous;
    }
    if(cipherNumber)
    {
        const auto place = this->places.find(*cipherNumber);
        if(place == this->places.end())
        {
            ThrowDamaged();
        }
        this->cipher.emplace(ReadPlain(place->second).data, *this->document);
        this->places.erase(place);
    }
}

void NPowerPointShow::CollectTexts(const std::vector<NRecord>& records, QStringList& texts, int depth)
{
    constexpr int MAX_DEPTH = 64;
    for(const NRecord& record : records)
    {
        if(record.kind == WIDE_TEXT)
        {
            texts.push_back(NNameDecoder::DecodeUtf16(record.data));
        }
        else if(record.kind == NARROW_TEXT)
        {
            texts.push_back(QString::fromLatin1(record.data));
        }
        // Drawings keep their text in a record that is a container, but does not say so in all versions.
        else if(record.isContainer && depth < MAX_DEPTH)
        {
            CollectTexts(Split(record.data), texts, depth + 1);
        }
    }
}

void NPowerPointShow::AddSlides(NPackedReader& reader, const QString& folder) const
{
    constexpr quint16 SLIDES = 0;
    constexpr quint16 NOTES = 2;
    constexpr quint64 ID_OFFSET = 12;
    std::map<quint32, int> numbers; // by the ID of the slide
    const auto addText = [&reader, &folder](int number, const QString& suffix, const QStringList& texts)
    {
        QString text = texts.join(QLatin1Char('\n'));
        text.replace(QChar(u'\v'), QLatin1Char('\n'));
        NDocumentFiles::AddText(reader, folder + QStringLiteral("slides/slide-%1%2.txt").arg(QString::number(number), suffix), text);
    };
    const auto addList = [this, &numbers, &addText](const NRecord& list)
    {
        // Each slide is a record with its place, followed by its texts.
        std::optional<NRecord> place;
        std::vector<NRecord> outline;
        const auto finish = [&]
        {
            if(!place)
            {
                return;
            }
            NByteParser parser(place->data);
            const quint32 reference = parser.ReadLe32();
            parser.Seek(ID_OFFSET);
            const quint32 id = parser.ReadLe32();
            const std::vector<NRecord> content = this->places.contains(reference) ? Split(ReadNumbered(reference).data) : std::vector<NRecord>();
            QStringList texts;
            CollectTexts(outline, texts);
            CollectTexts(content, texts);
            if(list.instance == SLIDES)
            {
                const int number = static_cast<int>(numbers.size()) + 1;
                numbers[id] = number;
                addText(number, QString(), texts);
                return;
            }
            const auto info = std::ranges::find(content, NOTES_INFO, &NRecord::kind);
            const auto slide = info == content.end() ? numbers.end() : numbers.find(NByteParser(info->data).ReadLe32());
            if(slide != numbers.end())
            {
                addText(slide->second, QStringLiteral("-notes"), texts);
            }
        };
        for(const NRecord& record : Split(list.data))
        {
            if(record.kind == SLIDE_PLACE)
            {
                finish();
                place = record;
                outline.clear();
            }
            else
            {
                outline.push_back(record);
            }
        }
        finish();
    };
    for(const quint16 instance : { SLIDES, NOTES })
    {
        for(const NRecord& record : this->main)
        {
            if(record.kind == SLIDE_LIST && record.instance == instance)
            {
                addList(record);
            }
        }
    }
}

void NPowerPointShow::AddSounds(NPackedReader& reader, const QString& folder, const std::vector<NRecord>& sounds) const
{
    for(const NRecord& sound : sounds)
    {
        if(sound.kind != SOUND)
        {
            continue;
        }
        QStringList names;
        QByteArray data;
        for(const NRecord& record : Split(sound.data))
        {
            if(record.kind == NAME)
            {
                names.push_back(NNameDecoder::DecodeUtf16(record.data));
            }
            else if(record.kind == SOUND_DATA)
            {
                data = record.data;
            }
        }
        if(names.isEmpty() || data.isEmpty())
        {
            continue;
        }
        const QString name = NProgramFile::CleanName(names.constFirst());
        const bool hasSuffix = name.endsWith(QLatin1StringView(".wav"), Qt::CaseInsensitive);
        NGamePack::AddText(reader, folder + QStringLiteral("sounds/") + name + (hasSuffix ? QString() : QStringLiteral(".wav")), data);
    }
}

// Each field of a picture is encrypted on its own, with the same key.
NFileReaderPtr NPowerPointShow::DecryptPictures() const
{
    constexpr quint16 FIRST_METAFILE = 0xF01A;
    constexpr quint16 LAST_METAFILE = 0xF01C;
    constexpr quint64 CHECKSUM_SIZE = 16;
    constexpr quint64 METAFILE_SIZE = 34;
    QByteArray data = NDocumentFiles::Read(*this->pictures);
    const quint64 total = static_cast<quint64>(data.size());
    quint64 offset = 0;
    const auto decrypt = [this, &data, &offset, total](quint64 size)
    {
        const quint64 count = std::min(size, total - offset);
        this->cipher->MakeCipher(0).Apply({ reinterpret_cast<quint8*>(data.data()) + offset, static_cast<size_t>(count) });
        offset += count;
    };
    while(total - offset >= HEADER_SIZE)
    {
        const quint64 start = offset;
        decrypt(HEADER_SIZE);
        quint32 size = 0;
        const NRecord picture = ReadHeader(data.sliced(static_cast<qsizetype>(start), HEADER_SIZE), size);
        const quint64 end = offset + std::min<quint64>(size, total - offset);
        const bool isMetafile = picture.kind >= FIRST_METAFILE && picture.kind <= LAST_METAFILE;
        const quint64 checksums = (picture.instance & 1) ? 2 : 1;
        for(quint64 index = 0; index < checksums; index++)
        {
            decrypt(std::min(CHECKSUM_SIZE, end - std::min(end, offset)));
        }
        decrypt(std::min(isMetafile ? METAFILE_SIZE : quint64{ 1 }, end - offset));
        decrypt(end - offset);
    }
    NFileReaderPtr file = NDocumentFiles::Wrap(this->pictures, data);
    return file;
}

void NPowerPointShow::AddFiles(NPackedReader& reader, const QString& folder) const
{
    AddSlides(reader, folder);
    for(const NRecord& record : this->main)
    {
        if(record.kind == SOUNDS)
        {
            AddSounds(reader, folder, Split(record.data));
        }
    }
    if(this->pictures)
    {
        int number = 0;
        NOfficeArt::AddPictures(reader, this->cipher ? DecryptPictures() : this->pictures, folder + QStringLiteral("images/"), number);
    }
}

std::vector<NPowerPointShow::NObject> NPowerPointShow::GetObjects() const
{
    constexpr quint16 IS_PACKED = 1;
    std::optional<quint32> macros;
    std::vector<NRecord> records = this->main;
    for(size_t index = 0; index < records.size() && !macros; index++)
    {
        const NRecord record = records[index];
        if(record.kind == MACROS_INFO)
        {
            macros = NByteParser(record.data).ReadLe32();
        }
        else if(record.isContainer && (record.kind == MACROS || index < this->main.size()))
        {
            const std::vector<NRecord> inner = Split(record.data);
            records.insert(records.end(), inner.begin(), inner.end());
        }
    }

    std::vector<NObject> objects;
    for(const auto& [number, place] : this->places)
    {
        const NRecord record = ReadNumbered(number);
        if(record.kind != OBJECT)
        {
            continue;
        }
        objects.push_back({ record.data, record.instance == IS_PACKED, macros == number });
    }
    return objects;
}

QByteArray NPowerPointShow::Unpack(const NObject& object)
{
    constexpr quint32 STEP = 64 * 1024;
    if(!object.isPacked)
    {
        return object.data;
    }
    NByteParser parser(object.data);
    const quint32 size = parser.ReadLe32();
    if(size > NDocumentFiles::MAX_SIZE)
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const NSourcePtr source = NGamePack::OpenZlib(std::make_unique<NMemorySource>(parser.ReadBytes(parser.GetLeft())));
    QByteArray data;
    // Only as much as the document says, because some packed objects have no end.
    while(static_cast<quint32>(data.size()) < size)
    {
        const qsizetype start = data.size();
        const quint32 count = std::min(STEP, size - static_cast<quint32>(start));
        data.resize(start + static_cast<qsizetype>(count));
        source->ReadExact(reinterpret_cast<quint8*>(data.data()) + start, count);
    }
    return data;
}

}
