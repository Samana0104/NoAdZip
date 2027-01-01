#pragma once

#include "NPackInput.h"

namespace NoAdZip
{

// The content of an image whose files are at certain places: headers, files, and the zeros between them. Everything is
// known before the first byte is written, so the image can be packed again in one go.
class NPackLayout final
{
public:
    void AddData(const std::vector<quint8>& data);
    void AddData(const QByteArray& data);
    void AddFile(const NPackItem& item);
    // For files that are not in one piece. All parts have to come in their order, and the parts of other files not between them.
    void AddPart(const NPackItem& item, quint64 offset, quint64 partSize);
    void AddLayout(const NPackLayout& layout);
    void AddZeros(quint64 size);
    // Adds zeros until the size is a multiple of alignment.
    void Align(quint64 alignment);
    [[nodiscard]] quint64 GetSize() const;

    // Reports to the monitor of the input. This layout and the input have to live as long as the source.
    [[nodiscard]] NSourcePtr Open(const NPackInput& input) const;
    void Write(const NPackInput& input, NByteSink& sink) const;

    // block: empty for zeros, and then count tells how many blocks of them follow
    using NUseBlock = std::function<void(std::span<const quint8> block, quint64 count)>;
    // Reads blocks of the same size, and jumps over large parts without data. The last one is filled up with zeros.
    void ReadBlocks(const NPackInput& input, size_t blockSize, const NUseBlock& use) const;

private:
    class NSource;

    struct NPart
    {
        std::optional<NPackItem> item; // if there is none, the data or zeros
        QByteArray data;
        quint64 size = 0;
        bool isContinued = false; // the file is open already
    };

    std::vector<NPart> parts;
    quint64 size = 0;
};

}
