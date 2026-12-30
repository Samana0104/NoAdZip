#include "NMainWindow.h"
#include "ui_NMainWindow.h"

#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QMimeData>
#include <QSettings>
#include <QUrl>

#include "NAppConfig.h"
#include "NAppPaths.h"
#include "NDataManager.h"
#include "NEntryModel.h"

namespace NoAdZip
{

namespace
{

constexpr int MAX_PERCENT = 100;
constexpr int NAME_COLUMN_WIDTH = 440;
constexpr QLatin1StringView KEY_GEOMETRY{ "window/geometry" };

// 끌어온 것이 파일 하나일 때만 그 경로, 아니면 빈 문자열
QString GetDroppedFile(const QMimeData* mimeData)
{
    const QList<QUrl> urls = mimeData->urls();
    QString path;
    if(urls.size() == 1)
    {
        path = urls.first().toLocalFile();
    }
    return path;
}

}

NMainWindow::NMainWindow(NArchiveHub* hub, const NAppConfig* config, QWidget* parent)
    : QMainWindow(parent)
    , ui(std::make_unique<Ui::NMainWindow>())
    , hub(hub)
    , config(config)
    , entryModel(new NEntryModel(this))
{
    this->ui->setupUi(this);
    this->ui->entryView->setModel(this->entryModel);
    this->ui->entryView->setColumnWidth(static_cast<int>(NEntryModel::NColumn::NAME), NAME_COLUMN_WIDTH);

    connect(this->ui->openAction, &QAction::triggered, this, &NMainWindow::OnOpenClicked);
    connect(this->ui->extractAction, &QAction::triggered, this, &NMainWindow::OnExtractClicked);
    connect(this->ui->cancelAction, &QAction::triggered, hub, &NArchiveHub::Cancel);

    connect(hub, &NArchiveHub::stateChanged, this, &NMainWindow::OnStateChanged);
    connect(hub, &NArchiveHub::archiveOpened, this, &NMainWindow::OnArchiveOpened);
    connect(hub, &NArchiveHub::extractProgressed, this, &NMainWindow::OnExtractProgressed);
    connect(hub, &NArchiveHub::extractFinished, this, &NMainWindow::OnExtractFinished);
    connect(hub, &NArchiveHub::extractCanceled, this, &NMainWindow::OnExtractCanceled);
    connect(hub, &NArchiveHub::failed, this, &NMainWindow::OnFailed);

    const QSettings settings(NAppPaths::GetUiSettingsFile(), QSettings::IniFormat);
    restoreGeometry(settings.value(KEY_GEOMETRY).toByteArray());
    OnStateChanged(hub->GetState());
}

NMainWindow::~NMainWindow() = default;

void NMainWindow::dragEnterEvent(QDragEnterEvent* event)
{
    if(this->hub->GetState() == NJobState::IDLE && !GetDroppedFile(event->mimeData()).isEmpty())
    {
        event->acceptProposedAction();
    }
}

void NMainWindow::dropEvent(QDropEvent* event)
{
    event->acceptProposedAction();
    // 오류 창이 떠도 끌어온 쪽(탐색기)이 멈추지 않게 이벤트를 끝낸 뒤에 연다.
    const QString path = GetDroppedFile(event->mimeData());
    QMetaObject::invokeMethod(
        this, [this, path]
        {
            this->hub->OpenArchive(path);
        },
        Qt::QueuedConnection);
}

void NMainWindow::closeEvent(QCloseEvent* event)
{
    QSettings settings(NAppPaths::GetUiSettingsFile(), QSettings::IniFormat);
    settings.setValue(KEY_GEOMETRY, saveGeometry());
    QMainWindow::closeEvent(event);
}

void NMainWindow::OnOpenClicked()
{
    const QStringList suffixes = this->hub->GetSuffixes();
    QStringList filters;
    if(!suffixes.isEmpty())
    {
        filters << QStringLiteral("%1 (*.%2)").arg(Text("open.filter"), suffixes.join(QStringLiteral(" *.")));
    }
    filters << QStringLiteral("%1 (*)").arg(Text("open.allFiles"));

    const QString path = QFileDialog::getOpenFileName(this, Text("open.title"), {}, filters.join(QStringLiteral(";;")));
    if(!path.isEmpty())
    {
        this->hub->OpenArchive(path);
    }
}

void NMainWindow::OnExtractClicked()
{
    const QString archiveDir = QFileInfo(this->currentArchive).absolutePath();
    const QString targetDir = QFileDialog::getExistingDirectory(this, Text("extract.title"), archiveDir);
    if(!targetDir.isEmpty())
    {
        this->hub->Extract(this->currentArchive, targetDir);
    }
}

void NMainWindow::OnStateChanged(NJobState state)
{
    const bool isIdle = state == NJobState::IDLE;
    this->ui->openAction->setEnabled(isIdle);
    this->ui->extractAction->setEnabled(isIdle && !this->currentArchive.isEmpty());
    this->ui->cancelAction->setEnabled(state == NJobState::EXTRACTING);

    this->ui->progressBar->setRange(0, 0); // 진행률을 알기 전에는 움직이는 막대
    this->ui->progressBar->setVisible(!isIdle);
    switch(state)
    {
    case NJobState::IDLE:
        this->ui->statusBar->clearMessage();
        break;
    case NJobState::LISTING:
        this->ui->statusBar->showMessage(Text("status.opening"));
        break;
    case NJobState::EXTRACTING:
        this->ui->statusBar->showMessage(Text("status.extracting"));
        break;
    }
}

void NMainWindow::OnArchiveOpened(const QString& archivePath, const QList<NArchiveEntry>& entries)
{
    this->currentArchive = archivePath;
    this->entryModel->SetEntries(entries);
    this->ui->archiveLabel->setText(QDir::toNativeSeparators(archivePath));
    this->ui->extractAction->setEnabled(true);
    this->ui->statusBar->showMessage(Text("main.entryCount", entries.size()));
}

void NMainWindow::OnExtractProgressed(int percent)
{
    this->ui->progressBar->setRange(0, MAX_PERCENT);
    this->ui->progressBar->setValue(percent);
}

void NMainWindow::OnExtractFinished(const QString& targetDir)
{
    this->ui->statusBar->showMessage(Text("status.extracted", QDir::toNativeSeparators(targetDir)));
    if(this->config->canOpenFolderAfterExtract)
    {
        QDesktopServices::openUrl(QUrl::fromLocalFile(targetDir));
    }
}

void NMainWindow::OnExtractCanceled()
{
    this->ui->statusBar->showMessage(Text("status.canceled"));
}

void NMainWindow::OnFailed(const QString& error)
{
    QMessageBox::warning(this, Text("error.title"), error);
}

}
