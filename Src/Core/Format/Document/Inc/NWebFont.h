#pragma once

#include "NByteParser.h"
#include "NFileReader.h"

namespace NoAdZip
{

// The font in a WOFF or WOFF2 file, and how it gets its first form back
class NWebFont final
{
public:
    explicit NWebFont(const NFileReaderPtr& file);

    [[nodiscard]] static bool IsMatch(const NFileReader& file);

    // The usual extension of the font
    [[nodiscard]] QString GetSuffix() const;
    // The size of the font, or UNKNOWN_SIZE
    [[nodiscard]] qint64 GetSize() const;
    [[nodiscard]] QByteArray Unpack() const;
    // Text about the font in XML, or nothing
    [[nodiscard]] QByteArray ReadInfo() const;
    [[nodiscard]] NExtent GetPrivateData() const;

    static constexpr quint32 MARK = 0x774F4646;        // wOFF
    static constexpr quint32 NEW_MARK = 0x774F4632;    // wOF2
    static constexpr quint32 COLLECTION = 0x74746366;  // ttcf
    static constexpr quint32 WITH_CURVES = 0x4F54544F; // OTTO
    static constexpr quint32 HEAD = 0x68656164;
    static constexpr quint32 GLYPHS = 0x676C7966;  // glyf
    static constexpr quint32 PLACES = 0x6C6F6361;  // loca
    static constexpr quint32 METRICS = 0x686D7478; // hmtx
    static constexpr size_t SUM_POS = 8;           // of the whole font, in the head table
    // Tables with a number in WOFF2. All others have their name.
    static const std::array<quint32, 63> KNOWN_TABLES;

    [[nodiscard]] static quint32 GetSum(QByteArrayView table);

private:
    struct NTable
    {
        quint32 name = 0;
        quint32 offset = 0; // in the file, or in the unpacked data
        quint32 packedSize = 0;
        quint32 size = 0;
        bool isChanged = false; // for a better compression
    };
    struct NFont
    {
        quint32 kind = 0;
        std::vector<size_t> tables; // by their index
    };

    void ReadTables(NByteParser& parser, size_t count);
    void ReadFonts(NByteParser& parser);
    [[nodiscard]] std::vector<QByteArray> UnpackTables() const;
    [[nodiscard]] std::vector<QByteArray> UnpackNewTables() const;
    // Sorts the tables of each font, and writes the lists in front of them.
    [[nodiscard]] QByteArray Join(const std::vector<QByteArray>& data) const;

    NFileReaderPtr file;
    bool isNew = false;
    quint32 kind = 0;
    quint64 listEnd = 0;
    quint32 fontSize = 0;
    quint32 packedSize = 0; // of all tables in WOFF2
    NExtent info;

    NExtent privateData;
    std::vector<NTable> tables;
    std::vector<NFont> fonts;
};

}
