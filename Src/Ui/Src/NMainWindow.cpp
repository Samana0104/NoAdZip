#include "NMainWindow.h"
#include "ui_NMainWindow.h"

#include <QCloseEvent>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QGraphicsOpacityEffect>
#include <QHeaderView>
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
constexpr int COMPACT_WIDTH = 600; // 창이 이보다 좁으면 좁은 창용 배치
constexpr int PAGE_MARGIN = 24;
constexpr int PAGE_MARGIN_COMPACT = 12;
constexpr int SIZE_COLUMN_WIDTH = 110;
constexpr int MODIFIED_COLUMN_WIDTH = 190;
constexpr int DROP_ICON_SIZE = 88;
constexpr int DROP_ICON_SIZE_DRAGGING = 112;
constexpr int DROP_ICON_MS = 180;
constexpr int FADE_MS = 220;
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

// 위젯을 투명한 상태에서 서서히 나타나게 한다.
void FadeIn(QWidget* widget)
{
    QGraphicsOpacityEffect* effect = new QGraphicsOpacityEffect(widget);
    effect->setOpacity(0.0);
    widget->setGraphicsEffect(effect); // 이전 효과가 있으면 여기서 지워진다

    QPropertyAnimation* animation = new QPropertyAnimation(effect, "opacity", effect);
    animation->setDuration(FADE_MS);
    animation->setStartValue(0.0);
    animation->setEndValue(1.0);
    // 효과가 남아 있으면 스크롤이 느려지므로 끝나면 뗀다.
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

NMainWindow::NMainWindow(NArchiveHub* hub, const NAppConfig* config, QWidget* parent)
    : QMainWindow(parent)
    , ui(std::make_unique<Ui::NMainWindow>())
    , hub(hub)
    , config(config)
    , entryModel(new NEntryModel(this))
{
    this->ui->setupUi(this);
    this->ui->entryView->setModel(this->entryModel);
    SetupLook();

    connect(this->ui->openAction, &QAction::triggered, this, &NMainWindow::OnOpenClicked);
    connect(this->ui->chooseButton, &QPushButton::clicked, this, &NMainWindow::OnOpenClicked);
    connect(this->ui->extractAction, &QAction::triggered, this, &NMainWindow::OnExtractClicked);
    connect(this->ui->cancelAction, &QAction::triggered, hub, &NArchiveHub::Cancel);

    connect(&this->dropIconAnimation, &QVariantAnimation::valueChanged, this, [this](const QVariant& size)
            {
                DrawDropIcon(size.toInt());
            });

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

void NMainWindow::SetupLook()
{
    this->ui->openAction->setIcon(QIcon(QStringLiteral(":/Res/Icons/open.svg")));
    this->ui->extractAction->setIcon(QIcon(QStringLiteral(":/Res/Icons/extract.svg")));
    this->ui->cancelAction->setIcon(QIcon(QStringLiteral(":/Res/Icons/cancel.svg")));
    // app.qss 에서 이 버튼만 강조색으로 칠하기 위한 이름
    this->ui->toolBar->widgetForAction(this->ui->extractAction)->setObjectName(QStringLiteral("extractButton"));

    // 이름 열이 남는 너비를 모두 쓴다.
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
    // app.qss 의 [isDragging="true"] 모양으로 바꾼다. 속성을 바꾼 뒤에는 스타일을 다시 입혀야 한다.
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
    if(this->hub->GetState() == NJobState::IDLE && !GetDroppedFile(event->mimeData()).isEmpty())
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
    // 오류 창이 떠도 끌어온 쪽(탐색기)이 멈추지 않게 이벤트를 끝낸 뒤에 연다.
    const QString path = GetDroppedFile(event->mimeData());
    QMetaObject::invokeMethod(
        this, [this, path]
        {
            this->hub->OpenArchive(path);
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
    this->ui->chooseButton->setEnabled(isIdle);
    this->ui->cancelAction->setEnabled(state == NJobState::EXTRACTING);
    this->ui->cancelAction->setVisible(state == NJobState::EXTRACTING);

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

void NMainWindow::OnExtractProgressed(int percent)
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

void NMainWindow::OnExtractCanceled()
{
    this->ui->zipperBar->SetProgress(0);
    this->ui->statusLabel->setText(Text("status.canceled"));
}

void NMainWindow::OnFailed(const QString& error)
{
    this->ui->zipperBar->SetProgress(0);
    QMessageBox::warning(this, Text("error.title"), error);
}

}
