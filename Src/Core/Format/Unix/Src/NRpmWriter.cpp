#include "NRpmWriter.h"

#include <QCryptographicHash>

#include "NArchiveError.h"
#include "NByteBuilder.h"
#include "NCpioSource.h"
#include "NHashSink.h"
#include "NPackTree.h"
#include "NParallelEncoder.h"
#include "NRpmHeader.h"
#include "NStreamEncoder.h"
#include "NTimeEncoder.h"

namespace NoAdZip
{

namespace
{

constexpr quint32 SIGNATURE_REGION = 62;
constexpr quint32 HEADER_REGION = 63;
constexpr qsizetype HASH_SIZE = 32;
constexpr size_t SIGNATURE_ALIGNMENT = 8;

struct NRequirement
{
    const char* name;
    const char* version;
};

QByteArray GetValue(const NPackJob& job, const char* key)
{
    const QByteArray value = job.values.value(QString::fromLatin1(key)).simplified().toUtf8();
    return value;
}

// Names and versions must not have spaces, and versions no dashes.
QByteArray GetWord(const NPackJob& job, const char* key, bool isVersion)
{
    QByteArray word = GetValue(job, key).replace(' ', '-');
    if(isVersion)
    {
        word.replace('-', '_');
    }
    return word;
}

}

QStringList NRpmWriter::GetSuffixes() const
{
    return { QStringLiteral("rpm") };
}

QList<NPackSlot> NRpmWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    const auto makeText = [](const char* key, const char* value)
    {
        return NPackSlot{ QString::fromLatin1(key), NSlotKind::ONE_TEXT, {}, false, {}, QString::fromLatin1(value) };
    };
    return {
        { NPackSlot::MAIN, NSlotKind::FILES, {}, true, {}, {} },
        makeText("packageName", "package"),
        makeText("version", "1.0"),
        makeText("release", "1"),
        { QStringLiteral("architecture"), NSlotKind::CHOICE, {}, false, { QStringLiteral("noarch"), QStringLiteral("x86_64"), QStringLiteral("aarch64"), QStringLiteral("i686"), QStringLiteral("riscv64") }, QStringLiteral("noarch") },
        makeText("license", "Unknown"),
        makeText("summary", "No summary"),
        makeText("description", "No description"),
    };
}

bool NRpmWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

QByteArray NRpmWriter::MakeHeader(const NPackJob& job, const QList<NPackItem>& items, const std::vector<QByteArray>& hashes, const QByteArray& payloadHash)
{
    constexpr quint32 SHA256 = 8;
    constexpr quint32 EQUAL = 0x08;
    constexpr quint32 LESS_OR_EQUAL_FOR_RPM = 0x0100000A;
    constexpr quint32 VERIFY_ALL = 0xFFFFFFFF;
    const QByteArray name = GetWord(job, "packageName", false);
    const QByteArray version = GetWord(job, "version", true);
    const QByteArray release = GetWord(job, "release", true);
    const quint32 now = static_cast<quint32>(NTimeEncoder::ToUnix(QDateTime::currentDateTimeUtc()));

    NRpmHeader header(HEADER_REGION);
    header.AddTexts(100, { "C" }); // the languages of the texts
    header.AddText(1000, name);
    header.AddText(1001, version);
    header.AddText(1002, release);
    header.AddLocalText(1004, GetValue(job, "summary"));
    header.AddLocalText(1005, GetValue(job, "description"));
    header.AddNumbers(1006, { now });
    header.AddText(1014, GetValue(job, "license"));
    header.AddLocalText(1016, "Unspecified"); // group
    header.AddText(1021, "linux");
    header.AddText(1022, GetWord(job, "architecture", false));
    header.AddText(1044, name + '-' + version + '-' + release + ".src.rpm"); // without this, it would be a source package
    header.AddTexts(1047, { name });                                         // provides itself
    header.AddNumbers(1112, { EQUAL });
    header.AddTexts(1113, { version + '-' + release });
    header.AddText(1064, "4.14.0"); // the version of rpm whose rules this follows
    header.AddText(1124, "cpio");
    header.AddText(1125, "xz");
    header.AddText(1126, "6");
    header.AddNumbers(5011, { SHA256 });
    header.AddTexts(5092, { payloadHash });
    header.AddNumbers(5093, { SHA256 });

    // What rpm has to know for reading this
    constexpr std::array<NRequirement, 4> REQUIREMENTS{ { { "rpmlib(CompressedFileNames)", "3.0.4-1" }, { "rpmlib(FileDigests)", "4.6.0-1" }, { "rpmlib(PayloadFilesHavePrefix)", "4.0-1" }, { "rpmlib(PayloadIsXz)", "5.2-1" } } };
    std::vector<QByteArray> requiredNames;
    std::vector<QByteArray> requiredVersions;
    for(const NRequirement& requirement : REQUIREMENTS)
    {
        requiredNames.emplace_back(requirement.name);
        requiredVersions.emplace_back(requirement.version);
    }
    header.AddNumbers(1048, std::vector<quint32>(REQUIREMENTS.size(), LESS_OR_EQUAL_FOR_RPM));
    header.AddTexts(1049, requiredNames);
    header.AddTexts(1050, requiredVersions);

    quint64 totalSize = 0;
    std::vector<quint32> sizes;
    std::vector<quint16> modes;
    std::vector<quint32> times;
    std::vector<QByteArray> digests;
    std::vector<QByteArray> links;
    std::vector<quint32> inodes;
    std::vector<quint32> folderIndexes;
    std::vector<QByteArray> names;
    std::vector<QByteArray> folders;
    std::map<QByteArray, quint32> folderPlaces;
    for(qsizetype index = 0; index < items.size(); index++)
    {
        const NPackItem& item = items.at(index);
        const QByteArray path = item.path.sliced(1).toUtf8(); // without the dot
        const qsizetype nameStart = path.lastIndexOf('/') + 1;
        const QByteArray folder = path.first(nameStart);
        const auto [place, isNew] = folderPlaces.try_emplace(folder, static_cast<quint32>(folders.size()));
        if(isNew)
        {
            folders.push_back(folder);
        }
        const QByteArray& hash = hashes[static_cast<size_t>(index)];
        const bool hasDigest = !item.isDirectory && !item.IsLink();
        totalSize += NPackInput::GetSize(item);
        sizes.push_back(static_cast<quint32>(NPackInput::GetSize(item)));
        modes.push_back(static_cast<quint16>(NCpioSource::GetMode(item)));
        times.push_back(static_cast<quint32>(std::max<qint64>(NTimeEncoder::ToUnix(item.modified), 0)));
        digests.push_back(!hasDigest ? QByteArray() : hash.isEmpty() ? QCryptographicHash::hash(QByteArray(), QCryptographicHash::Sha256).toHex()
                                                                     : hash.toHex());
        links.push_back(item.linkTarget.toUtf8());
        inodes.push_back(static_cast<quint32>(index) + 1);
        folderIndexes.push_back(place->second);
        names.push_back(path.sliced(nameStart));
    }
    const size_t count = names.size();
    if(totalSize > std::numeric_limits<quint32>::max())
    {
        header.AddLongs(5009, { totalSize });
    }
    else
    {
        header.AddNumbers(1009, { static_cast<quint32>(totalSize) });
    }
    header.AddNumbers(1028, sizes);
    header.AddShorts(1030, modes);
    header.AddShorts(1033, std::vector<quint16>(count, 0)); // device numbers
    header.AddNumbers(1034, times);
    header.AddTexts(1035, digests);
    header.AddTexts(1036, links);
    header.AddNumbers(1037, std::vector<quint32>(count, 0)); // flags
    header.AddTexts(1039, std::vector<QByteArray>(count, "root"));
    header.AddTexts(1040, std::vector<QByteArray>(count, "root"));
    header.AddNumbers(1045, std::vector<quint32>(count, VERIFY_ALL));
    header.AddNumbers(1095, std::vector<quint32>(count, 1)); // devices
    header.AddNumbers(1096, inodes);
    header.AddTexts(1097, std::vector<QByteArray>(count, QByteArray())); // languages
    header.AddNumbers(1116, folderIndexes);
    header.AddTexts(1117, names);
    header.AddTexts(1118, folders);
    const QByteArray bytes = header.Build();
    return bytes;
}

QByteArray NRpmWriter::MakeSignature(const NPackJob& job, const QByteArray& header, quint64 payloadSize, quint64 unpackedSize, bool isLarge)
{
    constexpr quint32 MAGIC = 0xEDABEEDB;
    constexpr quint16 VERSION = 0x0300;
    constexpr quint16 BINARY_PACKAGE = 0;
    constexpr quint16 ANY_MACHINE = 1;
    constexpr quint16 LINUX = 1;
    constexpr quint16 SIGNATURE_TYPE = 5;
    constexpr qsizetype NAME_SIZE = 66;
    constexpr size_t LEAD_SIZE = 96;
    const QByteArray name = GetWord(job, "packageName", false) + '-' + GetWord(job, "version", true) + '-' + GetWord(job, "release", true);
    NByteBuilder start;
    start.AddBe(MAGIC);
    start.AddBe(VERSION);
    start.AddBe(BINARY_PACKAGE);
    start.AddBe(ANY_MACHINE);
    start.AddBytes(name.left(NAME_SIZE - 1).leftJustified(NAME_SIZE, '\0'));
    start.AddBe(LINUX);
    start.AddBe(SIGNATURE_TYPE);
    start.Pad(LEAD_SIZE);

    NRpmHeader signature(SIGNATURE_REGION);
    const quint64 size = static_cast<quint64>(header.size()) + payloadSize;
    signature.AddText(269, QCryptographicHash::hash(header, QCryptographicHash::Sha1).toHex());
    signature.AddText(273, QCryptographicHash::hash(header, QCryptographicHash::Sha256).toHex());
    if(isLarge)
    {
        signature.AddLongs(270, { size });
        signature.AddLongs(271, { unpackedSize });
    }
    else
    {
        signature.AddNumbers(1000, { static_cast<quint32>(size) });
        signature.AddNumbers(1007, { static_cast<quint32>(unpackedSize) });
    }
    start.AddBytes(signature.Build());
    start.Pad(SIGNATURE_ALIGNMENT);
    const std::vector<quint8>& bytes = start.GetBytes();
    return QByteArray(reinterpret_cast<const char*>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

void NRpmWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    if(GetWord(job, "packageName", false).isEmpty() || GetWord(job, "version", true).isEmpty())
    {
        throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, QStringLiteral("packageName, version"));
    }
    // Folders that are not empty belong to the system. rpm wants the files in the order of their paths.
    const NPackTree tree(job.items);
    std::map<QByteArray, NPackItem> sorted;
    for(const std::unique_ptr<NPackNode>& node : tree.GetNodes())
    {
        if(node->item && node->children.empty())
        {
            NPackItem item = *node->item;
            item.path.prepend(QLatin1StringView("./"));
            sorted.insert_or_assign(item.path.toUtf8(), item);
        }
    }
    QList<NPackItem> items;
    for(const auto& [path, item] : sorted)
    {
        items.push_back(item);
    }

    // The headers have the same size with other hashes, so they can be written again at the end.
    const QByteArray noHash(HASH_SIZE * 2, '0');
    const QByteArray first = MakeHeader(job, items, std::vector<QByteArray>(static_cast<size_t>(items.size()), QByteArray(HASH_SIZE, '\0')), noHash);
    constexpr quint64 LARGE_SIZE = quint64{ 1 } << 31; // Packing can make the data a bit larger.
    quint64 unpackedSize = 0;
    for(const NPackItem& item : items)
    {
        unpackedSize += NPackInput::GetSize(item);
    }
    const bool isLarge = unpackedSize > LARGE_SIZE;
    const QByteArray start = MakeSignature(job, first, 0, 0, isLarge);
    out.Write(start);
    out.Write(first);

    const NBlockEncoderPtr encoder = NStreamEncoder::Make(QStringLiteral("xz"), job.level);
    encoder->SetMonitor(input.GetMonitor());
    NHashSink sink(out, QCryptographicHash::Sha256);
    NCpioSource source(items, input);
    const quint64 payloadStart = out.GetPos();
    NParallelEncoder::Run(source, *encoder, sink);
    const QByteArray header = MakeHeader(job, items, source.GetHashes(), sink.GetHash().toHex());
    const QByteArray last = MakeSignature(job, header, out.GetPos() - payloadStart, source.GetPos(), isLarge);
    if(last.size() != start.size() || header.size() != first.size())
    {
        throw NArchiveError(NArchiveErrorKind::TOO_LARGE);
    }
    const QByteArray whole = last + header;
    out.WriteAt(0, std::span(reinterpret_cast<const quint8*>(whole.constData()), static_cast<size_t>(whole.size())));
}

}
