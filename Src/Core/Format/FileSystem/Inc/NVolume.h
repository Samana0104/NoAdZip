#pragma once

#include "NArchiveEntry.h"
#include "NByteSource.h"

namespace NoAdZip
{

// A file system that stores its files by number. NVolumeReader makes the list of files from it.
class NVolume
{
public:
    struct NNode
    {
        NArchiveEntry entry;   // the path comes later
        bool hasData = false;  // a file, or a link whose target is stored like a file
        bool hasLinks = false; // may have several names
    };

    struct NName
    {
        quint64 id = 0;
        QString name;
    };

    NVolume() = default;
    virtual ~NVolume() = default;
    NVolume(const NVolume&) = delete;
    NVolume& operator=(const NVolume&) = delete;

    [[nodiscard]] virtual quint64 GetRoot() const = 0;
    // Returns nullopt for what cannot be extracted, such as devices.
    [[nodiscard]] virtual std::optional<NNode> ReadNode(quint64 id) = 0;
    // The names in a directory. "." and ".." may be among them.
    [[nodiscard]] virtual std::vector<NName> ReadNames(quint64 id) = 0;
    // Called on several threads.
    [[nodiscard]] virtual NSourcePtr OpenData(quint64 id) const = 0;

    // Fills in the type and the permissions from the mode of Unix. Returns nullopt for devices, pipes, and sockets.
    [[nodiscard]] static std::optional<NNode> MakeNode(quint32 mode, quint64 size, qint64 seconds, quint64 linkCount);
};

using NVolumePtr = std::unique_ptr<NVolume>;

}
