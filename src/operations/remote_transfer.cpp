#include "ui/window.h"
#include "filesystem/remote.h"

namespace {
using FileHandle=std::unique_ptr<void,decltype(&CloseHandle)>;

struct LocalInfo {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    bool exists;
    explicit LocalInfo(const Path& path):exists(GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&data)!=FALSE) {
        if (!exists) {
            const auto error=GetLastError();
            if (error==ERROR_FILE_NOT_FOUND || error==ERROR_PATH_NOT_FOUND) return;
            throw RemoteError{errorText(error)};
        }
        if (data.dwFileAttributes&FILE_ATTRIBUTE_REPARSE_POINT) throw RemoteError{tr(Text::RemoteUnsupported)};
    }
    bool directory() const {return data.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY;}
    Bytes size() const {return (Bytes(data.nFileSizeHigh)<<32)|data.nFileSizeLow;}
};

struct RemoteCopy {
    Remote& client;
    Transfer& transfer;
    bool retry;
    using Folder=std::map<wstring,RemoteEntry>;
    std::map<Path,Folder> folders;

    Folder& listing(const Path& folder) {
        const auto cached=folders.find(folder);
        if (cached!=folders.end()) return cached->second;
        Folder entries;
        for (auto& entry:client.list(folder)) entries.emplace(lower(entry.name),std::move(entry));
        return folders.emplace(folder,std::move(entries)).first->second;
    }

    const RemoteEntry* find(const Path& path) {
        const auto& entries=listing(path.parent_path());
        const auto name=path.filename().native();
        const auto it=entries.find(lower(name));
        if (it==entries.end()) return nullptr;
        if (it->second.name!=name) throw RemoteError{tr(Text::RemoteCollision)+name};
        return &it->second;
    }

    void remember(const Path& path,DWORD attributes,Bytes size) {
        const auto name=path.filename().native();
        auto& entry=folders.at(path.parent_path())[lower(name)];
        entry.name=name;
        entry.attributes=attributes;
        entry.size=size;
    }

    void ensureFolder(const Path& path) {
        if (!isRemote(path)) {
            const LocalInfo info(path);
            if (info.directory()) return;
            if (!info.exists && CreateDirectoryW(path.c_str(),nullptr)) return;
            throw RemoteError{tr(Text::NameTaken)+path.native()};
        }
        const auto prior=find(path);
        if (prior && prior->directory()) return;
        if (prior) throw RemoteError{tr(Text::NameTaken)+path.native()};
        client.mkdir(path);
        remember(path,FILE_ATTRIBUTE_DIRECTORY,0);
        folders[path]={};
    }

    void copy(const Path& source,const Path& target,const FolderSync::Item* expected) {
        if (!transfer.proceed()) throw RemoteError{tr(Text::Cancelled)};
        transfer.showFile(source.c_str());
        const bool upload=isRemote(target);
        const auto& local=upload?source:target;
        const auto& remote=upload?target:source;
        const LocalInfo info(local);
        const auto item=find(remote);
        if ((upload && !info.exists) || (!upload && !item)) throw RemoteError{tr(Text::SourceChanged)};
        const bool folder=upload?info.directory():item->directory();
        const bool exists=upload?item!=nullptr:info.exists;
        const auto size=upload?info.size():item->size;
        const bool replace=expected && expected->replace;
        if (expected) {
            const auto modified=upload?info.data.ftLastWriteTime:item->modified;
            if (folder!=expected->directory || (!folder && (size!=expected->size ||
                CompareFileTime(&modified,&expected->modified)))) throw RemoteError{tr(Text::SyncChanged)};
            if (replace) {
                if (!exists || (upload?item->directory():info.directory())) throw RemoteError{tr(Text::SyncChanged)};
                if (expected->remoteTag!=item->etag) throw RemoteError{tr(Text::SyncChanged)};
                const auto previous=upload?item->modified:info.data.ftLastWriteTime;
                if (expected->oldSize!=(upload?item->size:info.size()) ||
                    CompareFileTime(&previous,&expected->oldModified)) throw RemoteError{tr(Text::SyncChanged)};
            }
        }
        if (folder) {
            ensureFolder(target);
            if (expected) return;
            if (upload) {
                std::error_code ec;
                std::filesystem::directory_iterator it(source,ec);
                for (;!ec && it!=std::filesystem::directory_iterator{};it.increment(ec))
                    copy(it->path(),target/it->path().filename(),nullptr);
                if (ec) throw RemoteError{errorText(ec.value())};
                return;
            }
            for (const auto& [key,child]:listing(source)) copy(source/child.name,target/child.name,nullptr);
            return;
        }
        if (exists && !replace && (!retry || item->directory() || info.directory() || item->size!=info.size()))
            throw RemoteError{tr(Text::NameTaken)+target.native()};
        if (!expected) transfer.total+=size;
        if (upload || (exists && !replace)) {
            const auto input=CreateFileW(local.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,
                                         FILE_FLAG_SEQUENTIAL_SCAN|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if (input==INVALID_HANDLE_VALUE) throw RemoteError{errorText(GetLastError())};
            FileHandle handle(input,CloseHandle);
            if (exists && !replace) {
                if (!client.matches(remote,input,size)) throw RemoteError{tr(Text::NameTaken)+target.native()};
                transfer.bytes+=size;
                return;
            }
            client.put(remote,input,size,transfer,item);
            remember(remote,FILE_ATTRIBUTE_NORMAL,size);
            return;
        }
        GUID id;
        CoCreateGuid(&id);
        wchar_t uuid[40];
        StringFromGUID2(id,uuid,40);
        const auto pending=local.parent_path()/(wstring(uuid)+L".tmp");
        const auto output=CreateFileW(pending.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
        if (output==INVALID_HANDLE_VALUE) throw RemoteError{errorText(GetLastError())};
        struct Pending {
            Path path;
            ~Pending(){if (!path.empty()) DeleteFileW(path.c_str());}
        } cleanup{pending};
        FileHandle handle(output,CloseHandle);
        client.fetch(remote,output,&transfer);
        LARGE_INTEGER received;
        if (!GetFileSizeEx(output,&received) || Bytes(received.QuadPart)!=size) throw RemoteError{errorText(ERROR_HANDLE_EOF)};
        if (item->modified.dwHighDateTime) SetFileTime(output,nullptr,nullptr,&item->modified);
        handle.reset();
        if (!transfer.proceed()) throw RemoteError{tr(Text::Cancelled)};
        if (replace) {
            const LocalInfo current(local);
            if (!current.exists || current.size()!=info.size() ||
                CompareFileTime(&info.data.ftLastWriteTime,&current.data.ftLastWriteTime)) throw RemoteError{tr(Text::SyncChanged)};
        }
        if (!MoveFileExW(pending.c_str(),local.c_str(),replace?MOVEFILE_REPLACE_EXISTING:0))
            throw RemoteError{errorText(GetLastError())};
        cleanup.path.clear();
    }

    void run(const Job& job,size_t index,Result& row) {
        const auto& source=row.source;
        if (job.action==Copy) {
            const auto relative=job.sync?source.lexically_relative(job.sync->root):source.filename();
            auto parent=job.target;
            for (const auto& part:relative.parent_path()) {
                parent/=part;
                ensureFolder(parent);
            }
            copy(source,job.target/relative,job.sync?&job.sync->items[index]:nullptr);
            row.actual=job.target/relative;
            return;
        }
        if (job.action==PermanentDelete || job.action==Rename) {
            const auto prior=find(source);
            if (!prior) throw RemoteError{tr(Text::SourceChanged)};
            if (job.action==PermanentDelete) {
                client.erase(source,prior->directory());
                folders.erase(source.parent_path());
                return;
            }
            if (find(job.target)) throw RemoteError{tr(Text::NameTaken)+job.target.native()};
            client.rename(source,job.target,prior->directory(),prior->etag);
            row.actual=job.target;
            return;
        }
        if (find(source)) throw RemoteError{tr(Text::NameTaken)+source.native()};
        if (job.action==NewFolder) client.mkdir(source);
        if (job.action==NewFile) client.put(source,nullptr,0,transfer);
        row.actual=source;
    }
};
}

void remoteTransfer(const Job& job,Transfer& transfer) {
    transfer.work=unsigned(job.sources.size());
    if (job.sync) transfer.total=job.sync->bytes;
    for (const auto& path:job.sources) transfer.results.emplace_back(Text::Cancelled,path);
    try {
        Remote client(isRemote(job.target)?job.target:job.sources.front(),[&]{return transfer.proceed();});
        if (job.remoteRevision && client.revision()!=job.remoteRevision) throw RemoteError{tr(Text::RemoteChanged)};
        RemoteCopy copy{client,transfer,job.retryRemote};
        for (size_t i=0;i<job.sources.size() && transfer.proceed();++i) {
            auto& row=transfer.results[i];
            try {
                copy.run(job,i,row);
                row.state=Text::Completed;
            } catch (const RemoteError& error) {
                row.detail=error.message;
                if (transfer.cancelled) break;
                row.state=Text::Failed;
            }
            ++transfer.done;
            ++transfer.completedWork;
        }
    } catch (const RemoteError& error) {
        for (auto& row:transfer.results) {
            row.state=Text::Failed;
            row.detail=error.message;
        }
    }
}
