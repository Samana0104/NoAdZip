#include "NDebWriter.h"

#include "NArWriter.h"
#include "NArchiveError.h"
#include "NParallelEncoder.h"
#include "NStreamEncoder.h"
#include "NTarSource.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView CONTROL{ "control" };

}

QStringList NDebWriter::GetSuffixes() const
{
    return { QStringLiteral("deb") };
}

QList<NPackSlot> NDebWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const auto makeText = [](const char* key, const char* value)
    {
        return NPackSlot{ QString::fromLatin1(key), NSlotKind::ONE_TEXT, {}, false, {}, QString::fromLatin1(value) };
    };
    return {
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
        { CONTROL, NSlotKind::FILES, { QStringLiteral("DEBIAN/*") }, false, {}, {} },
        makeText("packageName", "package"),
        makeText("version", "1.0"),
        { QStringLiteral("architecture"), NSlotKind::CHOICE, {}, false, { QStringLiteral("all"), QStringLiteral("amd64"), QStringLiteral("arm64"), QStringLiteral("armhf"), QStringLiteral("i386"), QStringLiteral("riscv64") }, QStringLiteral("all") },
        makeText("maintainer", "Unknown <unknown@localhost>"),
        makeText("dependencies", ""),
        makeText("description", "No description"),
    };
}

bool NDebWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

QByteArray NDebWriter::MakeControl(const NPackJob& job, quint64 totalSize)
{
    constexpr quint64 KILOBYTE = 1024;
    const auto get = [&job](const char* key)
    {
        return job.values.value(QString::fromLatin1(key)).simplified();
    };
    QString text = QStringLiteral("Package: %1\nVersion: %2\nArchitecture: %3\nMaintainer: %4\nInstalled-Size: %5\n").arg(get("packageName").toLower().replace(QLatin1Char(' '), QLatin1Char('-')), get("version"), get("architecture"), get("maintainer")).arg((totalSize + KILOBYTE - 1) / KILOBYTE);
    if(!get("dependencies").isEmpty())
    {
        text += QStringLiteral("Depends: %1\n").arg(get("dependencies"));
    }
    text += QStringLiteral("Section: misc\nPriority: optional\nDescription: %1\n").arg(get("description"));
    return text.toUtf8();
}

void NDebWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    const QString VERSION_FILE = QStringLiteral("debian-binary");
    NArWriter::WriteStart(out);

    // The three parts of a package that was unpacked
    std::array<const NPackItem*, 3> parts{};
    const std::array<QString, 3> starts{ VERSION_FILE, QStringLiteral("control.tar"), QStringLiteral("data.tar") };
    for(const NPackItem& item : job.items)
    {
        for(size_t index = 0; index < parts.size(); index++)
        {
            parts[index] = item.path.startsWith(starts[index]) && !item.isDirectory ? &item : parts[index];
        }
    }
    if(std::ranges::find(parts, nullptr) == parts.end())
    {
        for(const NPackItem* part : parts)
        {
            out.Write(NArWriter::MakeHeader(part->path.toUtf8(), NTimeEncoder::ToUnix(part->modified), false, part->size));
            input.Copy(*part, out);
            NArWriter::Align(out);
        }
        return;
    }

    QList<NPackItem> control;
    QList<NPackItem> files;
    quint64 totalSize = 0;
    bool hasControl = false;
    for(NPackItem item : job.items)
    {
        const bool isControl = item.slot == CONTROL;
        if(!isControl && item.path == QLatin1StringView("DEBIAN"))
        {
            continue;
        }
        const QString path = isControl ? item.path.section(QLatin1Char('/'), -1) : item.path;
        hasControl = hasControl || (isControl && path == CONTROL);
        item.path = QStringLiteral("./") + path;
        // Files from Windows do not know that they are scripts.
        static const QStringList SCRIPTS{ QStringLiteral("preinst"), QStringLiteral("postinst"), QStringLiteral("prerm"), QStringLiteral("postrm"), QStringLiteral("config") };
        item.isExecutable = item.isExecutable || (isControl && SCRIPTS.contains(path));
        totalSize += isControl ? 0 : NPackInput::GetSize(item);
        (isControl ? control : files).push_back(item);
    }
    const QDateTime now = QDateTime::currentDateTimeUtc();
    if(!hasControl)
    {
        NPackItem item = NPackItem::Make(QStringLiteral("./control"), MakeControl(job, totalSize));
        item.modified = now;
        control.push_front(item);
    }

    const QByteArray version = QByteArrayLiteral("2.0\n");
    out.Write(NArWriter::MakeHeader(VERSION_FILE.toUtf8(), NTimeEncoder::ToUnix(now), false, static_cast<quint64>(version.size())) + version);
    const auto writeTar = [&](const QByteArray& name, const QString& packer, const QList<NPackItem>& items)
    {
        const quint64 headerPos = out.GetPos();
        out.Write(NArWriter::MakeHeader(name, NTimeEncoder::ToUnix(now), false, 0));
        const quint64 start = out.GetPos();
        const NBlockEncoderPtr encoder = NStreamEncoder::Make(packer, job.level);
        encoder->SetMonitor(input.GetMonitor());
        NTarSource source(items, input);
        NParallelEncoder::Run(source, *encoder, out);
        const QByteArray header = NArWriter::MakeHeader(name, NTimeEncoder::ToUnix(now), false, out.GetPos() - start);
        out.WriteAt(headerPos, std::span(reinterpret_cast<const quint8*>(header.constData()), static_cast<size_t>(header.size())));
        NArWriter::Align(out);
    };
    writeTar(QByteArrayLiteral("control.tar.gz"), QStringLiteral("gz"), control);
    writeTar(QByteArrayLiteral("data.tar.xz"), QStringLiteral("xz"), files);
}

}
