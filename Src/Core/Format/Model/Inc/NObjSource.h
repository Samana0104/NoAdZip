#pragma once

#include <QStringList>

#include "NByteSource.h"
#include "NModelMesh.h"

namespace NoAdZip
{

// Writes a mesh as a Wavefront OBJ file, which almost every 3D program can open. The text is made while it is read.
class NObjSource final : public NByteSource
{
public:
    // materials: the names that the numbers in the mesh stand for
    NObjSource(NModelMeshPtr mesh, const QString& name, const NModelPlace& place, QStringList materials);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    enum class NPart
    {
        POINTS,
        COORDS,
        NORMALS,
        FACES,
        DONE
    };

    // Makes the next piece of the text.
    void Fill();
    void AddNumbers(std::span<const double> numbers);
    void AddNumber(quint32 number);
    void AddPoint(size_t index);
    void AddNormal(size_t index);
    void AddFace(size_t index);

    NModelMeshPtr mesh;
    NModelPlace place;
    NModelPlace normalPlace;
    bool isFlipped = false; // mirrored meshes have their faces inside out
    QStringList materials;
    NPart part = NPart::POINTS;
    size_t next = 0; // in the part
    int material = -1;
    QByteArray text;
    size_t textPos = 0;
};

}
