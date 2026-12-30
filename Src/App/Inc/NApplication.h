#pragma once

#include <QObject>

#include "NAppConfig.h"

namespace NoAdZip
{

class NArchiveHub;
class NMainWindow;

// Where the app is put together: prepares settings, the string table, and NArchiveHub, then shows the main window.
class NApplication final : public QObject
{
    Q_OBJECT
public:
    explicit NApplication(QObject* parent = nullptr);
    ~NApplication() override;

    [[nodiscard]] bool Initialize();

private:
    void ApplyStyle();
    void RegisterBackends();

    NAppConfig appConfig;
    NArchiveHub* archiveHub = nullptr;
    std::unique_ptr<NMainWindow> mainWindow; // destroyed before archiveHub, which is a child object
};

}
