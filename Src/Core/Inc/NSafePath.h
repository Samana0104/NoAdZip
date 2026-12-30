#pragma once

#include <QString>

namespace NoAdZip
{

// Turns paths from an archive into paths that are safe to create on this system.
class NSafePath final
{
public:
    NSafePath() = delete;

    // Returns a relative path separated by '/', or nullopt if the entry points outside the target folder.
    // Characters and names that the system does not allow are replaced. The result is empty for the target folder itself.
    [[nodiscard]] static std::optional<QString> Clean(const QString& path);

    // Checks a symbolic link at linkPath (a result of Clean) that points to target.
    [[nodiscard]] static bool IsLinkInside(const QString& linkPath, const QString& target);

    // Follows all links in the path, on Windows also junctions, which Qt does not. Empty if the path does not exist.
    [[nodiscard]] static QString GetRealPath(const QString& path);
};

}
