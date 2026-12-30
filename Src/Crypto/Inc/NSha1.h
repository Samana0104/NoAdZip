#pragma once

#include <QByteArray>

namespace NoAdZip
{

// SHA-1 for the keys of RAR 3, which needs two things that Qt's class cannot do: results in the middle of the data,
// and a mistake that RAR made in 2002 and has to keep.
class NSha1 final
{
public:
    static constexpr size_t HASH_SIZE = 20;

    // RAR writes its working data back over the input when the input has whole blocks. data changes in the same way.
    void UpdateLikeRar(QByteArray& data);
    void Update(const quint8* data, size_t size);
    // The hash of the data so far. More data can follow.
    [[nodiscard]] std::array<quint8, HASH_SIZE> GetHash() const;

private:
    static constexpr size_t BLOCK_SIZE = 64;
    using NWords = std::array<quint32, 16>;

    void Compress(NWords& words);

    std::array<quint32, 5> state{ 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
    std::array<quint8, BLOCK_SIZE> pending{};
    quint64 totalSize = 0;
};

}
