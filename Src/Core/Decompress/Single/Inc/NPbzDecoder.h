#pragma once

#include "NInputBuffer.h"

namespace NoAdZip
{

// The chunks around packed data in installers and archives of Apple: "pbz", a letter for the method, and the size of the chunks
class NPbzDecoder final : public NByteSource
{
public:
    static constexpr quint64 HEADER_SIZE = 12;       // of the file
    static constexpr quint64 CHUNK_HEADER_SIZE = 16; // plain size, packed size

    explicit NPbzDecoder(NInputPtr input);

    [[nodiscard]] static bool IsMatch(const QByteArray& head);
    // Unpacks one chunk. source: has to end with the chunk. method: the letter
    [[nodiscard]] static NSourcePtr OpenChunk(char method, NSourcePtr source, quint64 packedSize, quint64 size);

    [[nodiscard]] size_t Read(quint8* out, size_t size) override;

private:
    NInputPtr input;
    char method = 0;
    NSourcePtr chunk;
    quint64 chunkLeft = 0; // of the plain data
};

}
