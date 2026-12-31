#include "NIrrlichtFormat.h"

#include "NArchiveError.h"
#include "NDocumentFiles.h"
#include "NModelFiles.h"
#include "NTokenReader.h"
#include "NXmlElement.h"

namespace NoAdZip
{

namespace
{

// The color is written as 8 hexadecimal digits, with the alpha first.
[[nodiscard]] NModelMaterial ReadMaterial(const NXmlElement& element)
{
    constexpr quint32 MAX_PART = 0xFF;
    NModelMaterial material;
    for(const NXmlElement& attribute : element.children)
    {
        const QString name = attribute.GetAttribute(QLatin1StringView("name"));
        const QString value = attribute.GetAttribute(QLatin1StringView("value"));
        if(name == QLatin1StringView("Diffuse"))
        {
            const quint32 color = value.toUInt(nullptr, 16);
            for(size_t part = 0; part < material.color.size(); part++)
            {
                material.color[part] = static_cast<double>(color >> (16 - 8 * part) & MAX_PART) / MAX_PART;
            }
            material.alpha = static_cast<double>(color >> 24) / MAX_PART;
        }
        else if(name == QLatin1StringView("Texture1"))
        {
            material.texture = QString(value).replace(QLatin1Char('\\'), QLatin1Char('/'));
        }
    }
    return material;
}

// Each line is a point: place, direction, color, place in the texture, and more for some kinds.
void ReadPoints(NModelMesh& mesh, const QString& text)
{
    NTokenReader tokens(text.toUtf8(), {});
    while(!tokens.IsAtEnd())
    {
        NTokenReader line(tokens.ReadLine().toByteArray(), {});
        const auto read = [&line]
        {
            return static_cast<float>(line.ReadNumber());
        };
        mesh.points.push_back({ read(), read(), read() });
        mesh.normals.push_back({ read(), read(), read() });
        static_cast<void>(line.Read()); // color
        const float across = read();
        mesh.coords.push_back({ across, 1 - read() });
    }
}

}

QStringList NIrrlichtFormat::GetSuffixes() const
{
    return { QStringLiteral("irrmesh") };
}

bool NIrrlichtFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 1024;
    const QByteArray head = NTokenReader::ToUtf8(file.Peek(0, HEAD_SIZE));
    const bool isMatch = head.startsWith('<') && head.contains("<mesh") && head.contains("irrlicht.sourceforge.net/IRRMESH");
    return isMatch;
}

NArchiveReaderPtr NIrrlichtFormat::Open(const NFileReaderPtr& file) const
{
    const NXmlElement root = NXmlElement::ReadTree(NDocumentFiles::Read(*file));
    const NXmlElement* const model = root.Find(QLatin1StringView("mesh"));
    if(model == nullptr)
    {
        ThrowDamaged();
    }
    auto reader = std::make_unique<NPackedReader>();
    NModelFiles files(*reader);
    for(const NXmlElement& buffer : model->children)
    {
        const NXmlElement* const points = buffer.Find(QLatin1StringView("vertices"));
        const NXmlElement* const indices = buffer.Find(QLatin1StringView("indices"));
        if(buffer.name != QLatin1StringView("buffer") || points == nullptr || indices == nullptr)
        {
            continue;
        }
        const NXmlElement* const look = buffer.Find(QLatin1StringView("material"));
        const int material = files.AddMaterial(look == nullptr ? NModelMaterial() : ReadMaterial(*look));
        NModelMesh mesh;
        ReadPoints(mesh, points->text);
        NTokenReader tokens(indices->text.toUtf8(), {});
        while(!tokens.IsAtEnd())
        {
            for(int corner = 0; corner < 3; corner++)
            {
                const quint32 point = tokens.ReadIndex();
                if(point >= mesh.points.size())
                {
                    ThrowDamaged();
                }
                mesh.corners.push_back({ point, point, point });
            }
            mesh.EndFace(material);
        }
        files.AddMesh({}, std::move(mesh));
    }
    files.Finish();
    return reader;
}

}
