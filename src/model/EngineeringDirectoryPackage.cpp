#include "EngineeringInterchange.h"
#include "EngineeringOwnedDirectory_p.h"
#include "model/StrictEngineeringJson.h"
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QSet>
#include <QRegularExpression>
#include <QUuid>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <vector>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winternl.h>
#endif

namespace {
bool failure(QString* e,const QString& message){if(e)*e=message;return false;}
bool typedEnvelope(const EngineeringPackageBytes& packet,QString* e)
{
    if(!packet.validateEnvelope(e))return false;QJsonObject object;
    if(!StrictEngineeringJson::parseObject(packet.manifest,EngineeringPackageBytes::MaximumManifestBytes,object,e))return false;
    if(object.value("format")==QJsonValue("nsktsh-engineering-request")){EngineeringRequest request;return EngineeringRequest::fromJson(object,request,e)&&request.validate(packet,e);}
    EngineeringResult result;return EngineeringResult::fromJson(object,result,e); // Binding requires explicit ResultAdmission + exact request.
}
#ifdef Q_OS_WIN
struct Handle final {
    HANDLE value=INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE h=INVALID_HANDLE_VALUE):value(h){}
    ~Handle(){close();}Handle(const Handle&)=delete;Handle& operator=(const Handle&)=delete;
    Handle(Handle&& h)noexcept:value(h.value){h.value=INVALID_HANDLE_VALUE;}
    Handle& operator=(Handle&& h)noexcept{if(this!=&h){close();value=h.value;h.value=INVALID_HANDLE_VALUE;}return *this;}
    void close(){if(valid())CloseHandle(value);value=INVALID_HANDLE_VALUE;}
    bool valid()const{return value!=INVALID_HANDLE_VALUE&&value!=nullptr;}
};
QString native(const QString& p){return QStringLiteral("\\\\?\\")+QDir::toNativeSeparators(p);}
LPCWSTR wide(const QString& p){return reinterpret_cast<LPCWSTR>(p.utf16());}
bool location(const QString& input,QString& output,QString* e)
{
    if(!StrictEngineeringJson::wellFormedUtf16(input)||input.size()<3||input.size()>30000)return failure(e,"Invalid directory text.");
    const auto p=QDir::fromNativeSeparators(input);
    if(!p[0].isLetter()||p[0].unicode()>127||p[1]!=':'||p[2]!='/'||QDir::cleanPath(p)!=p||p.contains("//"))return failure(e,"Only explicit normalized Windows local-drive paths are admitted.");
    for(const auto c:p)if(c.unicode()<32||c.unicode()==127)return failure(e,"Directory contains control text.");
    const auto driveRoot=QDir::toNativeSeparators(p.first(3));
    if(!EngineeringOwnedDirectory::admittedDriveType(GetDriveTypeW(wide(driveRoot))))return failure(e,"Only Windows DRIVE_FIXED package locations are qualified; remote/unknown/removable/optical/RAM drives are refused.");
    static const QRegularExpression device(QStringLiteral("\\A(?:CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])\\z"));
    for(const auto& part:p.mid(3).split('/',Qt::SkipEmptyParts)){
        if(part=="."||part==".."||part.contains(':')||part.endsWith('.')||part.endsWith(' ')||device.match(part.section('.',0,0).toUpper()).hasMatch())return failure(e,"Ambiguous directory component.");
        for(const auto c:part)if(QStringLiteral("<>\"|?*").contains(c))return failure(e,"Reserved directory character.");
    }
    output=p;return true;
}
bool directoryHandle(const QString& path,Handle& out,QString* e)
{
    const auto n=native(path);Handle h(CreateFileW(wide(n),FILE_READ_ATTRIBUTES|FILE_TRAVERSE,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if(!h.valid()||!GetFileInformationByHandle(h.value,&info)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT)||!(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY))return failure(e,"Directory ancestry is missing, linked, reparse or cannot be pinned.");
    out=std::move(h);return true;
}
bool pinAncestors(const QString& directory,std::vector<Handle>& pins,QString* e)
{
    QString path=directory.first(3);Handle root;if(!directoryHandle(path,root,e))return false;pins.emplace_back(std::move(root));
    for(const auto& part:directory.mid(3).split('/',Qt::SkipEmptyParts)){if(!path.endsWith('/'))path+='/';path+=part;Handle item;if(!directoryHandle(path,item,e))return false;pins.emplace_back(std::move(item));}
    return true;
}
bool readFile(const QString& path,quint64 maximum,QByteArray& out,QString* e,const LoadControl& control)
{
    const auto n=native(path);Handle h(CreateFileW(wide(n),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_SEQUENTIAL_SCAN,nullptr));
    BY_HANDLE_FILE_INFORMATION info{};LARGE_INTEGER size{};
    if(!h.valid()||GetFileType(h.value)!=FILE_TYPE_DISK||!GetFileInformationByHandle(h.value,&info)||(info.dwFileAttributes&(FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_DIRECTORY))||!GetFileSizeEx(h.value,&size)||size.QuadPart<=0||static_cast<quint64>(size.QuadPart)>maximum)return failure(e,"Artifact is missing, linked, non-regular, busy or exceeds declared bound.");
    QByteArray data;data.resize(static_cast<qsizetype>(size.QuadPart));qsizetype at=0;
    while(at<data.size()){if(control.isCancelled())return failure(e,"Package read cancelled.");DWORD got=0;const auto chunk=static_cast<DWORD>(std::min<qsizetype>(65536,data.size()-at));if(!ReadFile(h.value,data.data()+at,chunk,&got,nullptr)||got!=chunk)return failure(e,"Artifact read did not match pinned size.");at+=got;}
    char extra=0;DWORD got=0;if(!ReadFile(h.value,&extra,1,&got,nullptr)||got)return failure(e,"Artifact grew during bounded read.");out=std::move(data);return true;
}
struct OwnedFile {QString name;DWORD volume=0,high=0,low=0;};
bool writeFile(const QString& path,const QByteArray& data,OwnedFile& owned,bool& created,QString* e,const LoadControl& control)
{
    created=false;
    const auto n=native(path);Handle h(CreateFileW(wide(n),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
    if(!h.valid())return failure(e,"New owned artifact could not be created.");
    BY_HANDLE_FILE_INFORMATION identity{};if(!GetFileInformationByHandle(h.value,&identity))return failure(e,"Created file identity unavailable; retained for diagnosis.");
    owned.volume=identity.dwVolumeSerialNumber;owned.high=identity.nFileIndexHigh;owned.low=identity.nFileIndexLow;created=true;qsizetype at=0;
    while(at<data.size()){if(control.isCancelled())return failure(e,"Package write cancelled.");DWORD wrote=0;const auto chunk=static_cast<DWORD>(std::min<qsizetype>(65536,data.size()-at));if(!WriteFile(h.value,data.constData()+at,chunk,&wrote,nullptr)||wrote!=chunk)return failure(e,"Owned artifact write failed.");at+=wrote;}
    return FlushFileBuffers(h.value)||failure(e,"Owned artifact flush failed.");
}
struct Stage final {
    QString path;QVector<OwnedFile> createdFiles;Handle pin;bool published=false;QString* error=nullptr;
    ~Stage(){
        if(published||path.isEmpty())return;
        if(!pin.valid()){if(error)*error+=QStringLiteral(" Unadmitted staging candidate retained without name-based cleanup: ")+path;return;}
        for(const auto& owned:createdFiles){const auto n=native(QDir(path).filePath(owned.name));Handle h(CreateFileW(wide(n),DELETE|FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));BY_HANDLE_FILE_INFORMATION info{};
            if(h.valid()&&GetFileInformationByHandle(h.value,&info)&&!(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))&&info.dwVolumeSerialNumber==owned.volume&&info.nFileIndexHigh==owned.high&&info.nFileIndexLow==owned.low){FILE_DISPOSITION_INFO remove{TRUE};SetFileInformationByHandle(h.value,FileDispositionInfo,&remove,sizeof(remove));}}
        QString cleanupError;
        if(!EngineeringOwnedDirectory::markEmptyForDeletion(pin.value,&cleanupError)&&error)*error+=QStringLiteral(" Retained owned staging directory for diagnosis: ")+path+QStringLiteral(" (")+cleanupError+QLatin1Char(')');
        pin.close(); // Delete disposition addresses the retained object, never a replacement pathname.
    } // Exact created file identities + empty owned directory only; never recurse.
};
#endif
}

#ifdef Q_OS_WIN
bool EngineeringOwnedDirectory::admittedDriveType(UINT type){return type==DRIVE_FIXED;}
bool EngineeringOwnedDirectory::createOnly(HANDLE parent,const QString& leaf,HANDLE& owned,QString* e)
{
    if(owned!=INVALID_HANDLE_VALUE||parent==INVALID_HANDLE_VALUE||parent==nullptr||leaf.isEmpty()||leaf.size()>120||leaf=="."||leaf==".."||leaf.endsWith('.')||leaf.endsWith(' '))return failure(e,"Invalid new-directory ownership arguments.");
    for(const auto c:leaf)if(!((c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='.'||c=='-'||c=='_'))return failure(e,"New-directory name must be a bounded plain component.");
    BY_HANDLE_FILE_INFORMATION parentInfo{};
    if(!GetFileInformationByHandle(parent,&parentInfo)||!(parentInfo.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(parentInfo.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))return failure(e,"Parent handle is not a verified non-reparse directory.");
    const auto module=GetModuleHandleW(L"ntdll.dll");const auto address=module?GetProcAddress(module,"NtCreateFile"):nullptr;
    if(!address)return failure(e,"NtCreateFile is unavailable; no path-create fallback is permitted.");
    using Create=decltype(&NtCreateFile);Create create=nullptr;static_assert(sizeof(create)==sizeof(address));std::memcpy(&create,&address,sizeof(create));
    UNICODE_STRING name{};name.Buffer=const_cast<PWSTR>(reinterpret_cast<LPCWSTR>(leaf.utf16()));name.Length=static_cast<USHORT>(leaf.size()*static_cast<qsizetype>(sizeof(wchar_t)));name.MaximumLength=name.Length;
    OBJECT_ATTRIBUTES attributes{};attributes.Length=static_cast<ULONG>(sizeof(attributes));attributes.RootDirectory=parent;attributes.ObjectName=&name;attributes.Attributes=OBJ_CASE_INSENSITIVE;
    IO_STATUS_BLOCK status{};HANDLE created=INVALID_HANDLE_VALUE;
    const auto result=create(&created,DELETE|FILE_READ_ATTRIBUTES|FILE_TRAVERSE|SYNCHRONIZE,&attributes,&status,nullptr,FILE_ATTRIBUTE_NORMAL,FILE_SHARE_READ|FILE_SHARE_WRITE,FILE_CREATE,FILE_DIRECTORY_FILE|FILE_SYNCHRONOUS_IO_NONALERT,nullptr,0);
    if(result<0)return failure(e,QStringLiteral("Atomic create-only directory acquisition failed (NTSTATUS %1); no existing generation adopted.").arg(static_cast<quint32>(result),8,16,QLatin1Char('0')));
    Handle candidate(created);BY_HANDLE_FILE_INFORMATION info{};
    if(status.Information!=static_cast<ULONG_PTR>(FILE_CREATED)||!candidate.valid()||!GetFileInformationByHandle(candidate.value,&info)||!(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))return failure(e,"Created-directory ownership could not be admitted; no cleanup by name.");
    owned=candidate.value;candidate.value=INVALID_HANDLE_VALUE;return true;
}
bool EngineeringOwnedDirectory::markEmptyForDeletion(HANDLE owned,QString* e)
{
    BY_HANDLE_FILE_INFORMATION info{};
    if(owned==INVALID_HANDLE_VALUE||owned==nullptr||!GetFileInformationByHandle(owned,&info)||!(info.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)||(info.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT))return failure(e,"Owned directory handle could not be admitted for cleanup.");
    FILE_DISPOSITION_INFO remove{TRUE};
    return SetFileInformationByHandle(owned,FileDispositionInfo,&remove,sizeof(remove))||failure(e,QStringLiteral("Owned empty-directory deletion failed; retained (Win32 %1).").arg(GetLastError()));
}
#endif

bool EngineeringDirectoryPackage::read(const QString& directory,EngineeringPackageBytes& out,QString* e,const LoadControl& control)
{
    if(e)e->clear();
#ifdef Q_OS_WIN
    QString root;std::vector<Handle> pins;if(!location(directory,root,e)||!pinAncestors(root,pins,e)||control.isCancelled())return failure(e,"Package location/cancellation admission failed.");
    EngineeringPackageBytes c;if(!readFile(QDir(root).filePath("manifest.json"),EngineeringPackageBytes::MaximumManifestBytes,c.manifest,e,control))return false;
    QJsonObject o;if(!StrictEngineeringJson::parseObject(c.manifest,EngineeringPackageBytes::MaximumManifestBytes,o,e)||!o.value("artifacts").isArray()||o.value("artifacts").toArray().size()>64)return failure(e,"Artifact ledger invalid.");
    QVector<EngineeringArtifact> artifacts;QSet<QString> names{QStringLiteral("manifest.json")},ids;quint64 bytes=static_cast<quint64>(c.manifest.size());
    for(const auto& value:o.value("artifacts").toArray()){EngineeringArtifact a;if(!EngineeringArtifact::fromJson(value,a,e)||names.contains(a.relativePath.toCaseFolded())||ids.contains(a.id)||a.bytes>EngineeringPackageBytes::MaximumPackageBytes-bytes)return failure(e,"Artifact path collision/size overflow.");names.insert(a.relativePath.toCaseFolded());ids.insert(a.id);bytes+=a.bytes;artifacts.append(a);}
    WIN32_FIND_DATAW entry{};const auto pattern=native(QDir(root).filePath("*"));HANDLE search=FindFirstFileW(wide(pattern),&entry);if(search==INVALID_HANDLE_VALUE)return failure(e,"Package enumeration failed.");
    qsizetype entries=0;bool enumerationOk=true;DWORD enumerationError=ERROR_SUCCESS;
    do{const auto name=QString::fromWCharArray(entry.cFileName);if(name=="."||name=="..")continue;if(control.isCancelled()||++entries>names.size()||!names.contains(name)||(entry.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))){enumerationOk=false;break;}}while(FindNextFileW(search,&entry));
    enumerationError=GetLastError();FindClose(search);
    if(!enumerationOk||enumerationError!=ERROR_NO_MORE_FILES||entries!=names.size())return failure(e,"Package contains missing/unknown/linked entries or enumeration failed.");
    for(const auto& artifact:artifacts){QByteArray data;if(!readFile(QDir(root).filePath(artifact.relativePath),artifact.bytes,data,e,control)||static_cast<quint64>(data.size())!=artifact.bytes)return false;c.artifacts.insert(artifact.relativePath,std::move(data));}
    if(!typedEnvelope(c,e))return false;out=std::move(c);return true;
#else
    Q_UNUSED(directory);Q_UNUSED(out);Q_UNUSED(control);return failure(e,"Directory package IO is staged for Windows local drives only.");
#endif
}
bool EngineeringDirectoryPackage::writeNew(const QString& destination,const EngineeringPackageBytes& packet,QString* e,const LoadControl& control)
{
    if(e)e->clear();if(!typedEnvelope(packet,e)||control.isCancelled())return failure(e,"Package/cancellation admission failed before publication.");
#ifdef Q_OS_WIN
    QString target;if(!location(destination,target,e)||target.size()<=3)return failure(e,"New package destination invalid.");const auto parent=QFileInfo(target).absolutePath();std::vector<Handle> parents;if(!pinAncestors(parent,parents,e))return false;
    const auto finalNative=native(target);if(GetFileAttributesW(wide(finalNative))!=INVALID_FILE_ATTRIBUTES)return failure(e,"Destination already exists; replacement is forbidden.");
    Stage stage;stage.error=e;const auto stageName=".nsktsh-engineering-"+QUuid::createUuid().toString(QUuid::WithoutBraces);stage.path=QDir(parent).filePath(stageName);
    HANDLE stageHandle=INVALID_HANDLE_VALUE;
    if(!EngineeringOwnedDirectory::createOnly(parents.back().value,stageName,stageHandle,e))return false;
    stage.pin=Handle(stageHandle);
    const auto write=[&](const QString& name,const QByteArray& data){OwnedFile owned;owned.name=name;bool created=false;const bool ok=writeFile(QDir(stage.path).filePath(name),data,owned,created,e,control);if(created)stage.createdFiles.append(owned);return ok;};
    for(auto i=packet.artifacts.constBegin();i!=packet.artifacts.constEnd();++i)if(!write(i.key(),i.value()))return false;
    if(!write("manifest.json",packet.manifest)||control.isCancelled())return failure(e,"Publication cancelled before atomic rename.");
    // Files are already flushed. One native no-replace rename of the OWNED
    // directory handle; no check-then-overwrite operation or recursive move.
    QByteArray buffer(static_cast<qsizetype>(sizeof(FILE_RENAME_INFO))+finalNative.size()*static_cast<qsizetype>(sizeof(wchar_t)),char(0));
    auto* info=reinterpret_cast<FILE_RENAME_INFO*>(buffer.data());info->ReplaceIfExists=FALSE;info->RootDirectory=nullptr;info->FileNameLength=static_cast<DWORD>(finalNative.size()*static_cast<qsizetype>(sizeof(wchar_t)));memcpy(info->FileName,finalNative.utf16(),info->FileNameLength);
    if(!SetFileInformationByHandle(stage.pin.value,FileRenameInfo,info,static_cast<DWORD>(buffer.size())))return failure(e,"Atomic new-destination directory publication failed.");
    stage.published=true;stage.pin.close();EngineeringPackageBytes reread;
    if(!read(target,reread,e,control)||reread.manifest!=packet.manifest||reread.artifacts!=packet.artifacts)return failure(e,"Published generation failed re-admission; retained for diagnosis.");
    return true;
#else
    Q_UNUSED(destination);return failure(e,"Directory publication is staged for Windows local drives only.");
#endif
}
