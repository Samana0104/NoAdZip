#pragma once

#include <QtTypes>

// The numbers of the Zstandard format (RFC 8878), for the decoder and the encoder
namespace NoAdZip
{

inline constexpr quint32 ZSTD_BLOCK_RAW = 0;
inline constexpr quint32 ZSTD_BLOCK_REPEAT = 1;
inline constexpr quint32 ZSTD_BLOCK_PACKED = 2;

inline constexpr quint32 ZSTD_LITERALS_RAW = 0;
inline constexpr quint32 ZSTD_LITERALS_REPEAT = 1;
inline constexpr quint32 ZSTD_LITERALS_NEW_TABLE = 2;
inline constexpr quint32 ZSTD_LITERALS_SAME_TABLE = 3;

inline constexpr quint32 ZSTD_TABLE_PREDEFINED = 0;
inline constexpr quint32 ZSTD_TABLE_SINGLE = 1;
inline constexpr quint32 ZSTD_TABLE_FSE = 2;
inline constexpr quint32 ZSTD_TABLE_REPEAT = 3;

inline constexpr unsigned ZSTD_MAX_WEIGHT_TABLE_BITS = 6;
inline constexpr size_t ZSTD_LONG_SEQUENCE_COUNT = 0x7F00;

// A length code stands for base + the value of some extra bits.
struct NZstdLengthCode
{
    quint32 base;
    quint8 extraBits;
};

inline constexpr std::array<NZstdLengthCode, 36> ZSTD_LITERAL_LENGTHS{ {
    { 0, 0 },
    { 1, 0 },
    { 2, 0 },
    { 3, 0 },
    { 4, 0 },
    { 5, 0 },
    { 6, 0 },
    { 7, 0 },
    { 8, 0 },
    { 9, 0 },
    { 10, 0 },
    { 11, 0 },
    { 12, 0 },
    { 13, 0 },
    { 14, 0 },
    { 15, 0 },
    { 16, 1 },
    { 18, 1 },
    { 20, 1 },
    { 22, 1 },
    { 24, 2 },
    { 28, 2 },
    { 32, 3 },
    { 40, 3 },
    { 48, 4 },
    { 64, 6 },
    { 128, 7 },
    { 256, 8 },
    { 512, 9 },
    { 1024, 10 },
    { 2048, 11 },
    { 4096, 12 },
    { 8192, 13 },
    { 16384, 14 },
    { 32768, 15 },
    { 65536, 16 },
} };

inline constexpr std::array<NZstdLengthCode, 53> ZSTD_MATCH_LENGTHS{ {
    { 3, 0 },
    { 4, 0 },
    { 5, 0 },
    { 6, 0 },
    { 7, 0 },
    { 8, 0 },
    { 9, 0 },
    { 10, 0 },
    { 11, 0 },
    { 12, 0 },
    { 13, 0 },
    { 14, 0 },
    { 15, 0 },
    { 16, 0 },
    { 17, 0 },
    { 18, 0 },
    { 19, 0 },
    { 20, 0 },
    { 21, 0 },
    { 22, 0 },
    { 23, 0 },
    { 24, 0 },
    { 25, 0 },
    { 26, 0 },
    { 27, 0 },
    { 28, 0 },
    { 29, 0 },
    { 30, 0 },
    { 31, 0 },
    { 32, 0 },
    { 33, 0 },
    { 34, 0 },
    { 35, 1 },
    { 37, 1 },
    { 39, 1 },
    { 41, 1 },
    { 43, 2 },
    { 47, 2 },
    { 51, 3 },
    { 59, 3 },
    { 67, 4 },
    { 83, 4 },
    { 99, 5 },
    { 131, 7 },
    { 259, 8 },
    { 515, 9 },
    { 1027, 10 },
    { 2051, 11 },
    { 4099, 12 },
    { 8195, 13 },
    { 16387, 14 },
    { 32771, 15 },
    { 65539, 16 },
} };

inline constexpr size_t ZSTD_MAX_OFFSET_CODES = 32;

inline constexpr std::array<qint16, 36> ZSTD_DEFAULT_LITERAL_COUNTS{ 4, 3, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 1, 1, 1, 2, 2, 2, 2, 2, 2, 2, 2, 2, 3, 2, 1, 1, 1, 1, 1, -1, -1, -1, -1 };
inline constexpr std::array<qint16, 53> ZSTD_DEFAULT_MATCH_COUNTS{ 1, 4, 3, 2, 2, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1, -1, -1 };
inline constexpr std::array<qint16, 29> ZSTD_DEFAULT_OFFSET_COUNTS{ 1, 1, 1, 1, 1, 1, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, -1, -1, -1, -1, -1 };

}
