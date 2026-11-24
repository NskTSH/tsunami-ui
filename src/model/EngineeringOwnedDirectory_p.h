#pragma once
// STAGED private native boundary; not an installed SDK/API. NOT EXECUTED.
#include <QString>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
namespace EngineeringOwnedDirectory {
bool admittedDriveType(UINT); // Candidate profile: DRIVE_FIXED only.
// parent is already pinned/verified. singleComponent must be a plain new leaf.
// One FILE_CREATE syscall obtains ownership and handle together; no open-if.
bool createOnly(HANDLE parent,const QString& singleComponent,HANDLE& owned,
                QString* error=nullptr);
// Call only with the retained handle returned by createOnly, never by path.
// Unknown children cause failure/retention; no recursive removal/fallback.
bool markEmptyForDeletion(HANDLE owned,QString* error=nullptr);
}
#endif
