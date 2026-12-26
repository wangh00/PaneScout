#include "index.h"
#include <winioctl.h>
#include <unordered_map>

namespace {
bool journalState(HANDLE volume,USN_JOURNAL_DATA_V0& state) {
    DWORD bytes;
    return DeviceIoControl(volume,FSCTL_QUERY_USN_JOURNAL,nullptr,0,&state,sizeof(state),&bytes,nullptr)
           && bytes>=sizeof(state);
}

template<class Visitor>
bool visitRecords(const BYTE* data,DWORD bytes,Visitor visit) {
    for (DWORD offset=sizeof(USN); offset<bytes;) {
        if (bytes-offset<offsetof(USN_RECORD_V2,FileName)) return false;
        const auto& record=*reinterpret_cast<const USN_RECORD_V2*>(data+offset);
        if (record.MajorVersion!=2 || record.RecordLength>bytes-offset ||
            record.FileNameOffset<offsetof(USN_RECORD_V2,FileName) ||
            DWORD(record.FileNameOffset)+record.FileNameLength>record.RecordLength) return false;
        const auto name=reinterpret_cast<const wchar_t*>(data+offset+record.FileNameOffset);
        visit(record,std::wstring_view(name,record.FileNameLength/sizeof(wchar_t)));
        offset+=record.RecordLength;
    }
    return true;
}
}

bool beginJournal(HANDLE volume,Catalog& index,LONGLONG* first) {
    USN_JOURNAL_DATA_V0 state{};
    if (!journalState(volume,state)) return false;
    if (first) *first=state.FirstUsn;
    index.journal=state.UsnJournalID;
    index.cursor=state.NextUsn;
    return true;
}

bool enumerateMft(HANDLE volume,Catalog& index,const Path& excluded,const Pulse& pulse) {
    if (!beginJournal(volume,index)) return false;
    const auto root=CreateFileW(index.root.c_str(),FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_BACKUP_SEMANTICS,nullptr);
    if (root==INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info{};
    const bool identified=GetFileInformationByHandle(root,&info);
    CloseHandle(root);
    if (!identified) return false;
    const auto rootId=(Bytes(info.nFileIndexHigh)<<32)|info.nFileIndexLow;
    std::unordered_map<Bytes,FolderIndex> children;
    MFT_ENUM_DATA_V0 range{0,0,LLONG_MAX};
    vector<BYTE> buffer(1024*1024);
    size_t count=0;
    for (;;) {
        DWORD bytes;
        if (!DeviceIoControl(volume,FSCTL_ENUM_USN_DATA,&range,sizeof(range),buffer.data(),
                             DWORD(buffer.size()),&bytes,nullptr)) {
            if (GetLastError()==ERROR_HANDLE_EOF) break;
            return false;
        }
        if (bytes<sizeof(Bytes)) return false;
        memcpy(&range.StartFileReferenceNumber,buffer.data(),sizeof(Bytes));
        const auto add=[&](const USN_RECORD_V2& record,std::wstring_view name) {
            if (record.FileReferenceNumber==rootId || (record.FileReferenceNumber&0xffffffffffffULL)<16) return;
            auto& group=children[record.ParentFileReferenceNumber];
            group.add(name,record.FileAttributes,record.FileReferenceNumber,{});
            ++count;
        };
        if (!visitRecords(buffer.data(),bytes,add) || !pulse(count)) return false;
    }
    if (!children.contains(rootId)) return false;
    vector<FolderIndex> queue{{index.root,rootId}};
    while (!queue.empty()) {
        auto folder=std::move(queue.back());
        queue.pop_back();
        auto node=children.extract(folder.id);
        if (!node.empty()) {
            folder.nameMask=node.mapped().nameMask;
            folder.items=std::move(node.mapped().items);
            folder.names=std::move(node.mapped().names);
        }
        for (auto& item:folder.items) {
            const auto id=item.size;
            item.size=ULLONG_MAX;
            if (!(item.attributes&FILE_ATTRIBUTE_DIRECTORY) || (item.attributes&FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            const auto path=folder.path/folder.name(item);
            if (!_wcsicmp(path.c_str(),excluded.c_str()) || index.skips(path)) continue;
            queue.push_back({path,id,folder.hidden | visibilityOf(item.attributes)});
        }
        if (!index.exclusions.empty() && std::ranges::any_of(folder.items,[&](const auto& item) {
                return (item.attributes&FILE_ATTRIBUTE_DIRECTORY) && index.skips(folder.path/folder.name(item));
            })) {
            FolderIndex filtered{folder.path,folder.id,folder.hidden};
            for (const auto& item:folder.items) {
                const auto name=folder.name(item);
                if ((item.attributes&FILE_ATTRIBUTE_DIRECTORY) && index.skips(folder.path/name)) continue;
                filtered.add(name,item.attributes,item.size,item.modified);
            }
            folder=std::move(filtered);
        }
        folder.items.shrink_to_fit();
        folder.names.shrink_to_fit();
        index.count+=folder.items.size();
        index.folders.push_back(std::move(folder));
        if (index.folders.size()%512==0 && !pulse(count)) return false;
    }
    index.mft=true;
    return true;
}

bool readJournal(HANDLE volume,Catalog& index,const JournalVisitor& visit,const Pulse& pulse) {
    USN_JOURNAL_DATA_V0 state{};
    if (!journalState(volume,state) || state.UsnJournalID!=index.journal ||
        index.cursor<state.FirstUsn || index.cursor>state.NextUsn) return false;
    const DWORD operation=index.mft ? FSCTL_READ_USN_JOURNAL : FSCTL_READ_UNPRIVILEGED_USN_JOURNAL;
    READ_USN_JOURNAL_DATA_V1 read{index.cursor,0xffffffff,0,0,0,index.journal,2,2};
    vector<BYTE> buffer(256*1024);
    while (read.StartUsn<state.NextUsn) {
        DWORD bytes;
        if (!DeviceIoControl(volume,operation,&read,sizeof(read),buffer.data(),
                             DWORD(buffer.size()),&bytes,nullptr) || bytes<sizeof(USN)) return false;
        const auto previous=read.StartUsn;
        memcpy(&read.StartUsn,buffer.data(),sizeof(USN));
        if (read.StartUsn<=previous) return false;
        const auto note=[&](const USN_RECORD_V2& record,std::wstring_view) {
            visit(record.ParentFileReferenceNumber,record.FileReferenceNumber,record.Usn,record.FileAttributes,record.Reason);
        };
        if (!visitRecords(buffer.data(),bytes,note) || !pulse(index.count)) return false;
    }
    index.cursor=read.StartUsn;
    return true;
}

bool journalChanges(HANDLE volume,Catalog& index,std::unordered_set<Bytes>& modified,const Pulse& pulse) {
    std::unordered_set<Bytes> parents;
    for (const auto& folder:index.folders) {
        if (!folder.id) return false;
        parents.insert(folder.id);
    }
    // Unprivileged records omit names, so match directory IDs.
    return readJournal(volume,index,[&](Bytes parent,Bytes id,LONGLONG,DWORD,DWORD) {
        if (parents.contains(parent)) modified.insert(parent);
        if (parents.contains(id)) modified.insert(id);
    },pulse);
}
