#include "NArchiveWorker.h"

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QtEndian>

#include "NDataManager.h"
#include "NFormatRegistry.h"
#include "NWorkerSandbox.h"

#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#endif

namespace NoAdZip
{

namespace
{

// Ends the process at once, even if other threads are stuck.
[[noreturn]] void EndProcess()
{
#ifdef Q_OS_WIN
    TerminateProcess(GetCurrentProcess(), EXIT_FAILURE); // the MinGW of Qt cannot link std::_Exit
    std::abort();                                        // not reached
#else
    std::_Exit(EXIT_FAILURE);
#endif
}

}

NArchiveWorker::NArchiveWorker()
{
#ifdef Q_OS_WIN
    // Otherwise Windows changes line ends.
    _setmode(0, _O_BINARY);
    _setmode(1, _O_BINARY);
#endif
    // Not stdin and stdout: these have buffers of their own, and the app would wait for a message that is still in there.
    constexpr int INPUT = 0;
    constexpr int OUTPUT = 1;
    const bool isOpen = this->input.open(INPUT, QIODevice::ReadOnly | QIODevice::Unbuffered) && this->output.open(OUTPUT, QIODevice::WriteOnly | QIODevice::Unbuffered);
    if(!isOpen)
    {
        qWarning("cannot open the pipes");
    }
}

bool NArchiveWorker::IsWorker(int argc, char* argv[])
{
    const bool isWorker = argc == 2 && std::strcmp(argv[1], ARGUMENT) == 0;
    return isWorker;
}

int NArchiveWorker::Run()
{
    NArchiveWorker worker;
    const std::optional<NWorkerRequest> request = worker.ReadRequest();
    if(!request)
    {
        return EXIT_FAILURE;
    }
    const int exitCode = worker.RunJob(*request);
    return exitCode;
}

std::optional<NWorkerRequest> NArchiveWorker::ReadRequest()
{
    const auto readFully = [this](qint64 size)
    {
        QByteArray data;
        while(data.size() < size)
        {
            const QByteArray part = this->input.read(size - data.size());
            if(part.isEmpty())
            {
                break;
            }
            data += part;
        }
        return data;
    };
    std::optional<NWorkerRequest> request;
    const QByteArray sizeBytes = readFully(sizeof(quint32));
    if(sizeBytes.size() == sizeof(quint32))
    {
        const quint32 size = qFromLittleEndian<quint32>(sizeBytes.constData());
        if(size <= NWorkerMessage::MAX_SIZE)
        {
            request = NWorkerMessage::ReadRequest(readFully(size));
        }
    }
    return request;
}

int NArchiveWorker::RunJob(const NWorkerRequest& request)
{
    // The sandbox opens the target folder, so it has to exist. If this fails, NExtractor reports it.
    const QString writableDir = request.pack ? QFileInfo(request.pack->archivePath).absolutePath() : request.targetDir;
    if(!request.targetDir.isEmpty())
    {
        QDir().mkpath(request.targetDir);
    }
    const QStringList missing = NWorkerSandbox::Enter(writableDir);
    if(!missing.isEmpty())
    {
        qWarning().noquote() << "not restricted:" << missing.join(QStringLiteral(", "));
    }

    NDataManager& data = NDataManager::GetInstance();
    const NLoadResult loaded = data.LoadLocales(QStringLiteral(":/Res/Locale"));
    if(!loaded.isOk)
    {
        qWarning().noquote() << "string table:" << loaded.error;
    }
    data.SetLanguage(request.language);

    NFormatRegistry::Register(this->hub);
    ConnectHub();
    std::thread watcher([this]
                        {
                            WatchApp();
                        });
    // Starts after exec, because the hub can report an error at once.
    QMetaObject::invokeMethod(
        &this->hub, [this, &request]
        {
            if(request.pack)
            {
                this->hub.Pack(*request.pack);
                return;
            }
            this->hub.SetPassword(request.archivePath, request.password);
            this->hub.SetKeys(NKeyRing::FromText(request.keys));
            if(request.targetDir.isEmpty())
            {
                this->hub.OpenArchive(request.archivePath);
            }
            else
            {
                this->hub.Extract(request.archivePath, request.targetDir);
            }
        },
        Qt::QueuedConnection);
    const int exitCode = QCoreApplication::exec();
    this->jobEnd.set_value();
    watcher.join(); // ends when the app has read the result and closes the pipe
    return exitCode;
}

void NArchiveWorker::ConnectHub()
{
    const auto finish = [this](NWorkerMessageKind kind, const std::function<void(QDataStream&)>& write = {})
    {
        Send(NWorkerMessage::Pack(kind, write));
        QCoreApplication::quit();
    };
    QObject::connect(&this->hub, &NArchiveHub::progressed, &this->hub, [this](int percent)
                     {
                         Send(NWorkerMessage::Pack(NWorkerMessageKind::PROGRESS, [percent](QDataStream& stream)
                                                   {
                                                       stream << static_cast<qint32>(percent);
                                                   }));
                     });
    QObject::connect(&this->hub, &NArchiveHub::archiveOpened, &this->hub, [this, finish](const QString&, const QList<NArchiveEntry>& entries)
                     {
                         SendEntries(entries);
                         finish(NWorkerMessageKind::FINISHED);
                     });
    QObject::connect(&this->hub, &NArchiveHub::extractFinished, &this->hub, [finish]
                     {
                         finish(NWorkerMessageKind::FINISHED);
                     });
    QObject::connect(&this->hub, &NArchiveHub::packFinished, &this->hub, [finish]
                     {
                         finish(NWorkerMessageKind::FINISHED);
                     });
    QObject::connect(&this->hub, &NArchiveHub::jobCanceled, &this->hub, [finish]
                     {
                         finish(NWorkerMessageKind::CANCELED);
                     });
    QObject::connect(&this->hub, &NArchiveHub::passwordNeeded, &this->hub, [finish](const QString&, bool isWrong)
                     {
                         finish(NWorkerMessageKind::PASSWORD_NEEDED, [isWrong](QDataStream& stream)
                                {
                                    stream << isWrong;
                                });
                     });
    QObject::connect(&this->hub, &NArchiveHub::failed, &this->hub, [finish](const QString& error)
                     {
                         finish(NWorkerMessageKind::FAILED, [&error](QDataStream& stream)
                                {
                                    stream << error;
                                });
                     });
}

void NArchiveWorker::WatchApp()
{
    constexpr std::chrono::seconds MAX_WAIT{ 10 };
    char byte = 0;
    while(this->input.read(&byte, 1) == 1)
    {
        if(byte == NWorkerMessage::CANCEL_BYTE)
        {
            this->hub.Cancel();
        }
    }
    // The pipe is closed: the job is done, or the app is gone.
    this->hub.Cancel();
    if(this->jobEnd.get_future().wait_for(MAX_WAIT) != std::future_status::ready)
    {
        EndProcess();
    }
}

void NArchiveWorker::Send(const QByteArray& message)
{
    if(this->output.write(message) != message.size())
    {
        this->hub.Cancel(); // the app is gone
    }
}

void NArchiveWorker::SendEntries(const QList<NArchiveEntry>& entries)
{
    constexpr size_t MAX_COUNT = 1000; // in one message
    std::span<const NArchiveEntry> left(entries);
    while(!left.empty())
    {
        const size_t count = std::min(left.size(), MAX_COUNT);
        Send(NWorkerMessage::PackEntries(left.first(count)));
        left = left.subspan(count);
    }
}

}
