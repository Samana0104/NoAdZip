#pragma once

#include "NPstFile.h"

namespace NoAdZip
{

// The values of a folder, a mail, or an attached file in an Outlook data file
class NPstItem final
{
public:
    NPstItem(const NPstFile& file, const NPstFile::NNode& node);

    // Returns an empty array if there is no such value.
    [[nodiscard]] QByteArray Read(quint16 number, quint16 type) const;
    [[nodiscard]] const NPstFile::NNodes& GetInnerNodes() const;
    // The node that a value of the type OBJECT points to
    [[nodiscard]] std::optional<std::pair<quint32, NPstFile::NNode>> FindObject(quint16 number) const;

private:
    struct NValue
    {
        quint16 type = 0;
        quint32 data = 0; // the value itself, or where it is
    };

    // Reads a piece of the heap that the node holds.
    [[nodiscard]] QByteArray ReadHeap(quint32 id) const;
    void ReadTree(quint32 id, int level);

    const NPstFile& file;
    QList<QByteArray> pieces;
    NPstFile::NNodes inner;
    QHash<quint16, NValue> values;
    qsizetype linkCount = 0;
};

}
