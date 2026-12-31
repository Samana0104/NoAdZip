#pragma once

#include <QObject>

#include "NAppConfig.h"

namespace NoAdZip
{

class NArchiveClient;
class NMainWindow;

// Where the app is put together: prepares settings, the string table, and NArchiveClient, then shows the main window.
class NApplication final : public QObject
{
    Q_OBJECT
public:
    explicit NApplication(QObject* parent = nullptr);
    ~NApplication() override;

    [[nodiscard]] bool Initialize();

private:
    void ApplyStyle();

    NAppConfig appConfig;
    NArchiveClient* archiveClient = nullptr;
    std::unique_ptr<NMainWindow> mainWindow; // destroyed before archiveClient, which is a child object
};

}
