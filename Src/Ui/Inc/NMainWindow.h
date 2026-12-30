#pragma once

#include <QMainWindow>
#include <QVariantAnimation>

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
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void closeEvent(QCloseEvent* event) override;

private:
    void SetupLook();              // 아이콘, 열 너비처럼 .ui 에 적을 수 없는 모양
    void SetCompact(bool compact); // 좁은 창용 배치로 바꾼다
    void SetDragging(bool dragging);
    void DrawDropIcon(int size);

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
    QVariantAnimation dropIconAnimation; // 파일을 끌어오면 아이콘이 커진다
    bool isCompact = false;
    QString currentArchive; // 비어 있으면 아직 연 파일이 없다
};

}
