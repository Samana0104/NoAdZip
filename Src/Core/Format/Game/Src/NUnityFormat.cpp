#include "NUnityFormat.h"

#include <QFileInfo>
#include <QMap>

#include "NGamePack.h"
#include "NNestedReader.h"
#include "NUnityAssets.h"
#include "NUnityBundle.h"

namespace NoAdZip
{

QStringList NUnityFormat::GetSuffixes() const
{
    return { QStringLiteral("unity3d"), QStringLiteral("assets"), QStringLiteral("bundle"), QStringLiteral("assetbundle"), QStringLiteral("ab") };
}

bool NUnityFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NUnityBundle::IsMatch(file) || NUnityAssets::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NUnityFormat::Open(const NFileReaderPtr& file) const
{
    auto reader = std::make_unique<NPackedReader>();
    if(!NUnityBundle::IsMatch(*file))
    {
        // Large assets are in files next to this one.
        const auto others = std::make_shared<QMap<QString, NFileReaderPtr>>();
        const size_t count = NUnityAssets(*reader, file, [file, others](const QString& name)
                                          {
                                              const QString path = NGamePack::GetNeighbor(*file, name);
                                              if(!others->contains(name))
                                              {
                                                  others->insert(name, QFileInfo::exists(path) ? std::make_shared<NFileReader>(path) : nullptr);
                                              }
                                              const NFileReaderPtr other = others->value(name);
                                              return other;
                                          })
                                 .AddFiles();
        if(count == 0)
        {
            ThrowUnsupported(QStringLiteral("Unity file without named assets"));
        }
        return reader;
    }

    // The files of the bundle are there too, because not everything in them has a name.
    const std::vector<NUnityBundle::NItem> items = NUnityBundle::Open(file);
    const size_t assetCount = static_cast<size_t>(std::ranges::count_if(items, [](const NUnityBundle::NItem& item)
                                                                        {
                                                                            const bool isMatch = NUnityAssets::IsMatch(*item.file);
                                                                            return isMatch;
                                                                        }));
    auto result = std::make_unique<NNestedReader>();
    for(const NUnityBundle::NItem& item : items)
    {
        NGamePack::AddStored(*reader, item.file, QStringLiteral("files/") + item.path, { 0, item.file->GetSize() });
        if(!NUnityAssets::IsMatch(*item.file))
        {
            continue;
        }
        auto assets = std::make_unique<NPackedReader>();
        NUnityAssets(*assets, item.file, [&items](const QString& name)
                     {
                         const auto found = std::ranges::find_if(items, [&name](const NUnityBundle::NItem& candidate)
                                                                 {
                                                                     return candidate.path.section(QLatin1Char('/'), -1) == name;
                                                                 });
                         return found == items.end() ? nullptr : found->file;
                     })
            .AddFiles();
        const QString prefix = assetCount > 1 ? item.path + QStringLiteral(".assets/") : QString();
        result->Add(std::move(assets), [prefix](const QString& path)
                    {
                        const QString newPath = prefix + path;
                        return newPath;
                    });
    }
    result->Add(std::move(reader), [](const QString& path)
                {
                    return path;
                });
    return result;
}

}
