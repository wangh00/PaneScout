#pragma once
#include "directory.h"

inline bool under(const Path& path,const Path& directory) {
    const auto& base=directory.native();
    const auto& value=path.native();
    return value.size()>=base.size() && !_wcsnicmp(base.c_str(),value.c_str(),base.size()) &&
           (value.size()==base.size() || base.back()==L'\\' || value[base.size()]==L'\\');
}

struct Watch {
    HANDLE directory=INVALID_HANDLE_VALUE;
    OVERLAPPED operation{};
    alignas(DWORD) BYTE buffer[65536];
    bool active=false, recursive=true;
    DWORD filter=FILE_NOTIFY_CHANGE_FILE_NAME|FILE_NOTIFY_CHANGE_DIR_NAME|FILE_NOTIFY_CHANGE_SIZE|
                 FILE_NOTIFY_CHANGE_LAST_WRITE|FILE_NOTIFY_CHANGE_ATTRIBUTES;

    ~Watch() {
        if (directory==INVALID_HANDLE_VALUE) return;
        if (active) {
            CancelIoEx(directory,&operation);
            DWORD bytes;
            GetOverlappedResult(directory,&operation,&bytes,TRUE);
        }
        CloseHandle(directory);
        CloseHandle(operation.hEvent);
    }
    void arm() {
        ResetEvent(operation.hEvent);
        active=ReadDirectoryChangesW(directory,buffer,sizeof(buffer),recursive,filter,
                                     nullptr,&operation,nullptr);
    }
    void open(const Path& path,bool subtree=true) {
        recursive=subtree;
        directory=CreateFileW(path.c_str(),FILE_LIST_DIRECTORY,FILE_SHARE_WRITE|FILE_SHARE_READ|FILE_SHARE_DELETE,
                              nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OVERLAPPED,nullptr);
        if (directory==INVALID_HANDLE_VALUE) return;
        operation.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);
        arm();
    }
    bool collect(const Path& root,const Path& excluded,ChangedPaths& paths,bool rearm=true,std::pair<Path,Path>* renamed=nullptr) {
        DWORD bytes;
        const bool ok=GetOverlappedResult(directory,&operation,&bytes,FALSE);
        active=false;
        if (!ok) return !rearm && GetLastError()==ERROR_OPERATION_ABORTED;
        Path before;
        for (DWORD offset=0;offset<bytes;) {
            const auto change=reinterpret_cast<FILE_NOTIFY_INFORMATION*>(buffer+offset);
            const auto path=root/wstring(change->FileName,change->FileNameLength/sizeof(wchar_t));
            if (renamed) {
                if (!before.empty() && change->Action==FILE_ACTION_RENAMED_NEW_NAME) *renamed={std::move(before),path};
                if (change->Action==FILE_ACTION_RENAMED_OLD_NAME) before=path;
                if (change->Action!=FILE_ACTION_RENAMED_OLD_NAME) before.clear();
            }
            if (excluded.empty() || !under(path,excluded)) paths.insert(path.wstring());
            if (!change->NextEntryOffset) break;
            offset+=change->NextEntryOffset;
        }
        if (rearm) arm();
        return bytes!=0;
    }
};
