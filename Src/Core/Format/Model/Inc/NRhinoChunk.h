#pragma once

#include "NByteBuilder.h"

namespace NoAdZip
{

// A part of a Rhino file: a code, a size, and data that can have more parts between them
class NRhinoChunk final
{
public:
    enum NCode : quint32
    {
        START = 0x00000001,
        FILE_END = 0x00007FFF,
        CLASS_ID = 0x0002FFFB,
        CLASS_DATA = 0x0002FFFC,
        CLASS_END = 0x80027FFF,
        CLASS_START = 0x00027FFA,
        ATTRIBUTES = 0x02008072,
        TABLE_MATERIALS = 0x10000010,
        TABLE_LAYERS = 0x10000011,
        TABLE_LIGHTS = 0x10000012,
        TABLE_OBJECTS = 0x10000013,
        TABLE_PROPERTIES = 0x10000014,
        TABLE_SETTINGS = 0x10000015,
        TABLE_BITMAPS = 0x10000016,
        TABLE_GROUPS = 0x10000018,
        PREVIEW = 0x20008025,
        UNITS = 0x20008031,
        MATERIAL = 0x20008040,
        LAYER = 0x20008050,
        OBJECT = 0x20008070,
        DETAILS = 0x40008000, // of any kind
        OBJECT_KIND = 0x82000071,
        OBJECT_END = 0x8200007F,
        LIBRARY_VERSION = 0xA0000026,
        TABLE_END = 0xFFFFFFFF
    };

    explicit NRhinoChunk(quint32 code);

    void AddBytes(std::span<const quint8> data);
    void AddBytes(const QByteArray& data);
    template <typename T>
    void Add(T value)
    {
        NByteBuilder number;
        if constexpr(std::same_as<T, double>)
        {
            number.AddLe(std::bit_cast<quint64>(value));
        }
        else if constexpr(std::same_as<T, float>)
        {
            number.AddLe(std::bit_cast<quint32>(value));
        }
        else if constexpr(sizeof(T) == sizeof(quint8))
        {
            number.AddU8(static_cast<quint8>(value));
        }
        else
        {
            number.AddLe(value);
        }
        AddBytes(number.GetBytes());
    }
    // The number of letters with the end, and then the letters
    void AddText(const QString& text);
    // Packs the data with zlib if they get smaller.
    void AddBuffer(const std::vector<quint8>& data);
    // The checksum of this one does not include the others in it.
    void AddChunk(const NRhinoChunk& chunk);
    // A chunk that has a number instead of data
    void AddValue(quint32 code, quint32 value);
    // An object of a class, which is known by an id
    void AddObject(const QByteArray& classId, const NRhinoChunk& data);

    // Without the code and the size
    [[nodiscard]] const std::vector<quint8>& GetContent() const;
    // With the code and the size in front
    [[nodiscard]] std::vector<quint8> Finish() const;

private:
    quint32 code;
    quint32 checksum = 0;
    NByteBuilder content;
};

}
