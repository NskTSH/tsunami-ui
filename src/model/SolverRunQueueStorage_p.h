#pragma once
#include "SolverRunQueueIndex.h"
#include "NativeFilePath.h"
#include "ProjectAssetPromotion.h"
#include "ProjectStorage.h"
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QRegularExpression>
#include <limits>
#include <filesystem>
#include <system_error>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#elif defined(Q_OS_LINUX)
#include <cerrno>
#include <csignal>
#include <sys/types.h>
#endif
namespace NskTshSolverQueueStorage {
inline QString File(const QString& dir,const QString& name) { return QDir(dir).filePath(name); }
inline QString Sha(const QByteArray& bytes) { return QString::fromLatin1(QCryptographicHash::hash(bytes,QCryptographicHash::Sha256).toHex()); }
inline bool Id(const QString& id) { static const QRegularExpression re(QStringLiteral("\\A[a-z0-9][a-z0-9._-]{0,47}\\z"));return re.match(id).hasMatch(); }
inline bool Digest(const QString& id) { static const QRegularExpression re(QStringLiteral("\\A[0-9a-f]{64}\\z"));return re.match(id).hasMatch(); }
inline bool Keys(const QJsonObject& j,const QStringList& keys) { if(j.size()!=keys.size())return false;for(const auto& k:keys)if(!j.contains(k))return false;return true; }
inline bool Safe(const QString& path,bool write=false) { QString error;return QFileInfo(path).isAbsolute()&&ProjectAssetPromotion::validatePath(path,write,&error); }
inline std::optional<bool> Presence(const QString& path,QString* error=nullptr)
{
    if(!Safe(path)){if(error)*error=QStringLiteral("Ownership metadata path is unsafe.");return {};}
    std::error_code failure;
#ifdef Q_OS_WIN
    const std::filesystem::path native(NativeFilePath(path).toStdWString());
#else
    const std::filesystem::path native(QFile::encodeName(path).constData());
#endif
    const auto status=std::filesystem::symlink_status(native,failure);
    if(failure==std::errc::no_such_file_or_directory)return false;
    if(failure){if(error)*error=QStringLiteral("Ownership metadata presence is unknown (OS error %1).").arg(failure.value());return {};}
    if(std::filesystem::is_symlink(status)||QFileInfo(path).isJunction()){if(error)*error=QStringLiteral("Ownership metadata is a symbolic link or junction.");return {};}
    return status.type()!=std::filesystem::file_type::not_found;
}
inline bool EntryPath(const QString& dir) { return Safe(dir,true)&&QFileInfo(QFileInfo(dir).absolutePath()).fileName()==QStringLiteral("solver-queue")&&Id(QFileInfo(dir).fileName()); }
inline bool Decimal(const QJsonValue& j,quint64& n) { if(!j.isString())return false;bool ok=false;const auto s=j.toString();n=s.toULongLong(&ok);return ok&&QString::number(n)==s; }
inline QJsonObject Owner(const RunnerProcessIdentity& p) { return {{"pid",QString::number(p.processId)},{"birth",QString::number(p.processStartToken)},{"executable",p.executablePath}}; }
inline std::optional<RunnerProcessIdentity> Owner(const QJsonObject& j) {
    RunnerProcessIdentity p;if(!Keys(j,{"pid","birth","executable"})||!Decimal(j.value("pid"),p.processId)||!Decimal(j.value("birth"),p.processStartToken)||!j.value("executable").isString())return {};
    p.executablePath=j.value("executable").toString();return p.isValid()&&p.processId<=std::numeric_limits<quint32>::max()&&Safe(p.executablePath)?std::optional(p):std::nullopt;
}
inline bool SameOwner(const RunnerProcessIdentity& a,const RunnerProcessIdentity& b) {return a.processId==b.processId&&a.processStartToken==b.processStartToken&&ProjectStorage::sameFilePath(a.executablePath,b.executablePath);}
inline bool ProvenDead(const RunnerProcessIdentity& owner) {
#ifdef Q_OS_WIN
    HANDLE process=OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,static_cast<DWORD>(owner.processId));
    if(!process)return GetLastError()==ERROR_INVALID_PARAMETER;
    const bool exited=WaitForSingleObject(process,0)==WAIT_OBJECT_0;
    FILETIME created{},exitedAt{},kernel{},user{};bool different=false;
    if(GetProcessTimes(process,&created,&exitedAt,&kernel,&user)) { ULARGE_INTEGER time{};time.LowPart=created.dwLowDateTime;time.HighPart=created.dwHighDateTime;different=time.QuadPart!=owner.processStartToken; }
    CloseHandle(process);return exited||different;
#elif defined(Q_OS_LINUX)
    if(owner.processId>static_cast<quint64>(std::numeric_limits<pid_t>::max()))return false;
    errno=0;
    if(kill(static_cast<pid_t>(owner.processId),0)!=0&&errno==ESRCH)return true;
    QString error;const auto current=RunnerProcessControl::inspectProcess(owner.processId,owner.executablePath,&error);
    return current&&current->processStartToken!=owner.processStartToken;
#else
    QString error;const auto current=RunnerProcessControl::inspectProcess(owner.processId,owner.executablePath,&error);
    return current&&current->processStartToken!=owner.processStartToken;
#endif
}
inline bool Read(const QString& path,QJsonObject& output,QString* hash=nullptr) {
    if(!Safe(path)||!QFileInfo(path).isFile())return false;
    QByteArray bytes;
#ifdef Q_OS_WIN
    const QString native=NativeFilePath(path);HANDLE h=CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),GENERIC_READ,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_ATTRIBUTE_NORMAL,nullptr);
    if(h==INVALID_HANDLE_VALUE)return false;
    LARGE_INTEGER size{};bool ok=GetFileSizeEx(h,&size)&&size.QuadPart>0&&size.QuadPart<=SolverRunQueueIndex::MaximumMetadataBytes;
    if(ok){bytes.resize(static_cast<qsizetype>(size.QuadPart));DWORD done=0;ok=ReadFile(h,bytes.data(),static_cast<DWORD>(bytes.size()),&done,nullptr)&&done==static_cast<DWORD>(bytes.size());}CloseHandle(h);if(!ok)return false;
#else
    QFile file(path);if(!file.open(QIODevice::ReadOnly)||file.size()<=0||file.size()>SolverRunQueueIndex::MaximumMetadataBytes)return false;bytes=file.readAll();
#endif
    QJsonParseError error;const auto doc=QJsonDocument::fromJson(bytes,&error);
    if(error.error!=QJsonParseError::NoError||!doc.isObject()||doc.toJson(QJsonDocument::Compact)!=bytes)return false;
    output=doc.object();if(hash)*hash=Sha(bytes);return true;
}
inline bool BoundMarker(const QJsonObject& j,const SolverQueuedRunRecord& r) {return j.value("format")==QJsonValue("nsktsh-solver-queue-marker")&&j.value("schema_version")==QJsonValue(1)&&j.value("run_id")==QJsonValue(r.runId)&&j.value("request_sha256")==QJsonValue(r.requestSha256)&&j.value("time_utc").isString()&&QDateTime::fromString(j.value("time_utc").toString(),Qt::ISODateWithMs).isValid();}

}
