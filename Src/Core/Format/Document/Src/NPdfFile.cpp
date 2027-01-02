#include "NPdfFile.h"

#include <QSet>
#include <QtEndian>

#include "NArchiveError.h"
#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NPdfParser.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_LINKS = 16; // that lead to other links

// The number in front of a position in the text. Moves the position to its start.
[[nodiscard]] std::optional<quint32> ReadBackward(const QByteArray& data, qsizetype& pos)
{
    while(pos > 0 && NPdfParser::IsSpace(data[pos - 1]))
    {
        pos--;
    }
    const qsizetype end = pos;
    while(pos > 0 && data[pos - 1] >= '0' && data[pos - 1] <= '9')
    {
        pos--;
    }
    bool isNumber = false;
    const quint32 number = QByteArrayView(data).sliced(pos, end - pos).toUInt(&isNumber);
    return isNumber ? std::optional(number) : std::nullopt;
}

}

NPdfFile::NPdfFile(const NFileReader& file)
{
    constexpr qsizetype MAX_START = 1024;
    this->data = NDocumentFiles::Read(file);
    const qsizetype start = this->data.indexOf("%PDF-");
    if(start > 0 && start < MAX_START)
    {
        this->data.remove(0, start);
    }
    bool isRight = LoadTables();
    if(isRight)
    {
        MakeCipher(file);
        isRight = Get(Get(this->trailer, "Root"), "Pages").GetKind() == NPdfKind::MAP;
    }
    if(!isRight)
    {
        Scan();
        std::vector<quint32> streams;
        for(const quint32 number : GetNumbers())
        {
            if(Read(number).value.Get("Type").IsName("ObjStm"))
            {
                streams.push_back(number);
            }
        }
        MakeCipher(file);
        ScanPacked(streams);
    }
}

std::vector<quint32> NPdfFile::GetNumbers() const
{
    std::vector<quint32> numbers;
    for(auto place = this->places.cbegin(); place != this->places.cend(); ++place)
    {
        if(place->kind != NPlaceKind::FREE)
        {
            numbers.push_back(place.key());
        }
    }
    std::ranges::sort(numbers);
    return numbers;
}

const NPdfValue& NPdfFile::GetTrailer() const
{
    return this->trailer;
}

bool NPdfFile::LoadTables()
{
    const qsizetype mark = this->data.lastIndexOf("startxref");
    if(mark < 0)
    {
        return false;
    }
    NPdfParser parser(this->data, mark);
    const NPdfValue word = parser.Read(false);
    qint64 pos = parser.Read(false).GetInteger(-1);
    QSet<qint64> seen;
    while(word.GetKind() == NPdfKind::WORD && pos >= 0 && !seen.contains(pos))
    {
        seen.insert(pos);
        NPdfValue newTrailer;
        if(pos >= this->data.size() || !LoadTable(pos, newTrailer))
        {
            return false;
        }
        const qint64 packedTable = newTrailer.Get("XRefStm").GetInteger(-1);
        if(packedTable >= 0 && packedTable < this->data.size())
        {
            NPdfValue other;
            static_cast<void>(LoadTable(packedTable, other));
        }
        if(this->trailer.Get("Root").GetKind() == NPdfKind::NOTHING)
        {
            this->trailer = newTrailer;
        }
        pos = newTrailer.Get("Prev").GetInteger(-1);
    }
    bool isRight = this->trailer.Get("Root").GetKind() != NPdfKind::NOTHING;
    for(auto place = this->places.cbegin(); place != this->places.cend() && isRight; ++place)
    {
        if(place->kind == NPlaceKind::IN_FILE)
        {
            NPdfParser head(this->data, static_cast<qsizetype>(std::min<quint64>(place->pos, static_cast<quint64>(this->data.size()))));
            const qint64 number = head.Read(false).GetInteger(-1);
            static_cast<void>(head.Read(false));
            isRight = number == place.key() && head.Read(false).IsWord("obj");
        }
    }
    return isRight;
}

bool NPdfFile::LoadTable(const qsizetype pos, NPdfValue& trailer)
{
    NPdfParser parser(this->data, pos);
    if(!parser.Read(false).IsWord("xref"))
    {
        const std::optional<NPdfObject> table = ReadAt(pos);
        const bool isTable = table && table->HasStream() && table->value.Get("Type").IsName("XRef");
        if(isTable)
        {
            trailer = table->value;
            LoadPackedTable(*table);
        }
        return isTable;
    }
    while(true)
    {
        const NPdfValue first = parser.Read(false);
        if(first.IsWord("trailer"))
        {
            break;
        }
        const qint64 count = parser.Read(false).GetInteger(-1);
        if(first.GetKind() != NPdfKind::NUMBER || first.GetInteger() < 0 || count < 0)
        {
            return false;
        }
        for(qint64 index = 0; index < count; index++)
        {
            const NPdfValue place = parser.Read(false);
            const NPdfValue generation = parser.Read(false);
            const NPdfValue kind = parser.Read(false);
            const bool isUsed = kind.IsWord("n");
            if(place.GetKind() != NPdfKind::NUMBER || (!isUsed && !kind.IsWord("f")))
            {
                return false;
            }
            const quint32 number = static_cast<quint32>(first.GetInteger() + index);
            if(!this->places.contains(number))
            {
                this->places.insert(number, { isUsed && place.GetInteger() > 0 ? NPlaceKind::IN_FILE : NPlaceKind::FREE, static_cast<quint64>(place.GetInteger()), static_cast<quint32>(generation.GetInteger()) });
            }
        }
    }
    trailer = parser.Read();
    return trailer.GetKind() == NPdfKind::MAP;
}

void NPdfFile::LoadPackedTable(const NPdfObject& table)
{
    constexpr size_t FIELDS = 3;
    constexpr qint64 MAX_WIDTH = 8;
    constexpr unsigned BYTE_BITS = 8;
    const std::span<const NPdfValue> widths = table.value.Get("W").GetItems();
    std::array<qint64, FIELDS> sizes{};
    for(size_t field = 0; field < FIELDS; field++)
    {
        sizes[field] = field < widths.size() ? widths[field].GetInteger() : 0;
        if(sizes[field] < 0 || sizes[field] > MAX_WIDTH)
        {
            return;
        }
    }
    const QByteArray rows = Unpack(table).bytes;
    const qsizetype rowSize = sizes[0] + sizes[1] + sizes[2];
    std::vector<NPdfValue> ranges(table.value.Get("Index").GetItems().begin(), table.value.Get("Index").GetItems().end());
    if(ranges.empty())
    {
        ranges = { NPdfValue(NPdfKind::NUMBER, 0), table.value.Get("Size") };
    }
    qsizetype pos = 0;
    for(size_t range = 0; range + 1 < ranges.size() && rowSize > 0; range += 2)
    {
        const qint64 first = ranges[range].GetInteger();
        for(qint64 index = 0; index < ranges[range + 1].GetInteger() && pos + rowSize <= rows.size(); index++)
        {
            std::array<quint64, FIELDS> values{ 1, 0, 0 };
            for(size_t field = 0; field < FIELDS; field++)
            {
                values[field] = sizes[field] > 0 ? 0 : values[field];
                for(qint64 byte = 0; byte < sizes[field]; byte++)
                {
                    values[field] = values[field] << BYTE_BITS | static_cast<quint8>(rows[pos]);
                    pos++;
                }
            }
            const quint32 number = static_cast<quint32>(first + index);
            if(!this->places.contains(number))
            {
                const NPlaceKind kind = values[0] == 1 ? NPlaceKind::IN_FILE : values[0] == 2 ? NPlaceKind::IN_STREAM
                                                                                              : NPlaceKind::FREE;
                this->places.insert(number, { kind, values[1], kind == NPlaceKind::IN_FILE ? static_cast<quint32>(values[2]) : 0 });
            }
        }
    }
}

void NPdfFile::Scan()
{
    constexpr QByteArrayView WORD = "obj";
    this->places.clear();
    this->packed.clear();
    this->cipher.reset();
    this->cipherObject = 0;
    this->trailer = {};
    quint32 root = 0;
    qsizetype nextTrailer = this->data.indexOf("trailer");
    const auto useTrailer = [this](const NPdfValue& map)
    {
        if(map.Get("Root").GetKind() == NPdfKind::LINK)
        {
            this->trailer = map;
        }
    };
    for(qsizetype pos = this->data.indexOf(WORD); pos >= 0; pos = this->data.indexOf(WORD, pos))
    {
        for(; nextTrailer >= 0 && nextTrailer < pos; nextTrailer = this->data.indexOf("trailer", nextTrailer + 1))
        {
            NPdfParser parser(this->data, nextTrailer);
            static_cast<void>(parser.Read());
            useTrailer(parser.Read());
        }
        qsizetype start = pos;
        const std::optional<quint32> generation = ReadBackward(this->data, start);
        const std::optional<quint32> number = generation ? ReadBackward(this->data, start) : std::nullopt;
        pos += WORD.size();
        const std::optional<NPdfObject> object = number ? ReadAt(start) : std::nullopt;
        if(object)
        {
            this->places.insert(*number, { NPlaceKind::IN_FILE, static_cast<quint64>(start), *generation });
            const NPdfValue& type = object->value.Get("Type");
            root = type.IsName("Catalog") ? *number : root;
            if(type.IsName("XRef"))
            {
                useTrailer(object->value);
            }
            if(object->HasStream())
            {
                // Streams can hold other files with objects.
                const qsizetype end = object->dataPos + object->dataSize;
                nextTrailer = nextTrailer >= 0 && nextTrailer < end ? this->data.indexOf("trailer", end) : nextTrailer;
                pos = std::max(pos, end);
            }
        }
    }
    for(; nextTrailer >= 0; nextTrailer = this->data.indexOf("trailer", nextTrailer + 1))
    {
        NPdfParser parser(this->data, nextTrailer);
        static_cast<void>(parser.Read());
        useTrailer(parser.Read());
    }
    if(this->trailer.GetKind() == NPdfKind::NOTHING && root != 0)
    {
        this->trailer = { NPdfKind::MAP, { { NPdfKind::NAME, QByteArrayLiteral("Root") }, NPdfValue::MakeLink(root, 0) } };
    }
}

void NPdfFile::ScanPacked(const std::vector<quint32>& streams)
{
    for(const quint32 stream : streams)
    {
        const NPackedPtr opened = OpenPacked(stream);
        for(auto place = opened->places.cbegin(); place != opened->places.cend(); ++place)
        {
            const auto known = this->places.constFind(place.key());
            if(known == this->places.cend() || known->kind != NPlaceKind::IN_FILE)
            {
                this->places.insert(place.key(), { NPlaceKind::IN_STREAM, stream, 0 });
            }
        }
    }
    if(this->trailer.GetKind() == NPdfKind::NOTHING)
    {
        for(const quint32 number : GetNumbers())
        {
            if(Read(number).value.Get("Type").IsName("Catalog"))
            {
                this->trailer = { NPdfKind::MAP, { { NPdfKind::NAME, QByteArrayLiteral("Root") }, NPdfValue::MakeLink(number, 0) } };
            }
        }
    }
}

void NPdfFile::MakeCipher(const NFileReader& file)
{
    const NPdfValue& settings = this->trailer.Get("Encrypt");
    const NPdfValue map = ResolveAll(settings);
    if(map.GetKind() == NPdfKind::MAP)
    {
        const NPdfValue id = ResolveAll(this->trailer.Get("ID"));
        this->cipherObject = settings.GetObject();
        this->cipher.emplace(map, id.GetItems().empty() ? QByteArray() : id.GetItems().front().GetBytes(), file);
        const std::scoped_lock lock(this->packedMutex);
        this->packed.clear();
    }
}

std::optional<NPdfObject> NPdfFile::ReadAt(const qsizetype pos) const
{
    NPdfParser parser(this->data, pos);
    const NPdfValue number = parser.Read(false);
    const NPdfValue generation = parser.Read(false);
    if(number.GetKind() != NPdfKind::NUMBER || generation.GetKind() != NPdfKind::NUMBER || !parser.Read(false).IsWord("obj"))
    {
        return std::nullopt;
    }
    NPdfObject object;
    object.number = static_cast<quint32>(number.GetInteger());
    object.generation = static_cast<quint32>(generation.GetInteger());
    object.value = parser.Read();
    if(object.value.GetKind() == NPdfKind::MAP && parser.Read(false).IsWord("stream"))
    {
        FindStream(object, parser.GetPos());
    }
    return object;
}

void NPdfFile::FindStream(NPdfObject& object, qsizetype pos) const
{
    const auto at = [this](qsizetype place)
    {
        return place < this->data.size() ? this->data[place] : '\0';
    };
    while(at(pos) == ' ')
    {
        pos++;
    }
    pos += at(pos) == '\r' ? 1 : 0;
    pos += at(pos) == '\n' ? 1 : 0;
    const NPdfValue& length = object.value.Get("Length");
    qint64 size = length.GetInteger(-1);
    const auto place = this->places.constFind(length.GetObject());
    if(length.GetKind() == NPdfKind::LINK && place != this->places.cend())
    {
        // The stream with the size could need its own size.
        const bool canOpen = !object.value.Get("Type").IsName("ObjStm");
        if(place->kind == NPlaceKind::IN_FILE)
        {
            NPdfParser parser(this->data, static_cast<qsizetype>(std::min<quint64>(place->pos, static_cast<quint64>(this->data.size()))));
            static_cast<void>(parser.Read(false));
            static_cast<void>(parser.Read(false));
            static_cast<void>(parser.Read(false));
            size = parser.Read().GetInteger(-1);
        }
        else if(place->kind == NPlaceKind::IN_STREAM && canOpen)
        {
            size = ReadPacked(static_cast<quint32>(place->pos), place.key()).value.GetInteger(-1);
        }
    }
    bool isRight = size >= 0 && size <= this->data.size() - pos;
    if(isRight)
    {
        NPdfParser parser(this->data, pos + size);
        const NPdfValue end = parser.Read(false);
        isRight = end.GetBytes().startsWith("endstream") || end.IsWord("endobj");
    }
    if(!isRight)
    {
        qsizetype end = this->data.indexOf("endstream", pos);
        end = end < 0 ? this->data.size() : end;
        end -= end > pos && at(end - 1) == '\n' ? 1 : 0;
        end -= end > pos && at(end - 1) == '\r' ? 1 : 0;
        size = end - pos;
    }
    object.dataPos = pos;
    object.dataSize = size;
}

NPdfObject NPdfFile::Read(const quint32 number) const
{
    NPdfObject object;
    const auto place = this->places.constFind(number);
    if(place != this->places.cend() && place->kind == NPlaceKind::IN_FILE)
    {
        object = ReadAt(static_cast<qsizetype>(std::min<quint64>(place->pos, static_cast<quint64>(this->data.size())))).value_or(NPdfObject());
        const bool hasCipher = this->cipher && number != this->cipherObject && !object.value.Get("Type").IsName("XRef");
        if(hasCipher)
        {
            object.value = Decrypt(object.value, object.number, object.generation);
        }
    }
    else if(place != this->places.cend() && place->kind == NPlaceKind::IN_STREAM)
    {
        object = ReadPacked(static_cast<quint32>(place->pos), number);
    }
    return object;
}

NPdfObject NPdfFile::ReadPacked(const quint32 stream, const quint32 number) const
{
    NPdfObject object;
    const NPackedPtr opened = OpenPacked(stream);
    const auto place = opened->places.constFind(number);
    if(place != opened->places.cend())
    {
        object.number = number;
        object.isPlain = true;
        object.value = NPdfParser(opened->data, *place).Read();
    }
    return object;
}

NPdfFile::NPackedPtr NPdfFile::OpenPacked(const quint32 stream) const
{
    {
        const std::scoped_lock lock(this->packedMutex);
        const auto known = this->packed.constFind(stream);
        if(known != this->packed.cend())
        {
            return *known;
        }
    }
    const std::shared_ptr<NPacked> opened = std::make_shared<NPacked>();
    const auto place = this->places.constFind(stream);
    const std::optional<NPdfObject> object = place != this->places.cend() && place->kind == NPlaceKind::IN_FILE ? ReadAt(static_cast<qsizetype>(std::min<quint64>(place->pos, static_cast<quint64>(this->data.size())))) : std::nullopt;
    if(object && object->HasStream())
    {
        opened->data = UnpackAll(*object);
        const qint64 first = object->value.Get("First").GetInteger();
        NPdfParser parser(opened->data);
        for(qint64 index = 0; index < object->value.Get("N").GetInteger(); index++)
        {
            const NPdfValue number = parser.Read(false);
            const NPdfValue pos = parser.Read(false);
            const qint64 start = first + pos.GetInteger(-1);
            if(number.GetKind() != NPdfKind::NUMBER || pos.GetInteger(-1) < 0 || start < 0 || start >= opened->data.size())
            {
                break;
            }
            opened->places.insert(static_cast<quint32>(number.GetInteger()), start);
        }
    }
    const std::scoped_lock lock(this->packedMutex);
    this->packed.insert(stream, opened);
    return opened;
}

NPdfValue NPdfFile::Decrypt(const NPdfValue& value, const quint32 number, const quint32 generation) const
{
    NPdfValue plain = value;
    if(value.GetKind() == NPdfKind::TEXT)
    {
        plain = NPdfValue(NPdfKind::TEXT, this->cipher->DecryptText(value.GetBytes(), number, generation));
    }
    else if(value.GetKind() == NPdfKind::LIST || value.GetKind() == NPdfKind::MAP)
    {
        std::vector<NPdfValue> items;
        for(const NPdfValue& item : value.GetItems())
        {
            items.push_back(Decrypt(item, number, generation));
        }
        plain = NPdfValue(value.GetKind(), std::move(items));
    }
    return plain;
}

NPdfObject NPdfFile::Follow(const NPdfValue& value) const
{
    NPdfObject object;
    object.value = value;
    for(int link = 0; link < MAX_LINKS && object.value.GetKind() == NPdfKind::LINK; link++)
    {
        object = Read(object.value.GetObject());
    }
    return object;
}

NPdfValue NPdfFile::Resolve(const NPdfValue& value) const
{
    return value.GetKind() == NPdfKind::LINK ? Follow(value).value : value;
}

NPdfValue NPdfFile::Get(const NPdfValue& map, const QByteArrayView name) const
{
    const NPdfValue value = Resolve(map.Get(name));
    return value;
}

NPdfValue NPdfFile::ResolveAll(const NPdfValue& value, const int depth) const
{
    constexpr int MAX_DEPTH = 8;
    const NPdfObject object = Follow(value);
    NPdfValue result = object.HasStream() ? value : object.value;
    const std::span<const NPdfValue> items = object.value.GetItems();
    if(!object.HasStream() && !items.empty() && depth < MAX_DEPTH)
    {
        std::vector<NPdfValue> newItems;
        for(const NPdfValue& item : items)
        {
            newItems.push_back(ResolveAll(item, depth + 1));
        }
        result = NPdfValue(object.value.GetKind(), std::move(newItems));
    }
    return result;
}

NPdfData NPdfFile::Unpack(const NPdfObject& object) const
{
    QByteArray bytes = object.HasStream() ? this->data.mid(object.dataPos, object.dataSize) : QByteArray();
    const NPdfValue filters = ResolveAll(object.value.Get("Filter"));
    const NPdfValue settings = ResolveAll(object.value.Get("DecodeParms"));
    const NPdfValue& type = object.value.Get("Type");
    const bool isPlain = type.IsName("XRef") || (this->cipher && this->cipher->HasPlainMetadata() && type.IsName("Metadata"));
    if(this->cipher && !isPlain)
    {
        const bool isList = filters.GetKind() == NPdfKind::LIST;
        const NPdfValue first = !isList ? filters : filters.GetItems().empty() ? NPdfValue()
                                                                               : filters.GetItems().front();
        QByteArray filter = type.IsName("EmbeddedFile") ? this->cipher->GetFileFilter() : QByteArray();
        if(first.IsName("Crypt"))
        {
            const NPdfValue values = settings.GetItems().empty() || settings.GetKind() == NPdfKind::MAP ? settings : settings.GetItems().front();
            filter = values.Get("Name").GetBytes();
            filter = filter.isEmpty() ? QByteArrayLiteral("Identity") : filter;
        }
        bytes = this->cipher->DecryptStream(bytes, object.number, object.generation, filter);
    }
    NPdfData result = NPdfFilters::Unpack(std::move(bytes), filters, settings);
    return result;
}

QByteArray NPdfFile::UnpackAll(const NPdfObject& object) const
{
    const NPdfData unpacked = Unpack(object);
    return unpacked.filter.isEmpty() ? unpacked.bytes : QByteArray();
}

QString NPdfFile::DecodeText(const QByteArray& bytes)
{
    // The letters that are different from Latin-1
    constexpr std::u16string_view MARKS = u"\u02D8\u02C7\u02C6\u02D9\u02DD\u02DB\u02DA\u02DC";
    constexpr std::u16string_view LETTERS = u"\u2022\u2020\u2021\u2026\u2014\u2013\u0192\u2044\u2039\u203A\u2212\u2030\u201E\u201C\u201D\u2018\u2019\u201A\u2122\uFB01\uFB02\u0141\u0152\u0160\u0178\u017D\u0131\u0142\u0153\u0161\u017E\uFFFD\u20AC";
    constexpr char16_t FIRST_MARK = 0x18;
    constexpr char16_t FIRST_LETTER = 0x80;
    QString text;
    if(bytes.startsWith("\xFE\xFF") || bytes.startsWith("\xFF\xFE"))
    {
        const bool isBig = bytes.startsWith("\xFE\xFF");
        for(qsizetype pos = 2; pos + 1 < bytes.size(); pos += 2)
        {
            text += QChar(isBig ? qFromBigEndian<quint16>(bytes.constData() + pos) : qFromLittleEndian<quint16>(bytes.constData() + pos));
        }
    }
    else if(bytes.startsWith("\xEF\xBB\xBF"))
    {
        text = QString::fromUtf8(bytes.sliced(3));
    }
    else
    {
        text = QString::fromLatin1(bytes);
        for(QChar& letter : text)
        {
            const size_t mark = static_cast<size_t>(letter.unicode()) - FIRST_MARK;
            const size_t index = static_cast<size_t>(letter.unicode()) - FIRST_LETTER;
            if(letter.unicode() >= FIRST_MARK && mark < MARKS.size())
            {
                letter = MARKS[mark];
            }
            else if(letter.unicode() >= FIRST_LETTER && index < LETTERS.size())
            {
                letter = LETTERS[index];
            }
        }
    }
    return text;
}

}
