#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// Archives that unpack themselves are programs with an archive behind the code.
class NProgramFile final
{
public:
    NProgramFile() = delete;

    // True for programs of Windows, Linux, and macOS, and for scripts.
    [[nodiscard]] static bool IsProgram(const NFileReader& file);
    // Looks for the start of an archive behind the code. isValid checks a possible offset.
    [[nodiscard]] static std::optional<quint64> FindArchive(const NFileReader& file, const QByteArray& magic, const std::function<bool(quint64)>& isValid);
};

}
