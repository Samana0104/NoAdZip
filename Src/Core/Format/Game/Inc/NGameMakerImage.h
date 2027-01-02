#pragma once

#include <QByteArray>

#include "NByteParser.h"
#include "NFileReader.h"

namespace NoAdZip
{

// Pictures of GameMaker: PNG, or an early form of QOI, which can be packed with bzip2 once more
class NGameMakerImage final
{
public:
    NGameMakerImage() = delete;

    [[nodiscard]] static bool IsPng(const QByteArray& head);
    // Returns a PNG file. data: where the picture starts, and how far it can go
    [[nodiscard]] static QByteArray ToPng(const NFileReaderPtr& file, const NExtent& data);

private:
    [[nodiscard]] static std::vector<quint8> Unpack(NByteParser& packed, size_t pixelCount);
};

}
