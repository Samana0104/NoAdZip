#include "NArchiveRunner.h"

#include <QEventLoop>

#include "NDataManager.h"
#include "NFormatRegistry.h"

namespace NoAdZip
{

NArchiveRunner::NArchiveRunner(QObject* parent)
    : QObject(parent)
    , hub(new NArchiveHub(this))
{
    NDataManager& data = NDataManager::GetInstance();
    const NLoadResult loaded = data.LoadLocales(QStringLiteral(":/Res/Locale"));
    if(!loaded.isOk)
    {
        qFatal("string table: %s", qPrintable(loaded.error));
    }
    data.SetLanguage(QStringLiteral("en-us"));
    NFormatRegistry::Register(*this->hub);

    connect(this->hub, &NArchiveHub::archiveOpened, this,
            [this](const QString&, const QList<NArchiveEntry>& entries)
            {
                this->result.isOk = true;
                this->result.entries = entries;
            });
    connect(this->hub, &NArchiveHub::extractFinished, this,
            [this]
            {
                this->result.isOk = true;
            });
    connect(this->hub, &NArchiveHub::packFinished, this,
            [this]
            {
                this->result.isOk = true;
            });
    connect(this->hub, &NArchiveHub::jobCanceled, this,
            [this]
            {
                this->result.isCanceled = true;
            });
    connect(this->hub, &NArchiveHub::passwordNeeded, this,
            [this](const QString&, bool isWrong)
            {
                this->result.isPasswordNeeded = true;
                this->result.isPasswordWrong = isWrong;
            });
    connect(this->hub, &NArchiveHub::failed, this,
            [this](const QString& error)
            {
                this->result.error = error;
            });
    connect(this->hub, &NArchiveHub::progressed, this,
            [this](int percent)
            {
                if(this->cancelPercent && percent >= *this->cancelPercent)
                {
                    this->hub->Cancel();
                }
            });
}

NRunResult NArchiveRunner::Open(const QString& archivePath, const QString& password)
{
    this->result = {};
    this->hub->OpenArchive(archivePath);
    const NRunResult opened = Wait(password);
    return opened;
}

NRunResult NArchiveRunner::Extract(const QString& archivePath, const QString& targetDir, const QString& password)
{
    this->result = {};
    this->hub->Extract(archivePath, targetDir);
    const NRunResult extracted = Wait(password);
    return extracted;
}

NRunResult NArchiveRunner::Pack(const QStringList& paths, const QString& archivePath, NPackLevel level, const QString& password)
{
    this->result = {};
    this->hub->Pack(paths, archivePath, level, password);
    const NRunResult packed = Wait({});
    return packed;
}

void NArchiveRunner::CancelAt(int percent)
{
    this->cancelPercent = percent;
}

QStringList NArchiveRunner::GetPackSuffixes() const
{
    const QStringList suffixes = this->hub->GetPackSuffixes();
    return suffixes;
}

NRunResult NArchiveRunner::Wait(const QString& password)
{
    const auto waitForJob = [this]
    {
        // The result comes right after the state, in the same event.
        QEventLoop loop;
        connect(this->hub, &NArchiveHub::stateChanged, &loop,
                [&loop](NJobState state)
                {
                    if(state == NJobState::IDLE)
                    {
                        loop.quit();
                    }
                });
        if(this->hub->GetState() != NJobState::IDLE)
        {
            loop.exec();
        }
    };
    waitForJob();
    if(this->result.isPasswordNeeded && !password.isEmpty())
    {
        this->result = {};
        this->hub->EnterPassword(password);
        waitForJob();
    }
    this->cancelPercent.reset();
    const NRunResult finalResult = this->result;
    return finalResult;
}

}
