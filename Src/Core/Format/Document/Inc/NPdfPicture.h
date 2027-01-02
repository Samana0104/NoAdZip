#pragma once

#include <QByteArray>

namespace NoAdZip
{

// A picture file as a PDF file can hold it
struct NPdfPicture
{
    quint32 width = 0;
    quint32 height = 0;
    double pointsX = 0; // the size of a pixel on paper, in 1/72 inch
    double pointsY = 0;
    unsigned angle = 0; // how far viewers have to turn it to the right
    QByteArray entries; // of the dictionary, without the size
    QByteArray data;
    QByteArray mask; // the alpha channel, packed by zlib, or nothing

    // Takes JPEG, JPEG 2000, and PNG. Returns nothing for other files and for kinds that PDF does not know.
    // The data stays as it is, except for PNG files with alpha or interlacing.
    [[nodiscard]] static std::optional<NPdfPicture> Read(const QByteArray& file);
};

}
