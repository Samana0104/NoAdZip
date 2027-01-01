#pragma once

#include "NByteSource.h"
#include "NFileReader.h"

namespace NoAdZip
{

// Files that macOS packed itself. An attribute tells how, and also holds the data of small files.
class NAppleFile final
{
public:
    static constexpr const char* ATTRIBUTE_NAME = "com.apple.decmpfs";
    static constexpr quint32 PACKED_FLAG = 0x20; // in the flags of the file

    NAppleFile() = delete;

    // The size of the unpacked file. Throws DAMAGED if the attribute is too short.
    [[nodiscard]] static quint64 GetSize(const QByteArray& attribute);
    // resource: the resource fork, which holds the data of larger files. May be nullptr.
    [[nodiscard]] static NSourcePtr Open(const QByteArray& attribute, const NFileReaderPtr& resource);
};

}
