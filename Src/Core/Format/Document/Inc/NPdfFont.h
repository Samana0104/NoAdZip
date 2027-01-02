#pragma once

#include <QHash>
#include <QString>

#include "NPdfFile.h"

namespace NoAdZip
{

struct NPdfGlyph
{
    QString text;
    double width = 0; // for a font of size 1
    bool isSpace = false;
};

// Turns the bytes of a text on a page into letters. Which bytes stand for which letter is different for each font.
class NPdfFont final
{
public:
    NPdfFont(const NPdfFile& file, const NPdfValue& font);

    [[nodiscard]] std::vector<NPdfGlyph> Decode(const QByteArray& bytes) const;

private:
    // How the bytes form codes
    enum class NCoding : quint8
    {
        SINGLE, // one byte
        DOUBLE, // two bytes
        MIXED,  // one or two bytes, as a table in the file says it
        WIDE,   // UTF-16
        PAGE    // one or two bytes, as in a code page of Windows
    };

    void LoadSimple(const NPdfFile& file, const NPdfValue& font);
    void LoadLarge(const NPdfFile& file, const NPdfValue& font);
    void LoadWidths(const NPdfFile& file, const NPdfValue& widths);
    // Reads a table that maps codes to letters, or codes to the numbers of the letters in the font.
    void LoadMap(const QByteArray& map, bool isNumbers);
    void LoadOwnNames(const QByteArray& program);
    // Finds the letters for the glyphs in a TrueType font, which has the table for the other direction.
    void LoadGlyphs(const QByteArray& program, const QByteArray& glyphNumbers);
    [[nodiscard]] qsizetype ReadCode(const QByteArray& bytes, qsizetype pos, quint32& code) const;
    [[nodiscard]] QString GetLetter(quint32 code, quint32 number, const QByteArray& bytes) const;

    NCoding coding = NCoding::SINGLE;
    unsigned codePage = 0;
    std::span<const quint16> numberLetters; // the letters for the numbers in a font for East Asia
    QHash<quint32, QString> letters;        // by code
    QHash<quint32, quint32> numbers;        // by code, for tables in the file
    QHash<quint32, char32_t> glyphLetters;  // by number, if nothing else is known
    QHash<quint32, double> widths;          // by number, in 1/1000
    double otherWidth = 0;
    double widthScale = 0.001;
    std::array<QString, 256> simpleLetters;
    std::array<bool, 256> singleCodes{}; // the codes of one byte among longer ones
};

}
