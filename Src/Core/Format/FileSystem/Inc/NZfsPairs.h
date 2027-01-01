#pragma once

#include "NByteBuilder.h"

namespace NoAdZip
{

// Makes a list of names and values ("nvlist"), as it is in the labels of a ZFS pool
class NZfsPairs final
{
public:
    void Add(const QByteArray& name, quint64 value);
    void AddText(const QByteArray& name, const QByteArray& text);
    void AddList(const QByteArray& name, const NZfsPairs& list);
    // The same in an array with one item
    void AddArray(const QByteArray& name, const NZfsPairs& list);

    [[nodiscard]] QByteArray Finish() const;

private:
    // memorySize: of the value in the memory of a system with 64 bits
    void AddPair(const QByteArray& name, quint32 type, const QByteArray& value, quint32 memorySize);
    [[nodiscard]] QByteArray GetBody() const;

    NByteBuilder pairs;
};

}
