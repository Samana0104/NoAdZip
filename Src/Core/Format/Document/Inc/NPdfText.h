#pragma once

#include <QPointF>

#include "NPdfFont.h"

namespace NoAdZip
{

// Moves, turns, and scales places on a page.
struct NPdfMatrix
{
    double xToX = 1;
    double xToY = 0;
    double yToX = 0;
    double yToY = 1;
    double moveX = 0;
    double moveY = 0;

    // Takes the first 6 numbers, or changes nothing if there are not enough.
    [[nodiscard]] static NPdfMatrix FromValues(std::span<const NPdfValue> values);
    // First this one, then the other one
    [[nodiscard]] NPdfMatrix operator*(const NPdfMatrix& next) const;
    [[nodiscard]] QPointF Map(QPointF point) const;
};

// Collects the texts of the pages of a PDF file. A page only says where to draw which letters, so lines and words come from their places.
class NPdfText final
{
public:
    explicit NPdfText(NPdfFilePtr file);

    // page: the map of the page. resources: its fonts, which can come from a group of pages
    [[nodiscard]] QString Read(const NPdfValue& page, const NPdfValue& resources);

private:
    using NFontPtr = std::shared_ptr<const NPdfFont>;
    struct NState
    {
        NPdfMatrix place;
        NFontPtr font;
        double size = 1;
        double letterGap = 0;
        double wordGap = 0;
        double scale = 1;
        double leading = 0;
        double rise = 0;
    };

    void Run(const QByteArray& program, const NPdfValue& resources, int depth);
    void RunText(QByteArrayView word, std::span<const NPdfValue> values, const NPdfValue& resources);
    void RunForm(const NPdfObject& form, const NPdfValue& resources, int depth);
    void RunNotes(const NPdfValue& page);
    void Show(const QByteArray& bytes);
    void MoveLine(double x, double y);
    void AddPiece(const QString& piece, double width);
    [[nodiscard]] NFontPtr GetFont(const NPdfValue& name, const NPdfValue& resources);

    NPdfFilePtr file;
    QHash<quint32, NFontPtr> fonts; // by the number of the object
    NState state;
    std::vector<NState> states;
    NPdfMatrix line;   // the start of the line
    NPdfMatrix cursor; // the next letter
    QString text;
    QString lastPiece;
    QPointF lastStart;
    QPointF lastEnd;
    int formCount = 0;
};

}
