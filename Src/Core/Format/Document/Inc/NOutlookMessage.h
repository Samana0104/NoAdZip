#pragma once

#include "NCompoundParser.h"

namespace NoAdZip
{

// A mail that Outlook saved as msg: a compound file with one stream for each value
class NOutlookMessage final
{
public:
    NOutlookMessage() = delete;

    // True if the compound file is such a mail
    [[nodiscard]] static bool IsMatch(const NCompoundStreams& streams);
    [[nodiscard]] static std::unique_ptr<NPackedReader> Open(const NCompoundStreams& streams);

private:
    // storage: where the values are. folder: where their files go
    static void AddMail(NPackedReader& reader, const NCompoundStreams& streams, const QString& storage, const QString& folder, int depth);
    // headSize: of the stream that holds the values of a fixed size
    [[nodiscard]] static QByteArray ReadValue(const NCompoundStreams& streams, const QString& storage, quint64 headSize, quint16 number, quint16 type);
};

}
