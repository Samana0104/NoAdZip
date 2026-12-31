#include "NMd5Format.h"

#include "NArchiveError.h"
#include "NModelFiles.h"
#include "NTextScanner.h"

namespace NoAdZip
{

namespace
{

// The words of the file. Braces and quotes have a meaning, and comments are left out.
class NMd5Reader final
{
public:
    explicit NMd5Reader(const NFileReaderPtr& file)
        : scanner(file)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        while(!this->scanner.IsAtEnd())
        {
            const QByteArray word = TakeWord();
            if(word == "joints")
            {
                ReadJoints();
            }
            else if(word == "mesh")
            {
                ReadMesh();
            }
            else if(word == "commandline")
            {
                static_cast<void>(this->scanner.ReadLine());
            }
        }
        this->files.Finish();
        return std::move(this->reader);
    }

private:
    struct NWeight
    {
        quint32 joint = 0;
        double share = 0;
        std::array<double, 3> place{};
    };
    struct NRange
    {
        quint32 start = 0;
        quint32 count = 0;
    };

    [[nodiscard]] QByteArray TakeWord()
    {
        QByteArray word = this->scanner.ReadWord();
        while(word.startsWith("//"))
        {
            static_cast<void>(this->scanner.ReadLine());
            word = this->scanner.ReadWord();
        }
        return word;
    }

    // ( 1 2 3 )
    template <size_t SIZE>
    [[nodiscard]] std::array<double, SIZE> TakeVector()
    {
        std::array<double, SIZE> values{};
        Expect("(");
        for(double& value : values)
        {
            value = this->scanner.ReadNumber();
        }
        Expect(")");
        return values;
    }

    void Expect(QByteArrayView wanted)
    {
        if(TakeWord() != wanted)
        {
            ThrowDamaged();
        }
    }

    // Texts in quotes can have spaces.
    [[nodiscard]] QByteArray TakeText()
    {
        QByteArray text = this->scanner.ReadWord();
        while(text.startsWith('"') && (text.size() == 1 || !text.endsWith('"')))
        {
            const QByteArray more = this->scanner.ReadWord();
            if(more.isEmpty())
            {
                ThrowDamaged();
            }
            text += ' ' + more;
        }
        return text.size() > 1 && text.startsWith('"') ? text.mid(1, text.size() - 2) : text;
    }

    void ReadJoints()
    {
        Expect("{");
        while(!this->scanner.IsAtEnd())
        {
            const QByteArray name = TakeText();
            if(name == "}")
            {
                break;
            }
            if(name.startsWith("//"))
            {
                static_cast<void>(this->scanner.ReadLine());
                continue;
            }
            static_cast<void>(this->scanner.ReadNumber()); // the parent, which is already part of the place
            const std::array<double, 3> place = TakeVector<3>();
            const std::array<double, 3> turn = TakeVector<3>();
            const double rest = 1 - turn[0] * turn[0] - turn[1] * turn[1] - turn[2] * turn[2];
            const NModelPlace joint = NModelPlace::Move(place[0], place[1], place[2]) * NModelPlace::Turn(turn[0], turn[1], turn[2], -std::sqrt(std::max(rest, 0.0)));
            this->joints.push_back(joint);
        }
    }

    void ReadMesh()
    {
        NModelMesh mesh;
        NModelMaterial material;
        std::vector<NRange> ranges;
        std::vector<NWeight> weights;
        Expect("{");
        while(true)
        {
            const QByteArray word = TakeWord();
            if(word == "}")
            {
                break;
            }
            if(word.isEmpty())
            {
                ThrowDamaged();
            }
            if(word == "shader")
            {
                material.texture = QString::fromUtf8(TakeText());
                material.name = material.texture.section(QLatin1Char('/'), -1).section(QLatin1Char('.'), 0, 0);
            }
            else if(word == "vert")
            {
                static_cast<void>(this->scanner.ReadIndex());
                const std::array<double, 2> coord = TakeVector<2>();
                mesh.coords.push_back({ static_cast<float>(coord[0]), static_cast<float>(1 - coord[1]) });
                const quint32 start = this->scanner.ReadIndex();
                ranges.push_back({ start, this->scanner.ReadIndex() });
            }
            else if(word == "tri")
            {
                static_cast<void>(this->scanner.ReadIndex());
                std::array<quint32, 3> points{};
                for(quint32& point : points)
                {
                    point = this->scanner.ReadIndex();
                }
                // The faces turn the other way than in other programs.
                for(const quint32 point : { points[2], points[1], points[0] })
                {
                    mesh.corners.push_back({ point, point });
                }
                mesh.EndFace();
            }
            else if(word == "weight")
            {
                static_cast<void>(this->scanner.ReadIndex());
                NWeight weight;
                weight.joint = this->scanner.ReadIndex();
                weight.share = this->scanner.ReadNumber();
                weight.place = TakeVector<3>();
                weights.push_back(weight);
            }
        }
        // The points hang on the joints.
        size_t steps = 0;
        for(const NRange& range : ranges)
        {
            std::array<double, 3> sum{};
            steps += range.count;
            if(range.start > weights.size() || range.count > weights.size() - range.start || steps > NModelFiles::MAX_POINTS)
            {
                ThrowDamaged();
            }
            for(quint32 index = 0; index < range.count; index++)
            {
                const NWeight& weight = weights[range.start + index];
                if(weight.joint >= this->joints.size())
                {
                    ThrowDamaged();
                }
                const std::array<double, 3> place = this->joints[weight.joint].MapPoint(weight.place[0], weight.place[1], weight.place[2]);
                for(size_t axis = 0; axis < sum.size(); axis++)
                {
                    sum[axis] += place[axis] * weight.share;
                }
            }
            mesh.points.push_back({ static_cast<float>(sum[0]), static_cast<float>(sum[1]), static_cast<float>(sum[2]) });
        }
        const QString name = material.name;
        const int number = this->files.AddMaterial(std::move(material));
        for(NModelMesh::NFace& face : mesh.faces)
        {
            face.material = number;
        }
        this->files.AddMesh(name, std::move(mesh));
    }

    NTextScanner scanner;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    std::vector<NModelPlace> joints;
};

}

QStringList NMd5Format::GetSuffixes() const
{
    return { QStringLiteral("md5mesh") };
}

bool NMd5Format::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 4096;
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    const bool isMatch = head.trimmed().startsWith("MD5Version") && head.contains("numMeshes");
    return isMatch;
}

NArchiveReaderPtr NMd5Format::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NMd5Reader(file).Read();
    return reader;
}

}
