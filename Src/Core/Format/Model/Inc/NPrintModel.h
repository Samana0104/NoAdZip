#pragma once

#include "NModelFiles.h"

namespace NoAdZip
{

// The XML files of the 3D Manufacturing Format (.3mf). They can name objects in each other.
class NPrintModel final
{
public:
    // Returns the content of a file in the package, or an empty array.
    using NReadPart = std::function<QByteArray(const QString& path)>;

    NPrintModel(NModelFiles& files, NReadPart readPart);

    // Adds the objects that would be printed. path: the main file
    void AddMeshes(const QString& path);

private:
    struct NComponent
    {
        QString path; // empty for the same file
        int number = 0;
        NModelPlace place;
    };
    struct NObject
    {
        QString name;
        NModelMeshPtr mesh; // nullptr if it only has components
        std::vector<NComponent> components;
    };
    struct NPart
    {
        QHash<int, NObject> objects;
        std::vector<NComponent> items; // what is on the plate
    };

    [[nodiscard]] const NPart& GetPart(const QString& path);
    void AddObject(const QString& path, const NComponent& component, const NModelPlace& place, const QString& name, int depth);

    NModelFiles& files;
    NReadPart readPart;
    std::map<QString, NPart> parts;
    int objectCount = 0;
};

}
