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

// Same colors as the app icon (Res/Icons/app.svg). The fourth value is opacity (0 to 255): lower shows more background.
constexpr QColor TAPE_TOP_COLOR{ 0xCD, 0xEC, 0xFE, 200 };
constexpr QColor TAPE_BOTTOM_COLOR{ 0x93, 0xD2, 0xF9, 180 };
constexpr QColor INSIDE_COLOR{ 0x5C, 0xAF, 0xE6, 130 };
constexpr QColor TOOTH_COLOR{ 0xFF, 0xFF, 0xFF };
constexpr QColor TOOTH_LINE_COLOR{ 0x86, 0xC4, 0xEC };
constexpr QColor METAL_TOP_COLOR{ 0xF1, 0xF4, 0xF7 };
constexpr QColor METAL_BOTTOM_COLOR{ 0xD3, 0xDA, 0xE1 };
constexpr QColor METAL_LINE_COLOR{ 0xA9, 0xB8, 0xC6 };

constexpr qreal TOOTH_PITCH = 11.0; // distance between teeth in a row; the lower row is shifted by half of it
constexpr qreal TOOTH_WIDTH = 5.0;
constexpr qreal TOOTH_HEIGHT = 9.0;
constexpr qreal TOOTH_RADIUS = 1.5;
constexpr qreal TOOTH_OVERLAP = 2.5; // how far closed teeth reach past the center line to interlock
constexpr qreal MAX_HALF_GAP = 7.0;  // distance from the center line where fully open
constexpr qreal RAMP_LENGTH = 72.0;  // length of the part that spreads open behind the slider
constexpr qreal RAMP_STEP = 4.0;     // distance between points on the opening curve
constexpr qreal SLIDER_LEFT = 20.0;  // space left of the slider when closed
constexpr qreal SLIDER_RIGHT = 44.0; // space right of the slider when open, enough to show the pull tab

// How far the zipper is open at x. Grows smoothly to the left of the slider.
qreal GetHalfGap(qreal x, qreal sliderX)
{
    const qreal ratio = qBound(0.0, (sliderX - x) / RAMP_LENGTH, 1.0);
    const qreal smoothRatio = ratio * ratio * (3.0 - 2.0 * ratio);
    return smoothRatio * MAX_HALF_GAP;
}

// The slider. (0, 0) is where the zipper starts to open, and the pull tab extends to the right.
void DrawSlider(QPainter& painter)
{
    QLinearGradient metal(0.0, -10.0, 0.0, 10.0);
    metal.setColorAt(0.0, METAL_TOP_COLOR);
    metal.setColorAt(1.0, METAL_BOTTOM_COLOR);
    painter.setBrush(metal);
    painter.setPen(QPen(METAL_LINE_COLOR, 1.0));

    // Body, wider on the left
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

    // Pull tab with a hole at the end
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
    // Without a start value, the animation continues from the current position.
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

    // 1. The open part that shows the inside: build the upper and lower curves together, from the slider to the left edge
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

    // 2. Teeth: the lower row is shifted by half a step to fit between the upper teeth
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

    // 3. Slider
    painter.translate(sliderX, centerY);
    DrawSlider(painter);
}

}
