#pragma once

#include "NArchiveWriter.h"
#include "NPackTree.h"
#include "NZfsObject.h"
#include "NZfsTable.h"

namespace NoAdZip
{

// Makes a ZFS pool on one disk, with one dataset that has the files.
class NZfsBuilder final
{
public:
    NZfsBuilder(const NPackJob& job, const NPackInput& input, NFileWriter& out);

    [[nodiscard]] static QStringList GetMethods();

    void Write();

private:
    using NType = NZfsObject::NType;
    using NMethod = NZfsStore::NMethod;
    using NPointer = NZfsStore::NPointer;

    // What is known about the blocks of a file or a folder
    struct NContent
    {
        NPointer pointer{};
        quint64 used = 0;
        quint64 blockCount = 1;
        quint32 blockSize = 512;
        int levels = 1;
    };

    void WriteFiles();
    void WriteFolders();
    [[nodiscard]] NPointer WriteObjects();
    void AddBlock(const NPackNode& node, std::span<const quint8> data, const std::vector<quint8>& packed);
    void FinishFile();
    [[nodiscard]] std::vector<quint8> Pack(std::span<const quint8> data, size_t blockSize) const;
    [[nodiscard]] NMethod GetMethod(size_t size, size_t blockSize) const;

    void AddObject(const NZfsObject::NHead& head, const NZfsObject::NResult& result);
    void AddTable(NType type, NZfsTable table);
    void AddNode(const NPackNode& node);
    [[nodiscard]] QByteArray MakeAttributes(const NPackNode& node, bool hasTarget) const;
    [[nodiscard]] static NZfsTable MakeKinds();
    [[nodiscard]] static NZfsTable MakeLayouts();

    const NPackInput& input;
    NFileWriter& out;
    NPackTree tree;
    NPackLevel level;
    NMethod method = NMethod::LZ4;
    quint64 wantedSize = 0;
    NZfsStore store;
    std::vector<NContent> contents; // by the index of the node
    const NPackNode* current = nullptr;
    std::optional<NZfsObject> blocks; // of the current file

    std::optional<NZfsObject> objects;
    std::vector<quint8> objectBlock;
    quint64 blockObjects = 0; // in the current block
    quint64 objectCount = 0;
    quint64 userSpace = 0;
};

}
