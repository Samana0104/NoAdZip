#pragma once

#include "NCompoundParser.h"

namespace NoAdZip
{

// Takes documents apart: texts, pictures, macros, and the files that were put into them. Those can be documents again.
class NOfficeFiles final
{
public:
    NOfficeFiles() = delete;

    // Finds out which programs the streams belong to. If a part of a document is damaged, the rest is still added, and the error becomes the
    // one of the list. depth: of documents in documents. Throws ENCRYPTED or WRONG_PASSWORD.
    static void AddStreams(NPackedReader& reader, const NCompoundStreams& streams, const QString& folder, int depth);
    // The same for a whole compound file
    static void AddCompound(NPackedReader& reader, const NFileReaderPtr& file, const QString& folder, int depth);
    // A file that was put into a document with "insert object". data: without the size in front
    static void AddAttachment(NPackedReader& reader, const QByteArray& data, const QString& folder, const QString& number);
    // Newer documents are zip files, with the macros in a compound file inside.
    static void AddPackageMacros(NPackedReader& reader, const NFileReaderPtr& file);

private:
    static void AddStream(NPackedReader& reader, const NCompoundStreams& streams, const QString& path, const QString& folder, int depth);
};

}
