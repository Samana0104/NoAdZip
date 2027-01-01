#pragma once

#include "NArchiveWriter.h"
#include "NModelMesh.h"

namespace NoAdZip
{

// The shapes that go into a new 3D model, as this app unpacks them: OBJ files with their materials (.mtl) and pictures
class NModelInput final
{
public:
    static constexpr int NONE = -1;

    struct NImage
    {
        QString name; // without folders, and different from all others
        QByteArray data;
        QByteArray mimeType; // empty for kinds that browsers do not know
    };
    struct NMaterial
    {
        QString name;
        std::array<double, 3> color{ 0.8, 0.8, 0.8 };
        double alpha = 1;
        int image = NONE;
    };
    struct NMesh
    {
        QString name;
        NModelMesh shape; // the numbers in the faces are positions in the list of materials, or NONE
    };
    // The triangles with one material, as graphics cards draw them. The lists have one item for each point or are empty.
    struct NPart
    {
        int material = NONE;
        std::vector<std::array<float, 3>> points;
        std::vector<std::array<float, 3>> normals;
        std::vector<std::array<float, 3>> colors;
        std::vector<std::array<float, 2>> coords; // from the bottom left
        std::vector<quint32> triangles;

        // Fills in directions that make the surface look round.
        void MakeNormals();
    };

    // isMirrored: for programs that count the depth in the other direction
    NModelInput(const NPackJob& job, const NPackInput& input, bool isMirrored = false);

    // Formats without materials take these files too, because all models have them when they are unpacked.
    [[nodiscard]] static QList<NPackSlot> GetSlots();

    [[nodiscard]] const std::vector<NMesh>& GetMeshes() const;
    [[nodiscard]] const std::vector<NMaterial>& GetMaterials() const;
    // The materials, and one more at the end if there are faces without any
    [[nodiscard]] std::vector<NMaterial> GetAllMaterials() const;
    // The place of the material of a face in GetAllMaterials
    [[nodiscard]] size_t GetMaterialNumber(int material) const;
    [[nodiscard]] const std::vector<NImage>& GetImages() const;
    // Writes the pictures next to the new file, and returns their names.
    [[nodiscard]] QStringList WriteImages(NFileWriter& out) const;
    // names: of all pictures. Returns an empty name if the material has no picture.
    [[nodiscard]] static QString GetImageName(const NMaterial& material, const QStringList& names);
    // For formats that take only PNG and JPEG: throws UNSUPPORTED if a material needs something else.
    void CheckImages() const;
    // Cuts faces into triangles. Lines and single points are left out.
    using NUseTriangle = std::function<void(const std::array<NModelMesh::NCorner, 3>& corners, int material)>;
    static void ForEachTriangle(const NModelMesh& mesh, const NUseTriangle& use);
    // Larger parts are cut.
    struct NLimits
    {
        size_t points = std::numeric_limits<quint32>::max();
        size_t triangles = std::numeric_limits<quint32>::max();
    };
    // Lines and single points are left out.
    [[nodiscard]] static std::vector<NPart> MakeParts(const NModelMesh& mesh);
    [[nodiscard]] static std::vector<NPart> MakeParts(const NModelMesh& mesh, const NLimits& limits);
    // The parts of all meshes. The names are those of the meshes.
    [[nodiscard]] std::vector<std::pair<QString, NPart>> MakeAllParts() const;
    [[nodiscard]] std::vector<std::pair<QString, NPart>> MakeAllParts(const NLimits& limits) const;

private:
    static void Mirror(NModelMesh& mesh);
    void ReadImages(const NPackJob& job, const NPackInput& input);
    void ReadMaterials(const QByteArray& text);
    void ReadMeshes(const QString& name, const QByteArray& text);
    [[nodiscard]] int FindMaterial(const QString& name);

    std::vector<NMesh> meshes;
    std::vector<NMaterial> materials;
    std::vector<NImage> images;
};

}
