#pragma once

#include <QByteArray>
#include <QtEndian>

namespace NoAdZip
{

// Builds a header in memory.
class NByteBuilder final
{
public:
    void AddU8(quint8 value)
    {
        this->bytes.push_back(value);
    }

    template <typename TNumber>
        requires std::is_unsigned_v<TNumber>
    void AddLe(TNumber value)
    {
        this->bytes.resize(this->bytes.size() + sizeof(TNumber));
        qToLittleEndian(value, this->bytes.data() + this->bytes.size() - sizeof(TNumber));
    }

    template <typename TNumber>
        requires std::is_unsigned_v<TNumber>
    void AddBe(TNumber value)
    {
        this->bytes.resize(this->bytes.size() + sizeof(TNumber));
        qToBigEndian(value, this->bytes.data() + this->bytes.size() - sizeof(TNumber));
    }

    void AddFloats(std::span<const float> numbers)
    {
        for(const float number : numbers)
        {
            AddLe(std::bit_cast<quint32>(number));
        }
    }

    // Adds zeros until the size is a multiple of alignment.
    void Pad(size_t alignment)
    {
        this->bytes.resize((this->bytes.size() + alignment - 1) / alignment * alignment);
    }

    void AddBytes(std::span<const quint8> data)
    {
        this->bytes.insert(this->bytes.end(), data.begin(), data.end());
    }

    void AddBytes(const QByteArray& data)
    {
        AddBytes(std::span(reinterpret_cast<const quint8*>(data.constData()), static_cast<size_t>(data.size())));
    }

    // Replaces bytes that are there already.
    void SetBytes(size_t pos, std::span<const quint8> data)
    {
        std::ranges::copy(data, this->bytes.begin() + static_cast<ptrdiff_t>(pos));
    }

    [[nodiscard]] const std::vector<quint8>& GetBytes() const
    {
        return this->bytes;
    }

private:
    std::vector<quint8> bytes;
};

}
