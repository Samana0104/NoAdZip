#pragma once

#include <QMainWindow>
#include <QVariantAnimation>

#include "NArchiveClient.h"

namespace Ui
{
class NMainWindow;
}

namespace NoAdZip
{

struct NAppConfig;
class NEntryModel;

// Main window. The layout is in Design/NMainWindow.ui; this class only adds behavior.
class NMainWindow final : public QMainWindow
{
    Q_OBJECT
public:
    NMainWindow(NArchiveClient* client, const NAppConfig* config, QWidget* parent = nullptr);
    ~NMainWindow() override;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void SetupLook();              // looks that cannot be set in the .ui file, such as icons and column widths
    void SetCompact(bool compact); // switches to the layout for narrow windows
    void SetDragging(bool dragging);
    void DrawDropIcon(int size);

    void OnOpenClicked();
    void OnExtractClicked();
    void OnStateChanged(NJobState state);
    void OnArchiveOpened(const QString& archivePath, const QList<NArchiveEntry>& entries);
    void OnProgressed(int percent);
    void OnExtractFinished(const QString& targetDir);
    void OnJobCanceled();
    void OnPasswordNeeded(const QString& archivePath, bool isWrong);
    void OnFailed(const QString& error);

    std::unique_ptr<Ui::NMainWindow> ui;
    NArchiveClient* client;
    const NAppConfig* config;
    NEntryModel* entryModel;
    QVariantAnimation dropIconAnimation; // the icon grows while a file is dragged over the window
    bool isCompact = false;
    QString currentArchive; // empty until an archive is opened
};

}
