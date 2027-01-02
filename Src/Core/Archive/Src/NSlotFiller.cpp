#include "NSlotFiller.h"

#include <QCollator>
#include <QRegularExpression>
#include <QSet>

#include "NArchiveError.h"
#include "NDataManager.h"

namespace NoAdZip
{

bool NSlotFiller::IsMatch(const NPackSlot& place, const NPackItem& item)
{
    const QString name = item.path.section(QLatin1Char('/'), -1);
    const bool isMatch = std::ranges::any_of(place.patterns, [&item, &name](const QString& pattern)
                                             {
                                                 // A pattern with a folder is about the whole path. With a slash at the start, the file must not be in a folder.
                                                 const bool isTop = pattern.startsWith(QLatin1Char('/'));
                                                 const bool hasFolder = isTop || pattern.contains(QLatin1Char('/'));
                                                 const QRegularExpression expression = QRegularExpression::fromWildcard(isTop ? pattern.sliced(1) : pattern, Qt::CaseInsensitive, QRegularExpression::NonPathWildcardConversion);
                                                 const bool canMatch = !isTop || !item.path.contains(QLatin1Char('/'));
                                                 return canMatch && expression.match(hasFolder ? item.path : name).hasMatch();
                                             });
    return isMatch;
}

QStringList NSlotFiller::Fill(const QList<NPackSlot>& places, QList<NPackItem>& items)
{
    QSet<QString> filled; // places for one file
    for(const NPackItem& item : items)
    {
        filled.insert(item.slot);
    }
    const auto rest = std::ranges::find_if(places, [](const NPackSlot& place)
                                           {
                                               return place.IsForFiles() && place.patterns.isEmpty();
                                           });
    std::vector<qsizetype> found; // items that match a pattern
    for(const NPackSlot& place : places)
    {
        for(qsizetype index = 0; index < items.size(); index++)
        {
            NPackItem& item = items[index];
            const bool isFull = place.kind == NSlotKind::ONE_FILE && filled.contains(place.key);
            if(!item.slot.isEmpty() || item.isDirectory || !place.IsForFiles() || isFull || !IsMatch(place, item))
            {
                continue;
            }
            item.slot = place.key;
            filled.insert(place.key);
            found.push_back(index);
        }
    }
    SortByName(items, std::move(found));
    QStringList left;
    for(NPackItem& item : items)
    {
        const bool canTake = rest != places.end() && (rest->kind == NSlotKind::FILES || (!item.isDirectory && !filled.contains(rest->key)));
        if(item.slot.isEmpty() && canTake)
        {
            item.slot = rest->key;
            filled.insert(rest->key);
        }
        else if(item.slot.isEmpty() && !item.isDirectory)
        {
            left.push_back(item.path);
        }
    }
    items.removeIf([](const NPackItem& item)
                   {
                       return item.isDirectory && item.slot.isEmpty();
                   });
    return left;
}

void NSlotFiller::SortByName(QList<NPackItem>& items, std::vector<qsizetype> places)
{
    QCollator collator{ QLocale(QLocale::English) }; // The C locale ignores the numeric mode.
    collator.setNumericMode(true);
    std::ranges::sort(places);
    std::vector<NPackItem> sorted;
    for(const qsizetype place : places)
    {
        sorted.push_back(items.at(place));
    }
    std::ranges::stable_sort(sorted, [&collator](const NPackItem& first, const NPackItem& second)
                             {
                                 return collator.compare(first.path, second.path) < 0;
                             });
    for(size_t index = 0; index < places.size(); index++)
    {
        items[places[index]] = std::move(sorted[index]);
    }
}

void NSlotFiller::CheckRequired(const QList<NPackSlot>& places, const NPackJob& job)
{
    for(const NPackSlot& place : places)
    {
        const bool isFilled = place.IsForFiles() ? std::ranges::any_of(job.items, [&place](const NPackItem& item)
                                                                       {
                                                                           return item.slot == place.key;
                                                                       })
                                                 : !job.values.value(place.key).isEmpty();
        if(place.isRequired && !isFilled)
        {
            throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, Text(QStringLiteral("slot.") + place.key));
        }
    }
}

}
