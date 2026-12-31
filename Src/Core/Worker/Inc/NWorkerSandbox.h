#pragma once

#include <QStringList>

namespace NoAdZip
{

// Takes rights away from this process, for good. If a hostile archive takes over a worker, this is all that it can still do:
//
//            write files                             start programs   network
//   Linux    only in the target folder               no               no
//   Windows  nowhere while listing, else like the    no               yes
//            user
//   macOS    like the user                           yes              yes
//
// It can always read the files of the user, because an archive can have more parts, anywhere.
class NWorkerSandbox final
{
public:
    NWorkerSandbox() = delete;

    // targetDir: must exist, or be empty if nothing is written. Call it before the process starts any threads.
    // Returns what could not be restricted, for example because the system is too old. The job can still go on.
    [[nodiscard]] static QStringList Enter(const QString& targetDir);
};

}
