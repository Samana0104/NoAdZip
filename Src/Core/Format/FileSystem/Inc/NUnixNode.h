#pragma once

#include "NPackTree.h"

namespace NoAdZip
{

// What file systems of Unix store about a file, in the way that they all share
class NUnixNode final
{
public:
    NUnixNode() = delete;

    // The kind of the file and its permissions
    [[nodiscard]] static quint32 GetMode(const NPackNode& node);
    // How many names point to the file. Each folder has one in itself, and one in each folder inside it.
    [[nodiscard]] static quint32 GetLinkCount(const NPackNode& node);
    // Seconds since 1970
    [[nodiscard]] static qint64 GetTime(const NPackNode& node);
    // Of a link this is its target. Folders have none.
    [[nodiscard]] static quint64 GetDataSize(const NPackNode& node);
    // In UTF-8. Names that are too long are an error.
    [[nodiscard]] static QByteArray GetName(const NPackNode& node, qsizetype maxSize = MAX_NAME_SIZE);

private:
    static constexpr qsizetype MAX_NAME_SIZE = 255;
};

}
