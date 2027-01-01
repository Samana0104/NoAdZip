#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// Reads the words of a long text file, such as a list of numbers, without keeping the whole file in memory.
class NTextScanner final
{
public:
    explicit NTextScanner(NFileReaderPtr file, quint64 start = 0);

    // The text up to the next space or line end. Empty at the end of the file.
    [[nodiscard]] QByteArray ReadWord();
    // The rest of the line, without the line end
    [[nodiscard]] QByteArray ReadLine();
    // Throws DAMAGED if the next word is not a number.
    [[nodiscard]] double ReadNumber();
    // Throws DAMAGED if the next word is not a whole number that fits.
    [[nodiscard]] quint32 ReadIndex();

    [[nodiscard]] quint64 GetPos() const;
    [[nodiscard]] bool IsAtEnd();

private:
    // The next letter without reading it, or nothing at the end
    [[nodiscard]] std::optional<char> Peek();
    [[nodiscard]] QByteArrayView TakeWord();

    NFileReaderPtr file;
    quint64 bufferStart = 0;
    qsizetype pos = 0; // in the buffer
    QByteArray buffer;
    QByteArray word;
};

}
