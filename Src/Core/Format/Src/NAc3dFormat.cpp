#include "NAc3dFormat.h"

#include "NArchiveError.h"
#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NModelFiles.h"
#include "NTokenReader.h"

namespace NoAdZip
{

namespace
{

constexpr size_t AXES = 3;

class NAc3dReader final
{
public:
    explicit NAc3dReader(const NFileReaderPtr& file)
        : tokens(NTokenReader::ToUtf8(NDocumentFiles::Read(*file)), {})
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        static_cast<void>(this->tokens.ReadLine()); // the version
        while(!this->tokens.IsAtEnd())
        {
            const QByteArrayView word = this->tokens.Read();
            if(word == "MATERIAL")
            {
                ReadMaterial();
            }
            else if(word == "OBJECT")
            {
                ReadObject(NModelPlace(), 0);
            }
            else
            {
                static_cast<void>(this->tokens.ReadLine());
            }
        }
        this->files.Finish();
        return std::move(this->reader);
    }

private:
    [[nodiscard]] QString ReadText()
    {
        const QString text = QString::fromUtf8(this->tokens.Read());
        return text;
    }

    void ReadMaterial()
    {
        NModelMaterial material;
        material.name = ReadText();
        NTokenReader line(this->tokens.ReadLine().toByteArray(), {});
        while(!line.IsAtEnd())
        {
            const QByteArrayView word = line.Read();
            if(word == "rgb")
            {
                material.color = { line.ReadNumber(), line.ReadNumber(), line.ReadNumber() };
            }
            else if(word == "trans")
            {
                material.alpha = 1 - line.ReadNumber();
            }
        }
        this->materials.push_back(material);
    }

    // The same color with another texture is another material in OBJ files.
    [[nodiscard]] int GetMaterial(quint32 number, const QString& texture)
    {
        const QPair<quint32, QString> key(number, texture);
        const auto known = this->numbers.constFind(key);
        if(known != this->numbers.cend())
        {
            return *known;
        }
        NModelMaterial material = number < this->materials.size() ? this->materials[number] : NModelMaterial();
        material.texture = texture;
        const int added = this->files.AddMaterial(std::move(material));
        this->numbers.insert(key, added);
        return added;
    }

    void ReadObject(NModelPlace place, int depth)
    {
        constexpr int MAX_DEPTH = 200;
        if(depth > MAX_DEPTH)
        {
            ThrowDamaged();
        }
        static_cast<void>(this->tokens.ReadLine()); // the kind
        NModelMesh mesh;
        QString name;
        QString texture;
        NModelPlace turn;
        NModelPlace move;
        std::array<double, 2> repeat{ 1, 1 };
        std::array<double, 2> offset{};
        quint32 childCount = 0;
        while(!this->tokens.IsAtEnd())
        {
            const QByteArrayView word = this->tokens.Read();
            if(word == "kids")
            {
                childCount = this->tokens.ReadIndex();
                break;
            }
            if(word == "name")
            {
                name = ReadText();
            }
            else if(word == "data")
            {
                const quint32 size = this->tokens.ReadIndex();
                static_cast<void>(this->tokens.ReadLine());
                this->tokens.Skip(size);
            }
            else if(word == "texture")
            {
                texture = ReadText();
            }
            else if(word == "texrep")
            {
                repeat = { this->tokens.ReadNumber(), this->tokens.ReadNumber() };
            }
            else if(word == "texoff")
            {
                offset = { this->tokens.ReadNumber(), this->tokens.ReadNumber() };
            }
            else if(word == "rot")
            {
                for(size_t row = 0; row < AXES; row++)
                {
                    for(size_t column = 0; column < AXES; column++)
                    {
                        turn.cells[row * 4 + column] = this->tokens.ReadNumber();
                    }
                }
            }
            else if(word == "loc")
            {
                const double x = this->tokens.ReadNumber();
                const double y = this->tokens.ReadNumber();
                move = NModelPlace::Move(x, y, this->tokens.ReadNumber());
            }
            else if(word == "numvert")
            {
                ReadPoints(mesh);
            }
            else if(word == "numsurf")
            {
                const quint32 count = this->tokens.ReadIndex();
                for(quint32 number = 0; number < count; number++)
                {
                    ReadSurface(mesh, texture, repeat, offset);
                }
            }
            else
            {
                static_cast<void>(this->tokens.ReadLine());
            }
        }
        place = place * move * turn;
        this->files.AddMesh(name, std::move(mesh), place);
        for(quint32 child = 0; child < childCount && !this->tokens.IsAtEnd(); child++)
        {
            this->tokens.Expect("OBJECT");
            ReadObject(place, depth + 1);
        }
    }

    void ReadPoints(NModelMesh& mesh)
    {
        const quint32 count = this->tokens.ReadIndex();
        static_cast<void>(this->tokens.ReadLine());
        for(quint32 number = 0; number < count; number++)
        {
            // Newer files can have a direction behind the point.
            if(this->tokens.IsAtEnd())
            {
                ThrowDamaged();
            }
            NTokenReader line(this->tokens.ReadLine().toByteArray(), {});
            mesh.points.push_back({ static_cast<float>(line.ReadNumber()), static_cast<float>(line.ReadNumber()), static_cast<float>(line.ReadNumber()) });
        }
    }

    void ReadSurface(NModelMesh& mesh, const QString& texture, const std::array<double, 2>& repeat, const std::array<double, 2>& offset)
    {
        constexpr quint32 KIND_MASK = 0x0F;
        constexpr quint32 CLOSED_LINE = 1;
        constexpr quint32 OPEN_LINE = 2;
        constexpr quint32 STRIP = 4;
        quint32 flags = 0;
        quint32 material = 0;
        this->tokens.Expect("SURF");
        flags = this->tokens.Read().toUInt(nullptr, 0);
        std::vector<NModelMesh::NCorner> corners;
        QByteArrayView word = this->tokens.Read();
        while(word != "refs")
        {
            if(word == "mat")
            {
                material = this->tokens.ReadIndex();
            }
            else if(word.isEmpty())
            {
                ThrowDamaged();
            }
            word = this->tokens.Read();
        }
        const quint32 count = this->tokens.ReadIndex();
        for(quint32 number = 0; number < count; number++)
        {
            const quint32 point = this->tokens.ReadIndex();
            if(point >= mesh.points.size())
            {
                ThrowDamaged();
            }
            const double across = this->tokens.ReadNumber();
            const double up = this->tokens.ReadNumber();
            corners.push_back({ point, static_cast<quint32>(mesh.coords.size()) });
            mesh.coords.push_back({ static_cast<float>(across * repeat[0] + offset[0]), static_cast<float>(up * repeat[1] + offset[1]) });
            static_cast<void>(this->tokens.ReadLine()); // the other layers of textures
        }
        const int number = GetMaterial(material, texture);
        const auto add = [&mesh, &corners, number](std::initializer_list<size_t> places)
        {
            for(const size_t place : places)
            {
                mesh.corners.push_back(corners[place]);
            }
            mesh.EndFace(number);
        };
        const quint32 kind = flags & KIND_MASK;
        if(kind == CLOSED_LINE || kind == OPEN_LINE)
        {
            for(size_t place = 1; place < corners.size(); place++)
            {
                add({ place - 1, place });
            }
            if(kind == CLOSED_LINE && corners.size() > 2)
            {
                add({ corners.size() - 1, 0 });
            }
        }
        else if(kind == STRIP)
        {
            for(size_t place = 2; place < corners.size(); place++)
            {
                const size_t turn = place % 2;
                add({ place - 2 + turn, place - 1 - turn, place });
            }
        }
        else
        {
            mesh.corners.insert(mesh.corners.end(), corners.begin(), corners.end());
            mesh.EndFace(number);
        }
    }

    NTokenReader tokens;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    std::vector<NModelMaterial> materials;
    QHash<QPair<quint32, QString>, int> numbers;
};

}

QStringList NAc3dFormat::GetSuffixes() const
{
    return { QStringLiteral("ac"), QStringLiteral("acc") };
}

bool NAc3dFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 32;
    constexpr qsizetype MAGIC_SIZE = 4;
    const QByteArray head = NTokenReader::ToUtf8(file.Peek(0, HEAD_SIZE));
    const QByteArray version = head.mid(MAGIC_SIZE, 1).toLower();
    const char ending = head.size() > MAGIC_SIZE + 1 ? head.at(MAGIC_SIZE + 1) : '\0';
    const bool isMatch = head.startsWith("AC3D") && version >= "a" && version <= "f" && (ending == '\n' || ending == '\r' || ending == ' ');
    return isMatch;
}

NArchiveReaderPtr NAc3dFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NAc3dReader(file).Read();
    return reader;
}

}
