#pragma once

#include <QHash>
#include <QMap>

#include "NByteParser.h"
#include "NFileReader.h"

namespace NoAdZip
{

// The lower layers of an Outlook data file: nodes, which have a number, and the blocks that hold their data.
// Safe to use from several threads.
class NPstFile final
{
public:
    enum NNodeKind : quint32
    {
        FOLDER = 2,
        MESSAGE = 4,
        ATTACHMENT = 5
    };
    struct NNode
    {
        quint64 data = 0;  // number of the block
        quint64 inner = 0; // number of the block with the list of inner nodes, or 0
        quint32 parent = 0;
    };
    using NNodes = QMap<quint32, NNode>;

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    [[nodiscard]] static quint32 GetKind(quint32 node);

    explicit NPstFile(NFileReaderPtr file);

    [[nodiscard]] const NNodes& GetNodes() const;
    [[nodiscard]] NNodes ReadInnerNodes(const NNode& node) const;
    // The data of a node, in the pieces in which it is stored
    [[nodiscard]] QList<QByteArray> ReadPieces(const NNode& node) const;
    [[nodiscard]] QByteArray ReadData(const NNode& node) const;
    // Outlook 2013 and later use larger pages for mails that are also on a server.
    [[nodiscard]] bool HasLargePages() const;

private:
    enum class NCipher : quint8
    {
        NONE = 0,
        TABLE = 1,
        KEY = 2
    };
    struct NBlock
    {
        quint64 offset = 0;
        quint32 size = 0;
        quint32 fullSize = 0; // after unpacking
    };
    using NOnItem = std::function<void(NByteParser& item)>;

    [[nodiscard]] quint64 ReadNumber(NByteParser& parser) const;
    void ReadTree(quint64 offset, quint8 kind, int depth, quint64& pagesLeft, const NOnItem& onItem) const;
    [[nodiscard]] QByteArray ReadBlock(quint64 number) const;
    void AddPieces(quint64 number, int depth, quint64& sizeLeft, QList<QByteArray>& pieces) const;
    void AddInnerNodes(quint64 number, int depth, NNodes& inner) const;

    NFileReaderPtr file;
    bool isWide = false; // 64-bit numbers
    bool hasLargePages = false;
    NCipher cipher = NCipher::NONE;
    QHash<quint64, NBlock> blocks;
    NNodes nodes;
};

}
