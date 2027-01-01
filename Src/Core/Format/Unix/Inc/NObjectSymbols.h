#pragma once

#include <QByteArray>

namespace NoAdZip
{

// Finds the names that an object file gives to others. The linker looks for them at the start of a library.
class NObjectSymbols final
{
public:
    NObjectSymbols() = delete;

    // Knows ELF files, and the object files of Windows. Empty for anything else
    [[nodiscard]] static std::vector<QByteArray> Read(const QByteArray& file);

private:
    [[nodiscard]] static std::vector<QByteArray> ReadElf(const QByteArray& file);
    [[nodiscard]] static std::vector<QByteArray> ReadWindows(const QByteArray& file);
    // An object that only says that a name is in a DLL
    [[nodiscard]] static std::vector<QByteArray> ReadImport(const QByteArray& file);
};

}
