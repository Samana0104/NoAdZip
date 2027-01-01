#pragma once

#include <QtTypes>

namespace NoAdZip
{

// The numbers in a packet of Opus. Almost all of them need fractions of bits, and say how likely each value is. Some plain bits
// come from the end of the packet. Reading and writing have to do exactly the same things, so both use the same functions:
// a reader does not look at the value that it gets, and a writer returns this value.
class NOpusCoder
{
public:
    static constexpr int FINE = 8; // Budgets count in parts of a bit.

    explicit NOpusCoder(size_t size);
    NOpusCoder(const NOpusCoder&) = default;
    NOpusCoder& operator=(const NOpusCoder&) = default;
    virtual ~NOpusCoder() = default;

    [[nodiscard]] virtual bool IsWriting() const = 0;
    // A value has all places from its start up to its end, out of total. Returns a place of the next value. The caller looks up
    // which value this is, and has to call Take with its places.
    [[nodiscard]] virtual quint32 Find(quint32 total, quint32 start) = 0;
    virtual void Take(quint32 start, quint32 end, quint32 total) = 0;
    // Plain bits, up to 25
    virtual quint32 CodeBits(quint32 value, unsigned count) = 0;

    // true has the chance of 1 to 2 to the power of this.
    bool CodeFlag(bool value, unsigned power);
    // 0 up to total - 1, all with the same chance
    quint32 CodeNumber(quint32 value, quint32 total);
    // table: how many places are left behind each value, out of 2 to the power of this. The last one is 0.
    size_t CodeSymbol(size_t value, std::span<const quint8> table, unsigned power);
    // A number that is less likely the larger it is. zero: the places of 0, out of 32768. fall: of the next ones, out of 16384
    // Large numbers can become smaller.
    int CodeLaplace(int value, quint32 zero, int fall);

    [[nodiscard]] int GetPosition() const;     // in bits, rounded up
    [[nodiscard]] int GetFinePosition() const; // in parts of a bit
    [[nodiscard]] size_t GetSize() const;      // of the packet in bytes
    [[nodiscard]] quint32 GetRange() const;
    // Leaves all other bits out.
    void Skip();

protected:
    static constexpr unsigned CODE_BITS = 32;
    static constexpr quint32 TOP = 1U << (CODE_BITS - 1);
    static constexpr quint32 BOTTOM = TOP >> 8;
    static constexpr unsigned EXTRA_BITS = (CODE_BITS - 2) % 8 + 1;

    size_t size;
    quint32 range = 0;
    int bitCount = 0;
};

}
