#pragma once

#include "NPdfValue.h"

namespace NoAdZip
{

// The data of a stream in a PDF file
struct NPdfData
{
    QByteArray bytes;
    // Streams with pictures can end with a filter that is a picture format by itself. Empty if everything is unpacked.
    QByteArray filter;
    NPdfValue settings; // of that filter
};

// Undoes the filters of the streams in PDF files.
class NPdfFilters final
{
public:
    NPdfFilters() = delete;

    // filters, settings: one value or a list of them, without links. Keeps what can be unpacked of damaged data.
    [[nodiscard]] static NPdfData Unpack(QByteArray data, const NPdfValue& filters, const NPdfValue& settings);

private:
    [[nodiscard]] static QByteArray UnpackDeflate(const QByteArray& data);
    [[nodiscard]] static QByteArray UnpackLzw(const QByteArray& data, bool isEarly);
    [[nodiscard]] static QByteArray UnpackHex(const QByteArray& data);
    [[nodiscard]] static QByteArray UnpackBase85(const QByteArray& data);
    [[nodiscard]] static QByteArray UnpackRuns(const QByteArray& data);
    // Undoes the differences between the bytes of a picture or a table.
    [[nodiscard]] static QByteArray UndoPredictor(const QByteArray& data, const NPdfValue& settings);
};

}
