#include "NDracoWriter.h"

#include "NByteBuilder.h"
#include "NModelInput.h"
#include "NPackField.h"

namespace NoAdZip
{

namespace
{

// Seven bits in each byte, and a mark if more follow
void AddCount(NByteBuilder& data, quint32 number)
{
    constexpr quint32 MASK = 0x7F;
    constexpr quint8 HAS_MORE = 0x80;
    constexpr int BITS = 7;
    quint32 left = number;
    while(left > MASK)
    {
        data.AddU8(static_cast<quint8>(left & MASK) | HAS_MORE);
        left >>= BITS;
    }
    data.AddU8(static_cast<quint8>(left));
}

void AddIndex(NByteBuilder& data, quint32 index, quint32 pointCount)
{
    constexpr quint32 MAX_VARIABLE = 1 << 21;
    if(pointCount <= std::numeric_limits<quint8>::max())
    {
        data.AddU8(static_cast<quint8>(index));
    }
    else if(pointCount <= std::numeric_limits<quint16>::max())
    {
        data.AddLe(static_cast<quint16>(index));
    }
    else if(pointCount < MAX_VARIABLE)
    {
        AddCount(data, index);
    }
    else
    {
        data.AddLe(index);
    }
}

}

QStringList NDracoWriter::GetSuffixes() const
{
    return { QStringLiteral("drc") };
}

void NDracoWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    constexpr size_t CORNERS = 3;
    constexpr quint8 MAJOR = 2;
    constexpr quint8 MINOR = 2;
    constexpr quint8 MESH = 1;
    constexpr quint8 WITHOUT_TOPOLOGY = 0;
    constexpr quint8 PLAIN_INDICES = 1;
    constexpr quint8 FLOAT32 = 9;
    constexpr quint8 RAW = 0;
    const NModelInput model(job, input);
    // Only one shape without materials fits in.
    const std::vector<std::pair<QString, NModelInput::NPart>> parts = model.MakeAllParts();
    NByteBuilder points;
    NByteBuilder normals;
    NByteBuilder colors;
    NByteBuilder coords;
    quint64 pointCount = 0;
    quint64 cornerCount = 0;
    bool hasNormals = true;
    bool hasColors = false;
    bool hasCoords = false;
    for(const auto& [name, part] : parts)
    {
        pointCount += part.points.size();
        cornerCount += part.triangles.size();
        hasNormals = hasNormals && !part.normals.empty();
        hasColors = hasColors || !part.colors.empty();
        hasCoords = hasCoords || !part.coords.empty();
    }
    NByteBuilder data;
    data.AddBytes(QByteArrayLiteral("DRACO"));
    data.AddU8(MAJOR);
    data.AddU8(MINOR);
    data.AddU8(MESH);
    data.AddU8(WITHOUT_TOPOLOGY);
    data.AddLe(quint16{ 0 }); // flags
    AddCount(data, NPackField::Fit<quint32>(cornerCount / CORNERS));
    AddCount(data, NPackField::Fit<quint32>(pointCount));
    data.AddU8(PLAIN_INDICES);
    quint32 start = 0;
    for(const auto& [name, part] : parts)
    {
        for(const quint32 corner : part.triangles)
        {
            AddIndex(data, start + corner, static_cast<quint32>(pointCount));
        }
        for(size_t point = 0; point < part.points.size(); point++)
        {
            constexpr std::array<float, 3> WHITE{ 1, 1, 1 };
            points.AddFloats(part.points[point]);
            if(hasNormals)
            {
                normals.AddFloats(part.normals[point]);
            }
            colors.AddFloats(part.colors.empty() ? WHITE : part.colors[point]);
            coords.AddFloats(part.coords.empty() ? std::array<float, 2>{} : part.coords[point]);
        }
        start += static_cast<quint32>(part.points.size());
    }

    struct NList
    {
        quint8 meaning = 0;
        quint8 width = 0;
        const NByteBuilder* data = nullptr;
    };
    std::vector<NList> lists{ { 0, 3, &points } };
    if(hasNormals)
    {
        lists.push_back({ 1, 3, &normals });
    }
    if(hasColors)
    {
        lists.push_back({ 2, 3, &colors });
    }
    if(hasCoords)
    {
        lists.push_back({ 3, 2, &coords });
    }
    data.AddU8(1); // groups of lists
    AddCount(data, static_cast<quint32>(lists.size()));
    for(size_t number = 0; number < lists.size(); number++)
    {
        data.AddU8(lists[number].meaning);
        data.AddU8(FLOAT32);
        data.AddU8(lists[number].width);
        data.AddU8(0); // not scaled
        AddCount(data, static_cast<quint32>(number));
    }
    for([[maybe_unused]] const NList& list : lists)
    {
        data.AddU8(RAW);
    }
    out.Write(data.GetBytes());
    for(const NList& list : lists)
    {
        out.Write(list.data->GetBytes());
    }
}

}
