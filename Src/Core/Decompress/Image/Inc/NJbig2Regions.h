#pragma once

#include "NBitPicture.h"
#include "NMqDecoder.h"

namespace NoAdZip
{

// A point whose color helps to guess the next one. The file can choose some of them.
struct NJbig2Place
{
    qint32 x = 0;
    qint32 y = 0;
};

// The two ways in which JBIG2 stores the points of a picture with the arithmetic decoder
class NJbig2Regions final
{
public:
    using NContexts = std::vector<NMqDecoder::NContext>;
    using NPlaces = std::array<NJbig2Place, 4>;

    static constexpr size_t POINT_CONTEXTS = 1 << 16;
    static constexpr size_t CHANGE_CONTEXTS = 1 << 13;

    struct NPoints
    {
        quint32 width = 0;
        quint32 height = 0;
        unsigned layout = 0;               // which points around the next one count
        bool canRepeat = false;            // rows that are like the one above have a mark
        NPlaces places{};                  // the first layout has 4, the others 1
        const NBitPicture* skip = nullptr; // points that are not stored
    };
    struct NChanges
    {
        quint32 width = 0;
        quint32 height = 0;
        unsigned layout = 0;
        bool canRepeat = false;
        NPlaces places{}; // the first layout has 2, the other none
        const NBitPicture* original = nullptr;
        qint64 moveX = 0;
        qint64 moveY = 0;
    };

    NJbig2Regions() = delete;

    [[nodiscard]] static NBitPicture ReadPoints(NMqDecoder& decoder, NContexts& contexts, const NPoints& settings);
    // A picture that is almost like another one
    [[nodiscard]] static NBitPicture ReadChanges(NMqDecoder& decoder, NContexts& contexts, const NChanges& settings);
};

}
