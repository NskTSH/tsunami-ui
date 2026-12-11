#pragma once

#include "model/NativeFilePath.h"
#include "model/ProjectAssetPromotion.h"

#include <QDebug>
#include <QDir>
#include <QFileInfo>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QString>

#include <cstring>
#include <vector>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <aclapi.h>
#endif

// Fault injection is confined to one generated solver-queue/<id>/dispatch.json
// and that same entry directory. WRITE_DAC handles and original descriptors are
// retained before denial, so every failure path can restore without reopening.
class LegacyDispatchLookupDenial final
{
public:
    LegacyDispatchLookupDenial() = default;
    LegacyDispatchLookupDenial(const LegacyDispatchLookupDenial&) = delete;
    LegacyDispatchLookupDenial& operator=(const LegacyDispatchLookupDenial&) = delete;
    ~LegacyDispatchLookupDenial()
    {
        QString error;
        if(!restore(&error))qWarning().noquote()<<"Cannot restore the owned ACL fault fixture:"<<error;
    }

    bool apply(const QString& ownedTestRoot,const QString& runId,QString* error=nullptr)
    {
        if(error)error->clear();
#ifdef Q_OS_WIN
        const QRegularExpression id(QStringLiteral("\\A[a-z0-9][a-z0-9._-]{0,47}\\z"));
        const QString directory=QDir(ownedTestRoot).filePath(QStringLiteral("solver-queue/")+runId);
        const QString dispatch=QDir(directory).filePath(QStringLiteral("dispatch.json"));QString pathError;
        if(!id.match(runId).hasMatch()||!QFileInfo(ownedTestRoot).isAbsolute()||!QFileInfo(ownedTestRoot).isDir()||
            !ProjectAssetPromotion::validatePath(ownedTestRoot,true,&pathError)||
            !ProjectAssetPromotion::validatePath(directory,true,&pathError)||
            !ProjectAssetPromotion::validatePath(dispatch,true,&pathError)||!QFileInfo(directory).isDir()||!QFileInfo(dispatch).isFile())
            return fail(error,QStringLiteral("ACL fault injection requires the exact ordinary generated queue entry. %1").arg(pathError));
        if(!file_.capture(dispatch,false,error)||!directory_.capture(directory,true,error))return false;
        HANDLE token=nullptr;
        if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY|TOKEN_DUPLICATE,&token))return fail(error,QStringLiteral("Cannot inspect the fixture user token (%1).").arg(GetLastError()));
        const auto closeToken=qScopeGuard([&]{CloseHandle(token);});
        DWORD required=0;GetTokenInformation(token,TokenUser,nullptr,0,&required);const DWORD sizingError=GetLastError();
        if(sizingError!=ERROR_INSUFFICIENT_BUFFER||required==0||required>65536)return fail(error,QStringLiteral("Fixture user SID size is unavailable or exceeds its budget."));
        std::vector<BYTE> user(required);
        if(!GetTokenInformation(token,TokenUser,user.data(),required,&required))
            return fail(error,QStringLiteral("Cannot read the fixture user SID (%1).").arg(GetLastError()));
        const auto account=reinterpret_cast<TOKEN_USER*>(user.data());
        if(!IsValidSid(account->User.Sid))return fail(error,QStringLiteral("Fixture user SID is invalid."));
        if(!file_.deny(account->User.Sid,FILE_READ_ATTRIBUTES,error))return false;
        if(!directory_.deny(account->User.Sid,FILE_LIST_DIRECTORY,error))return false;
        return impersonateWithoutBackup(token,error);
#else
        Q_UNUSED(ownedTestRoot);Q_UNUSED(runId);
        return fail(error,QStringLiteral("This owned metadata-lookup ACL fixture requires Windows."));
#endif
    }

    bool restore(QString* error=nullptr)
    {
        if(error)error->clear();
#ifdef Q_OS_WIN
        if(impersonating_){
            if(!RevertToSelf())return fail(error,QStringLiteral("Cannot restore the fixture thread token (%1).").arg(GetLastError()));
            impersonating_=false;
        }
        QString directoryError,fileError;
        const bool directoryRestored=directory_.restore(&directoryError);
        const bool fileRestored=file_.restore(&fileError);
        if(!directoryRestored||!fileRestored)return fail(error,directoryError+QLatin1Char(' ')+fileError);
#endif
        return true;
    }

private:
    friend class DispatcherIntentCreationDenial;
    static bool fail(QString* error,const QString& message){if(error)*error=message;return false;}
#ifdef Q_OS_WIN
    bool impersonateWithoutBackup(HANDLE token,QString* error)
    {
        // Backup privilege can bypass the DACL in Windows metadata lookups.
        // Apply the denial to this test thread without changing the process token.
        HANDLE lookupToken=nullptr;
        if(!DuplicateTokenEx(token,TOKEN_ADJUST_PRIVILEGES|TOKEN_QUERY|TOKEN_IMPERSONATE,nullptr,
                SecurityImpersonation,TokenImpersonation,&lookupToken))
            return fail(error,QStringLiteral("Cannot duplicate the fixture token (%1).").arg(GetLastError()));
        const auto closeToken=qScopeGuard([&]{CloseHandle(lookupToken);});
        TOKEN_PRIVILEGES privileges{};
        privileges.PrivilegeCount=1;
        if(!LookupPrivilegeValueW(nullptr,L"SeBackupPrivilege",&privileges.Privileges[0].Luid))
            return fail(error,QStringLiteral("Cannot identify the backup privilege (%1).").arg(GetLastError()));
        if(!AdjustTokenPrivileges(lookupToken,FALSE,&privileges,0,nullptr,nullptr))
            return fail(error,QStringLiteral("Cannot disable the fixture backup privilege (%1).").arg(GetLastError()));
        const DWORD status=GetLastError();
        if(status!=ERROR_SUCCESS&&status!=ERROR_NOT_ALL_ASSIGNED)
            return fail(error,QStringLiteral("Cannot establish the fixture privilege state (%1).").arg(status));
        if(!ImpersonateLoggedOnUser(lookupToken))
            return fail(error,QStringLiteral("Cannot set the fixture thread token (%1).").arg(GetLastError()));
        impersonating_=true;
        return true;
    }

    class OriginalDacl final
    {
    public:
        OriginalDacl()=default;
        OriginalDacl(const OriginalDacl&)=delete;
        OriginalDacl& operator=(const OriginalDacl&)=delete;
        ~OriginalDacl()
        {
            QString ignored;restore(&ignored);
            if(replacement_)LocalFree(replacement_);
            if(descriptor_)LocalFree(descriptor_);
            if(handle_!=INVALID_HANDLE_VALUE)CloseHandle(handle_);
        }
        bool capture(const QString& path,bool isDirectory,QString* error)
        {
            if(handle_!=INVALID_HANDLE_VALUE)return fail(error,QStringLiteral("Use one ACL fixture per generated queue entry."));
            const QString native=NativeFilePath(path);
            handle_=CreateFileW(reinterpret_cast<LPCWSTR>(native.utf16()),READ_CONTROL|WRITE_DAC,
                FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
                isDirectory?FILE_FLAG_BACKUP_SEMANTICS:FILE_ATTRIBUTE_NORMAL,nullptr);
            if(handle_==INVALID_HANDLE_VALUE)return fail(error,QStringLiteral("Cannot retain the owned fixture WRITE_DAC handle (%1).").arg(GetLastError()));
            const DWORD status=GetSecurityInfo(handle_,SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,nullptr,nullptr,&original_,nullptr,&descriptor_);
            if(status!=ERROR_SUCCESS)return fail(error,QStringLiteral("Cannot save the original fixture security descriptor (%1).").arg(status));
            DWORD revision=0;
            if(!GetSecurityDescriptorControl(descriptor_,&control_,&revision))return fail(error,QStringLiteral("Cannot save the original fixture DACL control flags (%1).").arg(GetLastError()));
            return true;
        }
        bool deny(PSID userSid,DWORD deniedMask,QString* error,DWORD inheritance=NO_INHERITANCE)
        {
            EXPLICIT_ACCESSW entry{};entry.grfAccessPermissions=deniedMask;entry.grfAccessMode=DENY_ACCESS;entry.grfInheritance=inheritance;
            entry.Trustee.TrusteeForm=TRUSTEE_IS_SID;entry.Trustee.TrusteeType=TRUSTEE_IS_USER;entry.Trustee.ptstrName=reinterpret_cast<LPWSTR>(userSid);
            const DWORD merged=SetEntriesInAclW(1,&entry,original_,&replacement_);
            if(merged!=ERROR_SUCCESS)return fail(error,QStringLiteral("Cannot build the owned lookup-denial DACL (%1).").arg(merged));
            applied_=true;
            const DWORD status=SetSecurityInfo(handle_,SE_FILE_OBJECT,DACL_SECURITY_INFORMATION|PROTECTED_DACL_SECURITY_INFORMATION,nullptr,nullptr,replacement_,nullptr);
            if(status!=ERROR_SUCCESS)return fail(error,QStringLiteral("Cannot apply the owned lookup-denial DACL (%1).").arg(status));
            return true;
        }
        bool restore(QString* error)
        {
            if(!applied_)return true;
            const SECURITY_INFORMATION protection=(control_&SE_DACL_PROTECTED)?PROTECTED_DACL_SECURITY_INFORMATION:UNPROTECTED_DACL_SECURITY_INFORMATION;
            const DWORD status=SetSecurityInfo(handle_,SE_FILE_OBJECT,DACL_SECURITY_INFORMATION|protection,nullptr,nullptr,original_,nullptr);
            if(status!=ERROR_SUCCESS)return fail(error,QStringLiteral("Cannot restore the original owned fixture DACL (%1).").arg(status));
            PACL restored=nullptr;PSECURITY_DESCRIPTOR descriptor=nullptr;
            const DWORD descriptorRead=GetSecurityInfo(handle_,SE_FILE_OBJECT,DACL_SECURITY_INFORMATION,nullptr,nullptr,&restored,nullptr,&descriptor);
            if(descriptorRead!=ERROR_SUCCESS){if(descriptor)LocalFree(descriptor);return fail(error,QStringLiteral("Cannot verify the restored fixture DACL (%1).").arg(descriptorRead));}
            SECURITY_DESCRIPTOR_CONTROL restoredControl=0;DWORD revision=0;
            const bool controls=GetSecurityDescriptorControl(descriptor,&restoredControl,&revision)!=FALSE;
            const bool equal=(original_==nullptr&&restored==nullptr)||(original_&&restored&&original_->AclSize==restored->AclSize&&std::memcmp(original_,restored,original_->AclSize)==0);
            const bool protectedEqual=(restoredControl&SE_DACL_PROTECTED)==(control_&SE_DACL_PROTECTED);
            LocalFree(descriptor);
            if(!controls||!equal||!protectedEqual)return fail(error,QStringLiteral("The restored fixture DACL differs from its saved original."));
            applied_=false;return true;
        }
    private:
        HANDLE handle_=INVALID_HANDLE_VALUE;
        PSECURITY_DESCRIPTOR descriptor_=nullptr;
        PACL original_=nullptr;
        PACL replacement_=nullptr;
        SECURITY_DESCRIPTOR_CONTROL control_=0;
        bool applied_=false;
    };
    OriginalDacl file_,directory_;
    bool impersonating_=false;
#endif
};

// This independent fault affects only the generated registry directory and
// directories created below it. FILE_ADD_SUBDIRECTORY remains available while
// FILE_ADD_FILE is denied, so mkdir succeeds and intent publication must fail.
class DispatcherIntentCreationDenial final
{
public:
    DispatcherIntentCreationDenial()=default;
    DispatcherIntentCreationDenial(const DispatcherIntentCreationDenial&)=delete;
    DispatcherIntentCreationDenial& operator=(const DispatcherIntentCreationDenial&)=delete;
    ~DispatcherIntentCreationDenial()
    {
        QString error;
        if(!restore(&error))qWarning().noquote()<<"Cannot restore the owned intent-publication ACL fixture:"<<error;
    }
    bool apply(const QString& ownedTestRoot,QString* error=nullptr)
    {
        if(error)error->clear();
#ifdef Q_OS_WIN
        const QString directory=QDir(ownedTestRoot).filePath(QStringLiteral("dispatcher-attempts"));QString pathError;
        if(!QFileInfo(ownedTestRoot).isAbsolute()||!QFileInfo(ownedTestRoot).isDir()||
            !ProjectAssetPromotion::validatePath(ownedTestRoot,true,&pathError)||
            !ProjectAssetPromotion::validatePath(directory,true,&pathError)||!QFileInfo(directory).isDir()||
            !QDir(directory).entryList(QDir::AllEntries|QDir::Hidden|QDir::System|QDir::NoDotAndDotDot).isEmpty())
            return fail(error,QStringLiteral("Intent ACL fault injection requires its own empty ordinary registry directory. %1").arg(pathError));
        if(!directory_.capture(directory,true,error))return false;
        HANDLE token=nullptr;
        if(!OpenProcessToken(GetCurrentProcess(),TOKEN_QUERY,&token))return fail(error,QStringLiteral("Cannot inspect the fixture user token (%1).").arg(GetLastError()));
        DWORD required=0;GetTokenInformation(token,TokenUser,nullptr,0,&required);const DWORD sizingError=GetLastError();
        if(sizingError!=ERROR_INSUFFICIENT_BUFFER||required==0||required>65536){CloseHandle(token);return fail(error,QStringLiteral("Fixture user SID size is unavailable or exceeds its budget."));}
        std::vector<BYTE> user(required);
        const bool tokenRead=GetTokenInformation(token,TokenUser,user.data(),required,&required)!=FALSE;const DWORD tokenError=GetLastError();CloseHandle(token);
        if(!tokenRead)return fail(error,QStringLiteral("Cannot read the fixture user SID (%1).").arg(tokenError));
        const auto account=reinterpret_cast<TOKEN_USER*>(user.data());
        if(!IsValidSid(account->User.Sid))return fail(error,QStringLiteral("Fixture user SID is invalid."));
        return directory_.deny(account->User.Sid,FILE_ADD_FILE,error,CONTAINER_INHERIT_ACE);
#else
        Q_UNUSED(ownedTestRoot);
        return fail(error,QStringLiteral("This owned intent-publication ACL fixture requires Windows."));
#endif
    }
    bool restore(QString* error=nullptr)
    {
        if(error)error->clear();
#ifdef Q_OS_WIN
        return directory_.restore(error);
#else
        return true;
#endif
    }
private:
    static bool fail(QString* error,const QString& message){if(error)*error=message;return false;}
#ifdef Q_OS_WIN
    LegacyDispatchLookupDenial::OriginalDacl directory_;
#endif
};
