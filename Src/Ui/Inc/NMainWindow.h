#pragma once

#include <QMainWindow>

#include "NArchiveHub.h"

namespace Ui
{
class NMainWindow;
}

namespace NoAdZip
{

struct NAppConfig;
class NEntryModel;

// 메인 창. 모양은 Design/NMainWindow.ui 에 있고 여기서는 동작만 붙인다.
class NMainWindow final : public QMainWindow
{
    Q_OBJECT
public:
    NMainWindow(NArchiveHub* hub, const NAppConfig* config, QWidget* parent = nullptr);
    ~NMainWindow() override;

protected:
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void OnOpenClicked();
    void OnExtractClicked();
    void OnStateChanged(NJobState state);
    void OnArchiveOpened(const QString& archivePath, const QList<NArchiveEntry>& entries);
    void OnExtractProgressed(int percent);
    void OnExtractFinished(const QString& targetDir);
    void OnExtractCanceled();
    void OnFailed(const QString& error);

    std::unique_ptr<Ui::NMainWindow> ui;
    NArchiveHub* hub;
    const NAppConfig* config;
    NEntryModel* entryModel;
    QString currentArchive; // 비어 있으면 아직 연 파일이 없다
};

}
