#pragma once

#include <QByteArray>
#include <QMap>
#include <QString>

namespace NoAdZip
{

// Files to compare: path relative to the folder → content. Links count as the file they lead to.
class NFileTree final
{
public:
    // A folder with text, code, numbers, an empty file, and names in Korean. Always the same.
    [[nodiscard]] static NFileTree MakeSample();
    [[nodiscard]] static NFileTree Read(const QString& dir);

    void Write(const QString& dir) const;
    void Add(const QString& path, const QByteArray& content);
    [[nodiscard]] const QMap<QString, QByteArray>& GetFiles() const;
    // SHA-1 of all paths and contents, as in Tests/Data/fixtures.csv
    [[nodiscard]] QString GetDigest() const;
    [[nodiscard]] bool operator==(const NFileTree& other) const = default;

private:
    QMap<QString, QByteArray> files; // sorted by path
};

}
