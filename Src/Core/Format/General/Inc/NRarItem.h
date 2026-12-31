#pragma once

#include "NArchiveEntry.h"
#include "NArchiveError.h"
#include "NFileSource.h"

namespace NoAdZip
{

// How the data of a file is encrypted
struct NRarEncryption
{
    QByteArray salt;
    QByteArray startBlock;  // RAR 5
    unsigned roundBits = 0; // RAR 5
    QByteArray check;       // RAR 5: to notice a wrong password, can be empty
    bool hasMac = false;    // RAR 5: the checksums are changed with a key
};

// A file in a RAR archive, or the part of it in one volume
struct NRarItem
{
    static constexpr int VERSION_UNKNOWN = 999; // made by a later RAR

    NArchiveEntry entry;
    std::vector<NExtent> extents; // where the packed data is, one for each volume
    std::optional<quint64> size;
    std::optional<quint32> crc;
    QByteArray hash; // BLAKE2sp in place of the CRC-32
    int version = 0; // of RAR that is needed to unpack, times 10
    quint64 windowSize = 0;
    bool isStored = false;
    bool isSolid = false; // goes on with the state of the file before
    std::optional<NRarEncryption> encryption;
    bool isSplitBefore = false; // started in the volume before
    bool isSplitAfter = false;  // goes on in the next volume
};

// What the headers of one volume say
struct NRarVolume
{
    std::vector<NRarItem> items;
    bool isVolume = false; // part of a split archive
    bool isFirst = true;
    bool isLast = true;
    bool hasNewNames = true; // name.part1.rar and not name.rar, name.r00
    bool isSolid = false;
    std::optional<NArchiveError> error; // the headers after the items are damaged
};

}
