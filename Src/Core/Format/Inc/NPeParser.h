#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

enum class NPeType : quint32
{
    CURSOR = 1,
    BITMAP = 2,
    ICON = 3,
    STRING = 6,
    CURSOR_GROUP = 12,
    ICON_GROUP = 14,
    VERSION = 16,
    HTML = 23,
    MANIFEST = 24,
};

// A type or the name of a resource: a text or a number
struct NPeName
{
    QString text; // empty if it is a number
    quint32 id = 0;

    [[nodiscard]] bool operator==(const NPeName& other) const = default;
};

struct NPeResource
{
    NPeName type;
    NPeName name;
    quint32 language = 0;
    NExtent data;         // in the file
    bool isStored = true; // Packers such as UPX leave resources that exist only while the program runs.

    [[nodiscard]] bool Is(NPeType wanted) const;
};

struct NPeSection
{
    QString name;
    quint64 address = 0; // in memory
    NExtent data;        // in the file
};

// Finds the parts of a Windows program.
class NPeParser final
{
public:
    explicit NPeParser(const NFileReader& file);

    [[nodiscard]] bool IsProgram() const;
    [[nodiscard]] const std::vector<NPeSection>& GetSections() const;
    // The digital signature. Its size is 0 if there is none.
    [[nodiscard]] NExtent GetSignature() const;
    // Where the last section ends. More data can follow it.
    [[nodiscard]] quint64 GetEnd() const;
    [[nodiscard]] std::vector<NPeResource> FindResources() const;

private:
    struct NNode
    {
        NPeName name;
        quint32 offset;
        bool isDirectory;
    };

    // Returns the position in the file, if all of the data is there.
    [[nodiscard]] std::optional<quint64> FindOffset(quint64 address, quint64 size) const;
    // left: how many names and letters may still be read, because damaged files can use the same directory again and again
    [[nodiscard]] std::vector<NNode> ReadDirectory(quint32 offset, quint64& left) const;
    void ReadSections(const QByteArray& table, const QByteArray& longNames);

    const NFileReader& file;
    std::vector<NPeSection> sections;
    NExtent signature;
    quint64 end = 0;
    std::optional<quint64> root; // position of the resources in the file
    bool isProgram = false;
};

}
