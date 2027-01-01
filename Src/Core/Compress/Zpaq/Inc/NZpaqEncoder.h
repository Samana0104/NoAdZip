#pragma once

#include <QByteArray>

#include "NPackLevel.h"
#include "NPackMonitor.h"
#include "NZpaqModel.h"

namespace NoAdZip
{

// Makes blocks of ZPAQ archives with one segment each. Every block describes the model that its bits were predicted with.
class NZpaqEncoder final
{
public:
    // monitor: may be nullptr, and has to live as long as this
    NZpaqEncoder(NPackLevel level, const NPackMonitor* monitor);

    // Safe to use from several threads. Data that is packed already is only stored.
    [[nodiscard]] std::vector<quint8> Pack(const QByteArray& name, const QByteArray& comment, std::span<const quint8> data) const;
    // A block whose data can be replaced later, because it has no checksum
    [[nodiscard]] static std::vector<quint8> Store(const QByteArray& name, const QByteArray& comment, std::span<const quint8> data);
    // True if all bytes are equally common, as in data that was packed before
    [[nodiscard]] static bool IsRandom(std::span<const quint8> data);
    // Memory for one block
    [[nodiscard]] quint64 GetMemory() const;

private:
    // How the contexts come from the last bytes, and what predicts a bit from them
    struct NMethod
    {
        int hashBits = 0;
        int memoryBits = 0;
        std::vector<NZpaqModel::NComponent> components;
        std::vector<quint8> program;
    };

    [[nodiscard]] static NMethod MakeMethod(NPackLevel level);
    [[nodiscard]] static std::vector<quint8> MakeStart(const NMethod& method, const QByteArray& name, const QByteArray& comment);
    [[nodiscard]] static std::vector<quint8> MakeStored(const QByteArray& name, const QByteArray& comment, std::span<const quint8> data, bool hasChecksum);
    static void Finish(std::vector<quint8>& block, std::span<const quint8> data, bool hasChecksum);

    NMethod method;
    const NPackMonitor* monitor;
};

}
