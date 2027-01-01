#include "NAseWriter.h"

#include "NArchiveError.h"
#include "NModelInput.h"
#include "NModelText.h"

namespace NoAdZip
{

namespace
{

constexpr size_t CORNERS = 3;

// Numbers have tabs between them.
template <size_t SIZE>
[[nodiscard]] QByteArray MakeVector(const std::array<float, SIZE>& vector)
{
    const QByteArray text = NModelText::ToList(std::vector{ vector }, {}, "\t", {}, "\t");
    return text;
}

[[nodiscard]] QByteArray MakeNumber(size_t number)
{
    return QByteArray::number(static_cast<qulonglong>(number));
}

[[nodiscard]] QString MakeText(QString text)
{
    return text.replace(QLatin1Char('"'), QLatin1Char('\''));
}

[[nodiscard]] QByteArray MakeMaterial(const NModelInput::NMaterial& material, size_t number, const QString& image)
{
    const QByteArray color = MakeVector(NModelText::ToFloats(material.color));
    QByteArray text = "\t*MATERIAL " + MakeNumber(number) + " {\n\t\t*MATERIAL_NAME " + NModelText::Quote(MakeText(material.name)) + "\n\t\t*MATERIAL_CLASS \"Standard\"\n";
    text += "\t\t*MATERIAL_AMBIENT" + color + "\n\t\t*MATERIAL_DIFFUSE" + color + "\n\t\t*MATERIAL_SPECULAR\t0.0\t0.0\t0.0\n";
    text += "\t\t*MATERIAL_TRANSPARENCY" + MakeVector(std::array{ static_cast<float>(1 - material.alpha) }) + '\n';
    if(!image.isEmpty())
    {
        text += "\t\t*MAP_DIFFUSE {\n\t\t\t*MAP_CLASS \"Bitmap\"\n\t\t\t*MAP_AMOUNT\t1.0\n\t\t\t*BITMAP " + NModelText::Quote(image) + "\n\t\t}\n";
    }
    text += "\t}\n";
    return text;
}

[[nodiscard]] QByteArray MakeObject(const QString& name, const NModelInput::NPart& part, size_t material)
{
    const size_t faceCount = part.triangles.size() / CORNERS;
    const QByteArray title = NModelText::Quote(MakeText(name));
    QByteArray text = "*GEOMOBJECT {\n\t*NODE_NAME " + title + "\n\t*NODE_TM {\n\t\t*NODE_NAME " + title;
    text += "\n\t\t*TM_ROW0\t1.0\t0.0\t0.0\n\t\t*TM_ROW1\t0.0\t1.0\t0.0\n\t\t*TM_ROW2\t0.0\t0.0\t1.0\n\t\t*TM_ROW3\t0.0\t0.0\t0.0\n\t}\n";
    text += "\t*MESH {\n\t\t*TIMEVALUE 0\n\t\t*MESH_NUMVERTEX " + MakeNumber(part.points.size()) + "\n\t\t*MESH_NUMFACES " + MakeNumber(faceCount) + "\n\t\t*MESH_VERTEX_LIST {\n";
    for(size_t point = 0; point < part.points.size(); point++)
    {
        text += "\t\t\t*MESH_VERTEX " + MakeNumber(point) + MakeVector(part.points[point]) + '\n';
    }
    text += "\t\t}\n\t\t*MESH_FACE_LIST {\n";
    for(size_t face = 0; face < faceCount; face++)
    {
        const quint32* const points = &part.triangles[face * CORNERS];
        text += "\t\t\t*MESH_FACE " + MakeNumber(face) + ": A: " + QByteArray::number(points[0]) + " B: " + QByteArray::number(points[1]) + " C: " + QByteArray::number(points[2]) + " AB: 1 BC: 1 CA: 1\t*MESH_SMOOTHING 1\t*MESH_MTLID 0\n";
    }
    text += "\t\t}\n";
    // The places in the picture and the colors have lists of faces of their own.
    const auto addList = [&text, &part, faceCount](const char* count, const char* list, const char* item, const char* faceCountName, const char* faces, const char* faceName, const auto& vectors, const auto& make)
    {
        if(vectors.empty())
        {
            return;
        }
        text += QByteArray("\t\t") + count + ' ' + MakeNumber(vectors.size()) + "\n\t\t" + list + " {\n";
        for(size_t number = 0; number < vectors.size(); number++)
        {
            text += QByteArray("\t\t\t") + item + ' ' + MakeNumber(number) + make(vectors[number]) + '\n';
        }
        text += QByteArray("\t\t}\n\t\t") + faceCountName + ' ' + MakeNumber(faceCount) + "\n\t\t" + faces + " {\n";
        for(size_t face = 0; face < faceCount; face++)
        {
            text += QByteArray("\t\t\t") + faceName + ' ' + MakeNumber(face);
            for(size_t corner = 0; corner < CORNERS; corner++)
            {
                text += '\t' + QByteArray::number(part.triangles[face * CORNERS + corner]);
            }
            text += '\n';
        }
        text += "\t\t}\n";
    };
    addList("*MESH_NUMTVERTEX", "*MESH_TVERTLIST", "*MESH_TVERT", "*MESH_NUMTVFACES", "*MESH_TFACELIST", "*MESH_TFACE", part.coords, [](const std::array<float, 2>& coord)
            {
                const QByteArray vector = MakeVector(std::array{ coord[0], coord[1], 0.0F });
                return vector;
            });
    addList("*MESH_NUMCVERTEX", "*MESH_CVERTLIST", "*MESH_VERTCOL", "*MESH_NUMCVFACES", "*MESH_CFACELIST", "*MESH_CFACE", part.colors, [](const std::array<float, 3>& color)
            {
                const QByteArray vector = MakeVector(color);
                return vector;
            });
    if(!part.normals.empty())
    {
        text += "\t\t*MESH_NORMALS {\n";
        for(size_t face = 0; face < faceCount; face++)
        {
            std::array<float, 3> sum{};
            for(size_t corner = 0; corner < CORNERS; corner++)
            {
                const std::array<float, 3>& normal = part.normals[part.triangles[face * CORNERS + corner]];
                std::ranges::transform(sum, normal, sum.begin(), std::plus());
            }
            const float length = std::hypot(sum[0], sum[1], sum[2]);
            for(float& value : sum)
            {
                value = length > 0 ? value / length : 0;
            }
            text += "\t\t\t*MESH_FACENORMAL " + MakeNumber(face) + MakeVector(sum) + '\n';
            for(size_t corner = 0; corner < CORNERS; corner++)
            {
                const quint32 point = part.triangles[face * CORNERS + corner];
                text += "\t\t\t\t*MESH_VERTEXNORMAL " + QByteArray::number(point) + MakeVector(part.normals[point]) + '\n';
            }
        }
        text += "\t\t}\n";
    }
    text += "\t}\n\t*MATERIAL_REF " + MakeNumber(material) + "\n}\n";
    return text;
}

}

QStringList NAseWriter::GetSuffixes() const
{
    return { QStringLiteral("ase") };
}

void NAseWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    const std::vector<NModelInput::NMaterial> materials = model.GetAllMaterials();
    const QStringList images = model.WriteImages(out);
    QByteArray text = "*3DSMAX_ASCIIEXPORT\t200\n*COMMENT \"NoAdZip\"\n*SCENE {\n\t*SCENE_FILENAME \"\"\n\t*SCENE_FIRSTFRAME 0\n\t*SCENE_LASTFRAME 100\n\t*SCENE_FRAMESPEED 30\n\t*SCENE_TICKSPERFRAME 160\n}\n";
    text += "*MATERIAL_LIST {\n\t*MATERIAL_COUNT " + MakeNumber(materials.size()) + '\n';
    for(size_t number = 0; number < materials.size(); number++)
    {
        text += MakeMaterial(materials[number], number, NModelInput::GetImageName(materials[number], images));
    }
    text += "}\n";
    for(const auto& [name, part] : model.MakeAllParts())
    {
        text += MakeObject(name, part, model.GetMaterialNumber(part.material));
    }
    out.Write(text);
}

}
