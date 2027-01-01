#pragma once

#include <QHash>

#include "NBlendFile.h"
#include "NByteBuilder.h"

namespace NoAdZip
{

// Builds a Blender file: blocks of memory, and a description of the structures in them
class NBlendBuilder final
{
public:
    // A structure with some of its fields filled in. Parts of parts are written as "id.name".
    class NRecord final
    {
    public:
        void Set(QByteArrayView field, double number, size_t index = 0);
        void Set(QByteArrayView field, std::initializer_list<double> numbers);
        void SetPointer(QByteArrayView field, quint64 pointer, size_t index = 0);
        void SetText(QByteArrayView field, const QByteArray& text);

    private:
        friend class NBlendBuilder;

        NRecord(const NBlendBuilder& builder, const NBlendStruct& type);
        [[nodiscard]] std::pair<const NBlendField*, size_t> Find(QByteArrayView field, size_t index) const;

        const NBlendBuilder* builder;
        const NBlendStruct* type;
        std::vector<quint8> data;
    };

    // description: the structures as in C, each one after those that it contains: Name{type field;type *pointer;type list[3];}
    NBlendBuilder(int version, QByteArrayView description);

    // A new place in the memory that the file pretends to be a copy of
    [[nodiscard]] quint64 GetPlace();
    [[nodiscard]] NRecord Make(const QByteArray& type) const;
    // code: empty for blocks that belong to the last one with a code
    void Add(const QByteArray& code, quint64 place, const std::vector<NRecord>& records);
    void Add(const QByteArray& code, quint64 place, const NRecord& record);
    // Data without a structure
    void AddData(quint64 place, std::span<const quint8> data);
    void AddPointers(quint64 place, const std::vector<quint64>& pointers);
    [[nodiscard]] QByteArray Finish();

private:
    struct NMember
    {
        size_t type = 0;
        size_t name = 0;
    };

    void ReadDescription(QByteArrayView description);
    void AddBlock(const QByteArray& code, quint64 place, size_t type, size_t count, std::span<const quint8> data);
    [[nodiscard]] std::vector<quint8> MakeDescription() const;

    NByteBuilder file;
    quint64 lastPlace = 0;
    std::vector<QByteArray> typeNames;
    std::vector<size_t> typeSizes;
    std::vector<QByteArray> fieldNames;
    std::vector<NBlendStruct> structs;
    std::vector<std::vector<NMember>> members; // of each structure
    QHash<QByteArray, size_t> structNumbers;
};

}
