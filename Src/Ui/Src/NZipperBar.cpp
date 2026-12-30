#include "NZipperBar.h"

#include <QPainter>
#include <QPainterPath>
#include <QPropertyAnimation>

namespace NoAdZip
{

namespace
{

constexpr int MAX_PERCENT = 100;
constexpr int ANIMATION_MS = 350;

// 앱 아이콘(Res/Icons/app.svg)과 같은 색. 네 번째 값은 불투명도(0 ~ 255)라서 낮추면 뒤 배경이 더 비친다.
constexpr QColor TAPE_TOP_COLOR{ 0xCD, 0xEC, 0xFE, 200 };
constexpr QColor TAPE_BOTTOM_COLOR{ 0x93, 0xD2, 0xF9, 180 };
constexpr QColor INSIDE_COLOR{ 0x5C, 0xAF, 0xE6, 130 };
constexpr QColor TOOTH_COLOR{ 0xFF, 0xFF, 0xFF };
constexpr QColor TOOTH_LINE_COLOR{ 0x86, 0xC4, 0xEC };
constexpr QColor METAL_TOP_COLOR{ 0xF1, 0xF4, 0xF7 };
constexpr QColor METAL_BOTTOM_COLOR{ 0xD3, 0xDA, 0xE1 };
constexpr QColor METAL_LINE_COLOR{ 0xA9, 0xB8, 0xC6 };

constexpr qreal TOOTH_PITCH = 11.0; // 같은 줄의 이빨 사이 간격. 아랫줄은 반 칸 어긋난다
constexpr qreal TOOTH_WIDTH = 5.0;
constexpr qreal TOOTH_HEIGHT = 9.0;
constexpr qreal TOOTH_RADIUS = 1.5;
constexpr qreal TOOTH_OVERLAP = 2.5; // 닫혔을 때 가운데 선을 넘어 맞물리는 길이
constexpr qreal MAX_HALF_GAP = 7.0;  // 다 열린 곳에서 가운데 선부터 벌어진 거리
constexpr qreal RAMP_LENGTH = 72.0;  // 손잡이 뒤로 벌어지는 구간
constexpr qreal RAMP_STEP = 4.0;     // 벌어지는 곡선을 그리는 점 간격
constexpr qreal SLIDER_LEFT = 20.0;  // 다 닫혔을 때 손잡이의 왼쪽 여백
constexpr qreal SLIDER_RIGHT = 44.0; // 다 열렸을 때 손잡이의 오른쪽 여백 (고리까지 보이게)

// x 위치에서 지퍼가 벌어진 거리. 손잡이에서 왼쪽으로 멀어질수록 부드럽게 커진다.
qreal GetHalfGap(qreal x, qreal sliderX)
{
    const qreal ratio = qBound(0.0, (sliderX - x) / RAMP_LENGTH, 1.0);
    const qreal smoothRatio = ratio * ratio * (3.0 - 2.0 * ratio);
    return smoothRatio * MAX_HALF_GAP;
}

// 손잡이. (0, 0)은 지퍼가 벌어지기 시작하는 곳이고 고리는 오른쪽으로 뻗는다.
void DrawSlider(QPainter& painter)
{
    QLinearGradient metal(0.0, -10.0, 0.0, 10.0);
    metal.setColorAt(0.0, METAL_TOP_COLOR);
    metal.setColorAt(1.0, METAL_BOTTOM_COLOR);
    painter.setBrush(metal);
    painter.setPen(QPen(METAL_LINE_COLOR, 1.0));

    // 왼쪽이 넓은 몸통
    QPainterPath body;
    body.moveTo(-3.0, -10.0);
    body.lineTo(10.0, -7.5);
    body.quadTo(13.0, -7.0, 13.0, -4.0);
    body.lineTo(13.0, 4.0);
    body.quadTo(13.0, 7.0, 10.0, 7.5);
    body.lineTo(-3.0, 10.0);
    body.quadTo(-7.0, 10.5, -7.0, 6.5);
    body.lineTo(-7.0, -6.5);
    body.quadTo(-7.0, -10.5, -3.0, -10.0);
    painter.drawPath(body);

    // 끝에 구멍이 있는 고리
    painter.drawRoundedRect(QRectF(5.0, -5.0, 30.0, 10.0), 5.0, 5.0);
    painter.setBrush(TOOTH_COLOR);
    painter.drawEllipse(QPointF(29.0, 0.0), 2.5, 2.5);
}

}

NZipperBar::NZipperBar(QWidget* parent)
    : QWidget(parent)
    , animation(new QPropertyAnimation(this, "openRatio", this))
{
    this->animation->setDuration(ANIMATION_MS);
    this->animation->setEasingCurve(QEasingCurve::OutCubic);
}

void NZipperBar::SetProgress(int percent)
{
    // 시작 값을 정하지 않으면 지금 위치에서 이어서 움직인다.
    this->animation->stop();
    this->animation->setEndValue(static_cast<qreal>(percent) / MAX_PERCENT);
    this->animation->start();
}

qreal NZipperBar::GetOpenRatio() const
{
    return this->openRatio;
}

void NZipperBar::SetOpenRatio(qreal ratio)
{
    this->openRatio = ratio;
    update();
}

void NZipperBar::paintEvent([[maybe_unused]] QPaintEvent* event)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);

    QLinearGradient tape(0.0, 0.0, 0.0, height());
    tape.setColorAt(0.0, TAPE_TOP_COLOR);
    tape.setColorAt(1.0, TAPE_BOTTOM_COLOR);
    painter.fillRect(rect(), tape);

    const qreal centerY = height() / 2.0;
    const qreal sliderX = SLIDER_LEFT + (width() - SLIDER_LEFT - SLIDER_RIGHT) * this->openRatio;

    // 1. 열려서 안쪽이 보이는 부분: 손잡이에서 왼쪽 끝까지 위아래 곡선을 함께 만든다
    QPolygonF upperEdge;
    QPolygonF lowerEdge;
    for(qreal x = sliderX; x > sliderX - RAMP_LENGTH - RAMP_STEP; x -= RAMP_STEP)
    {
        const qreal halfGap = GetHalfGap(x, sliderX);
        upperEdge.prepend({ x, centerY - halfGap });
        lowerEdge.append({ x, centerY + halfGap });
    }
    upperEdge.prepend({ qMin(0.0, upperEdge.first().x()), upperEdge.first().y() });
    lowerEdge.append({ qMin(0.0, lowerEdge.last().x()), lowerEdge.last().y() });
    painter.setBrush(INSIDE_COLOR);
    painter.drawPolygon(upperEdge + lowerEdge);

    // 2. 이빨: 아랫줄을 반 칸 밀어서 윗줄 사이사이에 끼운다
    painter.setBrush(TOOTH_COLOR);
    painter.setPen(QPen(TOOTH_LINE_COLOR, 1.0));
    for(qreal x = 0.0; x < width(); x += TOOTH_PITCH)
    {
        const qreal upperGap = GetHalfGap(x + TOOTH_WIDTH / 2, sliderX);
        const qreal upperY = centerY - upperGap + TOOTH_OVERLAP - TOOTH_HEIGHT;
        painter.drawRoundedRect(QRectF(x, upperY, TOOTH_WIDTH, TOOTH_HEIGHT), TOOTH_RADIUS, TOOTH_RADIUS);

        const qreal lowerX = x + TOOTH_PITCH / 2;
        const qreal lowerGap = GetHalfGap(lowerX + TOOTH_WIDTH / 2, sliderX);
        const qreal lowerY = centerY + lowerGap - TOOTH_OVERLAP;
        painter.drawRoundedRect(QRectF(lowerX, lowerY, TOOTH_WIDTH, TOOTH_HEIGHT), TOOTH_RADIUS, TOOTH_RADIUS);
    }

    // 3. 손잡이
    painter.translate(sliderX, centerY);
    DrawSlider(painter);
}

}
