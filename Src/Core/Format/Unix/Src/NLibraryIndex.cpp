#include "NLibraryIndex.h"

#include <QSet>

#include "NByteBuilder.h"
#include "NPackField.h"

namespace NoAdZip
{

NLibraryIndex::NLibraryIndex(std::vector<std::vector<QByteArray>> names, std::vector<quint64> fileSizes)
    : names(std::move(names))
    , fileSizes(std::move(fileSizes))
{
}

bool NLibraryIndex::IsEmpty() const
{
    return std::ranges::all_of(this->names, [](const std::vector<QByteArray>& list)
                               {
                                   return list.empty();
                               });
}

void NLibraryIndex::RemoveDoubles()
{
    QSet<QByteArray> known;
    for(std::vector<QByteArray>& list : this->names)
    {
        std::erase_if(list, [&known](const QByteArray& name)
                      {
                          const qsizetype oldCount = known.size();
                          known.insert(name);
                          return known.size() == oldCount;
                      });
    }
}

std::vector<quint32> NLibraryIndex::GetPositions(quint64 firstFile) const
{
    std::vector<quint32> positions;
    quint64 pos = firstFile;
    for(const quint64 size : this->fileSizes)
    {
        positions.push_back(NPackField::Fit<quint32>(pos));
        pos += size;
    }
    return positions;
}

QByteArray NLibraryIndex::MakeTable(quint64 firstFile) const
{
    const std::vector<quint32> positions = GetPositions(firstFile);
    NByteBuilder out;
    QByteArray text;
    quint32 count = 0;
    NByteBuilder places;
    for(size_t file = 0; file < this->names.size(); file++)
    {
        for(const QByteArray& name : this->names[file])
        {
            places.AddBe(positions[file]);
            text += name + '\0';
            count++;
        }
    }
    out.AddBe(count);
    out.AddBytes(places.GetBytes());
    out.AddBytes(text);
    return QByteArray(out.GetBytes());
}

QByteArray NLibraryIndex::MakeWindowsTable(quint64 firstFile) const
{
    const std::vector<quint32> positions = GetPositions(firstFile);
    std::vector<std::pair<QByteArray, quint16>> sorted; // with the numbers of the files, which start at 1
    for(size_t file = 0; file < this->names.size(); file++)
    {
        for(const QByteArray& name : this->names[file])
        {
            sorted.emplace_back(name, NPackField::Fit<quint16>(file + 1));
        }
    }
    std::ranges::sort(sorted);
    NByteBuilder out;
    out.AddLe(static_cast<quint32>(positions.size()));
    for(const quint32 position : positions)
    {
        out.AddLe(position);
    }
    out.AddLe(static_cast<quint32>(sorted.size()));
    for(const auto& [name, file] : sorted)
    {
        out.AddLe(file);
    }
    for(const auto& [name, file] : sorted)
    {
        out.AddBytes(name);
        out.AddU8(0);
    }
    return QByteArray(out.GetBytes());
}

}
