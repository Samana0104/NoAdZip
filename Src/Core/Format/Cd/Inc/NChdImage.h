#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// Reads the data in a CHD file, which is packed in blocks ("hunks") with up to four methods.
class NChdImage final
{
public:
    // Reads the list of blocks. Throws UNSUPPORTED for the old versions 1 to 4.
    explicit NChdImage(NFileReaderPtr file);

    // The checksum of a block
    [[nodiscard]] static quint16 GetCrc(std::span<const quint8> data);
    static constexpr size_t FRAME_SIZE = 2448; // a CD sector, and the data that players show or ignore

    // The unpacked data. The image must stay alive.
    [[nodiscard]] static NFileReaderPtr Open(const std::shared_ptr<const NChdImage>& image);
    // The descriptions of the content, such as the tracks of a CD, in their order
    [[nodiscard]] const std::vector<std::pair<QByteArray, QByteArray>>& GetNotes() const;

private:
    struct NHunk
    {
        quint8 kind = 0;
        quint32 size = 0;
        quint64 offset = 0;
        std::optional<quint16> crc;
    };

    void ReadPackedMap(quint64 start);
    void ReadPlainMap(quint64 start);
    void ReadNotes(quint64 start);
    [[nodiscard]] std::vector<quint8> LoadHunk(quint64 index) const;
    [[nodiscard]] std::vector<quint8> Unpack(const QByteArray& method, const QByteArray& packed) const;
    [[nodiscard]] std::vector<quint8> UnpackDisc(const QByteArray& method, const QByteArray& packed) const;
    [[nodiscard]] static std::vector<quint8> UnpackPlain(char method, const QByteArray& packed, size_t size);

    NFileReaderPtr file;
    std::array<QByteArray, 4> methods;
    quint64 size = 0;
    quint32 hunkSize = 0;
    quint32 unitSize = 0;
    std::vector<NHunk> hunks;
    std::vector<std::pair<QByteArray, QByteArray>> notes;
};

}
