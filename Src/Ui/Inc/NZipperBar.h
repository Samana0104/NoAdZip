#pragma once

#include <QWidget>

class QPropertyAnimation;

namespace NoAdZip
{

// Progress bar drawn as a zipper. The slider moves right with the progress and opens the zipper.
// Callers only need SetProgress. The motion comes from changing openRatio little by little and repainting.
class NZipperBar final : public QWidget
{
    Q_OBJECT
    Q_PROPERTY(qreal openRatio READ GetOpenRatio WRITE SetOpenRatio)

public:
    explicit NZipperBar(QWidget* parent = nullptr);

    void SetProgress(int percent); // 0: closed, 100: fully open

    [[nodiscard]] qreal GetOpenRatio() const;
    void SetOpenRatio(qreal ratio); // called by the animation

protected:
    void paintEvent(QPaintEvent* event) override;

private:
    QPropertyAnimation* animation;
    qreal openRatio = 0.0; // how far the zipper is currently drawn open (0 to 1)
};

}
