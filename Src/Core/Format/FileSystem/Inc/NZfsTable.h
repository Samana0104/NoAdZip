#pragma once

#include "NByteBuilder.h"

namespace NoAdZip
{

// Makes a table with names and values, as ZFS has them for folders and for most of its settings.
// The counterpart of NZfsPool::ReadTable
class NZfsTable final
{
public:
    struct NResult
    {
        size_t blockSize = 0;
        std::vector<std::vector<quint8>> blocks;
    };

    void Add(const QByteArray& name, quint64 value);
    void AddText(const QByteArray& name, const QByteArray& text);
    void AddNumbers(const QByteArray& name, std::span<const quint16> values);

    [[nodiscard]] NResult Finish();

private:
    struct NItem
    {
        QByteArray name; // ends with a zero
        quint8 itemSize = 0;
        QByteArray data; // the highest byte of each number comes first
        quint64 hash = 0;
        quint32 order = 0; // among the items with the same hash
    };
    // A range of items whose hashes start with the same bits
    struct NLeaf
    {
        std::span<const NItem> items;
        unsigned depth = 0;
        quint64 prefix = 0;
    };

    void AddItem(const QByteArray& name, quint8 itemSize, const QByteArray& data);
    [[nodiscard]] NResult MakeSmall() const;
    [[nodiscard]] NResult MakeLarge() const;
    static void Split(std::vector<NLeaf>& leaves, const NLeaf& leaf);
    [[nodiscard]] static std::vector<quint8> MakeLeaf(const NLeaf& leaf);
    [[nodiscard]] static size_t CountPieces(const NItem& item);

    std::vector<NItem> items;
};

}
