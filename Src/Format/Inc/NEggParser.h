#pragma once

#include "NByteParser.h"
#include "NFileReader.h"
#include "NJoinedSource.h"
#include "NPackedReader.h"

namespace NoAdZip
{

struct NEggBlock
{
    quint8 method = 0;
    quint64 offset = 0;
    quint32 packedSize = 0;
    quint32 size = 0;
    quint32 crc = 0;

    [[nodiscard]] NSourcePtr Open(const NFileReaderPtr& file) const;
    // packed: the data of this block
    [[nodiscard]] NSourcePtr Open(NSourcePtr packed) const;
};

struct NEggEncryption
{
    quint8 method = 0;
    QByteArray head; // salt and check
    QByteArray tail; // checksum
};

// Reads the headers of an EGG archive.
class NEggParser final
{
public:
    explicit NEggParser(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    [[nodiscard]] NArchiveReaderPtr Parse();

private:
    struct NVolume
    {
        quint32 id = 0;
        quint32 previousId = 0; // 0 for the first one
        quint32 nextId = 0;     // 0 for the last one
        quint64 headerSize = 0;
        bool isSolid = false;
    };
    struct NEggFile
    {
        NArchiveEntry entry;
        quint32 id = 0;
        std::optional<quint32> parentId;
        quint64 size = 0;
        bool isNameEncrypted = false;
        std::optional<NEggEncryption> encryption;
        std::vector<NEggBlock> blocks;
    };

    [[nodiscard]] static NVolume ReadVolume(const NFileReader& file);
    // Finds the other files of a split archive and puts them in order.
    void JoinVolumes(NVolume first);
    // Reads an extra field after its magic number.
    [[nodiscard]] static QByteArray ReadField(NByteParser& parser, quint8& flags);
    void ReadItems();
    void ReadFileHeader();
    [[nodiscard]] static NEggEncryption ReadEncryption(NByteParser& parser);
    static void ReadName(NEggFile& file, NByteParser& parser);
    void ReadBlock();
    [[nodiscard]] QString GetPath(const NEggFile& file) const;
    void AddFiles(NPackedReader& reader);
    [[nodiscard]] std::vector<NStreamPart> MakeParts(const std::vector<NEggBlock>& blocks) const;

    NFileReaderPtr file;
    quint64 offset = 0;
    bool isSolid = false;
    std::vector<NEggFile> files;
    std::vector<NEggBlock> solidBlocks;
};

}
