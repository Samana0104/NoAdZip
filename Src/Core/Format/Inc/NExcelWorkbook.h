#pragma once

#include "NFileReader.h"
#include "NPackedReader.h"

namespace NoAdZip
{

// Workbooks of Excel 5 to 2003 (.xls)
class NExcelWorkbook final
{
public:
    NExcelWorkbook() = delete;

    // Adds each sheet as a CSV file, and the pictures. Throws ENCRYPTED or WRONG_PASSWORD.
    static void AddFiles(NPackedReader& reader, const NFileReaderPtr& stream, const QString& folder);
};

}
