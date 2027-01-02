#pragma once

#include "NArchiveWriter.h"

namespace NoAdZip
{

// Makes mails out of texts and files, and mailboxes out of mails.
class NMailWriter final : public NArchiveWriter
{
public:
    [[nodiscard]] QStringList GetSuffixes() const override;
    [[nodiscard]] QList<NPackSlot> GetSlots(const QString& suffix) const override;
    [[nodiscard]] bool IsFolderRoot(const QString& suffix) const override;
    void Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const override;

private:
    static void WriteMail(const NPackJob& job, const NPackInput& input, NFileWriter& out);
    static void WriteMailbox(const NPackJob& job, const NPackInput& input, NFileWriter& out);
};

}
