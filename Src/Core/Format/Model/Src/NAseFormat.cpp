#include "NAseFormat.h"

#include "NArchiveError.h"
#include "NDocumentFiles.h"
#include "NModelFiles.h"
#include "NTokenReader.h"

namespace NoAdZip
{

namespace
{

constexpr size_t AXES = 3;
constexpr NTokenReader::NRules RULES{ .marks = "{}" };

class NAseReader final
{
public:
    explicit NAseReader(const NFileReaderPtr& file)
        : tokens(NTokenReader::ToUtf8(NDocumentFiles::Read(*file)), RULES)
    {
    }

    [[nodiscard]] NArchiveReaderPtr Read()
    {
        ReadBlock([this](QByteArrayView key)
                  {
                      if(key == "*MATERIAL_LIST")
                      {
                          ReadMaterials();
                      }
                      else if(key == "*GEOMOBJECT")
                      {
                          ReadObject();
                      }
                  });
        this->files.Finish();
        return std::move(this->reader);
    }

private:
    struct NMaterial
    {
        int number = -1;
        std::vector<int> parts; // faces choose one of these
    };

    // Calls the function for each key up to the end of the block. The function does not have to read the values.
    void ReadBlock(const std::function<void(QByteArrayView key)>& onKey)
    {
        while(!this->tokens.IsAtEnd())
        {
            const QByteArrayView word = this->tokens.Read();
            if(this->tokens.IsText())
            {
                continue;
            }
            if(word == "}")
            {
                break;
            }
            if(word == "{") // of a key that nobody wanted
            {
                this->tokens.SkipBlock('{', '}');
            }
            else if(word.startsWith('*'))
            {
                onKey(word);
            }
        }
    }

    void ReadInner(const std::function<void(QByteArrayView key)>& onKey)
    {
        constexpr int MAX_DEPTH = 100;
        this->tokens.Expect("{");
        this->depth++;
        if(this->depth > MAX_DEPTH)
        {
            ThrowDamaged();
        }
        ReadBlock(onKey);
        this->depth--;
    }

    [[nodiscard]] QString ReadText()
    {
        const QString text = QString::fromUtf8(this->tokens.Read());
        return text;
    }

    [[nodiscard]] std::array<float, AXES> ReadVector()
    {
        const float x = static_cast<float>(this->tokens.ReadNumber());
        const float y = static_cast<float>(this->tokens.ReadNumber());
        return { x, y, static_cast<float>(this->tokens.ReadNumber()) };
    }

    void ReadMaterials()
    {
        ReadInner([this](QByteArrayView key)
                  {
                      if(key == "*MATERIAL")
                      {
                          const quint32 number = this->tokens.ReadIndex();
                          this->materials.insert(number, ReadMaterial());
                      }
                  });
    }

    [[nodiscard]] NMaterial ReadMaterial()
    {
        NModelMaterial material;
        NMaterial result;
        ReadInner([this, &material, &result](QByteArrayView key)
                  {
                      if(key == "*MATERIAL_NAME")
                      {
                          material.name = ReadText();
                      }
                      else if(key == "*MATERIAL_DIFFUSE")
                      {
                          const std::array<float, AXES> color = ReadVector();
                          std::ranges::copy(color, material.color.begin());
                      }
                      else if(key == "*MATERIAL_TRANSPARENCY")
                      {
                          material.alpha = 1 - this->tokens.ReadNumber();
                      }
                      else if(key == "*MAP_DIFFUSE")
                      {
                          ReadInner([this, &material](QByteArrayView inner)
                                    {
                                        if(inner == "*BITMAP")
                                        {
                                            material.texture = ReadText();
                                        }
                                    });
                      }
                      else if(key == "*SUBMATERIAL")
                      {
                          static_cast<void>(this->tokens.ReadIndex());
                          result.parts.push_back(ReadMaterial().number);
                      }
                  });
        if(result.parts.empty())
        {
            result.number = this->files.AddMaterial(std::move(material));
        }
        return result;
    }

    void ReadObject()
    {
        QString name;
        NModelMesh mesh;
        std::optional<quint32> material;
        ReadInner([this, &name, &mesh, &material](QByteArrayView key)
                  {
                      if(key == "*NODE_NAME")
                      {
                          name = ReadText();
                      }
                      else if(key == "*MATERIAL_REF")
                      {
                          material = this->tokens.ReadIndex();
                      }
                      else if(key == "*MESH")
                      {
                          mesh = {}; // the last one counts
                          ReadMesh(mesh);
                      }
                  });
        // The faces have the number of a part of the material.
        const NMaterial found = material.has_value() ? this->materials.value(*material) : NMaterial();
        for(NModelMesh::NFace& face : mesh.faces)
        {
            const bool hasPart = !found.parts.empty() && face.material >= 0;
            face.material = hasPart ? found.parts[static_cast<size_t>(face.material) % found.parts.size()] : found.number;
        }
        this->files.AddMesh(name, std::move(mesh));
    }

    void ReadMesh(NModelMesh& mesh)
    {
        ReadInner([this, &mesh](QByteArrayView key)
                  {
                      if(key == "*MESH_VERTEX_LIST" || key == "*MESH_FACE_LIST" || key == "*MESH_TVERTLIST" || key == "*MESH_TFACELIST")
                      {
                          ReadInner([this, &mesh](QByteArrayView item)
                                    {
                                        ReadItem(mesh, item);
                                    });
                      }
                  });
        for(const NModelMesh::NCorner& corner : mesh.corners)
        {
            if(corner.point >= mesh.points.size())
            {
                ThrowDamaged();
            }
        }
    }

    void ReadItem(NModelMesh& mesh, QByteArrayView item)
    {
        if(item == "*MESH_VERTEX")
        {
            static_cast<void>(this->tokens.ReadIndex());
            mesh.points.push_back(ReadVector());
        }
        else if(item == "*MESH_TVERT")
        {
            static_cast<void>(this->tokens.ReadIndex());
            const std::array<float, AXES> coord = ReadVector();
            mesh.coords.push_back({ coord[0], coord[1] });
        }
        else if(item == "*MESH_FACE")
        {
            // *MESH_FACE 0: A: 0 B: 1 C: 2 AB: 1 ...
            static_cast<void>(this->tokens.Read());
            for(size_t corner = 0; corner < AXES; corner++)
            {
                static_cast<void>(this->tokens.Read());
                mesh.corners.push_back({ this->tokens.ReadIndex() });
            }
            mesh.EndFace();
        }
        else if(item == "*MESH_MTLID" && !mesh.faces.empty())
        {
            constexpr quint32 MAX_PART = 0xFFFF;
            const QByteArrayView number = this->tokens.Peek();
            mesh.faces.back().material = static_cast<int>(std::min(number.toUInt(), MAX_PART)); // can be missing
        }
        else if(item == "*MESH_TFACE")
        {
            const size_t start = size_t{ this->tokens.ReadIndex() } * AXES;
            for(size_t corner = 0; corner < AXES; corner++)
            {
                const quint32 coord = this->tokens.ReadIndex();
                if(start + corner < mesh.corners.size())
                {
                    mesh.corners[start + corner].coord = coord;
                }
            }
        }
    }

    NTokenReader tokens;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NModelFiles files{ *this->reader };
    QHash<quint32, NMaterial> materials;
    int depth = 0;
};

}

QStringList NAseFormat::GetSuffixes() const
{
    return { QStringLiteral("ase") };
}

bool NAseFormat::IsMatch(const NFileReader& file) const
{
    constexpr size_t HEAD_SIZE = 256;
    const QByteArray head = NTokenReader::ToUtf8(file.Peek(0, HEAD_SIZE)).trimmed();
    const bool isMatch = head.startsWith("*3DSMAX_ASCIIEXPORT");
    return isMatch;
}

NArchiveReaderPtr NAseFormat::Open(const NFileReaderPtr& file) const
{
    NArchiveReaderPtr reader = NAseReader(file).Read();
    return reader;
}

}
