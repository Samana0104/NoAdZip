#pragma once

#include <QHash>

#include "NByteBuilder.h"
#include "NUsdScene.h"

namespace NoAdZip
{

// Writes a scene in the binary form of Universal Scene Description. Each different text, path, and list is stored once.
class NUsdCrateWriter final
{
public:
    [[nodiscard]] static QByteArray Write(const NUsdNode& scene);

private:
    // A path is a step from the one above it. Properties are steps too.
    struct NPath
    {
        QByteArray name;
        bool isProperty = false;
        std::vector<quint32> children;
    };
    struct NSpec
    {
        quint32 path = 0;
        quint32 fields = 0; // where its list of fields starts
        quint32 kind = 0;
    };
    // The place of a value in the file, or the value itself, and its type
    using NReference = quint64;
    using NFields = std::vector<std::pair<QByteArray, NReference>>;

    NUsdCrateWriter();

    [[nodiscard]] quint32 GetToken(const QByteArray& text);
    [[nodiscard]] quint32 GetString(const QByteArray& text);
    void AddPaths(const NUsdNode& node, quint32 parent, const QByteArray& parentPath);
    [[nodiscard]] quint32 AddPath(quint32 parent, const QByteArray& path, const QByteArray& name, bool isProperty);

    void AddSpec(const QByteArray& path, quint32 kind, const NFields& values);
    void AddNode(const NUsdNode& node, const QByteArray& parentPath);
    void AddAttribute(const NUsdAttribute& attribute, const QByteArray& nodePath);
    [[nodiscard]] NReference MakeValue(const NUsdAttribute& attribute);
    [[nodiscard]] NReference AddNumbers(const std::vector<quint32>& numbers);
    [[nodiscard]] NReference AddFractions(const std::vector<float>& numbers, size_t width);
    [[nodiscard]] NReference AddTokens(const std::vector<QByteArray>& names);
    [[nodiscard]] NReference AddTarget(const QByteArray& path);
    // Values that are not in the reference start at a multiple of 8.
    [[nodiscard]] quint64 StartValue();

    void AddSections();
    static void AddPacked(NByteBuilder& section, const std::vector<quint32>& numbers);
    [[nodiscard]] std::vector<quint8> MakeTokens() const;
    [[nodiscard]] std::vector<quint8> MakeStrings() const;
    [[nodiscard]] std::vector<quint8> MakeFields() const;
    [[nodiscard]] std::vector<quint8> MakeFieldLists() const;
    [[nodiscard]] std::vector<quint8> MakePaths() const;
    [[nodiscard]] std::vector<quint8> MakeSpecs() const;

    NByteBuilder file;
    std::vector<QByteArray> tokens;
    QHash<QByteArray, quint32> tokenNumbers;
    std::vector<quint32> strings; // each is a token
    QHash<QByteArray, quint32> stringNumbers;
    std::vector<NPath> paths;
    QHash<QByteArray, quint32> pathNumbers;
    std::vector<std::pair<quint32, NReference>> fields; // the token of the name, and the value
    std::map<std::pair<quint32, NReference>, quint32> fieldNumbers;
    std::vector<quint32> fieldLists;
    std::vector<NSpec> specs;
};

}
