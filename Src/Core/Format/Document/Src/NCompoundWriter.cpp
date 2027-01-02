#include "NCompoundWriter.h"

#include "NArchiveError.h"
#include "NCompoundBuilder.h"

namespace NoAdZip
{

namespace
{

constexpr QLatin1StringView FOLDER{ "streams/" };

// The stream that every document of a program has, and the number that Windows knows the program by
struct NProgram
{
    QStringList suffixes;
    QStringList mainStreams;
    NCompoundBuilder::NClassId classId;
};

const std::vector<NProgram>& GetPrograms()
{
    using namespace Qt::StringLiterals;
    static const std::vector<NProgram> PROGRAMS{
        { { u"doc"_s, u"dot"_s }, { u"WordDocument"_s }, { 0x06, 0x09, 0x02, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } },
        { { u"xls"_s, u"xlt"_s, u"xla"_s }, { u"Workbook"_s, u"Book"_s }, { 0x20, 0x08, 0x02, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } },
        { { u"ppt"_s, u"pps"_s, u"pot"_s }, { u"PowerPoint Document"_s }, { 0x10, 0x8D, 0x81, 0x64, 0x9B, 0x4F, 0xCF, 0x11, 0x86, 0xEA, 0, 0xAA, 0, 0xB9, 0x29, 0xE8 } },
        { { u"hwp"_s, u"hwt"_s }, { u"FileHeader"_s }, {} },
        { { u"msg"_s, u"oft"_s }, { u"__properties_version1.0"_s }, { 0x0B, 0x0D, 0x02, 0, 0, 0, 0, 0, 0xC0, 0, 0, 0, 0, 0, 0, 0x46 } },
        { { u"max"_s }, { u"Scene"_s }, { 0x20, 0xB4, 0xE4, 0x7B, 0x4C, 0x70, 0xD0, 0x11, 0xBC, 0x9A, 0, 0xA0, 0xC9, 0xA9, 0x35, 0x3B } },
    };
    return PROGRAMS;
}

}

QStringList NCompoundWriter::GetSuffixes() const
{
    QStringList suffixes;
    for(const NProgram& program : GetPrograms())
    {
        suffixes << program.suffixes;
    }
    return suffixes;
}

QList<NPackSlot> NCompoundWriter::GetSlots([[maybe_unused]] const QString& suffix) const
{
    return { { QStringLiteral("streams"), NSlotKind::FILES, {}, true, {}, {} } };
}

bool NCompoundWriter::IsFolderRoot([[maybe_unused]] const QString& suffix) const
{
    return true;
}

void NCompoundWriter::Write(const NPackJob& job, const NPackInput& input, NFileWriter& out) const
{
    // Next to that folder are texts and pictures, which were made from the streams.
    const bool hasFolder = std::ranges::any_of(job.items, [](const NPackItem& item)
                                               {
                                                   return item.path.startsWith(FOLDER);
                                               });
    QList<NPackItem> items;
    for(NPackItem item : job.items)
    {
        if(hasFolder && !item.path.startsWith(FOLDER))
        {
            continue;
        }
        item.path.remove(0, hasFolder ? FOLDER.size() : 0);
        items.push_back(item);
    }
    const auto program = std::ranges::find_if(GetPrograms(), [&job](const NProgram& candidate)
                                              {
                                                  return candidate.suffixes.contains(job.suffix);
                                              });
    const bool hasMain = std::ranges::any_of(items, [&program](const NPackItem& item)
                                             {
                                                 return program->mainStreams.contains(item.path);
                                             });
    if(!hasMain)
    {
        throw NArchiveError(NArchiveErrorKind::EMPTY_SLOT, program->mainStreams.first());
    }
    const NPackTree tree(items);
    NCompoundBuilder(tree, program->classId, input).Write(out);
}

}
