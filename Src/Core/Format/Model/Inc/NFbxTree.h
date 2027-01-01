#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// A value of a node. The numbers of a long list stay in the file until they are needed.
struct NFbxValue
{
    enum class NKind
    {
        NUMBER,
        TEXT,
        LIST,
        BYTES
    };

    NKind kind = NKind::NUMBER;
    double number = 0;
    qint64 integer = 0;
    QByteArray text; // also for BYTES in text files
    char listType = 0;
    bool isPacked = false;
    quint32 count = 0;
    NExtent data; // for LIST, and for BYTES in binary files
};

struct NFbxNode
{
    QByteArray name;
    std::vector<NFbxValue> values;
    std::vector<double> numbers; // all values that are numbers, if there are many of them
    std::vector<NFbxNode> children;

    // nullptr if there is none
    [[nodiscard]] const NFbxNode* Find(QByteArrayView child) const;
    // The text of the first value of a child, or an empty text
    [[nodiscard]] QByteArray GetText(QByteArrayView child) const;
};

// The tree of nodes that an Autodesk FBX file consists of, either as binary data or as text
class NFbxTree final
{
public:
    static constexpr size_t HEAD_SIZE = 1024; // for IsMatch

    explicit NFbxTree(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const QByteArray& head);
    [[nodiscard]] static bool IsBinary(const QByteArray& head);

    [[nodiscard]] const NFbxNode& GetRoot() const;
    // The numbers of a node, however they are stored. Safe to use from several threads.
    [[nodiscard]] std::vector<double> ReadNumbers(const NFbxNode& node) const;
    // The nodes as text, without long lists
    [[nodiscard]] QByteArray MakeText() const;

private:
    NFileReaderPtr file;
    NFbxNode root;
};

}
