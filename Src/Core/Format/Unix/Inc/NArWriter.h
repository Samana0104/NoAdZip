#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// ar archives, and the libraries of Unix and Windows. They have no folders, so only the names of the files are stored.
class NArWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

    static void WriteStart(NFileWriter& out);
    // The header in front of a file. longName: its place in the list of long names, if it is there
    [[nodiscard]] static QByteArray MakeHeader(const QByteArray& name, qint64 modified, bool isExecutable, quint64 size);
    // Files start at even places.
    static void Align(NFileWriter& out);

private:
    [[nodiscard]] static std::vector<std::vector<QByteArray>> ReadNames(const QList<NPackItem>& files, const NPackInput& input);
};

}
