#pragma once

#include "NPdfColors.h"

namespace NoAdZip
{

// A picture in a PDF file as a file of its own. Photos stay as they are, and the others become PNG files.
class NPdfImage final
{
public:
    // resources: of the page, which can give names to colors
    NPdfImage(NPdfFilePtr file, quint32 number, NPdfValue resources);

    [[nodiscard]] QString GetSuffix() const;
    // The size of the file, or UNKNOWN_SIZE if it must be made first
    [[nodiscard]] qint64 GetSize() const;
    [[nodiscard]] QByteArray Make() const;
    // The picture with the alpha values. 0 if there is none, or if it is a part of the picture.
    [[nodiscard]] quint32 GetMask() const;

private:
    // The points before they become colors
    struct NRows
    {
        QByteArray data;
        quint32 width = 0;
        quint32 height = 0;
        unsigned depth = 1;
        NPdfValue colors;
    };

    [[nodiscard]] static NRows ReadRows(const NPdfFile& file, const NPdfObject& object);
    [[nodiscard]] static QByteArray ReadFilter(const NPdfFile& file, const NPdfValue& map);
    // A byte for each point, or nothing if the mask has another size
    [[nodiscard]] std::vector<quint8> ReadAlpha(quint32 width, quint32 height) const;
    [[nodiscard]] NPdfObject FindMask() const;

    NPdfFilePtr file;
    NPdfObject object;
    NPdfValue resources;
    QByteArray filter; // the last one, if it is a picture format
};

}
