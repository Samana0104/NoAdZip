#include "NValveTextFormat.h"

#include "NArchiveError.h"
#include "NDocumentFiles.h"
#include "NModelFiles.h"
#include "NTokenReader.h"

namespace NoAdZip
{

namespace
{

constexpr NTokenReader::NRules RULES{ .comment = "//" };

// Goes behind the lines of a part that is not needed.
void SkipPart(NTokenReader& tokens)
{
    while(!tokens.IsAtEnd() && tokens.Peek() != "end")
    {
        static_cast<void>(tokens.ReadLine());
    }
    static_cast<void>(tokens.Read());
}

void ReadTriangles(NTokenReader& tokens, NModelFiles& files, NModelMesh& mesh)
{
    QHash<QByteArray, int> materials;
    while(!tokens.IsAtEnd())
    {
        const QByteArray name = tokens.ReadLine().trimmed().toByteArray(); // can have spaces
        if(name == "end")
        {
            break;
        }
        if(!materials.contains(name))
        {
            NModelMaterial material;
            material.name = QString::fromUtf8(name).section(QLatin1Char('.'), 0, 0);
            material.texture = QString::fromUtf8(name);
            materials.insert(name, files.AddMaterial(std::move(material)));
        }
        for(int corner = 0; corner < 3; corner++)
        {
            static_cast<void>(tokens.Read()); // the bone
            std::array<float, 8> numbers{};
            for(float& number : numbers)
            {
                number = static_cast<float>(tokens.ReadNumber());
            }
            static_cast<void>(tokens.ReadLine()); // more bones
            const quint32 index = static_cast<quint32>(mesh.points.size());
            mesh.points.push_back({ numbers[0], numbers[1], numbers[2] });
            mesh.normals.push_back({ numbers[3], numbers[4], numbers[5] });
            mesh.coords.push_back({ numbers[6], numbers[7] });
            mesh.corners.push_back({ index, index, index });
        }
        mesh.EndFace(materials.value(name));
        static_cast<void>(tokens.IsAtEnd()); // moves to the start of the next line
    }
}

}

QStringList NValveTextFormat::GetSuffixes() const
{
    return { QStringLiteral("smd") };
}

bool NValveTextFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 4096;
    NTokenReader tokens(file.Peek(0, HEAD_SIZE), RULES);
    const bool isVersion = tokens.Read() == "version" && tokens.Read() == "1";
    const bool isMatch = isVersion && (tokens.Peek() == "nodes" || tokens.Peek() == "skeleton" || tokens.Peek() == "triangles");
    return isMatch;
}

NArchiveReaderPtr NValveTextFormat::Open(const NFileReaderPtr& file) const
{
    NTokenReader tokens(NDocumentFiles::Read(*file), RULES);
    auto reader = std::make_unique<NPackedReader>();
    NModelFiles files(*reader);
    NModelMesh mesh;
    static_cast<void>(tokens.ReadLine()); // the version
    while(!tokens.IsAtEnd())
    {
        const QByteArrayView part = tokens.Read();
        static_cast<void>(tokens.ReadLine());
        if(part == "triangles")
        {
            static_cast<void>(tokens.IsAtEnd());
            ReadTriangles(tokens, files, mesh);
        }
        else if(part == "nodes" || part == "skeleton" || part == "vertexanimation")
        {
            SkipPart(tokens);
        }
    }
    files.AddMesh({}, std::move(mesh));
    files.Finish();
    return reader;
}

}
