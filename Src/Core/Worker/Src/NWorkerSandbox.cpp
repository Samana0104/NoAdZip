#include "NWorkerSandbox.h"

#include <QFile>

#ifdef Q_OS_WIN
#include <windows.h>
#elif defined(Q_OS_LINUX)
#include <fcntl.h>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <unistd.h>
#if __has_include(<linux/landlock.h>)
#include <linux/landlock.h>
#endif
#endif

namespace NoAdZip
{

namespace
{

#ifdef Q_OS_WIN

struct NHandleCloser
{
    void operator()(HANDLE handle) const
    {
        CloseHandle(handle);
    }
};
using NHandlePtr = std::unique_ptr<void, NHandleCloser>;

// A process in this job cannot start others.
bool ForbidProcesses()
{
    // Stays open as long as the process runs.
    const HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION;
    limits.BasicLimitInformation.ActiveProcessLimit = 1;
    const bool isDone = job != nullptr && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) != 0 && AssignProcessToJobObject(job, GetCurrentProcess()) != 0;
    return isDone;
}

// With low integrity, Windows denies writing to nearly everything, and also access to the windows and processes of other programs.
bool LowerIntegrity()
{
    HANDLE opened = nullptr;
    if(OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_DEFAULT | TOKEN_QUERY, &opened) == 0)
    {
        return false;
    }
    const NHandlePtr token(opened);
    std::array<quint8, SECURITY_MAX_SID_SIZE> sid{};
    DWORD sidSize = sid.size();
    if(CreateWellKnownSid(WinLowLabelSid, nullptr, sid.data(), &sidSize) == 0)
    {
        return false;
    }
    TOKEN_MANDATORY_LABEL label{};
    label.Label.Attributes = SE_GROUP_INTEGRITY;
    label.Label.Sid = sid.data();
    const bool isDone = SetTokenInformation(token.get(), TokenIntegrityLevel, &label, sizeof(label) + sidSize) != 0;
    return isDone;
}

#elif defined(Q_OS_LINUX)

// Landlock lets a process give up rights to files. Needs Linux 5.13.
bool ForbidWriting([[maybe_unused]] const QString& targetDir)
{
    bool isDone = false;
#if defined(LANDLOCK_CREATE_RULESET_VERSION) && defined(SYS_landlock_create_ruleset)
    constexpr quint64 TRUNCATE = 1ULL << 14; // not in older headers
    constexpr long FIRST_WITH_TRUNCATE = 3;
    const long version = syscall(SYS_landlock_create_ruleset, nullptr, 0, LANDLOCK_CREATE_RULESET_VERSION);
    if(version < 1)
    {
        return false;
    }
    const quint64 writing = LANDLOCK_ACCESS_FS_WRITE_FILE | LANDLOCK_ACCESS_FS_REMOVE_DIR | LANDLOCK_ACCESS_FS_REMOVE_FILE | LANDLOCK_ACCESS_FS_MAKE_DIR | LANDLOCK_ACCESS_FS_MAKE_REG | LANDLOCK_ACCESS_FS_MAKE_SYM | (version >= FIRST_WITH_TRUNCATE ? TRUNCATE : 0);
    landlock_ruleset_attr rules{};
    rules.handled_access_fs = writing | LANDLOCK_ACCESS_FS_EXECUTE | LANDLOCK_ACCESS_FS_MAKE_CHAR | LANDLOCK_ACCESS_FS_MAKE_BLOCK | LANDLOCK_ACCESS_FS_MAKE_FIFO | LANDLOCK_ACCESS_FS_MAKE_SOCK;
    const int ruleset = static_cast<int>(syscall(SYS_landlock_create_ruleset, &rules, sizeof(rules), 0));
    if(ruleset < 0)
    {
        return false;
    }
    isDone = true;
    if(!targetDir.isEmpty())
    {
        landlock_path_beneath_attr folder{};
        folder.allowed_access = writing;
        folder.parent_fd = open(QFile::encodeName(targetDir).constData(), O_PATH | O_CLOEXEC);
        isDone = folder.parent_fd >= 0 && syscall(SYS_landlock_add_rule, ruleset, LANDLOCK_RULE_PATH_BENEATH, &folder, 0) == 0;
        if(folder.parent_fd >= 0)
        {
            close(folder.parent_fd);
        }
    }
    isDone = isDone && syscall(SYS_landlock_restrict_self, ruleset, 0) == 0;
    close(ruleset);
#endif
    return isDone;
}

// Seccomp makes system calls fail: those that start programs, open sockets, or disturb other processes.
bool ForbidSystemCalls()
{
#if defined(__x86_64__)
    constexpr quint32 ARCHITECTURE = AUDIT_ARCH_X86_64;
#elif defined(__aarch64__)
    constexpr quint32 ARCHITECTURE = AUDIT_ARCH_AARCH64;
#else
    constexpr quint32 ARCHITECTURE = 0;
#endif
    if(ARCHITECTURE == 0)
    {
        return false;
    }
    constexpr quint32 X32_START = 0x40000000; // the same calls again under other numbers
    constexpr std::array FORBIDDEN{ SYS_execve, SYS_execveat, SYS_socket, SYS_socketpair, SYS_io_uring_setup, SYS_kill, SYS_tkill, SYS_pidfd_send_signal, SYS_rt_sigqueueinfo, SYS_rt_tgsigqueueinfo };
    const auto load = [](size_t offset)
    {
        const sock_filter step = BPF_STMT(BPF_LD | BPF_W | BPF_ABS, static_cast<quint32>(offset));
        return step;
    };
    const auto skipUnless = [](quint16 test, quint32 value)
    {
        const sock_filter step = BPF_JUMP(static_cast<quint16>(BPF_JMP | test | BPF_K), value, 0, 1); // skips one step
        return step;
    };
    const sock_filter deny = BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | EPERM);
    std::vector<sock_filter> steps{ load(offsetof(seccomp_data, arch)), BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ARCHITECTURE, 1, 0), deny, load(offsetof(seccomp_data, nr)),
                                    skipUnless(BPF_JGE, X32_START), deny };
    for(const long call : FORBIDDEN)
    {
        steps.push_back(skipUnless(BPF_JEQ, static_cast<quint32>(call)));
        steps.push_back(deny);
    }
    // Allowed only with this first argument: a signal to a thread of this process (std::abort needs it), and the limits of this process.
    const std::array<std::pair<long, quint32>, 2> ownOnly{ { { SYS_tgkill, static_cast<quint32>(getpid()) }, { SYS_prlimit64, 0 } } };
    const sock_filter allow = BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW);
    for(const auto& [call, argument] : ownOnly)
    {
        constexpr quint8 CHECK_SIZE = 4; // the steps after the first one
        steps.push_back(BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, static_cast<quint32>(call), 0, CHECK_SIZE));
        steps.push_back(load(offsetof(seccomp_data, args))); // the low half. Both arguments are 32-bit numbers.
        steps.push_back(skipUnless(BPF_JEQ, argument));
        steps.push_back(allow);
        steps.push_back(deny);
    }
    steps.push_back(allow);
    const sock_fprog program{ static_cast<unsigned short>(steps.size()), steps.data() };
    const bool isDone = prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) == 0;
    return isDone;
}

#endif

}

QStringList NWorkerSandbox::Enter([[maybe_unused]] const QString& targetDir)
{
    QStringList missing;
    const auto check = [&missing](bool isDone, const char* name)
    {
        if(!isDone)
        {
            missing.push_back(QString::fromLatin1(name));
        }
    };
#ifdef Q_OS_WIN
    check(ForbidProcesses(), "job object");
    if(targetDir.isEmpty())
    {
        check(LowerIntegrity(), "low integrity");
    }
#elif defined(Q_OS_LINUX)
    // Without this, the system does not allow the other two.
    check(prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) == 0, "no_new_privs");
    check(ForbidWriting(targetDir), "landlock");
    check(ForbidSystemCalls(), "seccomp");
#else
    check(false, "sandbox");
#endif
    return missing;
}

}
