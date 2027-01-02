#pragma once

#include "NFileReader.h"
#include "NMailHeader.h"
#include "NPackedReader.h"
#include "NUniquePaths.h"

namespace NoAdZip
{

// Takes mails apart into texts and attached files.
class NMailParser final
{
public:
    explicit NMailParser(NFileReaderPtr file);

    // A file with one mail
    [[nodiscard]] NArchiveReaderPtr ParseMail();
    // A file with many of them, each after a line that starts with "From "
    [[nodiscard]] NArchiveReaderPtr ParseMailbox();

private:
    // folder: where the files of the mail go. Empty, or with a slash at the end
    void AddMail(const QByteArray& data, quint64 offset, const QString& folder, int depth);
    void AddPart(const QByteArray& data, quint64 offset, const QString& folder, int depth);
    void AddBody(const QByteArray& data, const NMailHeader& header, const NMailHeader::NField& type, const QString& folder);
    void AddAttachment(const QByteArray& data, quint64 offset, const NMailHeader& header, const NMailHeader::NField& type, const QString& folder);

    NFileReaderPtr file;
    std::unique_ptr<NPackedReader> reader = std::make_unique<NPackedReader>();
    NUniquePaths paths;
};

}
