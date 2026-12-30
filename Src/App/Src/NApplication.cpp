#include "NApplication.h"

#include <QApplication>
#include <QDebug>
#include <QFile>
#include <QIcon>
#include <QStyleHints>

#include "NAppPaths.h"
#include "NArchiveHub.h"
#include "NCsvTranslator.h"
#include "NDataManager.h"
#include "NDefine.h"
#include "NMainWindow.h"

namespace NoAdZip
{

NApplication::NApplication(QObject* parent)
    : QObject(parent)
{
}

NApplication::~NApplication() = default;

bool NApplication::Initialize()
{
    const QString configFile = NAppPaths::GetConfigFile();
    this->appConfig = NAppConfig::Load(configFile);
    if(!QFile::exists(configFile) && !this->appConfig.Save(configFile))
    {
        qWarning().noquote() << "cannot save" << configFile;
    }

    // The string table must be ready before any UI.
    NDataManager& data = NDataManager::GetInstance();
    const NLoadResult loaded = data.LoadLocales(QStringLiteral(":/Res/Locale"));
    if(!loaded.isOk)
    {
        qCritical().noquote() << "string table:" << loaded.error;
        return false;
    }
    data.SetFallbackLanguage(QStringLiteral("ko-kr"));
    data.SetLanguage(this->appConfig.language);
    QCoreApplication::installTranslator(new NCsvTranslator(this));

    this->archiveHub = new NArchiveHub(this);
    RegisterBackends();

    ApplyStyle();
    this->mainWindow = std::make_unique<NMainWindow>(this->archiveHub, &this->appConfig);
    this->mainWindow->show();

    // "Open with" in the file manager passes the file path as an argument.
    const QStringList arguments = QCoreApplication::arguments();
    if(arguments.size() > 1)
    {
        this->archiveHub->OpenArchive(arguments.at(1));
    }
    return true;
}

void NApplication::ApplyStyle()
{
    // Use app.qss on top of Fusion instead of the native style, so the app looks the same on every OS.
    QApplication::setStyle(QStringLiteral("Fusion"));
    QGuiApplication::styleHints()->setColorScheme(Qt::ColorScheme::Light);
    QApplication::setWindowIcon(QIcon(APP_ICON));

    QFile styleFile(APP_STYLE);
    if(styleFile.open(QIODevice::ReadOnly))
    {
        qApp->setStyleSheet(QString::fromUtf8(styleFile.readAll()));
    }
}

void NApplication::RegisterBackends()
{
    // TODO: Register NArchiveBackend implementations here once the archive library is chosen.
    //   this->archiveHub->AddBackend(std::make_unique<NZipBackend>());
}

}
