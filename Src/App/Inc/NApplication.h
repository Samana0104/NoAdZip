#pragma once

#include <QObject>

#include "NAppConfig.h"

namespace NoAdZip
{

class NArchiveHub;
class NMainWindow;

// 앱 전체의 조립 지점. 설정, 문자열 표, NArchiveHub 를 준비하고 메인 창을 띄운다.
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
    std::unique_ptr<NMainWindow> mainWindow; // 자식 객체인 archiveHub 보다 먼저 사라진다
};

}
