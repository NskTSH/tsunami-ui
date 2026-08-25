#include "CrashDumpHandler.h"

#include <QDir>
#include <QFileInfo>

#include <algorithm>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#include <dbghelp.h>

#include <array>
#include <cwchar>

namespace {

std::array<wchar_t, 32768> g_dumpDirectory{};

LONG WINAPI WriteUnhandledDump(EXCEPTION_POINTERS* exceptionPointers)
{
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    std::array<wchar_t, 32768> path{};
    const int count = _snwprintf_s(
        path.data(), path.size(), _TRUNCATE,
        L"%ls\\TsunamiSimUI-%04u%02u%02uT%02u%02u%02uZ-pid%lu.dmp",
        g_dumpDirectory.data(), utc.wYear, utc.wMonth, utc.wDay, utc.wHour,
        utc.wMinute, utc.wSecond, GetCurrentProcessId());
    if (count <= 0) return EXCEPTION_EXECUTE_HANDLER;

    const HANDLE file = CreateFileW(
        path.data(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
    if (file == INVALID_HANDLE_VALUE) return EXCEPTION_EXECUTE_HANDLER;

    MINIDUMP_EXCEPTION_INFORMATION exceptionInfo{};
    exceptionInfo.ThreadId = GetCurrentThreadId();
    exceptionInfo.ExceptionPointers = exceptionPointers;
    exceptionInfo.ClientPointers = FALSE;
    const auto type = static_cast<MINIDUMP_TYPE>(
        MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory |
        MiniDumpWithUnloadedModules);
    (void)MiniDumpWriteDump(
        GetCurrentProcess(), GetCurrentProcessId(), file, type,
        exceptionPointers != nullptr ? &exceptionInfo : nullptr,
        nullptr, nullptr);
    (void)FlushFileBuffers(file);
    CloseHandle(file);
    return EXCEPTION_EXECUTE_HANDLER;
}

} // namespace
#endif

bool CrashDumpHandler::install(const QString& directory, QString* error)
{
#ifdef Q_OS_WIN
    const QFileInfo info(directory);
    if (!info.isAbsolute() ||
        (!info.exists() && !QDir().mkpath(info.absoluteFilePath()))) {
        if (error) *error = QStringLiteral("crash dump directory is unavailable");
        return false;
    }
    const QFileInfo created(info.absoluteFilePath());
    if (!created.isDir() || created.isSymLink()) {
        if (error) *error = QStringLiteral("crash dump directory is unsafe");
        return false;
    }
    const std::wstring native = QDir::toNativeSeparators(
        created.absoluteFilePath()).toStdWString();
    if (native.empty() || native.size() >= g_dumpDirectory.size()) {
        if (error) *error = QStringLiteral("crash dump directory path is too long");
        return false;
    }
    std::copy(native.cbegin(), native.cend(), g_dumpDirectory.begin());
    g_dumpDirectory[native.size()] = L'\0';
    SetUnhandledExceptionFilter(WriteUnhandledDump);
#else
    Q_UNUSED(directory);
    Q_UNUSED(error);
#endif
    return true;
}
