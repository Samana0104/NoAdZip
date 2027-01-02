#pragma once

#include <QByteArray>

namespace NoAdZip
{

// The best method of Kindle books: Huffman codes for whole phrases, which may be packed themselves
class NWordHuffman final
{
public:
    // codes: the record with the lengths of the codes
    explicit NWordHuffman(const QByteArray& codes);

    // Adds the next record with phrases.
    void AddPhrases(const QByteArray& record);
    // Throws DAMAGED if the text gets longer than maxSize.
    [[nodiscard]] QByteArray Unpack(QByteArrayView packed, qsizetype maxSize);

private:
    static constexpr quint32 MAX_LENGTH = 32;

    struct NFastCode
    {
        quint8 length = 0;
        bool isComplete = false; // Otherwise it is only the least length.
        quint32 last = 0;        // code of this length, moved to the top bits
    };
    struct NPhrase
    {
        QByteArray text;
        bool isPacked = false;
        bool isBusy = false; // while it is unpacked, so that no phrase can hold itself
    };

    void UnpackTo(QByteArray& text, QByteArrayView packed, qsizetype maxSize, int depth);

    std::array<NFastCode, 256> fastCodes;
    std::array<quint32, MAX_LENGTH + 1> firstCodes{};
    std::array<quint32, MAX_LENGTH + 1> lastCodes{};
    std::vector<NPhrase> phrases;
};

}
