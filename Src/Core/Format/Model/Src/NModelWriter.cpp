#include "NModelWriter.h"

#include "NModelInput.h"

namespace NoAdZip
{

QList<NPackSlot> NModelWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const QList<NPackSlot> places = NModelInput::GetSlots();
    return places;
}

}
