#pragma once

#include <QByteArray>
#include <QDataStream>
#include <QList>

#include "NArchiveEntry.h"
#include "NPackRequest.h"

namespace NoAdZip
{

// What the app asks a worker process to do. Every worker does one job.
struct NWorkerRequest
{
    QString archivePath;
    QString targetDir; // empty: only read the list of entries
    QString password;
    QString language;                 // for the error messages
    QString keys;                     // for games and consoles, as in NKeyRing::ToText
    std::optional<NPackRequest> pack; // Makes a new archive instead. Then only this and the language count.
};

// What a worker reports. Everything but ENTRIES and PROGRESS is the end of the job.
enum class NWorkerMessageKind : quint8
{
    ENTRIES,  // a part of the list
    PROGRESS, // in percent
    FINISHED,
    CANCELED,
    PASSWORD_NEEDED, // and whether the last one was wrong
    FAILED           // and the error message
};

// The two processes talk through the standard input and output of the worker, in blocks: the size (32 bits), then the data.
class NWorkerMessage final
{
public:
    NWorkerMessage() = delete;

    static constexpr quint32 MAX_SIZE = 64 * 1024 * 1024;
    static constexpr char CANCEL_BYTE = 'C'; // the only thing that the app sends after the request

    [[nodiscard]] static QByteArray PackRequest(const NWorkerRequest& request);
    [[nodiscard]] static std::optional<NWorkerRequest> ReadRequest(const QByteArray& data);

    // write: puts the values of the message into the stream
    [[nodiscard]] static QByteArray Pack(NWorkerMessageKind kind, const std::function<void(QDataStream&)>& write = {});
    [[nodiscard]] static QByteArray PackEntries(std::span<const NArchiveEntry> entries);
    // Adds the entries to the list. False if the data makes no sense.
    [[nodiscard]] static bool ReadEntries(QDataStream& stream, QList<NArchiveEntry>& entries);

    static constexpr QDataStream::Version STREAM_VERSION = QDataStream::Qt_6_5;

private:
    [[nodiscard]] static QByteArray AddSize(const QByteArray& data);
};

}
