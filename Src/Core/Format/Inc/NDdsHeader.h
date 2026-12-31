#pragma once

#include <QByteArray>

namespace NoAdZip
{

// The header of DDS pictures, for textures that games store without one
class NDdsHeader final
{
public:
    NDdsHeader() = delete;

    struct NTexture
    {
        quint32 width = 0;
        quint32 height = 0;
        quint32 mipCount = 1;
        quint32 format = 0; // DXGI_FORMAT
        bool isCube = false;
    };

    [[nodiscard]] static QByteArray Make(const NTexture& texture);
};

}
