#include "NTrackFiles.h"

#include <QFileInfo>

#include "NFuzzMode.h"
#include "NGamePack.h"

namespace NoAdZip
{

NTrackFiles::NTrackFiles(NFileReaderPtr file)
    : file(std::move(file))
{
}

void NTrackFiles::AddSelf()
{
    this->parts.insert(QFileInfo(this->file->GetPath()).fileName().toLower(), 0);
}

NExtent NTrackFiles::Add(const QString& name)
{
    if(IS_FUZZING)
    {
        // There is only one file, so the list is the image too.
        return { 0, this->file->GetSize() };
    }
    const QString path = NGamePack::GetNeighbor(*this->file, name);
    const QString key = QFileInfo(path).fileName().toLower();
    if(!this->parts.contains(key))
    {
        this->parts.insert(key, this->file->GetPartCount());
        this->file->AddPart(path);
    }
    const size_t part = this->parts.value(key);
    const quint64 start = this->file->GetPartStart(part);
    const quint64 end = part + 1 < this->file->GetPartCount() ? this->file->GetPartStart(part + 1) : this->file->GetSize();
    return { start, end - start };
}

QString NTrackFiles::FindTwin(const NFileReader& file, const QStringList& suffixes)
{
    const QFileInfo info(file.GetPath());
    QString found;
    for(const QString& suffix : suffixes)
    {
        const QString path = info.path() + QLatin1Char('/') + info.completeBaseName() + QLatin1Char('.') + suffix;
        if(found.isEmpty() && QFileInfo::exists(path) && path.compare(info.filePath(), Qt::CaseInsensitive) != 0)
        {
            found = path;
        }
    }
    return found;
}

}
