#include "NWebFontFormat.h"

#include <QFileInfo>

#include "NGamePack.h"
#include "NWebFont.h"

namespace NoAdZip
{

QStringList NWebFontFormat::GetSuffixes() const
{
    return { QStringLiteral("woff"), QStringLiteral("woff2") };
}

bool NWebFontFormat::IsMatch(const NFileReader& file) const
{
    const bool isMatch = NWebFont::IsMatch(file);
    return isMatch;
}

NArchiveReaderPtr NWebFontFormat::Open(const NFileReaderPtr& file) const
{
    const auto font = std::make_shared<const NWebFont>(file);
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    const QString name = QFileInfo(file->GetPath()).completeBaseName();
    NGamePack::AddMade(*reader, (name.isEmpty() ? QStringLiteral("font") : name) + QLatin1Char('.') + font->GetSuffix(), font->GetSize(), [font]
                       {
                           const QByteArray bytes = font->Unpack();
                           return bytes;
                       });
    const QByteArray info = font->ReadInfo();
    if(!info.isEmpty())
    {
        NGamePack::AddText(*reader, INFO_NAME, info);
    }
    const NExtent privateData = font->GetPrivateData();
    if(privateData.size > 0)
    {
        NGamePack::AddStored(*reader, file, PRIVATE_NAME, privateData);
    }
    return reader;
}

}
