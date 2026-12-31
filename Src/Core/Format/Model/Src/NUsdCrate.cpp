#include "NUsdCrate.h"

#include <QFloat16>
#include <QtEndian>

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NLz4Decoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 LIST_END = 0xFFFFFFFF;
constexpr quint32 MAX_ITEMS = 100'000'000;

[[nodiscard]] QByteArray Unpack(const QByteArray& packed, quint64 size)
{
    constexpr quint64 MAX_RATIO = 256; // LZ4 cannot pack better than this
    if(packed.isEmpty() || size > static_cast<quint64>(packed.size()) * MAX_RATIO + MAX_RATIO)
    {
        ThrowDamaged();
    }
    const std::span<const quint8> bytes(reinterpret_cast<const quint8*>(packed.constData()), static_cast<size_t>(packed.size()));
    const quint8 partCount = bytes.front();
    QByteArray data;
    const auto add = [&data, size](std::span<const quint8> part)
    {
        const std::vector<quint8> unpacked = NLz4Decoder::UnpackBlock(part, static_cast<size_t>(size) - static_cast<size_t>(data.size()));
        data.append(reinterpret_cast<const char*>(unpacked.data()), static_cast<qsizetype>(unpacked.size()));
    };
    if(partCount == 0)
    {
        add(bytes.subspan(1));
    }
    else
    {
        NByteParser parser(packed);
        parser.Skip(1);
        for(quint8 part = 0; part < partCount; part++)
        {
            const quint32 partSize = parser.ReadLe32();
            const size_t start = static_cast<size_t>(parser.GetPos());
            parser.Skip(partSize);
            add(bytes.subspan(start, partSize));
        }
    }
    return data;
}

// Lists of whole numbers are packed as the differences between neighbors, with two bits for the size of each one.
template <typename T>
[[nodiscard]] std::vector<T> UnpackNumbers(const QByteArray& packed, quint64 count)
{
    constexpr quint64 CODES = 4; // in one byte
    constexpr int CODE_BITS = 2;
    constexpr int CODE_MASK = 3;
    if(count > MAX_ITEMS)
    {
        ThrowDamaged();
    }
    const quint64 codeSize = (count + CODES - 1) / CODES;
    const quint64 maxSize = sizeof(T) + codeSize + count * sizeof(T);
    constexpr quint64 MAX_RATIO = 256;
    const QByteArray data = Unpack(packed, std::min(maxSize, static_cast<quint64>(packed.size()) * MAX_RATIO));
    NByteParser parser(data);
    using NSigned = std::make_signed_t<T>;
    const auto readSmall = [&parser]
    {
        const qint8 value = static_cast<qint8>(parser.ReadU8());
        return static_cast<NSigned>(value);
    };
    const auto readShort = [&parser]
    {
        const qint16 value = static_cast<qint16>(parser.ReadLe16());
        return static_cast<NSigned>(value);
    };
    const auto readNormal = [&parser]
    {
        const qint32 value = static_cast<qint32>(parser.ReadLe32());
        return static_cast<NSigned>(value);
    };
    constexpr bool IS_LONG = sizeof(T) == sizeof(quint64);
    const T common = IS_LONG ? static_cast<T>(parser.ReadLe64()) : static_cast<T>(parser.ReadLe32());
    const QByteArray codes = parser.ReadBytes(codeSize);
    std::vector<T> numbers(static_cast<size_t>(count));
    T last = 0;
    for(size_t index = 0; index < numbers.size(); index++)
    {
        const int code = static_cast<quint8>(codes[static_cast<qsizetype>(index / CODES)]) >> (index % CODES * CODE_BITS) & CODE_MASK;
        T step = common;
        if(code == 1)
        {
            step = static_cast<T>(IS_LONG ? readShort() : readSmall());
        }
        else if(code == 2)
        {
            step = static_cast<T>(IS_LONG ? readNormal() : readShort());
        }
        else if(code == 3)
        {
            step = IS_LONG ? static_cast<T>(parser.ReadLe64()) : static_cast<T>(readNormal());
        }
        last += step;
        numbers[index] = last;
    }
    return numbers;
}

enum class NTypeKind : quint8
{
    BOOL = 1,
    UINT8 = 2,
    INT32 = 3,
    UINT32 = 4,
    INT64 = 5,
    UINT64 = 6,
    HALF = 7,
    FLOAT = 8,
    DOUBLE = 9,
    TEXT = 10,
    TOKEN = 11,
    FILE_PATH = 12,
    MATRIX2 = 13,
    MATRIX3 = 14,
    MATRIX4 = 15,
    QUATERNION_DOUBLE = 16,
    QUATERNION_FLOAT = 17,
    QUATERNION_HALF = 18,
    VECTOR2_DOUBLE = 19,
    VECTOR4_INT32 = 30,
    PATH_LIST = 34,
    REFERENCES = 35,
    PATHS = 40,
    TOKENS = 41,
    SPECIFIER = 42,
    TIMES = 46,
    PAYLOAD = 47,
    TEXTS = 50,
    PAYLOADS = 55
};

// Where a value is and what it is, all in one number
struct NReference
{
    static constexpr int TYPE_SHIFT = 48;
    static constexpr quint64 ARRAY_BIT = 1ULL << 63;
    static constexpr quint64 INLINE_BIT = 1ULL << 62;
    static constexpr quint64 PACKED_BIT = 1ULL << 61;

    quint64 bits = 0;

    [[nodiscard]] NTypeKind GetKind() const
    {
        return static_cast<NTypeKind>(this->bits >> TYPE_SHIFT & 0xFF);
    }
    [[nodiscard]] bool Has(quint64 bit) const
    {
        return (this->bits & bit) != 0;
    }
    [[nodiscard]] quint64 GetPlace() const
    {
        return this->bits & ((1ULL << TYPE_SHIFT) - 1);
    }
};

// How the numbers of a type are stored
struct NLayout
{
    NTypeKind number = NTypeKind::FLOAT; // of each one
    size_t count = 0;                    // in one item. Zero for types without numbers
};

[[nodiscard]] NLayout GetLayout(NTypeKind kind)
{
    NLayout layout;
    switch(kind)
    {
    case NTypeKind::BOOL:
    case NTypeKind::UINT8:
    case NTypeKind::INT32:
    case NTypeKind::UINT32:
    case NTypeKind::INT64:
    case NTypeKind::UINT64:
    case NTypeKind::HALF:
    case NTypeKind::FLOAT:
    case NTypeKind::DOUBLE:
        layout = { kind, 1 };
        break;
    case NTypeKind::MATRIX2:
        layout = { NTypeKind::DOUBLE, 4 };
        break;
    case NTypeKind::MATRIX3:
        layout = { NTypeKind::DOUBLE, 9 };
        break;
    case NTypeKind::MATRIX4:
        layout = { NTypeKind::DOUBLE, 16 };
        break;
    case NTypeKind::QUATERNION_DOUBLE:
        layout = { NTypeKind::DOUBLE, 4 };
        break;
    case NTypeKind::QUATERNION_FLOAT:
        layout = { NTypeKind::FLOAT, 4 };
        break;
    case NTypeKind::QUATERNION_HALF:
        layout = { NTypeKind::HALF, 4 };
        break;
    default:
        if(kind >= NTypeKind::VECTOR2_DOUBLE && kind <= NTypeKind::VECTOR4_INT32)
        {
            // Two to four numbers, each time as double, float, half, and int
            static constexpr std::array NUMBERS{ NTypeKind::DOUBLE, NTypeKind::FLOAT, NTypeKind::HALF, NTypeKind::INT32 };
            const size_t place = static_cast<size_t>(kind) - static_cast<size_t>(NTypeKind::VECTOR2_DOUBLE);
            layout = { NUMBERS[place % NUMBERS.size()], place / NUMBERS.size() + 2 };
        }
        break;
    }
    return layout;
}

[[nodiscard]] size_t GetSize(NTypeKind number)
{
    size_t size = 0;
    switch(number)
    {
    case NTypeKind::BOOL:
    case NTypeKind::UINT8:
        size = 1;
        break;
    case NTypeKind::HALF:
        size = sizeof(quint16);
        break;
    case NTypeKind::INT64:
    case NTypeKind::UINT64:
    case NTypeKind::DOUBLE:
        size = sizeof(quint64);
        break;
    default:
        size = sizeof(quint32);
        break;
    }
    return size;
}

[[nodiscard]] double LoadHalf(quint16 bits)
{
    const float value = std::bit_cast<qfloat16>(bits);
    return value;
}

[[nodiscard]] double LoadNumber(const char* bytes, NTypeKind number)
{
    double value = 0;
    switch(number)
    {
    case NTypeKind::BOOL:
    case NTypeKind::UINT8:
        value = static_cast<quint8>(*bytes);
        break;
    case NTypeKind::INT32:
        value = qFromLittleEndian<qint32>(bytes);
        break;
    case NTypeKind::UINT32:
        value = qFromLittleEndian<quint32>(bytes);
        break;
    case NTypeKind::INT64:
        value = static_cast<double>(qFromLittleEndian<qint64>(bytes));
        break;
    case NTypeKind::UINT64:
        value = static_cast<double>(qFromLittleEndian<quint64>(bytes));
        break;
    case NTypeKind::HALF:
        value = LoadHalf(qFromLittleEndian<quint16>(bytes));
        break;
    case NTypeKind::DOUBLE:
        value = std::bit_cast<double>(qFromLittleEndian<quint64>(bytes));
        break;
    default:
        value = std::bit_cast<float>(qFromLittleEndian<quint32>(bytes));
        break;
    }
    return value;
}

class NCrateData final
{
public:
    explicit NCrateData(const NFileReaderPtr& file)
        : data(NDocumentFiles::Read(*file))
    {
        constexpr quint64 VERSION_SIZE = 8;
        constexpr quint64 NAME_SIZE = 16;
        NByteParser parser(this->data);
        parser.Skip(NUsdCrate::MAGIC.size());
        const quint8 major = parser.ReadU8();
        this->version = parser.ReadU8();
        parser.Skip(VERSION_SIZE - 2);
        if(major != 0 || this->version < 4)
        {
            ThrowUnsupported(QStringLiteral("USD %1.%2").arg(major).arg(this->version));
        }
        parser.Seek(parser.ReadLe64());
        const quint64 count = parser.ReadLe64();
        NGamePack::CheckCount(count, NAME_SIZE, parser.GetLeft());
        for(quint64 number = 0; number < count; number++)
        {
            const QByteArray name = NGamePack::ReadName(parser, NAME_SIZE);
            const quint64 start = parser.ReadLe64();
            this->sections.insert(name, { start, parser.ReadLe64() });
        }
        ReadTokens();
        ReadFields();
        ReadPaths();
    }

    // The properties of one thing: fields with a name and a value
    using NFields = QHash<QByteArray, NReference>;

    struct NSpec
    {
        QByteArray path;
        quint32 kind = 0;
        NFields fields;
    };

    [[nodiscard]] std::vector<NSpec> ReadSpecs() const
    {
        NByteParser parser = OpenSection("SPECS");
        const quint64 count = parser.ReadLe64();
        const std::vector<quint32> pathNumbers = ReadIndices(parser, count);
        const std::vector<quint32> fieldLists = ReadIndices(parser, count);
        const std::vector<quint32> kinds = ReadIndices(parser, count);
        std::vector<NSpec> specs(static_cast<size_t>(count));
        size_t steps = 0;
        for(size_t number = 0; number < specs.size(); number++)
        {
            NSpec& spec = specs[number];
            spec.path = pathNumbers[number] < this->paths.size() ? this->paths[pathNumbers[number]] : QByteArray();
            spec.kind = kinds[number];
            for(size_t place = fieldLists[number]; place < this->fieldLists.size() && this->fieldLists[place] != LIST_END; place++)
            {
                const quint32 field = this->fieldLists[place];
                steps++;
                if(field >= this->fields.size() || steps > MAX_ITEMS)
                {
                    ThrowDamaged();
                }
                spec.fields.insert(this->fields[field].first, this->fields[field].second);
            }
        }
        return specs;
    }

    [[nodiscard]] NUsdValue ReadValue(const NReference& reference) const
    {
        NUsdValue value;
        const NTypeKind kind = reference.GetKind();
        if(kind == NTypeKind::TIMES)
        {
            value = ReadFirstTime(reference);
            return value;
        }
        const bool isInline = reference.Has(NReference::INLINE_BIT);
        const bool isArray = reference.Has(NReference::ARRAY_BIT);
        if(kind == NTypeKind::TEXT || kind == NTypeKind::TOKEN || kind == NTypeKind::FILE_PATH || kind == NTypeKind::TOKENS || kind == NTypeKind::TEXTS)
        {
            const bool isText = kind == NTypeKind::TEXT || kind == NTypeKind::TEXTS;
            if(isInline)
            {
                value.texts.push_back(GetText(static_cast<quint32>(reference.GetPlace()), isText));
            }
            else if((isArray || kind == NTypeKind::TOKENS || kind == NTypeKind::TEXTS) && reference.GetPlace() != 0)
            {
                NByteParser parser(this->data);
                parser.Seek(reference.GetPlace());
                const quint64 count = isArray ? ReadCount(parser) : parser.ReadLe64();
                NGamePack::CheckCount(count, sizeof(quint32), parser.GetLeft());
                for(quint64 index = 0; index < count; index++)
                {
                    value.texts.push_back(GetText(parser.ReadLe32(), isText));
                }
            }
            return value;
        }
        const NLayout layout = GetLayout(kind);
        if(layout.count == 0)
        {
            return value;
        }
        if(isArray)
        {
            value.numbers = reference.GetPlace() == 0 ? std::vector<double>() : ReadArray(reference, layout);
        }
        else if(isInline)
        {
            value.numbers = ReadInline(reference, layout);
        }
        else
        {
            NByteParser parser(this->data);
            parser.Seek(reference.GetPlace());
            value.numbers = ReadNumbers(parser, layout, 1);
        }
        const bool isTurn = kind == NTypeKind::QUATERNION_DOUBLE || kind == NTypeKind::QUATERNION_FLOAT || kind == NTypeKind::QUATERNION_HALF;
        for(size_t start = 0; isTurn && start + layout.count <= value.numbers.size(); start += layout.count)
        {
            const auto first = value.numbers.begin() + static_cast<ptrdiff_t>(start);
            std::rotate(first, first + 3, first + 4); // the real part is stored last
        }
        return value;
    }

    // The paths that a property points to
    [[nodiscard]] std::vector<QByteArray> ReadTargets(const NReference& reference) const
    {
        constexpr quint8 IS_CLEAR = 1; // not a list
        constexpr quint8 LIST_BITS = 0x7E;
        std::vector<QByteArray> targets;
        if(reference.GetKind() != NTypeKind::PATH_LIST || reference.Has(NReference::INLINE_BIT))
        {
            return targets;
        }
        NByteParser parser(this->data);
        parser.Seek(reference.GetPlace());
        const quint8 lists = parser.ReadU8() & static_cast<quint8>(~IS_CLEAR) & LIST_BITS;
        for(int left = std::popcount(lists); left > 0; left--)
        {
            const quint64 count = parser.ReadLe64();
            NGamePack::CheckCount(count, sizeof(quint32), parser.GetLeft());
            for(quint64 index = 0; index < count; index++)
            {
                const quint32 path = parser.ReadLe32();
                targets.push_back(path < this->paths.size() ? this->paths[path] : QByteArray());
            }
        }
        return targets;
    }

    // What other files or other parts of this file bring in
    [[nodiscard]] std::vector<NUsdLink> ReadLinks(const NReference& reference) const
    {
        constexpr quint8 ALL_ITEMS = 0x02 | 0x04 | 0x20 | 0x40; // the lists that add something
        constexpr quint8 LIST_BITS = 0x7E;
        constexpr quint64 TIME_SIZE = 2 * sizeof(double); // moves and scales the time
        constexpr int PAYLOAD_TIME_VERSION = 8;
        const NTypeKind kind = reference.GetKind();
        const bool isReference = kind == NTypeKind::REFERENCES;
        std::vector<NUsdLink> links;
        if(reference.Has(NReference::INLINE_BIT) || (!isReference && kind != NTypeKind::PAYLOAD && kind != NTypeKind::PAYLOADS))
        {
            return links;
        }
        NByteParser parser(this->data);
        parser.Seek(reference.GetPlace());
        const auto readLink = [this, &parser, isReference]
        {
            NUsdLink link;
            link.file = GetText(parser.ReadLe32(), true);
            const quint32 path = parser.ReadLe32();
            link.path = path < this->paths.size() ? this->paths[path] : QByteArray();
            parser.Skip(isReference || this->version >= PAYLOAD_TIME_VERSION ? TIME_SIZE : 0);
            return link;
        };
        if(kind == NTypeKind::PAYLOAD)
        {
            links.push_back(readLink());
            return links;
        }
        const quint8 lists = parser.ReadU8() & LIST_BITS;
        if((lists & ALL_ITEMS) == 0)
        {
            return links;
        }
        // The lists that take something away come last.
        for(int left = std::popcount(static_cast<quint8>(lists & ALL_ITEMS)); left > 0; left--)
        {
            const quint64 count = parser.ReadLe64();
            NGamePack::CheckCount(count, sizeof(quint32) * 2, parser.GetLeft());
            for(quint64 index = 0; index < count; index++)
            {
                links.push_back(readLink());
                if(isReference && parser.ReadLe64() != 0)
                {
                    return links; // notes of a program, whose size is not known
                }
            }
        }
        return links;
    }

private:
    [[nodiscard]] NByteParser OpenSection(const QByteArray& name) const
    {
        const auto section = this->sections.constFind(name);
        if(section == this->sections.cend())
        {
            ThrowDamaged();
        }
        NByteParser parser(this->data);
        parser.Seek(section->offset);
        return parser;
    }

    [[nodiscard]] static std::vector<quint32> ReadIndices(NByteParser& parser, quint64 count)
    {
        const quint64 size = parser.ReadLe64();
        const QByteArray packed = parser.ReadBytes(size);
        const std::vector<quint32> numbers = count == 0 ? std::vector<quint32>() : UnpackNumbers<quint32>(packed, count);
        return numbers;
    }

    void ReadTokens()
    {
        NByteParser parser = OpenSection("TOKENS");
        const quint64 count = parser.ReadLe64();
        const quint64 size = parser.ReadLe64();
        const quint64 packedSize = parser.ReadLe64();
        NByteParser names(size == 0 ? QByteArray() : Unpack(parser.ReadBytes(packedSize), size));
        NGamePack::CheckCount(count, 1, size);
        for(quint64 number = 0; number < count; number++)
        {
            this->tokens.push_back(names.ReadCString());
        }
        NByteParser list = OpenSection("STRINGS");
        const quint64 textCount = list.ReadLe64();
        NGamePack::CheckCount(textCount, sizeof(quint32), list.GetLeft());
        for(quint64 number = 0; number < textCount; number++)
        {
            this->texts.push_back(list.ReadLe32());
        }
    }

    // text: the number is one of a text, which has the number of a token
    [[nodiscard]] QByteArray GetText(quint32 number, bool isText) const
    {
        const quint32 token = !isText ? number : number < this->texts.size() ? this->texts[number]
                                                                             : LIST_END;
        return token < this->tokens.size() ? this->tokens[token] : QByteArray();
    }

    void ReadFields()
    {
        NByteParser parser = OpenSection("FIELDS");
        const quint64 count = parser.ReadLe64();
        const std::vector<quint32> names = ReadIndices(parser, count);
        const quint64 packedSize = parser.ReadLe64();
        NByteParser values(count == 0 ? QByteArray() : Unpack(parser.ReadBytes(packedSize), count * sizeof(quint64)));
        for(const quint32 name : names)
        {
            this->fields.emplace_back(GetText(name, false), NReference{ values.ReadLe64() });
        }
        NByteParser lists = OpenSection("FIELDSETS");
        const quint64 listCount = lists.ReadLe64();
        this->fieldLists = ReadIndices(lists, listCount);
    }

    // The paths are a tree. Each step says whether a child and a neighbor follow.
    void ReadPaths()
    {
        constexpr qint32 ONLY_CHILD = -1;
        constexpr quint64 MAX_SIZE = 256ULL * 1024 * 1024; // of all paths
        NByteParser parser = OpenSection("PATHS");
        const quint64 count = parser.ReadLe64();
        const quint64 stepCount = parser.ReadLe64();
        const std::vector<quint32> places = ReadIndices(parser, stepCount);
        const std::vector<quint32> names = ReadIndices(parser, stepCount);
        const std::vector<quint32> jumps = ReadIndices(parser, stepCount);
        NGamePack::CheckCount(count, 1, stepCount + 1);
        this->paths.resize(static_cast<size_t>(count));
        std::vector<bool> isDone(places.size());
        std::vector<std::pair<size_t, QByteArray>> open{ { 0, {} } }; // where to go on, and the path above
        quint64 size = 0;
        while(!open.empty())
        {
            auto [step, parent] = std::move(open.back());
            open.pop_back();
            bool isGoing = step < places.size();
            while(isGoing)
            {
                if(isDone[step] || places[step] >= this->paths.size())
                {
                    ThrowDamaged();
                }
                isDone[step] = true;
                const qint32 name = static_cast<qint32>(names[step]);
                const bool isProperty = name < 0;
                const quint32 token = isProperty ? 0U - names[step] : names[step];
                QByteArray path;
                if(step == 0)
                {
                    path = "/";
                }
                else
                {
                    const QByteArray last = GetText(token, false);
                    const bool isPlain = !isProperty && !last.startsWith('{') && !last.startsWith('[');
                    path = (parent == "/" && !isProperty ? QByteArray() : parent) + (isProperty ? "." : isPlain ? "/"
                                                                                                                : "") +
                           last;
                }
                size += static_cast<quint64>(path.size());
                if(size > MAX_SIZE)
                {
                    ThrowDamaged();
                }
                this->paths[places[step]] = path;
                const qint32 jump = static_cast<qint32>(jumps[step]);
                const bool hasChild = jump > 0 || jump == ONLY_CHILD;
                const bool hasNeighbor = jump >= 0;
                if(hasChild && hasNeighbor)
                {
                    open.emplace_back(step + static_cast<size_t>(jump), parent);
                }
                if(hasChild)
                {
                    parent = path;
                }
                step++;
                isGoing = (hasChild || hasNeighbor) && step < places.size();
            }
        }
    }

    [[nodiscard]] quint64 ReadCount(NByteParser& parser) const
    {
        constexpr int LONG_COUNT_VERSION = 7;
        constexpr int PLAIN_COUNT_VERSION = 5;
        if(this->version < PLAIN_COUNT_VERSION)
        {
            parser.Skip(sizeof(quint32)); // the number of dimensions, which is always one
        }
        const quint64 count = this->version < LONG_COUNT_VERSION ? parser.ReadLe32() : parser.ReadLe64();
        return count;
    }

    [[nodiscard]] static std::vector<double> ReadNumbers(NByteParser& parser, const NLayout& layout, quint64 count)
    {
        const size_t size = GetSize(layout.number);
        NGamePack::CheckCount(count, size * layout.count, parser.GetLeft());
        const QByteArray bytes = parser.ReadBytes(count * size * layout.count);
        std::vector<double> numbers(static_cast<size_t>(count) * layout.count);
        for(size_t index = 0; index < numbers.size(); index++)
        {
            numbers[index] = LoadNumber(bytes.constData() + index * size, layout.number);
        }
        return numbers;
    }

    [[nodiscard]] std::vector<double> ReadArray(const NReference& reference, const NLayout& layout) const
    {
        constexpr quint64 MIN_PACKED_COUNT = 16;
        NByteParser parser(this->data);
        parser.Seek(reference.GetPlace());
        const quint64 count = ReadCount(parser);
        if(count > MAX_ITEMS)
        {
            ThrowDamaged();
        }
        std::vector<double> numbers;
        if(!reference.Has(NReference::PACKED_BIT) || count < MIN_PACKED_COUNT)
        {
            numbers = ReadNumbers(parser, layout, count);
            return numbers;
        }
        const NTypeKind kind = layout.number;
        if(kind == NTypeKind::INT64 || kind == NTypeKind::UINT64)
        {
            const quint64 size = parser.ReadLe64();
            const std::vector<quint64> values = UnpackNumbers<quint64>(parser.ReadBytes(size), count);
            for(const quint64 value : values)
            {
                numbers.push_back(kind == NTypeKind::INT64 ? static_cast<double>(static_cast<qint64>(value)) : static_cast<double>(value));
            }
        }
        else if(kind == NTypeKind::INT32 || kind == NTypeKind::UINT32)
        {
            for(const quint32 value : ReadIndices(parser, count))
            {
                numbers.push_back(kind == NTypeKind::INT32 ? static_cast<double>(static_cast<qint32>(value)) : value);
            }
        }
        else
        {
            // Numbers with a fraction are only packed if they are whole, or if there are few different ones.
            const quint8 method = parser.ReadU8();
            if(method == 'i')
            {
                for(const quint32 value : ReadIndices(parser, count))
                {
                    numbers.push_back(static_cast<qint32>(value));
                }
            }
            else if(method == 't')
            {
                const quint32 tableSize = parser.ReadLe32();
                const std::vector<double> table = ReadNumbers(parser, layout, tableSize);
                for(const quint32 index : ReadIndices(parser, count))
                {
                    if(index >= table.size())
                    {
                        ThrowDamaged();
                    }
                    numbers.push_back(table[index]);
                }
            }
            else
            {
                ThrowDamaged();
            }
        }
        return numbers;
    }

    // Small values are in the reference itself.
    [[nodiscard]] static std::vector<double> ReadInline(const NReference& reference, const NLayout& layout)
    {
        std::array<char, sizeof(quint64)> bytes{};
        qToLittleEndian(reference.GetPlace(), bytes.data());
        const size_t size = GetSize(layout.number) * layout.count;
        std::vector<double> numbers;
        if(size <= sizeof(quint32))
        {
            for(size_t index = 0; index < layout.count; index++)
            {
                numbers.push_back(LoadNumber(bytes.data() + index * GetSize(layout.number), layout.number));
            }
        }
        else if(layout.count == 1)
        {
            const NTypeKind shorter = layout.number == NTypeKind::DOUBLE ? NTypeKind::FLOAT : layout.number == NTypeKind::INT64 ? NTypeKind::INT32
                                                                                                                                : NTypeKind::UINT32;
            numbers.push_back(LoadNumber(bytes.data(), shorter));
        }
        else
        {
            // One byte for each number. Of a matrix, only the ones on the diagonal are there.
            const NTypeKind kind = reference.GetKind();
            const bool isMatrix = kind >= NTypeKind::MATRIX2 && kind <= NTypeKind::MATRIX4;
            const size_t side = isMatrix ? static_cast<size_t>(kind) - static_cast<size_t>(NTypeKind::MATRIX2) + 2 : layout.count;
            numbers.resize(layout.count);
            for(size_t index = 0; index < side; index++)
            {
                numbers[isMatrix ? index * (side + 1) : index] = static_cast<qint8>(bytes[index]);
            }
        }
        return numbers;
    }

    // Values that change with time. The first one is used.
    [[nodiscard]] NUsdValue ReadFirstTime(const NReference& reference) const
    {
        NByteParser parser(this->data);
        parser.Seek(reference.GetPlace());
        const auto jump = [&parser]
        {
            const quint64 start = parser.GetPos();
            parser.Seek(start + parser.ReadLe64());
        };
        jump();
        parser.Skip(sizeof(quint64)); // the times
        jump();
        NUsdValue value;
        if(parser.ReadLe64() > 0)
        {
            const NReference first{ parser.ReadLe64() };
            if(first.GetKind() != NTypeKind::TIMES)
            {
                value = ReadValue(first);
            }
        }
        return value;
    }

    QByteArray data;
    int version = 0;
    QHash<QByteArray, NExtent> sections;
    std::vector<QByteArray> tokens;
    std::vector<quint32> texts;
    std::vector<std::pair<QByteArray, NReference>> fields;
    std::vector<quint32> fieldLists;
    std::vector<QByteArray> paths;
};

}

NUsdContent NUsdCrate::Read(const NFileReaderPtr& file)
{
    constexpr quint32 ROOT = 7;
    constexpr quint32 ATTRIBUTE = 1;
    constexpr quint32 PRIM = 6;
    constexpr quint32 RELATION = 8;
    const auto crate = std::make_shared<const NCrateData>(file);
    std::vector<NCrateData::NSpec> specs = crate->ReadSpecs();
    // A path is longer than the one of its parent.
    std::ranges::stable_sort(specs, {}, [](const NCrateData::NSpec& spec)
                             {
                                 return spec.path.size();
                             });
    NUsdContent content;
    std::vector<NUsdPrim>& prims = content.prims;
    QHash<QByteArray, size_t> numbers;
    const auto getParent = [&numbers](QByteArray path)
    {
        std::optional<size_t> parent;
        while(!path.isEmpty() && !parent.has_value())
        {
            // Variants are a part of the path, but not things of their own.
            const qsizetype cut = std::max(path.lastIndexOf('/'), path.lastIndexOf('{'));
            path.truncate(std::max<qsizetype>(cut, 0));
            const auto found = numbers.constFind(path);
            parent = found == numbers.cend() ? std::nullopt : std::optional<size_t>(*found);
        }
        return parent;
    };
    const auto read = [&crate](const NReference& reference)
    {
        NUsdValue value = crate->ReadValue(reference);
        return value;
    };
    const auto readText = [&read](const NCrateData::NSpec& spec, const QByteArray& field)
    {
        const NUsdValue value = spec.fields.contains(field) ? read(spec.fields.value(field)) : NUsdValue();
        return value.texts.empty() ? QByteArray() : value.texts.front();
    };
    for(const NCrateData::NSpec& spec : specs)
    {
        if(spec.kind == PRIM)
        {
            NUsdPrim prim;
            prim.path = spec.path;
            prim.name = spec.path.mid(spec.path.lastIndexOf('/') + 1);
            prim.name = prim.name.mid(prim.name.lastIndexOf('}') + 1);
            prim.type = readText(spec, "typeName");
            prim.parent = getParent(spec.path);
            constexpr quint64 CLASS = 2;
            const NReference specifier = spec.fields.value("specifier");
            const bool isClass = specifier.GetKind() == NTypeKind::SPECIFIER && specifier.GetPlace() == CLASS;
            prim.isPattern = isClass || (prim.parent.has_value() && prims[*prim.parent].isPattern);
            for(const QByteArray& field : { QByteArrayLiteral("references"), QByteArrayLiteral("payload") })
            {
                const std::vector<NUsdLink> links = crate->ReadLinks(spec.fields.value(field));
                prim.links.insert(prim.links.end(), links.begin(), links.end());
            }
            numbers.insert(spec.path, prims.size());
            prims.push_back(std::move(prim));
        }
        else if(spec.kind == ROOT)
        {
            content.mainPrim = readText(spec, "defaultPrim");
            content.files = spec.fields.contains("subLayers") ? read(spec.fields.value("subLayers")).texts : std::vector<QByteArray>();
        }
    }
    for(const NCrateData::NSpec& spec : specs)
    {
        const qsizetype dot = spec.path.lastIndexOf('.');
        if((spec.kind != ATTRIBUTE && spec.kind != RELATION) || dot < 0)
        {
            continue;
        }
        const QByteArray owner = spec.path.left(dot);
        const auto found = numbers.constFind(owner);
        const std::optional<size_t> prim = found != numbers.cend() ? std::optional<size_t>(*found) : getParent(owner);
        if(!prim.has_value())
        {
            continue;
        }
        NUsdProperty property;
        property.type = readText(spec, "typeName");
        property.interpolation = readText(spec, "interpolation");
        const QByteArray field = spec.fields.contains("default") ? "default" : "timeSamples";
        if(spec.fields.contains(field))
        {
            property.read = [crate, reference = spec.fields.value(field)]
            {
                NUsdValue value = crate->ReadValue(reference);
                return value;
            };
        }
        const QByteArray list = spec.kind == RELATION ? "targetPaths" : "connectionPaths";
        if(spec.fields.contains(list))
        {
            property.targets = crate->ReadTargets(spec.fields.value(list));
        }
        prims[*prim].properties.insert(spec.path.mid(dot + 1), std::move(property));
    }
    return content;
}

}
