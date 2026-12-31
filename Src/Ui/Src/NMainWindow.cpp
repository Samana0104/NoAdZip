#include "NMainWindow.h"
#include "ui_NMainWindow.h"

#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGraphicsOpacityEffect>
#include <QHeaderView>
#include <QInputDialog>
#include <QMessageBox>
#include <QMimeData>
#include <QPointer>
#include <QPropertyAnimation>
#include <QSettings>
#include <QStyle>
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
constexpr int COMPACT_WIDTH = 600; // windows narrower than this use the compact layout
constexpr int PAGE_MARGIN = 24;
constexpr int PAGE_MARGIN_COMPACT = 12;
constexpr int SIZE_COLUMN_WIDTH = 110;
constexpr int MODIFIED_COLUMN_WIDTH = 190;
constexpr int DROP_ICON_SIZE = 88;
constexpr int DROP_ICON_SIZE_DRAGGING = 112;
constexpr int DROP_ICON_MS = 180;
constexpr int FADE_MS = 220;
constexpr QLatin1StringView KEY_GEOMETRY{ "window/geometry" };

// Path of the dragged file if there is exactly one, otherwise an empty string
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

// Fades a widget in from fully transparent.
void FadeIn(QWidget* widget)
{
    QGraphicsOpacityEffect* effect = new QGraphicsOpacityEffect(widget);
    effect->setOpacity(0.0);
    widget->setGraphicsEffect(effect); // this deletes the previous effect, if any

    QPropertyAnimation* animation = new QPropertyAnimation(effect, "opacity", effect);
    animation->setDuration(FADE_MS);
    animation->setStartValue(0.0);
    animation->setEndValue(1.0);
    // Remove the effect when done, because it slows down scrolling.
    const QPointer<QGraphicsOpacityEffect> guard(effect);
    QObject::connect(
        animation, &QPropertyAnimation::finished, widget, [widget, guard]()
        {
            if(guard && widget->graphicsEffect() == guard)
            {
                widget->setGraphicsEffect(nullptr);
            }
        },
        Qt::QueuedConnection);
    animation->start();
}

}

NMainWindow::NMainWindow(NArchiveClient* client, const NAppConfig* config, QWidget* parent)
    : QMainWindow(parent)
    , ui(std::make_unique<Ui::NMainWindow>())
    , client(client)
    , config(config)
    , entryModel(new NEntryModel(this))
{
    this->ui->setupUi(this);
    this->ui->entryView->setModel(this->entryModel);
    SetupLook();

    connect(this->ui->openAction, &QAction::triggered, this, &NMainWindow::OnOpenClicked);
    connect(this->ui->chooseButton, &QPushButton::clicked, this, &NMainWindow::OnOpenClicked);
    connect(this->ui->extractAction, &QAction::triggered, this, &NMainWindow::OnExtractClicked);
    connect(this->ui->cancelAction, &QAction::triggered, client, &NArchiveClient::Cancel);

    connect(&this->dropIconAnimation, &QVariantAnimation::valueChanged, this, [this](const QVariant& size)
            {
                DrawDropIcon(size.toInt());
            });

    connect(client, &NArchiveClient::stateChanged, this, &NMainWindow::OnStateChanged);
    connect(client, &NArchiveClient::archiveOpened, this, &NMainWindow::OnArchiveOpened);
    connect(client, &NArchiveClient::progressed, this, &NMainWindow::OnProgressed);
    connect(client, &NArchiveClient::extractFinished, this, &NMainWindow::OnExtractFinished);
    connect(client, &NArchiveClient::jobCanceled, this, &NMainWindow::OnJobCanceled);
    connect(client, &NArchiveClient::passwordNeeded, this, &NMainWindow::OnPasswordNeeded);
    connect(client, &NArchiveClient::failed, this, &NMainWindow::OnFailed);

    const QSettings settings(NAppPaths::GetUiSettingsFile(), QSettings::IniFormat);
    restoreGeometry(settings.value(KEY_GEOMETRY).toByteArray());
    OnStateChanged(client->GetState());
}

NMainWindow::~NMainWindow() = default;

void NMainWindow::SetupLook()
{
    this->ui->openAction->setIcon(QIcon(QStringLiteral(":/Res/Icons/open.svg")));
    this->ui->extractAction->setIcon(QIcon(QStringLiteral(":/Res/Icons/extract.svg")));
    this->ui->cancelAction->setIcon(QIcon(QStringLiteral(":/Res/Icons/cancel.svg")));
    // Name used in app.qss to give only this button the accent color
    this->ui->toolBar->widgetForAction(this->ui->extractAction)->setObjectName(QStringLiteral("extractButton"));

    // The name column takes all the remaining width.
    QHeaderView* header = this->ui->entryView->header();
    header->setStretchLastSection(false);
    header->setSectionResizeMode(QHeaderView::Fixed);
    header->setSectionResizeMode(static_cast<int>(NEntryModel::NColumn::NAME), QHeaderView::Stretch);
    header->resizeSection(static_cast<int>(NEntryModel::NColumn::SIZE), SIZE_COLUMN_WIDTH);
    header->resizeSection(static_cast<int>(NEntryModel::NColumn::MODIFIED), MODIFIED_COLUMN_WIDTH);

    this->dropIconAnimation.setDuration(DROP_ICON_MS);
    this->dropIconAnimation.setEasingCurve(QEasingCurve::OutBack);
    this->dropIconAnimation.setStartValue(DROP_ICON_SIZE);
    this->dropIconAnimation.setEndValue(DROP_ICON_SIZE_DRAGGING);
    DrawDropIcon(DROP_ICON_SIZE);
    SetCompact(false);
}

void NMainWindow::SetCompact(bool compact)
{
    this->isCompact = compact;
    const int margin = compact ? PAGE_MARGIN_COMPACT : PAGE_MARGIN;
    this->ui->emptyLayout->setContentsMargins(margin, margin, margin, 0);
    this->ui->listLayout->setContentsMargins(margin, margin, margin, 0);
    this->ui->statusLabel->setContentsMargins(margin, 0, margin, 0);
    this->ui->toolBar->setToolButtonStyle(compact ? Qt::ToolButtonIconOnly : Qt::ToolButtonTextBesideIcon);
    this->ui->entryView->setColumnHidden(static_cast<int>(NEntryModel::NColumn::MODIFIED), compact);
}

void NMainWindow::SetDragging(bool dragging)
{
    // Switches to the [isDragging="true"] look in app.qss. The style must be reapplied after a property changes.
    const std::initializer_list<QWidget*> targets{ this->ui->dropZone, this->ui->entryView };
    for(QWidget* widget : targets)
    {
        widget->setProperty("isDragging", dragging);
        widget->style()->unpolish(widget);
        widget->style()->polish(widget);
    }
    this->dropIconAnimation.setDirection(dragging ? QAbstractAnimation::Forward : QAbstractAnimation::Backward);
    this->dropIconAnimation.start();
}

void NMainWindow::DrawDropIcon(int size)
{
    this->ui->dropIcon->setPixmap(windowIcon().pixmap(QSize(size, size), devicePixelRatio()));
}

void NMainWindow::dragEnterEvent(QDragEnterEvent* event)
{
    if(this->client->GetState() == NJobState::IDLE && !GetDroppedFile(event->mimeData()).isEmpty())
    {
        event->acceptProposedAction();
        SetDragging(true);
    }
}

void NMainWindow::dragLeaveEvent([[maybe_unused]] QDragLeaveEvent* event)
{
    SetDragging(false);
}

void NMainWindow::dropEvent(QDropEvent* event)
{
    event->acceptProposedAction();
    SetDragging(false);
    // Open the file after this event ends, so an error dialog does not freeze the drag source (file manager).
    const QString path = GetDroppedFile(event->mimeData());
    QMetaObject::invokeMethod(
        this, [this, path]
        {
            this->client->OpenArchive(path);
        },
        Qt::QueuedConnection);
}

void NMainWindow::resizeEvent(QResizeEvent* event)
{
    QMainWindow::resizeEvent(event);
    const bool shouldBeCompact = width() < COMPACT_WIDTH;
    if(shouldBeCompact != this->isCompact)
    {
        SetCompact(shouldBeCompact);
    }
}

void NMainWindow::closeEvent(QCloseEvent* event)
{
    QSettings settings(NAppPaths::GetUiSettingsFile(), QSettings::IniFormat);
    settings.setValue(KEY_GEOMETRY, saveGeometry());
    QMainWindow::closeEvent(event);
}

void NMainWindow::OnOpenClicked()
{
    const QStringList suffixes = this->client->GetSuffixes();
    QStringList filters;
    if(!suffixes.isEmpty())
    {
        filters << QStringLiteral("%1 (*.%2)").arg(Text("open.filter"), suffixes.join(QStringLiteral(" *.")));
    }
    filters << QStringLiteral("%1 (*)").arg(Text("open.allFiles"));

    const QString path = QFileDialog::getOpenFileName(this, Text("open.title"), {}, filters.join(QStringLiteral(";;")));
    if(!path.isEmpty())
    {
        this->client->OpenArchive(path);
    }
}

void NMainWindow::OnExtractClicked()
{
    const QString archiveDir = QFileInfo(this->currentArchive).absolutePath();
    const QString targetDir = QFileDialog::getExistingDirectory(this, Text("extract.title"), archiveDir);
    if(!targetDir.isEmpty())
    {
        this->client->Extract(this->currentArchive, targetDir);
    }
}

void NMainWindow::OnStateChanged(NJobState state)
{
    const bool isIdle = state == NJobState::IDLE;
    this->ui->openAction->setEnabled(isIdle);
    this->ui->extractAction->setEnabled(isIdle && !this->currentArchive.isEmpty());
    this->ui->chooseButton->setEnabled(isIdle);
    this->ui->cancelAction->setEnabled(!isIdle);
    this->ui->cancelAction->setVisible(!isIdle);

    switch(state)
    {
    case NJobState::IDLE:
        this->ui->statusLabel->clear();
        break;
    case NJobState::LISTING:
        this->ui->statusLabel->setText(Text("status.opening"));
        break;
    case NJobState::EXTRACTING:
        this->ui->zipperBar->SetProgress(0);
        this->ui->statusLabel->setText(Text("status.extracting"));
        break;
    case NJobState::PACKING:
        this->ui->zipperBar->SetProgress(0);
        this->ui->statusLabel->setText(Text("status.packing"));
        break;
    }
}

void NMainWindow::OnArchiveOpened(const QString& archivePath, const QList<NArchiveEntry>& entries)
{
    this->currentArchive = archivePath;
    this->entryModel->SetEntries(entries);
    this->ui->extractAction->setEnabled(true);
    this->ui->zipperBar->SetProgress(0);

    const QFileInfo file(archivePath);
    this->ui->archiveLabel->setText(file.fileName());
    this->ui->archiveInfoLabel->setText(QStringLiteral("%1 · %2").arg(Text("main.entryCount", entries.size()), QDir::toNativeSeparators(file.absolutePath())));
    this->ui->archiveLabel->setToolTip(QDir::toNativeSeparators(file.absoluteFilePath()));

    this->ui->pages->setCurrentWidget(this->ui->listPage);
    FadeIn(this->ui->listPage);
}

void NMainWindow::OnProgressed(int percent)
{
    this->ui->zipperBar->SetProgress(percent);
}

void NMainWindow::OnExtractFinished(const QString& targetDir)
{
    this->ui->zipperBar->SetProgress(MAX_PERCENT);
    this->ui->statusLabel->setText(Text("status.extracted", QDir::toNativeSeparators(targetDir)));
    if(this->config->canOpenFolderAfterExtract)
    {
        QDesktopServices::openUrl(QUrl::fromLocalFile(targetDir));
    }
}

void NMainWindow::OnJobCanceled()
{
    this->ui->zipperBar->SetProgress(0);
    this->ui->statusLabel->setText(Text("status.canceled"));
}

void NMainWindow::OnPasswordNeeded(const QString& archivePath, bool isWrong)
{
    this->ui->zipperBar->SetProgress(0);
    const QString prompt = Text(isWrong ? "password.wrong" : "password.prompt", QFileInfo(archivePath).fileName());
    QInputDialog dialog(this);
    dialog.setWindowTitle(Text("password.title"));
    dialog.setLabelText(prompt);
    dialog.setTextEchoMode(QLineEdit::Password);
    dialog.setOkButtonText(Text("dialog.ok"));
    dialog.setCancelButtonText(Text("dialog.cancel"));
    if(dialog.exec() == QDialog::Accepted && !dialog.textValue().isEmpty())
    {
        this->client->EnterPassword(dialog.textValue());
    }
}

void NMainWindow::OnFailed(const QString& error)
{
    this->ui->zipperBar->SetProgress(0);
    QMessageBox::warning(this, Text("error.title"), error);
}

}
