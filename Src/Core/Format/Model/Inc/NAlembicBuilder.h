#pragma once

#include "NAlembicFile.h"
#include "NByteBuilder.h"

namespace NoAdZip
{

// Builds the Ogawa container of Alembic files from the leaves to the root. Every value has one sample, which never changes.
class NAlembicBuilder final
{
public:
    struct NProperty
    {
        QByteArray name;
        QByteArray details; // "key=value;key=value"
        quint32 info = 0;   // what kind of value it is
        quint64 place = 0;  // of its group
    };
    struct NObject
    {
        QByteArray name;
        QByteArray details;
        quint64 place = 0;
    };

    NAlembicBuilder();

    // width: how many numbers are in one item
    template <typename T>
        requires std::same_as<T, float> || std::same_as<T, qint32> || std::same_as<T, quint32>
    [[nodiscard]] NProperty AddList(const QByteArray& name, const QByteArray& details, const std::vector<T>& numbers, quint32 width = 1)
    {
        constexpr NAlembicFile::NNumberKind KIND = std::is_same_v<T, float> ? NAlembicFile::NNumberKind::FLOAT : std::is_signed_v<T> ? NAlembicFile::NNumberKind::INT32
                                                                                                                                     : NAlembicFile::NNumberKind::UINT32;
        const NProperty property = AddSample(name, details, MakeBytes(numbers), KIND, width, true);
        return property;
    }
    // One item with a fixed number of numbers
    template <typename T>
    [[nodiscard]] NProperty AddValue(const QByteArray& name, const QByteArray& details, const std::vector<T>& numbers, NAlembicFile::NNumberKind kind)
    {
        const NProperty property = AddSample(name, details, MakeBytes(numbers), kind, static_cast<quint32>(numbers.size()), false);
        return property;
    }
    [[nodiscard]] NProperty AddGroup(const QByteArray& name, const QByteArray& details, const std::vector<NProperty>& properties);
    [[nodiscard]] NObject AddObject(const QByteArray& name, const QByteArray& details, const std::vector<NProperty>& properties, const std::vector<NObject>& children = {});
    [[nodiscard]] QByteArray Finish(const std::vector<NObject>& objects);

private:
    template <typename T>
    [[nodiscard]] static std::vector<quint8> MakeBytes(const std::vector<T>& numbers)
    {
        using NBits = std::conditional_t<sizeof(T) == sizeof(quint8), quint8, std::conditional_t<sizeof(T) == sizeof(quint32), quint32, quint64>>;
        std::vector<quint8> bytes(numbers.size() * sizeof(T));
        for(size_t index = 0; index < numbers.size(); index++)
        {
            qToLittleEndian(std::bit_cast<NBits>(numbers[index]), bytes.data() + index * sizeof(T));
        }
        return bytes;
    }

    [[nodiscard]] NProperty AddSample(const QByteArray& name, const QByteArray& details, const std::vector<quint8>& bytes, NAlembicFile::NNumberKind kind, quint32 width, bool isList);
    [[nodiscard]] quint64 AddPropertyList(const std::vector<NProperty>& properties);
    [[nodiscard]] quint64 AddData(const std::vector<quint8>& bytes);
    [[nodiscard]] quint64 AddChildren(const std::vector<quint64>& children);

    NByteBuilder file;
};

}
