#pragma once

#include "NFileReader.h"

namespace NoAdZip
{

// The files in an AssetBundle
class NUnityBundle final
{
public:
    NUnityBundle() = delete;

    struct NItem
    {
        QString path;
        NFileReaderPtr file;
    };

    [[nodiscard]] static bool IsMatch(const NFileReader& file);
    [[nodiscard]] static std::vector<NItem> Open(const NFileReaderPtr& file);
};

}
