#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

enum class NBlendNumber
{
    NONE,
    INT8,
    UINT8,
    INT16,
    UINT16,
    INT32,
    UINT32,
    INT64,
    UINT64,
    FLOAT,
    DOUBLE
};

// A part of a structure
struct NBlendField
{
    QByteArray type; // of C, such as "float"
    NBlendNumber number = NBlendNumber::NONE;
    size_t offset = 0;
    size_t itemSize = 0;
    size_t count = 1;
    bool isPointer = false;
};

struct NBlendStruct
{
    QByteArray name;
    size_t size = 0;
    QHash<QByteArray, NBlendField> fields; // by name, without stars and brackets
};

// A structure that was read from the file. The functions return 0 for fields that this version of Blender does not have.
class NBlendItem final
{
public:
    NBlendItem() = default;
    NBlendItem(QByteArray data, const NBlendStruct* type, size_t block, bool isBig);

    [[nodiscard]] bool IsEmpty() const;
    [[nodiscard]] QByteArray GetType() const;
    [[nodiscard]] size_t GetBlock() const; // its number in the file
    [[nodiscard]] bool Contains(const QByteArray& field) const;

    [[nodiscard]] double GetNumber(const QByteArray& field, size_t index = 0) const;
    [[nodiscard]] int GetInteger(const QByteArray& field, size_t index = 0) const;
    [[nodiscard]] quint64 GetPointer(const QByteArray& field, size_t index = 0) const;
    [[nodiscard]] QByteArray GetText(const QByteArray& field) const; // of an array of letters

private:
    friend class NBlendFile;

    QByteArray data;
    const NBlendStruct* type = nullptr;
    size_t block = 0;
    bool isBig = false;
};

// Values of one kind that come again and again, such as a coordinate of all points
class NBlendColumn final
{
public:
    NBlendColumn() = default;
    NBlendColumn(QByteArray data, size_t stride, NBlendField field, bool isBig);

    [[nodiscard]] size_t GetCount() const;
    // Throws DAMAGED if there is no such row.
    [[nodiscard]] double Get(size_t row, size_t index = 0) const;
    [[nodiscard]] qint64 GetInteger(size_t row, size_t index = 0) const;

private:
    QByteArray data;
    size_t stride = 1;
    NBlendField field;
    bool isBig = false;
};

// A Blender file is a copy of the structures in the memory of the program. It also describes them, so files of all versions can be read.
class NBlendFile final
{
public:
    static constexpr size_t MAGIC_SIZE = 7;

    explicit NBlendFile(NFileReaderPtr file);

    [[nodiscard]] static bool IsMatch(const QByteArray& head);

    [[nodiscard]] const NFileReaderPtr& GetFile() const;
    [[nodiscard]] int GetVersion() const; // 248, 402, ...
    // The things that have a name, such as objects, in the order of the file
    [[nodiscard]] std::vector<NBlendItem> ReadNamed() const;
    // Follows a pointer. owner: the item that has the pointer. Returns an empty item if the file does not have the target.
    [[nodiscard]] NBlendItem Read(quint64 pointer, const NBlendItem& owner, size_t index = 0) const;
    // Where an item was in memory, which is what pointers to it say
    [[nodiscard]] quint64 GetPointer(const NBlendItem& item) const;
    // Follows a pointer to one of the things that have a name.
    [[nodiscard]] std::optional<size_t> FindNamed(quint64 pointer) const;
    // A structure that is a part of another one
    [[nodiscard]] NBlendItem ReadPart(const NBlendItem& owner, const QByteArray& field) const;
    // All items of a list. list: the name of the field
    [[nodiscard]] std::vector<NBlendItem> ReadList(const NBlendItem& owner, const QByteArray& list) const;
    // The target of a pointer as it is
    [[nodiscard]] std::optional<NExtent> FindData(quint64 pointer, const NBlendItem& owner) const;
    // The target as an array of structures. Empty if the file does not have it.
    [[nodiscard]] NBlendColumn ReadColumn(quint64 pointer, const NBlendItem& owner, const QByteArray& type, const QByteArray& field) const;
    // The target as an array of groups of numbers, without a structure
    [[nodiscard]] NBlendColumn ReadColumn(quint64 pointer, const NBlendItem& owner, NBlendNumber number, size_t groupSize) const;
    // The target as a list of pointers
    [[nodiscard]] std::vector<quint64> ReadPointers(quint64 pointer, const NBlendItem& owner) const;
    // The picture that file managers show, as PNG. Empty if there is none.
    [[nodiscard]] QByteArray ReadPreview() const;

private:
    struct NBlock
    {
        QByteArray code;
        quint64 pointer = 0; // where it was in memory
        NExtent data;
        size_t type = 0;
        size_t group = 0; // the last block before it that has a name, or itself
    };

    void ReadBlocks(quint64 pos, bool isNew);
    void ReadStructs(const QByteArray& data);
    // The block that a pointer means, seen from another block
    [[nodiscard]] std::optional<size_t> FindBlock(quint64 pointer, size_t owner) const;
    [[nodiscard]] NBlendItem ReadBlock(size_t block, size_t index) const;
    [[nodiscard]] QByteArray ReadAll(quint64 pointer, const NBlendItem& owner) const;

    NFileReaderPtr file;
    bool isBig = false;
    size_t pointerSize = 0;
    int version = 0;
    std::vector<NBlock> blocks;
    std::vector<std::pair<quint64, size_t>> pointers; // of the blocks without a name, sorted
    QHash<quint64, size_t> named;
    std::vector<NBlendStruct> structs;
    QHash<QByteArray, size_t> structNumbers;
};

}
