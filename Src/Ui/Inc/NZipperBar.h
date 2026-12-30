#pragma once

#include <QWidget>

class QPropertyAnimation;

namespace NoAdZip
{

// 지퍼 모양의 진행 막대. 진행률만큼 손잡이가 오른쪽으로 가면서 지퍼가 열린다.
// 바깥에서는 SetProgress 만 부르면 된다. 움직임은 openRatio 를 조금씩 바꿔 가며 다시 그려서 만든다.
class NZipperBar final : public QWidget
{
    Q_OBJECT
    Q_PROPERTY(qreal openRatio READ GetOpenRatio WRITE SetOpenRatio)

public:
    explicit NZipperBar(QWidget* parent = nullptr);

    void SetProgress(int percent); // 0: 닫힘, 100: 다 열림

    [[nodiscard]] qreal GetOpenRatio() const;
    void SetOpenRatio(qreal ratio); // 애니메이션이 부른다

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QPropertyAnimation* animation;
    qreal openRatio = 0.0; // 지금 화면에 그려진 정도 (0 ~ 1)
};

}
