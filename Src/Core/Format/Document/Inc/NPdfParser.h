#pragma once

#include "NPdfValue.h"

namespace NoAdZip
{

// Reads the values of a PDF file, of its pages, and of its tables of letters, which all look the same.
// It never throws: what makes no sense becomes a word or is dropped, as other programs do it.
class NPdfParser final
{
public:
    explicit NPdfParser(QByteArray data, qsizetype pos = 0);

    // hasLinks: pages do not have links to objects
    [[nodiscard]] NPdfValue Read(bool hasLinks = true);

    [[nodiscard]] qsizetype GetPos() const;
    void Seek(qsizetype newPos);
    void SkipSpace();

    [[nodiscard]] static bool IsSpace(char letter);

private:
    [[nodiscard]] NPdfValue ReadValue(bool hasLinks, int depth);
    [[nodiscard]] NPdfValue ReadNumber(bool hasLinks);
    [[nodiscard]] NPdfValue ReadItems(bool isMap, bool hasLinks, int depth);
    [[nodiscard]] NPdfValue ReadName();
    [[nodiscard]] NPdfValue ReadText();
    [[nodiscard]] NPdfValue ReadHexText();
    [[nodiscard]] NPdfValue ReadWord();
    [[nodiscard]] std::optional<quint32> ReadInteger(); // without a sign
    [[nodiscard]] char Peek(qsizetype ahead = 0) const; // 0 at the end

    QByteArray data;
    qsizetype pos = 0;
};

}
