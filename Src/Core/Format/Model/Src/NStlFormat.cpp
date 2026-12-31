#include "NStlFormat.h"

#include <QtEndian>

#include "NArchiveError.h"
#include "NModelFiles.h"
#include "NTextScanner.h"

namespace NoAdZip
{

namespace
{

constexpr quint64 TITLE_SIZE = 80;
constexpr quint64 HEAD_SIZE = TITLE_SIZE + 4;
constexpr quint64 FACE_SIZE = 50;

using NPoint = std::array<float, 3>;

// Every triangle has its own points. This joins the ones at the same place, so that the triangles are connected again.
class NPointJoiner final
{
public:
    explicit NPointJoiner(NModelMesh& mesh)
        : mesh(mesh)
    {
    }

    [[nodiscard]] quint32 Add(const NPoint& point)
    {
        const auto [place, isNew] = this->places.try_emplace(point, static_cast<quint32>(this->mesh.points.size()));
        if(isNew)
        {
            this->mesh.points.push_back(point);
        }
        return place->second;
    }

private:
    struct NHash
    {
        [[nodiscard]] size_t operator()(const NPoint& point) const
        {
            const size_t hash = qHashMulti(0, point[0], point[1], point[2]);
            return hash;
        }
    };

    NModelMesh& mesh;
    std::unordered_map<NPoint, quint32, NHash> places;
};

[[nodiscard]] bool IsBinary(const NFileReader& file)
{
    const QByteArray head = file.Peek(0, HEAD_SIZE);
    bool isBinary = false;
    if(head.size() == static_cast<qsizetype>(HEAD_SIZE))
    {
        const quint32 count = qFromLittleEndian<quint32>(head.constData() + TITLE_SIZE);
        isBinary = count > 0 && file.GetSize() == HEAD_SIZE + quint64{ count } * FACE_SIZE;
    }
    return isBinary;
}

[[nodiscard]] NModelMeshPtr LoadBinary(const NFileReader& file)
{
    constexpr quint64 MAX_FACES_AT_ONCE = 4096;
    constexpr size_t NORMAL_SIZE = 12;
    constexpr size_t CORNERS = 3;
    auto mesh = std::make_shared<NModelMesh>();
    NPointJoiner joiner(*mesh);
    for(quint64 pos = HEAD_SIZE; pos < file.GetSize();)
    {
        const QByteArray data = file.ReadBlock(pos, std::min(file.GetSize() - pos, MAX_FACES_AT_ONCE * FACE_SIZE));
        for(qsizetype face = 0; face < data.size(); face += FACE_SIZE)
        {
            const char* number = data.constData() + face + NORMAL_SIZE;
            for(size_t corner = 0; corner < CORNERS; corner++)
            {
                NPoint point{};
                for(float& axis : point)
                {
                    axis = qFromLittleEndian<float>(number);
                    number += sizeof(axis);
                }
                mesh->corners.push_back({ joiner.Add(point) });
            }
            mesh->EndFace();
        }
        pos += static_cast<quint64>(data.size());
    }
    return mesh;
}

// The triangles up to "endsolid"
[[nodiscard]] NModelMeshPtr LoadText(const NFileReaderPtr& file, quint64 start)
{
    auto mesh = std::make_shared<NModelMesh>();
    NPointJoiner joiner(*mesh);
    NTextScanner scanner(file, start);
    while(!scanner.IsAtEnd())
    {
        const QByteArray word = scanner.ReadWord().toLower();
        if(word == "vertex")
        {
            NPoint point{};
            for(float& axis : point)
            {
                axis = static_cast<float>(scanner.ReadNumber());
            }
            mesh->corners.push_back({ joiner.Add(point) });
        }
        else if(word == "endfacet")
        {
            mesh->EndFace();
        }
        else if(word == "endsolid")
        {
            break;
        }
    }
    return mesh;
}

}

QStringList NStlFormat::GetSuffixes() const
{
    return { QStringLiteral("stl") };
}

bool NStlFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t START_SIZE = 1024;
    const QByteArray head = file.Peek(0, START_SIZE).trimmed().toLower();
    const bool isMatch = IsBinary(file) || (head.startsWith("solid") && (head.contains("facet") || head.contains("endsolid")));
    return isMatch;
}

NArchiveReaderPtr NStlFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    NModelFiles files(*reader);
    if(IsBinary(*file))
    {
        files.AddMesh({}, [file]
                      {
                          NModelMeshPtr mesh = LoadBinary(*file);
                          return mesh;
                      });
        return reader;
    }
    NTextScanner scanner(file);
    while(!scanner.IsAtEnd())
    {
        const QByteArray line = scanner.ReadLine().trimmed();
        if(line.startsWith("solid") || line.startsWith("SOLID"))
        {
            constexpr qsizetype WORD_SIZE = 5;
            files.AddMesh(QString::fromUtf8(line.mid(WORD_SIZE)), [file, start = scanner.GetPos()]
                          {
                              NModelMeshPtr mesh = LoadText(file, start);
                              return mesh;
                          });
        }
    }
    return reader;
}

}
