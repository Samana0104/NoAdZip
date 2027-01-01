#include "NRhinoChunk.h"

#include "NCrc32.h"
#include "NZlibEncoder.h"

namespace NoAdZip
{

NRhinoChunk::NRhinoChunk(quint32 code)
    : code(code)
{
}

void NRhinoChunk::AddBytes(std::span<const quint8> data)
{
    this->checksum = NCrc32::Update(this->checksum, data.data(), data.size());
    this->content.AddBytes(data);
}

void NRhinoChunk::AddBytes(const QByteArray& data)
{
    AddBytes(std::span(reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size())));
}

void NRhinoChunk::AddText(const QString& text)
{
    Add(text.isEmpty() ? 0U : static_cast<quint32>(text.size() + 1));
    for(const QChar letter : text)
    {
        Add(static_cast<quint16>(letter.unicode()));
    }
    if(!text.isEmpty())
    {
        Add(quint16{ 0 });
    }
}

void NRhinoChunk::AddBuffer(const std::vector<quint8>& data)
{
    constexpr size_t MIN_PACKED_SIZE = 128;
    Add(static_cast<quint32>(data.size()));
    if(data.empty())
    {
        return;
    }
    Add(NCrc32::Update(0, data.data(), data.size()));
    const std::vector<quint8> packed = data.size() < MIN_PACKED_SIZE ? data : NZlibEncoder::Pack(data, NPackLevel::NORMAL);
    const bool isPacked = !packed.empty() && packed.size() < data.size();
    Add(static_cast<quint8>(isPacked));
    if(isPacked)
    {
        NRhinoChunk part(DETAILS);
        part.AddBytes(packed);
        AddChunk(part);
    }
    else
    {
        AddBytes(data);
    }
}

void NRhinoChunk::AddChunk(const NRhinoChunk& chunk)
{
    this->content.AddBytes(chunk.Finish());
}

void NRhinoChunk::AddValue(quint32 code, quint32 value)
{
    this->content.AddLe(code);
    this->content.AddLe(value);
}

void NRhinoChunk::AddObject(const QByteArray& classId, const NRhinoChunk& data)
{
    NRhinoChunk id(CLASS_ID);
    id.AddBytes(classId);
    NRhinoChunk object(CLASS_START);
    object.AddChunk(id);
    object.AddChunk(data);
    object.AddValue(CLASS_END, 0);
    AddChunk(object);
}

const std::vector<quint8>& NRhinoChunk::GetContent() const
{
    return this->content.GetBytes();
}

std::vector<quint8> NRhinoChunk::Finish() const
{
    constexpr quint32 HAS_CHECKSUM = 0x8000;
    const bool hasChecksum = (this->code & HAS_CHECKSUM) != 0;
    NByteBuilder chunk;
    chunk.AddLe(this->code);
    chunk.AddLe(static_cast<quint32>(this->content.GetBytes().size() + (hasChecksum ? sizeof(quint32) : 0)));
    chunk.AddBytes(this->content.GetBytes());
    if(hasChecksum)
    {
        chunk.AddLe(this->checksum);
    }
    const std::vector<quint8> bytes = chunk.GetBytes();
    return bytes;
}

}
