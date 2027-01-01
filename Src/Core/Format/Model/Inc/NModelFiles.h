#pragma once

#include <QSet>

#include "NFileReader.h"
#include "NModelMesh.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Turns the parts of a 3D model into files that other programs can open: meshes become OBJ, materials become one MTL file, and the textures are
// kept as they are.
class NModelFiles final
{
public:
    // Makes a mesh when it is needed. May throw NArchiveError.
    using NLoadMesh = std::function<NModelMeshPtr()>;

    // Limits what a small file can ask for
    static constexpr quint64 MAX_POINTS = 100'000'000;

    explicit NModelFiles(NPackedReader& reader);

    // name: may be empty. Returns the number of the material.
    int AddMaterial(NModelMaterial material);
    [[nodiscard]] int GetMaterialCount() const;
    // name: may be a path and may have a suffix. Returns the path in the archive, for NModelMaterial::texture.
    QString AddTexture(const QString& name, const NFileReaderPtr& file, const NExtent& data);
    QString AddTexture(const QString& name, const NFileReaderPtr& container, const QByteArray& data);
    void SetTexture(int material, const QString& path);
    // materials: the numbers in the mesh are positions in this list. Without it, they are the ones from AddMaterial.
    void AddMesh(const QString& name, NLoadMesh load, const NModelPlace& place = {}, std::vector<int> materials = {});
    void AddMesh(const QString& name, NModelMesh mesh, const NModelPlace& place = {});
    // Other files, such as sounds
    void AddData(const QString& path, const NFileReaderPtr& file, const NExtent& data);
    void AddText(const QString& path, const QByteArray& text);
    // Adds the materials. Call this last.
    void Finish();

    // Makes a path that is not used yet.
    [[nodiscard]] QString MakePath(const QString& path);
    // Moves one more error to the list, but not when the file cannot be read.
    void KeepError(const NArchiveError& error);

private:
    NPackedReader& reader;
    std::shared_ptr<std::vector<NModelMaterial>> materials = std::make_shared<std::vector<NModelMaterial>>();
    QSet<QString> paths;               // in lower case
    QHash<QString, QString> neighbors; // files that were in the archive before: name in lower case -> path
    QHash<QString, int> copies;
    int meshCount = 0;
    int textureCount = 0;
};

}
