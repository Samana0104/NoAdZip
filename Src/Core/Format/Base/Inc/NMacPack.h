#pragma once

#include "NMacFile.h"
#include "NPackInput.h"

namespace NoAdZip
{

// Joins each file with the "._" file next to it, which holds its resources. Formats for old Macs store both as one.
class NMacPack final
{
public:
    static constexpr qsizetype MAX_NAME = 63;

    struct NSide
    {
        NMacFile mac;
        QByteArray resource;
    };

    NMacPack(const QList<NPackItem>& items, const NPackInput& input);

    // True for the "._" files that go into other files
    [[nodiscard]] bool IsSide(const NPackItem& item) const;
    // Everything but the data. Reads the resources.
    [[nodiscard]] NSide Read(const NPackItem& item) const;

private:
    const NPackInput& input;
    QHash<QString, const NPackItem*> sides; // by the path of the file that they belong to
};

}
