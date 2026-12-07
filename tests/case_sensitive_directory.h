#pragma once

#include <QtGlobal>

#ifdef Q_OS_WIN
#include <QDir>
#include <QScopeGuard>
#include <qt_windows.h>

namespace PinloomTest {

inline DWORD setDirectoryCaseSensitivity(const QString &path, bool sensitive)
{
    // MinGW omits two preceding enum entries at this project's Windows target level.
    constexpr auto caseInfoClass = static_cast<FILE_INFO_BY_HANDLE_CLASS>(23);
    const QString native = QDir::toNativeSeparators(path);
    const HANDLE handle = CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),
        FILE_READ_ATTRIBUTES | FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return GetLastError();
    const auto close = qScopeGuard([handle] { CloseHandle(handle); });
    FILE_CASE_SENSITIVE_INFO mode{};
    if (!GetFileInformationByHandleEx(handle, caseInfoClass, &mode, sizeof(mode)))
        return GetLastError();
    if (bool(mode.Flags & FILE_CS_FLAG_CASE_SENSITIVE_DIR) == sensitive)
        return ERROR_SUCCESS;
    mode.Flags = sensitive ? FILE_CS_FLAG_CASE_SENSITIVE_DIR : 0;
    if (!SetFileInformationByHandle(handle, caseInfoClass, &mode, sizeof(mode))
        || !GetFileInformationByHandleEx(handle, caseInfoClass, &mode, sizeof(mode)))
        return GetLastError();
    return bool(mode.Flags & FILE_CS_FLAG_CASE_SENSITIVE_DIR) == sensitive ? ERROR_SUCCESS : ERROR_NOT_SUPPORTED;
}

} // namespace PinloomTest
#endif
