#pragma once

#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Pictures in the binary documents of Word, Excel, and PowerPoint. All three store them as the same kind of record.
class NOfficeArt final
{
public:
    NOfficeArt() = delete;

    // Adds all pictures of a stream as folder/image-1.png and so on. number: of the last picture so far
    static void AddPictures(NPackedReader& reader, const NFileReaderPtr& stream, const QString& folder, int& number);
    // Bitmaps are stored without the header of the file, which tells where the pixels are.
    [[nodiscard]] static QByteArray MakeBitmap(const QByteArray& data);
    // Windows metafiles are stored without the header that tells their size. width, height: in EMU
    [[nodiscard]] static QByteArray MakeMetafile(const QByteArray& data, qint32 width, qint32 height);
};

}
