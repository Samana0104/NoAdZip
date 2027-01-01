#pragma once

#include <QByteArray>
#include <QString>

namespace NoAdZip
{

// What Windows stores with a link or a special file, on NTFS and ReFS. It starts with a number that says what it is.
class NReparsePoint final
{
public:
    static constexpr quint32 JUNCTION = 0xA0000003;
    static constexpr quint32 SYMLINK = 0xA000000C;
    static constexpr quint32 UNIX_SYMLINK = 0xA000001D;
    static constexpr quint32 PACKED = 0x80000017; // packed by "compact /exe", the data is in another stream

    NReparsePoint() = delete;

    // 0 if there is nothing
    [[nodiscard]] static quint32 GetTag(const QByteArray& data);
    [[nodiscard]] static bool IsLink(quint32 tag);
    // Sockets, pipes, and devices of Linux
    [[nodiscard]] static bool IsDevice(quint32 tag);
    // Only for links
    [[nodiscard]] static QString ReadTarget(const QByteArray& data);
};

}
