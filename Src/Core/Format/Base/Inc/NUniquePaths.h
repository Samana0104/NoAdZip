#pragma once

#include <QHash>
#include <QString>

namespace NoAdZip
{

// Gives every file a path of its own, for formats in which names can come more than once.
class NUniquePaths final
{
public:
    // Returns the path, or one with a number in front of the extension if it was used before.
    [[nodiscard]] QString Make(const QString& path);

private:
    QHash<QString, int> used; // how often. The names are lowercase, because Windows does not tell them apart
};

}
