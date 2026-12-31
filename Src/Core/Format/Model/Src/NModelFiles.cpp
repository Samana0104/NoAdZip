#include "NModelFiles.h"

#include "NDocumentFiles.h"
#include "NGamePack.h"
#include "NObjSource.h"
#include "NProgramFile.h"

namespace NoAdZip
{

namespace
{

// In OBJ files a name ends at the first space for many programs.
[[nodiscard]] QString CleanMaterial(QString name)
{
    name = name.simplified();
    name.replace(QLatin1Char(' '), QLatin1Char('_'));
    return name;
}

void AddNumbers(QByteArray& text, const char* name, std::initializer_list<double> numbers)
{
    text += name;
    for(const double number : numbers)
    {
        text += ' ' + QByteArray::number(number);
    }
    text += "\r\n";
}

[[nodiscard]] QByteArray MakeMaterials(const std::vector<NModelMaterial>& materials)
{
    QByteArray text;
    for(const NModelMaterial& material : materials)
    {
        text += "newmtl " + material.name.toUtf8() + "\r\n";
        AddNumbers(text, "Kd", { material.color[0], material.color[1], material.color[2] });
        AddNumbers(text, "d", { material.alpha });
        if(!material.texture.isEmpty())
        {
            text += "map_Kd " + material.texture.toUtf8() + "\r\n";
        }
        text += "\r\n";
    }
    return text;
}

}

NModelFiles::NModelFiles(NPackedReader& reader)
    : reader(reader)
{
    // The model can be added to an archive that has other files.
    for(const NArchiveEntry& entry : reader.GetEntries())
    {
        this->paths.insert(entry.path.toLower());
        this->neighbors.insert(entry.path.section(QLatin1Char('/'), -1).toLower(), entry.path);
    }
}

int NModelFiles::AddMaterial(NModelMaterial material)
{
    const int number = GetMaterialCount();
    const QString name = CleanMaterial(material.name);
    // The numbers keep materials apart that have the same name.
    const bool isTaken = name.isEmpty() || std::ranges::find(*this->materials, name, &NModelMaterial::name) != this->materials->end();
    material.name = isTaken ? name + QStringLiteral("_%1").arg(number) : name;
    this->materials->push_back(std::move(material));
    return number;
}

int NModelFiles::GetMaterialCount() const
{
    return static_cast<int>(this->materials->size());
}

QString NModelFiles::AddTexture(const QString& name, const NFileReaderPtr& file, const NExtent& data)
{
    this->textureCount++;
    const QString clean = NGamePack::CleanPath(name.isEmpty() ? QStringLiteral("texture-%1").arg(this->textureCount) : name).section(QLatin1Char('/'), -1);
    const QString guessed = NProgramFile::GuessSuffix(*file, data);
    // The data knows better than the name what it is.
    const qsizetype dot = clean.lastIndexOf(QLatin1Char('.'));
    const QString suffix = clean.mid(dot + 1).toLower();
    const bool isSame = suffix == guessed || (suffix == QLatin1StringView("jpeg") && guessed == QLatin1StringView("jpg"));
    constexpr qsizetype MAX_SUFFIX_SIZE = 5;
    const bool hasSuffix = dot > 0 && !suffix.isEmpty() && suffix.size() <= MAX_SUFFIX_SIZE;
    QString path = clean;
    if(!hasSuffix)
    {
        path += QLatin1Char('.') + guessed;
    }
    else if(guessed != QLatin1StringView("bin") && !isSame)
    {
        path = clean.left(dot + 1) + guessed;
    }
    path = MakePath(QStringLiteral("textures/") + path);
    NGamePack::AddStored(this->reader, file, path, data);
    return path;
}

QString NModelFiles::AddTexture(const QString& name, const NFileReaderPtr& container, const QByteArray& data)
{
    const QString path = AddTexture(name, NDocumentFiles::Wrap(container, data), NExtent{ 0, static_cast<quint64>(data.size()) });
    return path;
}

void NModelFiles::SetTexture(int material, const QString& path)
{
    if(material >= 0 && material < GetMaterialCount())
    {
        this->materials->at(static_cast<size_t>(material)).texture = path;
    }
}

void NModelFiles::AddMesh(const QString& name, NLoadMesh load, const NModelPlace& place, std::vector<int> used)
{
    this->meshCount++;
    const QString clean = name.trimmed().isEmpty() ? QStringLiteral("mesh-%1").arg(this->meshCount) : NProgramFile::CleanName(name.trimmed());
    NArchiveEntry entry;
    entry.path = MakePath(QStringLiteral("meshes/") + clean + QStringLiteral(".obj"));
    entry.size = NArchiveEntry::UNKNOWN_SIZE;
    this->reader.AddFile(std::move(entry), std::nullopt, std::nullopt, [load = std::move(load), clean, place, used = std::move(used), known = this->materials]
                         {
                             QStringList names;
                             if(used.empty())
                             {
                                 for(const NModelMaterial& material : *known)
                                 {
                                     names.push_back(material.name);
                                 }
                             }
                             for(const int number : used)
                             {
                                 names.push_back(number >= 0 && static_cast<size_t>(number) < known->size() ? known->at(static_cast<size_t>(number)).name : QStringLiteral("none"));
                             }
                             NSourcePtr source = std::make_unique<NObjSource>(load(), clean, place, std::move(names));
                             return source;
                         });
}

void NModelFiles::AddMesh(const QString& name, NModelMesh mesh, const NModelPlace& place)
{
    if(mesh.points.empty())
    {
        return;
    }
    const auto shared = std::make_shared<const NModelMesh>(std::move(mesh));
    AddMesh(name, [shared]
            {
                return shared;
            },
            place);
}

void NModelFiles::AddData(const QString& path, const NFileReaderPtr& file, const NExtent& data)
{
    NGamePack::AddStored(this->reader, file, MakePath(path), data);
}

void NModelFiles::AddText(const QString& path, const QByteArray& text)
{
    if(!text.isEmpty())
    {
        NGamePack::AddText(this->reader, MakePath(path), text);
    }
}

void NModelFiles::Finish()
{
    if(!this->materials->empty() && this->meshCount > 0)
    {
        for(NModelMaterial& material : *this->materials)
        {
            // The meshes are in a folder of their own.
            const QString found = material.texture.startsWith(QStringLiteral("textures/")) ? material.texture : this->neighbors.value(material.texture.section(QLatin1Char('/'), -1).toLower());
            material.texture = found.isEmpty() ? material.texture : QStringLiteral("../") + found;
        }
        AddText(QStringLiteral("meshes/materials.mtl"), MakeMaterials(*this->materials));
    }
}

QString NModelFiles::MakePath(const QString& path)
{
    constexpr qsizetype MAX_NAME_SIZE = 120;
    const qsizetype slash = path.lastIndexOf(QLatin1Char('/'));
    const qsizetype dot = path.lastIndexOf(QLatin1Char('.'));
    const QString suffix = dot > slash ? path.mid(dot) : QString();
    const QString stem = path.left(std::min(path.size() - suffix.size(), slash + 1 + MAX_NAME_SIZE));
    QString result = stem + suffix;
    const QString key = result.toLower();
    while(this->paths.contains(result.toLower()))
    {
        int& copy = this->copies[key];
        copy = std::max(copy, 1) + 1;
        result = stem + QStringLiteral(" (%1)").arg(copy) + suffix;
    }
    this->paths.insert(result.toLower());
    return result;
}

void NModelFiles::KeepError(const NArchiveError& error)
{
    if(error.GetKind() == NArchiveErrorKind::READ_FAILED || error.GetKind() == NArchiveErrorKind::CANCELED)
    {
        throw error;
    }
    this->reader.SetListError(error);
}

}
