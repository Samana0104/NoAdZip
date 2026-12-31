#pragma once

#include "NByteParser.h"
#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// The files of a DS game. Packs inside of it (NARC) become folders, and files that are packed on their own are unpacked.
class NNitroFiles final
{
public:
    explicit NNitroFiles(NPackedReader& reader);

    [[nodiscard]] static bool IsNarc(const NFileReader& file);

    // names: the table of folders and files. places: where each file starts and ends, counted from base
    // Returns the numbers of the files that had a name.
    std::vector<bool> AddTree(const NFileReaderPtr& file, const QByteArray& names, const QByteArray& places, quint64 base, const QString& prefix);
    void AddNarc(const NFileReaderPtr& file, const QString& prefix);
    // Adds one file. Without a suffix, it gets one that fits the data.
    void AddData(const NFileReaderPtr& file, QString path, const NExtent& data, bool hasSuffix = true);
    // Adds a program, which is unpacked if it is packed.
    void AddProgram(const NFileReaderPtr& file, const QString& path, const NExtent& data);

private:
    void AddNamed(const NFileReaderPtr& file, NByteParser& places, quint64 base, quint32 number, const QString& path, bool hasSuffix);

    NPackedReader* reader;
    int depth = 0;
    quint64 keptSize = 0; // of unpacked packs, which stay in memory
};

}
