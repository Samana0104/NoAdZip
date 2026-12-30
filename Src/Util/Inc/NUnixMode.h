#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The file type and permission bits of Unix, which many formats store
class NUnixMode final
{
public:
    explicit constexpr NUnixMode(quint32 value)
        : value(value)
    {
    }

    [[nodiscard]] constexpr bool IsDirectory() const
    {
        return (this->value & TYPE_MASK) == DIRECTORY;
    }
    [[nodiscard]] constexpr bool IsSymLink() const
    {
        return (this->value & TYPE_MASK) == SYMBOLIC_LINK;
    }
    // Also true if there is no type.
    [[nodiscard]] constexpr bool IsFile() const
    {
        return (this->value & TYPE_MASK) == REGULAR || (this->value & TYPE_MASK) == 0;
    }
    [[nodiscard]] constexpr bool IsExecutable() const
    {
        return IsFile() && (this->value & OWNER_EXECUTE) != 0;
    }

private:
    static constexpr quint32 TYPE_MASK = 0170000;
    static constexpr quint32 DIRECTORY = 0040000;
    static constexpr quint32 REGULAR = 0100000;
    static constexpr quint32 SYMBOLIC_LINK = 0120000;
    static constexpr quint32 OWNER_EXECUTE = 0100;

    quint32 value;
};

}
