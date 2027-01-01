#include "NVitaPackage.h"

#include <QCryptographicHash>

#include "NArchiveError.h"
#include "NParamTable.h"
#include "NZipWriter.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView PROGRAM{ "eboot.bin" };
constexpr QLatin1StringView FACTS{ "sce_sys/param.sfo" };

// The console knows its programs by four letters and five digits.
[[nodiscard]] QByteArray MakeCode(const QString& title)
{
    constexpr quint32 CODE_COUNT = 100000;
    constexpr int DIGITS = 5;
    const QByteArray hash = QCryptographicHash::hash(title.toUtf8(), QCryptographicHash::Sha256);
    const quint32 number = hash.first(4).toHex().toUInt(nullptr, 16) % CODE_COUNT;
    const QByteArray code = "NOAD" + QByteArray::number(number).rightJustified(DIGITS, '0');
    return code;
}

[[nodiscard]] QByteArray MakeFacts(const QString& title, const QByteArray& code)
{
    constexpr quint32 CONTENT_SIZE = 48;
    constexpr quint32 TITLE_SIZE = 128;
    constexpr quint32 SHORT_TITLE_SIZE = 52;
    constexpr quint32 CODE_SIZE = 12;
    using NKind = NParamTable::NKind;
    const auto cut = [&title](quint32 size)
    {
        QString text = title;
        while(text.toUtf8().size() >= static_cast<qsizetype>(size))
        {
            text.chop(1);
        }
        return text.toUtf8();
    };
    const NParamTable table({ { "APP_VER", NKind::TEXT, "01.00", 0, 8 },
                              { "ATTRIBUTE", NKind::NUMBER, {}, 0, 0 },
                              { "ATTRIBUTE2", NKind::NUMBER, {}, 0, 0 },
                              { "ATTRIBUTE_MINOR", NKind::NUMBER, {}, 0x10, 0 },
                              { "BOOT_FILE", NKind::TEXT, {}, 0, 32 },
                              { "CATEGORY", NKind::TEXT, "gd", 0, 4 },
                              { "CONTENT_ID", NKind::TEXT, {}, 0, CONTENT_SIZE },
                              { "EBOOT_APP_MEMSIZE", NKind::NUMBER, {}, 0, 0 },
                              { "EBOOT_ATTRIBUTE", NKind::NUMBER, {}, 0, 0 },
                              { "EBOOT_PHY_MEMSIZE", NKind::NUMBER, {}, 0, 0 },
                              { "LAREA_TYPE", NKind::NUMBER, {}, 0, 0 },
                              { "NP_COMMUNICATION_ID", NKind::TEXT, {}, 0, 16 },
                              { "PARENTAL_LEVEL", NKind::NUMBER, {}, 0, 0 },
                              { "PSP2_DISP_VER", NKind::TEXT, "00.000", 0, 8 },
                              { "PSP2_SYSTEM_VER", NKind::NUMBER, {}, 0, 0 },
                              { "STITLE", NKind::TEXT, cut(SHORT_TITLE_SIZE), 0, SHORT_TITLE_SIZE },
                              { "TITLE", NKind::TEXT, cut(TITLE_SIZE), 0, TITLE_SIZE },
                              { "TITLE_ID", NKind::TEXT, code, 0, CODE_SIZE },
                              { "VERSION", NKind::TEXT, "01.00", 0, 8 } });
    const QByteArray file = table.MakeFile();
    return file;
}

}

bool NVitaPackage::IsPackage(const QList<NPackItem>& files)
{
    const bool isPackage = std::ranges::find(files, QString(PROGRAM), &NPackItem::path) != files.end();
    return isPackage;
}

void NVitaPackage::Write(const NPackJob& job, const QString& title, const QString& code, const NPackInput& input, NFileWriter& out)
{
    NPackJob package = job;
    package.items = job.GetFiles();
    if(!IsPackage(package.items))
    {
        throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, PROGRAM);
    }
    const auto facts = std::ranges::find(package.items, QString(FACTS), &NPackItem::path);
    if(facts == package.items.end())
    {
        constexpr qsizetype CODE_LENGTH = 9;
        const QString name = title.isEmpty() ? QStringLiteral("Homebrew") : title;
        const QByteArray id = code.isEmpty() ? MakeCode(name) : code.toUpper().toLatin1();
        if(id.size() != CODE_LENGTH)
        {
            ThrowUnsupported(code);
        }
        package.items.push_back(NPackItem::Make(FACTS, MakeFacts(name, id)));
    }
    NZipWriter::Write(package, input, out, { .storedPaths = {}, .hasTimes = false });
}

}
