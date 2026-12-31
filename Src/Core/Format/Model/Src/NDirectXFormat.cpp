#include "NDirectXFormat.h"

#include "NByteParser.h"
#include "NDocumentFiles.h"
#include "NFileSource.h"
#include "NGamePack.h"
#include "NModelFiles.h"
#include "NMszipDecoder.h"
#include "NNameDecoder.h"

namespace NoAdZip
{

namespace
{

constexpr qsizetype HEAD_SIZE = 16; // xof 0303txt 0032

// The file is a tree of objects. Each one has a type, numbers, texts, and more objects.
struct NXObject
{
    QByteArray type;
    QByteArray name;
    std::vector<double> numbers;
    std::vector<QByteArray> texts;
    std::vector<NXObject> children;
    std::vector<QByteArray> references; // names of objects that are somewhere else

    [[nodiscard]] const NXObject* Find(QByteArrayView wanted) const
    {
        const auto found = std::ranges::find_if(this->children, [wanted](const NXObject& child)
                                                {
                                                    return child.type.compare(wanted, Qt::CaseInsensitive) == 0;
                                                });
        return found == this->children.end() ? nullptr : &*found;
    }
};

struct NToken
{
    enum class NKind
    {
        END,
        NAME,
        TEXT,
        NUMBERS,
        OPEN,
        CLOSE,
        OTHER
    };

    NKind kind = NKind::END;
    QByteArray text;
    std::vector<double> numbers;
};

class NTokenReader
{
public:
    NTokenReader() = default;
    virtual ~NTokenReader() = default;
    NTokenReader(const NTokenReader&) = delete;
    NTokenReader& operator=(const NTokenReader&) = delete;

    [[nodiscard]] virtual NToken Read() = 0;
};

class NTextTokens final : public NTokenReader
{
public:
    explicit NTextTokens(QByteArray data)
        : data(std::move(data))
    {
    }

    [[nodiscard]] NToken Read() override
    {
        SkipSpace();
        NToken token;
        if(this->pos >= this->data.size())
        {
            return token;
        }
        const char letter = this->data[this->pos];
        const qsizetype start = this->pos;
        if(letter == '{' || letter == '}')
        {
            token.kind = letter == '{' ? NToken::NKind::OPEN : NToken::NKind::CLOSE;
            this->pos++;
        }
        else if(letter == '"')
        {
            const qsizetype end = this->data.indexOf('"', start + 1);
            if(end < 0)
            {
                ThrowDamaged();
            }
            token.kind = NToken::NKind::TEXT;
            token.text = this->data.mid(start + 1, end - start - 1);
            this->pos = end + 1;
        }
        else if(letter == '<') // the number of a type
        {
            const qsizetype end = this->data.indexOf('>', start);
            token.kind = NToken::NKind::OTHER;
            this->pos = end < 0 ? this->data.size() : end + 1;
        }
        else
        {
            while(this->pos < this->data.size() && !IsBreak(this->data[this->pos]))
            {
                this->pos++;
            }
            token.text = this->data.mid(start, this->pos - start);
            bool isNumber = false;
            const double number = token.text.toDouble(&isNumber);
            const bool isName = std::isalpha(static_cast<unsigned char>(letter)) != 0 || letter == '_';
            token.kind = isNumber && !isName ? NToken::NKind::NUMBERS : NToken::NKind::NAME;
            if(token.kind == NToken::NKind::NUMBERS)
            {
                token.numbers.push_back(number);
            }
            else if(token.text.isEmpty())
            {
                this->pos++; // brackets
                token.kind = NToken::NKind::OTHER;
            }
            else if(!isName) // such as 1.#QNAN, which old programs wrote
            {
                token.kind = NToken::NKind::NUMBERS;
                token.numbers.push_back(0);
            }
        }
        return token;
    }

private:
    [[nodiscard]] static bool IsSpace(char letter)
    {
        return letter == ' ' || (letter >= '\t' && letter <= '\r') || letter == ';' || letter == ',' || letter == '\0';
    }
    [[nodiscard]] static bool IsBreak(char letter)
    {
        return IsSpace(letter) || letter == '{' || letter == '}' || letter == '"' || letter == '<' || letter == '[' || letter == ']';
    }

    // The marks between numbers have no meaning, because the counts say where a list ends.
    void SkipSpace()
    {
        while(this->pos < this->data.size())
        {
            const char letter = this->data[this->pos];
            const bool isComment = letter == '#' || QByteArrayView(this->data).sliced(this->pos).startsWith("//");
            if(isComment)
            {
                const qsizetype end = this->data.indexOf('\n', this->pos);
                this->pos = end < 0 ? this->data.size() : end;
            }
            else if(IsSpace(letter))
            {
                this->pos++;
            }
            else
            {
                break;
            }
        }
    }

    QByteArray data;
    qsizetype pos = 0;
};

class NBinaryTokens final : public NTokenReader
{
public:
    NBinaryTokens(QByteArray data, bool isDouble)
        : parser(std::move(data))
        , isDouble(isDouble)
    {
    }

    [[nodiscard]] NToken Read() override
    {
        enum class NCode : quint16
        {
            NAME = 1,
            TEXT = 2,
            INTEGER = 3,
            TYPE_NUMBER = 5,
            INTEGERS = 6,
            FLOATS = 7,
            OPEN = 10,
            CLOSE = 11
        };
        constexpr quint64 TYPE_NUMBER_SIZE = 16;
        NToken token;
        if(this->parser.GetLeft() < sizeof(quint16))
        {
            return token;
        }
        switch(static_cast<NCode>(this->parser.ReadLe16()))
        {
        case NCode::NAME:
            token.kind = NToken::NKind::NAME;
            token.text = ReadText();
            break;
        case NCode::TEXT:
            token.kind = NToken::NKind::TEXT;
            token.text = ReadText();
            token.text = token.text.left(token.text.indexOf('\0') < 0 ? token.text.size() : token.text.indexOf('\0'));
            this->parser.Skip(std::min<quint64>(sizeof(quint16), this->parser.GetLeft())); // the mark behind it
            break;
        case NCode::INTEGER:
            token.kind = NToken::NKind::NUMBERS;
            token.numbers.push_back(this->parser.ReadLe32());
            break;
        case NCode::TYPE_NUMBER:
            token.kind = NToken::NKind::OTHER;
            this->parser.Skip(TYPE_NUMBER_SIZE);
            break;
        case NCode::INTEGERS:
        {
            token.kind = NToken::NKind::NUMBERS;
            const quint32 count = this->parser.ReadLe32();
            NGamePack::CheckCount(count, sizeof(quint32), this->parser.GetLeft());
            for(quint32 number = 0; number < count; number++)
            {
                token.numbers.push_back(this->parser.ReadLe32());
            }
            break;
        }
        case NCode::FLOATS:
        {
            token.kind = NToken::NKind::NUMBERS;
            const quint32 count = this->parser.ReadLe32();
            NGamePack::CheckCount(count, this->isDouble ? sizeof(double) : sizeof(float), this->parser.GetLeft());
            for(quint32 number = 0; number < count; number++)
            {
                token.numbers.push_back(this->isDouble ? std::bit_cast<double>(this->parser.ReadLe64()) : std::bit_cast<float>(this->parser.ReadLe32()));
            }
            break;
        }
        case NCode::OPEN:
            token.kind = NToken::NKind::OPEN;
            break;
        case NCode::CLOSE:
            token.kind = NToken::NKind::CLOSE;
            break;
        default: // other marks, and the words of type descriptions
            token.kind = NToken::NKind::OTHER;
            break;
        }
        return token;
    }

private:
    [[nodiscard]] QByteArray ReadText()
    {
        const quint32 size = this->parser.ReadLe32();
        const QByteArray text = this->parser.ReadBytes(size);
        return text;
    }

    NByteParser parser;
    bool isDouble = false;
};

// Reads what is between two braces.
void ReadContent(NTokenReader& tokens, NXObject& object, int depth)
{
    constexpr int MAX_DEPTH = 500;
    if(depth > MAX_DEPTH)
    {
        ThrowDamaged();
    }
    QByteArrayList names; // the type and the name of the next object
    while(true)
    {
        NToken token = tokens.Read();
        if(token.kind == NToken::NKind::END || token.kind == NToken::NKind::CLOSE)
        {
            break;
        }
        if(token.kind == NToken::NKind::NAME)
        {
            names.push_back(token.text);
        }
        else if(token.kind == NToken::NKind::TEXT)
        {
            object.texts.push_back(token.text);
        }
        else if(token.kind == NToken::NKind::NUMBERS)
        {
            object.numbers.insert(object.numbers.end(), token.numbers.begin(), token.numbers.end());
        }
        else if(token.kind == NToken::NKind::OPEN)
        {
            NXObject child;
            child.type = names.value(0);
            child.name = names.value(1);
            names.clear();
            ReadContent(tokens, child, depth + 1);
            if(!child.type.isEmpty())
            {
                object.children.push_back(std::move(child));
            }
            else
            {
                object.references.insert(object.references.end(), child.references.begin(), child.references.end());
            }
        }
    }
    object.references.insert(object.references.end(), names.begin(), names.end());
}

[[nodiscard]] QByteArray Unpack(const NFileReaderPtr& file)
{
    constexpr quint64 BLOCK_HEAD_SIZE = 4;
    quint64 pos = HEAD_SIZE;
    const quint32 size = NByteParser(file->ReadBlock(pos, sizeof(quint32))).ReadLe32(); // with the header
    pos += sizeof(quint32);
    std::vector<NExtent> blocks;
    while(pos + BLOCK_HEAD_SIZE <= file->GetSize())
    {
        NByteParser parser(file->ReadBlock(pos, BLOCK_HEAD_SIZE));
        parser.Skip(sizeof(quint16));
        const quint64 blockSize = parser.ReadLe16();
        pos += BLOCK_HEAD_SIZE;
        blocks.push_back({ pos, std::min(blockSize, file->GetSize() - pos) });
        pos += blockSize;
    }
    const auto joined = std::make_shared<NFileReader>(file, blocks);
    NMszipDecoder decoder(std::make_shared<NInputBuffer>(std::make_unique<NFileSource>(joined, 0, joined->GetSize())));
    if(size < HEAD_SIZE || size > NDocumentFiles::MAX_SIZE)
    {
        ThrowDamaged();
    }
    std::vector<quint8> data(std::min<quint64>(size - HEAD_SIZE, joined->GetSize() * 1032)); // Deflate cannot pack better than this
    const size_t count = decoder.ReadFully(data.data(), data.size());
    return QByteArray(reinterpret_cast<const char*>(data.data()), static_cast<qsizetype>(count));
}

// Takes the numbers of an object one after another.
class NNumbers final
{
public:
    explicit NNumbers(const NXObject* object)
        : numbers(object == nullptr ? std::span<const double>() : std::span<const double>(object->numbers))
    {
    }

    [[nodiscard]] double Take()
    {
        if(this->pos >= this->numbers.size())
        {
            ThrowDamaged();
        }
        const double number = this->numbers[this->pos];
        this->pos++;
        return number;
    }

    // A count of things that need at least one number each
    [[nodiscard]] quint32 TakeCount()
    {
        const double count = this->pos < this->numbers.size() ? Take() : 0;
        if(!(count >= 0 && count <= static_cast<double>(this->numbers.size() - this->pos)))
        {
            ThrowDamaged();
        }
        return static_cast<quint32>(count);
    }

    [[nodiscard]] quint32 TakeIndex()
    {
        const double index = Take();
        return index >= 0 && index < NModelMesh::NONE ? static_cast<quint32>(index) : NModelMesh::NONE;
    }

private:
    std::span<const double> numbers;
    size_t pos = 0;
};

class NDirectXReader final
{
public:
    explicit NDirectXReader(const NFileReaderPtr& file)
    {
        const QByteArray head = file->ReadBlock(0, HEAD_SIZE);
        const bool isPacked = head.mid(8, 4) == "tzip" || head.mid(8, 4) == "bzip";
        const bool isText = head.mid(8, 4) == "txt " || head.mid(8, 4) == "tzip";
        const QByteArray data = isPacked ? Unpack(file) : NDocumentFiles::Read(*file).mid(HEAD_SIZE);
        std::unique_ptr<NTokenReader> tokens;
        if(isText)
        {
            tokens = std::make_unique<NTextTokens>(data);
        }
        else
        {
            tokens = std::make_unique<NBinaryTokens>(data, head.endsWith("0064"));
        }
        ReadContent(*tokens, this->root, 0);
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        for(const NXObject& object : this->root.children)
        {
            if(object.type.compare("Material", Qt::CaseInsensitive) == 0)
            {
                this->materials.insert(object.name, AddMaterial(object));
            }
        }
        // This program counts the depth in the other direction.
        AddObjects(this->root, NModelPlace::Scale(1, 1, -1), {});
        this->files.Finish();
        return std::move(this->reader);
    }

private:
    [[nodiscard]] int AddMaterial(const NXObject& object)
    {
        constexpr size_t COLOR_SIZE = 4;
        NModelMaterial material;
        material.name = NNameDecoder::Decode(object.name);
        if(object.numbers.size() >= COLOR_SIZE)
        {
            std::copy_n(object.numbers.begin(), material.color.size(), material.color.begin());
            material.alpha = object.numbers[material.color.size()];
        }
        const NXObject* const texture = object.Find("TextureFilename");
        if(texture != nullptr && !texture->texts.empty())
        {
            material.texture = NNameDecoder::Decode(texture->texts.front()).replace(QLatin1Char('\\'), QLatin1Char('/')).section(QLatin1Char('/'), -1);
        }
        const int number = this->files.AddMaterial(std::move(material));
        return number;
    }

    void AddObjects(const NXObject& parent, const NModelPlace& place, const QByteArray& name)
    {
        NModelPlace inner = place;
        const NXObject* const matrix = parent.Find("FrameTransformMatrix");
        if(matrix != nullptr && matrix->numbers.size() >= inner.cells.size())
        {
            NModelPlace own;
            std::copy_n(matrix->numbers.begin(), own.cells.size(), own.cells.begin());
            inner = place * own;
        }
        for(const NXObject& object : parent.children)
        {
            if(object.type.compare("Frame", Qt::CaseInsensitive) == 0)
            {
                AddObjects(object, inner, object.name.isEmpty() ? name : object.name);
            }
            else if(object.type.compare("Mesh", Qt::CaseInsensitive) == 0)
            {
                AddMesh(object, inner, object.name.isEmpty() ? name : object.name);
            }
        }
    }

    void AddMesh(const NXObject& object, const NModelPlace& place, const QByteArray& name)
    {
        NModelMesh mesh;
        NNumbers shape(&object);
        const quint32 pointCount = shape.TakeCount();
        for(quint32 point = 0; point < pointCount; point++)
        {
            mesh.points.push_back({ static_cast<float>(shape.Take()), static_cast<float>(shape.Take()), static_cast<float>(shape.Take()) });
        }
        NNumbers coords(object.Find("MeshTextureCoords"));
        const quint32 coordCount = coords.TakeCount();
        for(quint32 coord = 0; coord < coordCount; coord++)
        {
            const float across = static_cast<float>(coords.Take());
            mesh.coords.push_back({ across, static_cast<float>(1 - coords.Take()) });
        }
        NNumbers normals(object.Find("MeshNormals"));
        const quint32 normalCount = normals.TakeCount();
        for(quint32 normal = 0; normal < normalCount; normal++)
        {
            mesh.normals.push_back({ static_cast<float>(normals.Take()), static_cast<float>(normals.Take()), static_cast<float>(normals.Take()) });
        }
        const quint32 normalFaceCount = normals.TakeCount();
        const std::vector<int> used = FindMaterials(object);

        const quint32 faceCount = shape.TakeCount();
        for(quint32 face = 0; face < faceCount; face++)
        {
            const quint32 cornerCount = shape.TakeCount();
            const quint32 normalCorners = face < normalFaceCount ? normals.TakeCount() : 0;
            for(quint32 corner = 0; corner < cornerCount; corner++)
            {
                const quint32 point = shape.TakeIndex();
                mesh.corners.push_back({ point, point, corner < normalCorners ? normals.TakeIndex() : NModelMesh::NONE });
            }
            for(quint32 corner = cornerCount; corner < normalCorners; corner++)
            {
                static_cast<void>(normals.TakeIndex());
            }
            mesh.EndFace(face < used.size() ? used[face] : used.empty() ? -1
                                                                        : used.back());
        }
        this->files.AddMesh(NNameDecoder::Decode(name), std::move(mesh), place);
    }

    // The material of each face. The last one is also for the faces that follow.
    [[nodiscard]] std::vector<int> FindMaterials(const NXObject& mesh)
    {
        std::vector<int> faces;
        const NXObject* const list = mesh.Find("MeshMaterialList");
        if(list == nullptr)
        {
            return faces;
        }
        std::vector<int> known;
        for(const QByteArray& name : list->references)
        {
            known.push_back(this->materials.value(name, -1));
        }
        for(const NXObject& child : list->children)
        {
            if(child.type.compare("Material", Qt::CaseInsensitive) == 0)
            {
                known.push_back(AddMaterial(child));
            }
        }
        NNumbers numbers(list);
        static_cast<void>(numbers.Take());
        const quint32 count = numbers.TakeCount();
        for(quint32 face = 0; face < count; face++)
        {
            const quint32 number = numbers.TakeIndex();
            faces.push_back(number < known.size() ? known[number] : -1);
        }
        return faces;
    }

    NXObject root;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    QHash<QByteArray, int> materials;
};

}

QStringList NDirectXFormat::GetSuffixes() const
{
    return { QStringLiteral("x") };
}

bool NDirectXFormat::IsMatch(const NFileReader& file) const
{
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const bool isMatch = head.size() == HEAD_SIZE && head.startsWith("xof 0") && (head.endsWith("0032") || head.endsWith("0064"));
    return isMatch;
}

NArchiveReaderPtr NDirectXFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NDirectXReader(file).Read();
    return reader;
}

}
