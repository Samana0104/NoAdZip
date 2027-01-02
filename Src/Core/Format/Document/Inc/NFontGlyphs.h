#pragma once

#include "NByteParser.h"

namespace NoAdZip
{

// Makes the glyph tables of a font from the form that they have in WOFF2.
class NFontGlyphs final
{
public:
    explicit NFontGlyphs(const QByteArray& packed);

    [[nodiscard]] const QByteArray& GetGlyphs() const;
    // Where each glyph starts (loca)
    [[nodiscard]] const QByteArray& GetPlaces() const;
    // Adds the left sides to a table of widths (hmtx) that does not have them.
    [[nodiscard]] QByteArray MakeMetrics(const QByteArray& packedMetrics, size_t widthCount) const;

    // A number of up to three bytes
    [[nodiscard]] static quint16 ReadShort(NByteParser& parser);

private:
    struct NPoint
    {
        int x = 0;
        int y = 0;
        bool isOnCurve = false;
    };
    struct NStreams
    {
        NByteParser contours;
        NByteParser points;
        NByteParser flags;
        NByteParser glyphs;
        NByteParser parts;
        NByteParser boxes;
        NByteParser code;
    };

    void ReadSimple(NStreams& streams, size_t contourCount, const QByteArray& box, bool hasOverlap);
    void ReadJoined(NStreams& streams, const QByteArray& box);
    [[nodiscard]] static NPoint ReadStep(NStreams& streams);
    void WritePoints(const std::vector<NPoint>& steps, bool hasOverlap);

    QByteArray glyphs;
    QByteArray places;
    std::vector<qint16> leftSides;
};

}
