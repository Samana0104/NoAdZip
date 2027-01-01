#pragma once

#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// What the programs of all systems have in common. Archives that unpack themselves are programs with an archive behind the code.
class NProgramFile final
{
public:
    NProgramFile() = delete;

    // True for programs of Windows, Linux, and macOS, and for scripts.
    [[nodiscard]] static bool IsProgram(const NFileReader& file);
    // Looks for the start of an archive behind the code. isValid checks a possible offset.
    [[nodiscard]] static std::optional<quint64> FindArchive(const NFileReader& file, const QByteArray& magic, const std::function<bool(quint64)>& isValid);

    // Adds a piece of the program as a file. Throws DAMAGED if the piece lies outside of the program.
    static void AddPart(NPackedReader& reader, const NFileReaderPtr& file, const QString& path, const NExtent& data);
    // Adds the data behind the end of the program, if there is any. Setup programs often keep their files there.
    static void AddTail(NPackedReader& reader, const NFileReaderPtr& file, quint64 end);
    // Makes one name out of a text that can contain slashes.
    [[nodiscard]] static QString CleanName(QString name);
    // Many kinds of files start with bytes of their own. Returns "bin" for others.
    [[nodiscard]] static QString GuessSuffix(const NFileReader& file, const NExtent& data);
    // The same with the first 16 bytes
    [[nodiscard]] static QString GuessSuffix(const QByteArray& head);
};

}
