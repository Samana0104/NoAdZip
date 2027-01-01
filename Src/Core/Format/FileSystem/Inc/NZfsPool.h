#pragma once

#include <QCache>

#include "NFileReader.h"

namespace NoAdZip
{

// The blocks and objects of a ZFS pool on one disk. Safe to use from several threads.
class NZfsPool final
{
public:
    using NBlock = QByteArray;

    // A file, a directory, or a table
    struct NObject
    {
        quint8 type = 0;
        quint8 bonusType = 0;
        int levels = 0;
        unsigned branchShift = 0; // of the blocks with pointers
        quint64 blockSize = 0;
        quint64 blockCount = 0;
        QByteArray pointers;
        QByteArray bonus;
        QByteArray spill; // a pointer to more bonus data, or empty
    };
    struct NObjectSet
    {
        NObject table; // the objects
        quint64 type = 0;
    };
    struct NValue
    {
        QByteArray name;
        size_t itemSize = 0;
        QByteArray data; // the highest byte of each number comes first

        // Throws DAMAGED if there is not a single number.
        [[nodiscard]] quint64 GetNumber() const;
    };

    explicit NZfsPool(NFileReaderPtr file);

    // The object set with the list of datasets
    [[nodiscard]] const NObjectSet& GetMainSet() const;
    // pointer: 128 bytes, such as from the description of a dataset
    [[nodiscard]] NObjectSet ReadSet(const QByteArray& pointer) const;
    [[nodiscard]] NObject ReadObject(const NObjectSet& set, quint64 number) const;
    // Returns an empty array for a hole.
    [[nodiscard]] NBlock ReadBlock(const NObject& object, quint64 number) const;
    [[nodiscard]] NBlock ReadPointer(const QByteArray& pointer) const;
    // Reads a table of names and values.
    [[nodiscard]] std::vector<NValue> ReadTable(const NObject& object) const;

    // The sum that is stored next to each address
    [[nodiscard]] static std::array<quint64, 4> GetFletcher4(std::span<const quint8> data);

    static constexpr qsizetype POINTER_SIZE = 128;

private:
    void ReadLabel();
    [[nodiscard]] NObject ParseObject(const QByteArray& data) const;
    // Reads from one of the three copies. Returns an empty array if it is damaged.
    [[nodiscard]] QByteArray ReadCopy(const QByteArray& pointer, int copy, quint64 size) const;
    [[nodiscard]] QByteArray ReadGang(quint64 offset, quint64 size, int depth) const;
    static void AddSmallTable(std::vector<NValue>& values, const NBlock& block);
    static void AddLeaf(std::vector<NValue>& values, const NBlock& block);

    NFileReaderPtr file;
    NObjectSet mainSet;
    quint64 diskNumber = 0;
    mutable std::mutex cacheMutex;
    mutable QCache<QByteArray, NBlock> cache;
};

}
