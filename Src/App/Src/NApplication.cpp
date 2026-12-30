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

    // 문자열 표는 화면보다 먼저 준비한다.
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

    // 탐색기의 "연결 프로그램"으로 실행하면 파일 경로가 인자로 온다.
    const QStringList arguments = QCoreApplication::arguments();
    if(arguments.size() > 1)
    {
        this->archiveHub->OpenArchive(arguments.at(1));
    }
    return true;
}

void NApplication::ApplyStyle()
{
    // OS 마다 다른 기본 모양 대신 Fusion 위에 app.qss 를 입혀 어디서나 똑같이 보이게 한다.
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
    // TODO: 압축 라이브러리를 정하면 NArchiveBackend 구현을 여기서 등록한다.
    //   this->archiveHub->AddBackend(std::make_unique<NZipBackend>());
}

}
