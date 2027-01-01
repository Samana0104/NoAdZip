#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The tables for voices in Opus. Most of them say how likely the values are, as NOpusCoder needs it.
class NVoiceTables final
{
public:
    // The curve of the tones in a voice, as lines at their places
    struct NLines
    {
        size_t order;
        qint32 step;
        std::span<const quint8> books; // one for each of two kinds of sound
        std::span<const quint8> lines; // of all books, behind each other
        std::span<const qint16> weights;
        std::span<const quint8> parts; // what two lines use of the next two tables
        std::span<const quint8> steps;
        std::span<const quint8> links;     // how much of the step of the next line counts
        std::span<const qint16> distances; // the least ones between two lines
    };

    static constexpr unsigned POWER = 8; // All values have places out of 2 to the power of this.

    NVoiceTables() = delete;

    // Which frames of a packet have a worse copy of the packet before, for two and three frames
    static constexpr std::array<quint8, 3> TWO_COPIES{ 203, 150, 0 };
    static constexpr std::array<quint8, 7> THREE_COPIES{ 215, 195, 166, 125, 110, 82, 0 };
    // The kind of a frame, with a voice and without
    static constexpr std::array<quint8, 4> KINDS{ 232, 158, 10, 0 };
    static constexpr std::array<quint8, 2> QUIET_KINDS{ 230, 0 };
    // The loudness, for each kind of sound
    static constexpr std::array<std::array<quint8, 8>, 3> GAINS{ { { 224, 112, 44, 15, 3, 2, 1, 0 }, { 254, 237, 192, 132, 70, 23, 4, 0 }, { 255, 252, 226, 155, 61, 11, 2, 0 } } };
    static constexpr std::array<quint8, 41> GAIN_STEPS{ 250, 245, 234, 203, 71, 50, 42, 38, 35, 33, 31, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 };
    // Numbers that all have the same chance
    static constexpr std::array<quint8, 3> THREE{ 171, 85, 0 };
    static constexpr std::array<quint8, 4> FOUR{ 192, 128, 64, 0 };
    static constexpr std::array<quint8, 5> FIVE{ 205, 154, 102, 51, 0 };
    static constexpr std::array<quint8, 6> SIX{ 213, 171, 128, 85, 43, 0 };
    static constexpr std::array<quint8, 8> EIGHT{ 224, 192, 160, 128, 96, 64, 32, 0 };
    // How far the first half of a frame is from the frame before
    static constexpr std::array<quint8, 5> BLEND{ 243, 221, 192, 181, 0 };
    // The rest of a large step
    static constexpr std::array<quint8, 7> FAR_LINES{ 100, 40, 16, 7, 3, 1, 0 };
    // The distance between two waves of a voice
    static constexpr std::array<quint8, 32> LAGS{ 253, 250, 244, 233, 212, 182, 150, 131, 120, 110, 98, 85, 72, 60, 49, 40, 32, 25, 19, 15, 13, 11, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 };
    static constexpr std::array<quint8, 21> LAG_STEPS{ 210, 208, 206, 203, 199, 193, 183, 168, 142, 104, 74, 52, 37, 27, 20, 14, 10, 6, 4, 2, 0 };
    // How the distance changes in a frame, for low and high rates, and for frames of half the size
    static constexpr std::array<quint8, 11> LOW_CURVES{ 188, 176, 155, 138, 119, 97, 67, 43, 26, 10, 0 };
    static constexpr std::array<quint8, 3> LOW_SHORT_CURVES{ 113, 63, 0 };
    static constexpr std::array<quint8, 34> HIGH_CURVES{ 223, 201, 183, 167, 152, 138, 124, 111, 98, 88, 79, 70, 62, 56, 50, 44, 39, 35, 31, 27, 24, 21, 18, 16, 14, 12, 10, 8, 6, 4, 3, 2, 1, 0 };
    static constexpr std::array<quint8, 12> HIGH_SHORT_CURVES{ 165, 119, 80, 61, 47, 35, 27, 20, 14, 9, 4, 0 };
    // The steps of the parts of a frame for each curve
    static constexpr std::array<std::array<qint8, 11>, 4> LOW_CURVE_STEPS{ { { 0, 2, -1, -1, -1, 0, 0, 1, 1, 0, 1 }, { 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0 }, { 0, 0, 1, 0, 0, 0, 1, 0, 0, 0, 0 }, { 0, -1, 2, 1, 0, 1, 1, 0, 0, -1, -1 } } };
    static constexpr std::array<std::array<qint8, 3>, 2> LOW_SHORT_CURVE_STEPS{ { { 0, 1, 0 }, { 0, 0, 1 } } };
    static constexpr std::array<std::array<qint8, 34>, 4> HIGH_CURVE_STEPS{ { { 0, 0, 1, -1, 0, 1, -1, 0, -1, 1, -2, 2, -2, -2, 2, -3, 2, 3, -3, -4, 3, -4, 4, 4, -5, 5, -6, -5, 6, -7, 6, 5, 8, -9 }, { 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, -1, 1, 0, 0, 1, -1, 0, 1, -1, -1, 1, -1, 2, 1, -1, 2, -2, -2, 2, -2, 2, 2, 3, -3 }, { 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 1, -1, 1, 0, 0, 2, 1, -1, 2, -1, -1, 2, -1, 2, 2, -1, 3, -2, -2, -2, 3 }, { 0, 1, 0, 0, 1, 0, 1, -1, 2, -1, 2, -1, 2, 3, -2, 3, -2, -2, 4, 4, -3, 5, -3, -4, 6, -4, 6, 5, -5, 8, -6, -5, -7, 9 } } };
    static constexpr std::array<std::array<qint8, 12>, 2> HIGH_SHORT_CURVE_STEPS{ { { 0, 0, 1, -1, 1, -1, 2, -2, 2, -2, 3, -3 }, { 0, 1, 0, 1, -1, 2, -1, 2, -2, 3, -2, 3 } } };
    // How a wave comes from the one before: one of three books, and the filter in it
    static constexpr std::array<quint8, 3> ECHO_KINDS{ 179, 99, 0 };
    static constexpr std::array<quint8, 8> ECHOES_0{ 71, 56, 43, 30, 21, 12, 6, 0 };
    static constexpr std::array<quint8, 16> ECHOES_1{ 199, 165, 144, 124, 109, 96, 84, 71, 61, 51, 42, 32, 23, 15, 8, 0 };
    static constexpr std::array<quint8, 32> ECHOES_2{ 241, 225, 211, 199, 187, 175, 164, 153, 142, 132, 123, 114, 105, 96, 88, 80, 72, 64, 57, 50, 44, 38, 33, 29, 24, 20, 16, 12, 9, 5, 2, 0 };
    static constexpr std::array<std::array<qint8, 5>, 8> ECHO_FILTERS_0{ { { 4, 6, 24, 7, 5 }, { 0, 0, 2, 0, 0 }, { 12, 28, 41, 13, -4 }, { -9, 15, 42, 25, 14 }, { 1, -2, 62, 41, -9 }, { -10, 37, 65, -4, 3 }, { -6, 4, 66, 7, -8 }, { 16, 14, 38, -3, 33 } } };
    static constexpr std::array<std::array<qint8, 5>, 16> ECHO_FILTERS_1{ { { 13, 22, 39, 23, 12 }, { -1, 36, 64, 27, -6 }, { -7, 10, 55, 43, 17 }, { 1, 1, 8, 1, 1 }, { 6, -11, 74, 53, -9 }, { -12, 55, 76, -12, 8 }, { -3, 3, 93, 27, -4 }, { 26, 39, 59, 3, -8 }, { 2, 0, 77, 11, 9 }, { -8, 22, 44, -6, 7 }, { 40, 9, 26, 3, 9 }, { -7, 20, 101, -7, 4 }, { 3, -8, 42, 26, 0 }, { -15, 33, 68, 2, 23 }, { -2, 55, 46, -2, 15 }, { 3, -1, 21, 16, 41 } } };
    static constexpr std::array<std::array<qint8, 5>, 32> ECHO_FILTERS_2{ { { -6, 27, 61, 39, 5 }, { -11, 42, 88, 4, 1 }, { -2, 60, 65, 6, -4 }, { -1, -5, 73, 56, 1 }, { -9, 19, 94, 29, -9 }, { 0, 12, 99, 6, 4 }, { 8, -19, 102, 46, -13 }, { 3, 2, 13, 3, 2 }, { 9, -21, 84, 72, -18 }, { -11, 46, 104, -22, 8 }, { 18, 38, 48, 23, 0 }, { -16, 70, 83, -21, 11 }, { 5, -11, 117, 22, -8 }, { -6, 23, 117, -12, 3 }, { 3, -8, 95, 28, 4 }, { -10, 15, 77, 60, -15 }, { -1, 4, 124, 2, -4 }, { 3, 38, 84, 24, -25 }, { 2, 13, 42, 13, 31 }, { 21, -4, 56, 46, -1 }, { -1, 35, 79, -13, 19 }, { -7, 65, 88, -9, -14 }, { 20, 4, 81, 49, -29 }, { 20, 0, 75, 3, -17 }, { 5, -9, 44, 92, -8 }, { 1, -3, 22, 69, 31 }, { -6, 95, 41, -12, 5 }, { 39, 67, 16, -4, 1 }, { 0, -6, 120, 55, -36 }, { -13, 44, 122, 4, -24 }, { 81, 5, 11, 3, 7 }, { 2, 0, 9, 10, 88 } } };
    // How much of the frame before counts
    static constexpr std::array<quint8, 3> ECHO_SCALES{ 128, 64, 0 };
    static constexpr std::array<qint32, 3> ECHO_SCALE_VALUES{ 15565, 12288, 8192 };
    // How many pulses a block has
    static constexpr std::array<std::array<quint8, 9>, 2> PULSE_KINDS{ { { 241, 190, 178, 132, 87, 74, 41, 14, 0 }, { 223, 193, 157, 140, 106, 57, 39, 18, 0 } } };
    static constexpr std::array<std::array<quint8, 18>, 10> PULSE_SUMS{ { { 125, 51, 26, 18, 15, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 }, { 198, 105, 45, 22, 15, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 }, { 213, 162, 116, 83, 59, 43, 32, 24, 18, 15, 12, 9, 7, 6, 5, 3, 2, 0 }, { 239, 187, 116, 59, 28, 16, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0 }, { 250, 229, 188, 135, 86, 51, 30, 19, 13, 10, 8, 6, 5, 4, 3, 2, 1, 0 }, { 249, 235, 213, 185, 156, 128, 103, 83, 66, 53, 42, 33, 26, 21, 17, 13, 10, 0 }, { 254, 249, 235, 206, 164, 118, 77, 46, 27, 16, 10, 7, 5, 4, 3, 2, 1, 0 }, { 255, 253, 249, 239, 220, 191, 156, 119, 85, 57, 37, 23, 15, 10, 6, 4, 2, 0 }, { 255, 253, 251, 246, 237, 223, 203, 179, 152, 124, 98, 75, 55, 40, 29, 21, 15, 0 }, { 255, 254, 253, 247, 220, 162, 106, 67, 42, 28, 18, 12, 9, 6, 4, 3, 2, 0 } } };
    // How many of them lie in the first half of a part, for 2, 4, 8, and 16 places
    static constexpr std::array<quint8, 152> PULSE_SPLITS_0{ 128, 0, 214, 42, 0, 235, 128, 21, 0, 244, 184, 72, 11, 0, 248, 214, 128, 42, 7, 0, 248, 225, 170, 80, 25, 5, 0, 251, 236, 198, 126, 54, 18, 3, 0, 250, 238, 211, 159, 82, 35, 15, 5, 0, 250, 231, 203, 168, 128, 88, 53, 25, 6, 0, 252, 238, 216, 185, 148, 108, 71, 40, 18, 4, 0, 253, 243, 225, 199, 166, 128, 90, 57, 31, 13, 3, 0, 254, 246, 233, 212, 183, 147, 109, 73, 44, 23, 10, 2, 0, 255, 250, 240, 223, 198, 166, 128, 90, 58, 33, 16, 6, 1, 0, 255, 251, 244, 231, 210, 181, 146, 110, 75, 46, 25, 12, 5, 1, 0, 255, 253, 248, 238, 221, 196, 164, 128, 92, 60, 35, 18, 8, 3, 1, 0, 255, 253, 249, 242, 229, 208, 180, 146, 110, 76, 48, 27, 14, 7, 3, 1, 0 };
    static constexpr std::array<quint8, 152> PULSE_SPLITS_1{ 129, 0, 207, 50, 0, 236, 129, 20, 0, 245, 185, 72, 10, 0, 249, 213, 129, 42, 6, 0, 250, 226, 169, 87, 27, 4, 0, 251, 233, 194, 130, 62, 20, 4, 0, 250, 236, 207, 160, 99, 47, 17, 3, 0, 255, 240, 217, 182, 131, 81, 41, 11, 1, 0, 255, 254, 233, 201, 159, 107, 61, 20, 2, 1, 0, 255, 249, 233, 206, 170, 128, 86, 50, 23, 7, 1, 0, 255, 250, 238, 217, 186, 148, 108, 70, 39, 18, 6, 1, 0, 255, 252, 243, 226, 200, 166, 128, 90, 56, 30, 13, 4, 1, 0, 255, 252, 245, 231, 209, 180, 146, 110, 76, 47, 25, 11, 4, 1, 0, 255, 253, 248, 237, 219, 194, 163, 128, 93, 62, 37, 19, 8, 3, 1, 0, 255, 254, 250, 241, 226, 205, 177, 145, 111, 79, 51, 30, 15, 6, 2, 1, 0 };
    static constexpr std::array<quint8, 152> PULSE_SPLITS_2{ 129, 0, 203, 54, 0, 234, 129, 23, 0, 245, 184, 73, 10, 0, 250, 215, 129, 41, 5, 0, 252, 232, 173, 86, 24, 3, 0, 253, 240, 200, 129, 56, 15, 2, 0, 253, 244, 217, 164, 94, 38, 10, 1, 0, 253, 245, 226, 189, 132, 71, 27, 7, 1, 0, 253, 246, 231, 203, 159, 105, 56, 23, 6, 1, 0, 255, 248, 235, 213, 179, 133, 85, 47, 19, 5, 1, 0, 255, 254, 243, 221, 194, 159, 117, 70, 37, 12, 2, 1, 0, 255, 254, 248, 234, 208, 171, 128, 85, 48, 22, 8, 2, 1, 0, 255, 254, 250, 240, 220, 189, 149, 107, 67, 36, 16, 6, 2, 1, 0, 255, 254, 251, 243, 227, 201, 166, 128, 90, 55, 29, 13, 5, 2, 1, 0, 255, 254, 252, 246, 234, 213, 183, 147, 109, 73, 43, 22, 10, 4, 2, 1, 0 };
    static constexpr std::array<quint8, 152> PULSE_SPLITS_3{ 130, 0, 200, 58, 0, 231, 130, 26, 0, 244, 184, 76, 12, 0, 249, 214, 130, 43, 6, 0, 252, 232, 173, 87, 24, 3, 0, 253, 241, 203, 131, 56, 14, 2, 0, 254, 246, 221, 167, 94, 35, 8, 1, 0, 254, 249, 232, 193, 130, 65, 23, 5, 1, 0, 255, 251, 239, 211, 162, 99, 45, 15, 4, 1, 0, 255, 251, 243, 223, 186, 131, 74, 33, 11, 3, 1, 0, 255, 252, 245, 230, 202, 158, 105, 57, 24, 8, 2, 1, 0, 255, 253, 247, 235, 214, 179, 132, 84, 44, 19, 7, 2, 1, 0, 255, 254, 250, 240, 223, 196, 159, 112, 69, 36, 15, 6, 2, 1, 0, 255, 254, 253, 245, 231, 209, 176, 136, 93, 55, 27, 11, 3, 2, 1, 0, 255, 254, 253, 252, 239, 221, 194, 158, 117, 76, 42, 18, 4, 3, 2, 1, 0 };
    // Where the numbers for each sum of pulses start
    static constexpr std::array<quint8, 17> PULSE_SPLIT_STARTS{ 0, 0, 2, 5, 9, 14, 20, 27, 35, 44, 54, 65, 77, 90, 104, 119, 135 };
    // The low bits of large pulses
    static constexpr std::array<quint8, 2> PULSE_BITS{ 120, 0 };
    // For each kind of frame, and up to 6 pulses in a block
    static constexpr std::array<quint8, 42> SIGNS{ 254, 49, 67, 77, 82, 93, 99, 198, 11, 18, 24, 31, 36, 45, 255, 46, 66, 78, 87, 94, 104, 208, 14, 21, 32, 42, 51, 66, 255, 94, 104, 109, 112, 115, 118, 248, 53, 69, 80, 88, 95, 102 };
    // What is added to each pulse
    static constexpr std::array<std::array<qint32, 2>, 2> PULSE_OFFSETS{ { { 100, 240 }, { 32, 100 } } };
    // How the second channel comes from the first one
    static constexpr std::array<quint8, 25> SIDE_FILTERS{ 249, 247, 246, 245, 244, 234, 210, 202, 201, 200, 197, 174, 82, 59, 56, 55, 54, 46, 22, 12, 11, 10, 9, 7, 0 };
    static constexpr std::array<qint32, 16> SIDE_FILTER_VALUES{ -13732, -10050, -8266, -7526, -6500, -5000, -2950, -820, 820, 2950, 5000, 6500, 7526, 8266, 10050, 13732 };
    static constexpr std::array<quint8, 2> SIDE_FLAG{ 64, 0 };
    // From 0 to 180 degrees
    static constexpr std::array<qint16, 129> COSINES{ 8192, 8190, 8182, 8170, 8152, 8130, 8104, 8072, 8034, 7994, 7946, 7896, 7840, 7778, 7714, 7644, 7568, 7490, 7406, 7318, 7226, 7128, 7026, 6922, 6812, 6698, 6580, 6458, 6332, 6204, 6070, 5934, 5792, 5648, 5502, 5352, 5198, 5040, 4880, 4718, 4552, 4382, 4212, 4038, 3862, 3684, 3502, 3320, 3136, 2948, 2760, 2570, 2378, 2186, 1990, 1794, 1598, 1400, 1202, 1002, 802, 602, 402, 202, 0, -202, -402, -602, -802, -1002, -1202, -1400, -1598, -1794, -1990, -2186, -2378, -2570, -2760, -2948, -3136, -3320, -3502, -3684, -3862, -4038, -4212, -4382, -4552, -4718, -4880, -5040, -5198, -5352, -5502, -5648, -5792, -5934, -6070, -6204, -6332, -6458, -6580, -6698, -6812, -6922, -7026, -7128, -7226, -7318, -7406, -7490, -7568, -7644, -7714, -7778, -7840, -7896, -7946, -7994, -8034, -8072, -8104, -8130, -8152, -8170, -8182, -8190, -8192 };
    // For the change of the rate
    static constexpr std::array<std::array<qint32, 4>, 12> RATE_FILTER{ { { 189, -600, 617, 30567 }, { 117, -159, -1070, 29704 }, { 52, 221, -2392, 28276 }, { -4, 529, -3350, 26341 }, { -48, 758, -3956, 23973 }, { -80, 905, -4235, 21254 }, { -99, 972, -4222, 18278 }, { -107, 967, -3957, 15143 }, { -103, 896, -3487, 11950 }, { -91, 773, -2865, 8798 }, { -71, 611, -2143, 5784 }, { -46, 425, -1375, 2996 } } };
    // For rates up to 12000, and for 16000
    static const NLines LOW_LINES;
    static const NLines HIGH_LINES;
};

}
