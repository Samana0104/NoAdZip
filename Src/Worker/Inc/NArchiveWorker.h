#pragma once

#include <QFile>

#include "NArchiveHub.h"
#include "NWorkerMessage.h"

namespace NoAdZip
{

// The other side of NArchiveClient: the same program, started again without a window. It reads the archive, does one job, and ends.
class NArchiveWorker final
{
public:
    // The argument that starts the program as a worker
    static constexpr const char* ARGUMENT = "--archive-worker";

    [[nodiscard]] static bool IsWorker(int argc, char* argv[]);
    // Needs a QCoreApplication. Returns the exit code.
    [[nodiscard]] static int Run();

private:
    NArchiveWorker();

    [[nodiscard]] std::optional<NWorkerRequest> ReadRequest();
    [[nodiscard]] int RunJob(const NWorkerRequest& request);
    void ConnectHub();
    // Waits for the app to cancel the job or to end. Runs on a thread of its own.
    void WatchApp();
    void Send(const QByteArray& message);
    void SendEntries(const QList<NArchiveEntry>& entries);

    QFile input;
    QFile output;
    NArchiveHub hub;
    std::promise<void> jobEnd;
};

}
