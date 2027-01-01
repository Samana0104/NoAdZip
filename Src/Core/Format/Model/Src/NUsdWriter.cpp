#include "NUsdWriter.h"

#include "NModelInput.h"
#include "NUsdCrateWriter.h"
#include "NZipWriter.h"

namespace NoAdZip
{

QStringList NUsdWriter::GetSuffixes() const
{
    return { QStringLiteral("usda"), QStringLiteral("usd"), QStringLiteral("usdc"), QStringLiteral("usdz") };
}

void NUsdWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const NModelInput model(job, input);
    if(job.suffix != QLatin1StringView("usdz"))
    {
        const NUsdNode scene = NUsdScene::Make(model, model.WriteImages(out));
        const QByteArray file = job.suffix == QLatin1StringView("usda") ? NUsdScene::ToText(scene) : NUsdCrateWriter::Write(scene);
        out.Write(file);
        return;
    }
    constexpr size_t ALIGNMENT = 64;
    constexpr quint16 PADDING_ID = 0x1986;
    model.CheckImages();
    QStringList paths;
    NPackJob inner;
    inner.suffix = QStringLiteral("zip");
    for(const NModelInput::NImage& image : model.GetImages())
    {
        paths.push_back(QStringLiteral("textures/") + image.name);
        inner.items.push_back(NPackItem::Make(paths.back(), image.data));
    }
    // The scene has to be the first file.
    inner.items.push_front(NPackItem::Make(QStringLiteral("model.usdc"), NUsdCrateWriter::Write(NUsdScene::Make(model, paths))));
    NZipWriter::Write(inner, input, out, { .storedPaths = {}, .isStored = true, .alignment = ALIGNMENT, .paddingId = PADDING_ID, .hasTimes = false });
}

}
