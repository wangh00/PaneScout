#include "glass.h"
#include "ids.h"
#include <bcrypt.h>
#include <thread>
#include <propkey.h>
#include <propsys.h>
#include <propvarutil.h>

namespace {
constexpr DWORD digestSizes[]{32,20,16};

struct FileDigest {
    wstring values[3];
    DWORD error{};

    DWORD calculate(const Path& path,vector<BYTE>& buffer,std::stop_token stop,std::atomic_int& percent) {
        const auto file=CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN,nullptr);
        if (file==INVALID_HANDLE_VALUE) return GetLastError();
        std::unique_ptr<void,decltype(&CloseHandle)> handle(file,CloseHandle);
        LARGE_INTEGER size;
        if (!GetFileSizeEx(file,&size)) return GetLastError();
        struct Hash {
            BCRYPT_HASH_HANDLE value{};
            ~Hash() { if (value) BCryptDestroyHash(value); }
        } hashes[3];
        const BCRYPT_ALG_HANDLE algorithms[]{BCRYPT_SHA256_ALG_HANDLE,BCRYPT_SHA1_ALG_HANDLE,BCRYPT_MD5_ALG_HANDLE};
        for (int i=0;i<3;++i)
            if (BCryptCreateHash(algorithms[i],&hashes[i].value,nullptr,0,nullptr,0,0)<0) return ERROR_NOT_SUPPORTED;
        LONGLONG read=0;
        while (!stop.stop_requested()) {
            DWORD bytes;
            if (!ReadFile(file,buffer.data(),DWORD(buffer.size()),&bytes,nullptr)) return GetLastError();
            if (!bytes) break;
            for (auto& hash:hashes)
                if (BCryptHashData(hash.value,buffer.data(),bytes,0)<0) return ERROR_INVALID_DATA;
            read+=bytes;
            percent=int(read*100/size.QuadPart);
        }
        if (stop.stop_requested()) return ERROR_CANCELLED;
        constexpr wchar_t hex[]=L"0123456789ABCDEF";
        for (int i=0;i<3;++i) {
            BYTE digest[32];
            if (BCryptFinishHash(hashes[i].value,digest,digestSizes[i],0)<0) return ERROR_INVALID_DATA;
            for (DWORD j=0;j<digestSizes[i];++j) {
                values[i]+=hex[digest[j]>>4];
                values[i]+=hex[digest[j]&15];
            }
        }
        return 0;
    }
};

struct HashDialog {
    vector<Path> paths;
    vector<FileDigest> results;
    DialogShade shade;
    std::atomic_size_t finished{};
    std::atomic_int percent{};
    size_t displayed{};
    std::jthread worker;

    void refresh(HWND dialog) {
        const auto row=size_t(SendDlgItemMessageW(dialog,ID_ROWS,CB_GETCURSEL,0,0));
        const auto algorithm=int(SendDlgItemMessageW(dialog,ID_ALGORITHM,CB_GETCURSEL,0,0));
        const bool pending=row>=finished.load();
        const bool ready=!pending && !results[row].error;
        EnableWindow(GetDlgItem(dialog,ID_COPY_HASH),ready);
        SetDlgItemTextW(dialog,ID_DIGEST,ready?results[row].values[algorithm].c_str():L"");
        if (!ready) {
            const auto status=pending?wstring(tr(Text::CalculatingHash)):errorText(results[row].error);
            SetDlgItemTextW(dialog,ID_HASH_STATUS,status.c_str());
            return;
        }
        auto expected=controlText(GetDlgItem(dialog,ID_EXPECTED));
        std::erase_if(expected,[](wchar_t c){return iswspace(c);});
        if (expected.empty()) {
            SetDlgItemTextW(dialog,ID_HASH_STATUS,L"");
            return;
        }
        const auto& digest=results[row].values[algorithm];
        const bool valid=expected.size()==digest.size() && wcsspn(expected.c_str(),L"0123456789abcdefABCDEF")==digest.size();
        const auto status=!valid?Text::InvalidHash:_wcsicmp(expected.c_str(),digest.c_str())?Text::HashMismatch:Text::HashMatch;
        SetDlgItemTextW(dialog,ID_HASH_STATUS,tr(status));
    }

    static INT_PTR CALLBACK procedure(HWND dialog,UINT msg,WPARAM w,LPARAM l) {
        if (msg==WM_INITDIALOG) {
            SetWindowLongPtrW(dialog,DWLP_USER,l);
            auto& sheet=*reinterpret_cast<HashDialog*>(l);
            sheet.shade.open(dialog);
            SetWindowTextW(dialog,tr(Text::FileHashes));
            SetDlgItemTextW(dialog,ID_HINT,tr(Text::ExpectedHash));
            SetDlgItemTextW(dialog,ID_COPY_HASH,tr(Text::Copy));
            SetDlgItemTextW(dialog,IDCANCEL,tr(Text::Close));
            for (const auto& path:sheet.paths)
                SendDlgItemMessageW(dialog,ID_ROWS,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(path.c_str()));
            for (auto name:{L"SHA-256",L"SHA-1",L"MD5"})
                SendDlgItemMessageW(dialog,ID_ALGORITHM,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(name));
            for (int id:{ID_ROWS,ID_ALGORITHM}) SendDlgItemMessageW(dialog,id,CB_SETCURSEL,0,0);
            sheet.results.resize(sheet.paths.size());
            sheet.refresh(dialog);
            sheet.worker=std::jthread([&sheet](std::stop_token stop) {
                vector<BYTE> buffer(512*1024);
                for (size_t i=0;i<sheet.paths.size() && !stop.stop_requested();++i) {
                    auto& result=sheet.results[i];
                    result.error=result.calculate(sheet.paths[i],buffer,stop,sheet.percent);
                    sheet.percent=0;
                    ++sheet.finished;
                }
            });
            SetTimer(dialog,1,80,nullptr);
            SetFocus(GetDlgItem(dialog,ID_EXPECTED));
            return FALSE;
        }
        if (msg!=WM_COMMAND && msg!=WM_TIMER) return FALSE;
        auto& sheet=*reinterpret_cast<HashDialog*>(GetWindowLongPtrW(dialog,DWLP_USER));
        if (msg==WM_TIMER) {
            const auto count=sheet.finished.load();
            const auto total=sheet.paths.size();
            SendDlgItemMessageW(dialog,ID_HASH_PROGRESS,PBM_SETPOS,(count*100+sheet.percent)/total,0);
            if (count!=sheet.displayed) {
                sheet.displayed=count;
                sheet.refresh(dialog);
            }
            if (count==total) KillTimer(dialog,1);
            return TRUE;
        }
        const int id=LOWORD(w);
        if (id==IDCANCEL || id==IDOK) {
            sheet.worker.request_stop();
            CancelSynchronousIo(sheet.worker.native_handle());
            EndDialog(dialog,0);
            return TRUE;
        }
        if (id==ID_COPY_HASH) {
            SendDlgItemMessageW(dialog,ID_DIGEST,EM_SETSEL,0,-1);
            SendDlgItemMessageW(dialog,ID_DIGEST,WM_COPY,0,0);
            return TRUE;
        }
        if (id==ID_EXPECTED && HIWORD(w)==EN_CHANGE) {
            const auto expected=controlText(GetDlgItem(dialog,ID_EXPECTED));
            const auto length=std::ranges::count_if(expected,[](wchar_t c){return !iswspace(c);});
            for (int i=0;i<3;++i)
                if (length==2*digestSizes[i]) SendDlgItemMessageW(dialog,ID_ALGORITHM,CB_SETCURSEL,i,0);
            sheet.refresh(dialog);
            return TRUE;
        }
        if ((id==ID_ROWS || id==ID_ALGORITHM) && HIWORD(w)==CBN_SELCHANGE) {
            sheet.refresh(dialog);
            return TRUE;
        }
        return FALSE;
    }
};
}

void Window::fileHashes(vector<Path> paths) {
    HashDialog sheet;
    sheet.paths=std::move(paths);
    DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(ID_HASH_DIALOG),hwnd,HashDialog::procedure,reinterpret_cast<LPARAM>(&sheet));
}

void MediaInfo::read(const Path& path,DWORD flags) {
    if (flags&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_RECALL_ON_OPEN|
                    FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_REPARSE_POINT)) return;
    if (!PathMatchSpecW(path.c_str(),L"*.jpg;*.jpeg;*.png;*.webp;*.heic;*.heif;*.bmp;*.avif;*.gif;*.tif;*.tiff;*.dng;*.mp3;*.wav;*.flac;*.m4a;*.aac;*.mp4;*.mov;*.avi;*.wmv;*.mkv;*.webm;*.ogg;*.m4v;*.wma")) return;
    Microsoft::WRL::ComPtr<IShellItem2> item;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(),nullptr,IID_PPV_ARGS(&item)))) return;
    ULONG x{},y{};
    if ((SUCCEEDED(item->GetUInt32(PKEY_Image_HorizontalSize,&x)) && SUCCEEDED(item->GetUInt32(PKEY_Image_VerticalSize,&y))) ||
        (SUCCEEDED(item->GetUInt32(PKEY_Video_FrameWidth,&x)) && SUCCEEDED(item->GetUInt32(PKEY_Video_FrameHeight,&y)))) {
        width=x;
        height=y;
    }
    item->GetUInt64(PKEY_Media_Duration,&duration);
}

wstring MediaInfo::dimensionsText() const {
    return width?to_wstring(width)+L" × "+to_wstring(height):wstring{};
}

wstring MediaInfo::durationText() const {
    if (!duration) return {};
    const auto seconds=duration/10000000;
    wchar_t time[40];
    swprintf_s(time,L"%02llu:%02llu:%02llu",seconds/3600,seconds/60%60,seconds%60);
    return time;
}

namespace {
int stars(Bytes value) {
    return int(value>0)+int(value>12)+int(value>37)+int(value>62)+int(value>87);
}

struct FileMetadata {
    Path path;
    FILETIME modified{};
    DWORD attributes{};
    bool mediaRequested=false;
    int requested=0;
    std::array<wstring,columnCount-9> fields;
    wstring created;
    std::array<Bytes,columnCount-9> numbers{};
    MediaInfo info;
    std::atomic_bool ready=false;

    void read(bool media=true,bool creation=true) {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (creation && GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&data)) created=formatTime(data.ftCreationTime);
        if (media) info.read(path,attributes);
        if (!requested) return;
        constexpr int allocated=1<<15,sync=1<<16;
        constexpr DWORD remote=FILE_ATTRIBUTE_RECALL_ON_OPEN|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_OFFLINE;
        if ((requested&allocated) && !(attributes&FILE_ATTRIBUTE_DIRECTORY)) {
            const auto handle=CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if (handle!=INVALID_HANDLE_VALUE) {
                FILE_STANDARD_INFO standard{};
                if (GetFileInformationByHandleEx(handle,FileStandardInfo,&standard,sizeof(standard))) {
                    numbers[8]=standard.AllocationSize.QuadPart;
                    fields[8]=formatSize(numbers[8]);
                }
                CloseHandle(handle);
            }
        }
        const int readable=(attributes&FILE_ATTRIBUTE_DIRECTORY)?1<<14:allocated-1;
        const bool details=(requested&readable) && !(attributes&(remote|FILE_ATTRIBUTE_REPARSE_POINT));
        const bool cloud=(requested&sync) && (attributes&(remote|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_PINNED|FILE_ATTRIBUTE_UNPINNED));
        if (!details && !cloud) return;
        Microsoft::WRL::ComPtr<IPropertyStore> store;
        const auto flags=details?GPS_BESTEFFORT:GPS_FASTPROPERTIESONLY;
        SHGetPropertyStoreFromParsingName(path.c_str(),nullptr,flags,IID_PPV_ARGS(&store));
        if (store && details) {
            const PROPERTYKEY keys[]{PKEY_Photo_DateTaken,PKEY_Music_Artist,PKEY_Music_AlbumTitle,PKEY_Audio_EncodingBitrate,
                                     PKEY_Author,PKEY_Title,PKEY_Rating,PKEY_FileOwner};
            for (int i=0;i<int(std::size(keys));++i) {
                if (!(requested&readable&(128<<i))) continue;
                PROPVARIANT value{};
                PWSTR text=nullptr;
                if (SUCCEEDED(store->GetValue(keys[i],&value)) && value.vt!=VT_EMPTY &&
                    SUCCEEDED(PSFormatForDisplayAlloc(keys[i],value,PDFF_DEFAULT,&text))) {
                    if (value.vt==VT_FILETIME) numbers[i]=(Bytes(value.filetime.dwHighDateTime)<<32)|value.filetime.dwLowDateTime;
                    if (value.vt==VT_UI4) numbers[i]=value.ulVal;
                    fields[i]=text;
                    CoTaskMemFree(text);
                }
                PropVariantClear(&value);
            }
        }
        if (!cloud) return;
        DWORD status=0;
        if (store) {
            PROPVARIANT value{};
            if (SUCCEEDED(store->GetValue(PKEY_SyncTransferStatus,&value)) && value.vt==VT_UI4) status=value.ulVal;
            PropVariantClear(&value);
        }
        if (!status && !(attributes&(FILE_ATTRIBUTE_PINNED|FILE_ATTRIBUTE_UNPINNED))) {
            WIN32_FIND_DATAW file{};
            const auto handle=FindFirstFileW(path.c_str(),&file);
            if (handle==INVALID_HANDLE_VALUE) return;
            FindClose(handle);
            if ((file.dwReserved0&0xffff0fff)!=IO_REPARSE_TAG_CLOUD) return;
        }
        auto state=Text::CloudLocal;
        if (attributes&FILE_ATTRIBUTE_PINNED) state=Text::CloudPinned;
        if (attributes&remote) state=Text::CloudOnline;
        if (status&(STS_NEEDSUPLOAD|STS_NEEDSDOWNLOAD)) state=Text::CloudWait;
        if (status&STS_TRANSFERRING) state=Text::CloudBusy;
        if (status&STS_PAUSED) state=Text::CloudPause;
        if (status&STS_HASERROR) state=Text::CloudError;
        fields[9]=tr(state);
    }
};
}

bool RowFilters::matchesProperties(const Entry& entry) const {
    FileMetadata metadata{entry.path(),entry.modified,entry.attributes};
    const auto first=filters.lower_bound(9);
    for (auto it=first;it!=filters.end();++it) metadata.requested|=1<<(it->first-2);
    metadata.read(false,false);
    for (auto it=first;it!=filters.end();++it) {
        const auto& [column,rule]=*it;
        const auto& text=metadata.fields[column-9];
        if (rule.option==3 && !StrStrIW(text.c_str(),rule.value.c_str())) return false;
        if (rule.option==4 && text.empty()) return false;
        if (rule.option==5 && !text.empty()) return false;
        if (rule.option<6) continue;
        if (text.empty()) return false;
        const int bucket=rule.option-6;
        const auto number=metadata.numbers[column-9];
        if (column==9) {
            FILETIME now;
            GetSystemTimeAsFileTime(&now);
            const Bytes days[]{1,7,30};
            if (number+days[bucket]*864000000000ULL<((Bytes(now.dwHighDateTime)<<32)|now.dwLowDateTime)) return false;
        }
        if (column==15 && bucket+1!=stars(number)) return false;
        if (column==17 && bucket!=int(number>=1048576)+int(number>=104857600)+int(number>=1073741824)) return false;
        if (column==18) {
            constexpr Text states[]{Text::CloudOnline,Text::CloudLocal,Text::CloudPinned,Text::CloudBusy,
                                    Text::CloudError,Text::CloudWait,Text::CloudPause};
            if (text!=tr(states[bucket])) return false;
        }
    }
    return true;
}

void ColumnValue::load(const Entry& entry,int column,bool withMedia) {
    const auto path=entry.path();
    if (withMedia || column==7 || column==8) read(path,entry.attributes);
    if (column<9) return;
    FileMetadata metadata{path,entry.modified,entry.attributes};
    metadata.requested=1<<(column-2);
    metadata.read(false,false);
    text=std::move(metadata.fields[column-9]);
    number=metadata.numbers[column-9];
}

void Window::editProperty(const Path& path,Command action) {
    using Microsoft::WRL::ComPtr;
    const PROPERTYKEY keys[]{PKEY_Title,PKEY_Author,PKEY_Rating};
    constexpr Text titles[]{Text::DocTitle,Text::EditAuthors,Text::EditStars};
    const auto& key=keys[action-EditTitle];
    const auto title=tr(titles[action-EditTitle]);
    const Job edit{Rename,{path}};
    const auto reservation=edit.reserve();
    if (!reservation || conflicts(edit,nullptr)) return showError(hwnd,tr(Text::PathBusy));
    ComPtr<IPropertyStore> store;
    auto hr=SHGetPropertyStoreFromParsingName(path.c_str(),nullptr,GPS_READWRITE,IID_PPV_ARGS(&store));
    if (FAILED(hr)) return showError(hwnd,errorText(hr));
    ComPtr<IPropertyStoreCapabilities> capabilities;
    if (SUCCEEDED(store.As(&capabilities)) && capabilities->IsPropertyWritable(key)==S_FALSE)
        return showError(hwnd,tr(Text::PropertyReadOnly));
    PROPVARIANT previous{};
    hr=store->GetValue(key,&previous);
    if (FAILED(hr)) return showError(hwnd,errorText(hr));
    wstring initial;
    if (previous.vt==VT_LPWSTR) initial=previous.pwszVal;
    if (previous.vt==(VT_VECTOR|VT_LPWSTR)) {
        for (ULONG i=0;i<previous.calpwstr.cElems;++i) {
            if (i) initial+=L"; ";
            initial+=previous.calpwstr.pElems[i];
        }
    }
    if (previous.vt==VT_UI4) initial=to_wstring(stars(previous.ulVal));
    PropVariantClear(&previous);
    const auto input=prompt(hwnd,title,initial);
    if (input.empty() || input==initial) return;
    PROPVARIANT value{};
    if (action==EditTitle) hr=InitPropVariantFromString(input.c_str(),&value);
    if (action==EditAuthor) {
        vector<wstring> names;
        for (size_t start=0;start<input.size();) {
            const auto end=input.find_first_of(L";；",start);
            auto name=input.substr(start,end-start);
            StrTrimW(name.data(),L" \t");
            if (*name.c_str()) names.emplace_back(name.c_str());
            if (end==wstring::npos) break;
            start=end+1;
        }
        vector<LPCWSTR> authors;
        for (const auto& name:names) authors.push_back(name.c_str());
        if (authors.empty()) return showError(hwnd,title);
        hr=InitPropVariantFromStringVector(authors.data(),ULONG(authors.size()),&value);
    }
    if (action==EditRating) {
        if (input.size()!=1 || input.front()<L'0' || input.front()>L'5') return showError(hwnd,title);
        constexpr ULONG values[]{0,1,25,50,75,99};
        if (input.front()!=L'0') hr=InitPropVariantFromUInt32(values[input.front()-L'0'],&value);
    }
    if (SUCCEEDED(hr)) hr=store->SetValue(key,value);
    PropVariantClear(&value);
    if (SUCCEEDED(hr)) hr=store->Commit();
    capabilities.Reset();
    store.Reset();
    if (FAILED(hr)) return showError(hwnd,errorText(hr));
    recordEdit({});
    SHChangeNotify(SHCNE_UPDATEITEM,SHCNF_PATHW,path.c_str(),nullptr);
    refresh(active);
}

wstring attributeText(DWORD flags) {
    wstring text;
    if (flags&FILE_ATTRIBUTE_READONLY) text+=L"R";
    if (flags&FILE_ATTRIBUTE_HIDDEN) text+=L"H";
    if (flags&FILE_ATTRIBUTE_SYSTEM) text+=L"S";
    if (flags&FILE_ATTRIBUTE_DIRECTORY) text+=L"D";
    if (flags&FILE_ATTRIBUTE_ARCHIVE) text+=L"A";
    if (flags&FILE_ATTRIBUTE_COMPRESSED) text+=L"C";
    if (flags&FILE_ATTRIBUTE_ENCRYPTED) text+=L"E";
    if (flags&FILE_ATTRIBUTE_REPARSE_POINT) text+=L"L";
    return text;
}

wstring fileDetails(const Entry& item,unsigned tags) {
    FileMetadata props{item.path(),item.modified,item.attributes};
    props.requested=extraMask;
    props.read();
    wstring result;
    const auto field=[&](Text key,const wstring& value) {
        if (!value.empty()) result+=wstring(tr(key))+L"\r\n"+value+L"\r\n\r\n";
    };
    field(Text::ParentFolder,item.folder->native());
    field(Text::Type,item.directory()?tr(Text::Folder):item.extension());
    field(Text::Created,props.created);
    field(Text::DateModified,formatTime(item.modified));
    field(Text::Pixels,props.info.dimensionsText());
    field(Text::Duration,props.info.durationText());
    field(Text::Attributes,attributeText(item.attributes));
    for (size_t i=0;i<props.fields.size();++i) field(extraHeaders[i+4],props.fields[i]);
    wstring labels;
    for (int i=0;i<allTags;++i) if (tags&(1u<<i)) labels+=wstring(tr(tagNames[i]))+L"  ";
    field(Text::Tags,labels);
    return result;
}

struct PropertyQueue {
    std::map<Path,std::shared_ptr<FileMetadata>,PathOrder> cache;
    std::mutex lock;
    std::deque<std::weak_ptr<FileMetadata>> pending;
    bool running=false;
};

void Window::invalidateProperties(const ChangedPaths& paths) {
    for (const auto& path:paths) properties->cache.erase(path);
}

wstring Window::metadataCell(Pane& p,const Entry& item,int column) {
    if (column==5 && (item.created.dwHighDateTime || item.created.dwLowDateTime)) return formatTime(item.created);
    if (column>=9 && column==p.current().sort) {
        if (p.loading) return {};
        const auto it=p.media.find(&item);
        return it==p.media.end()?wstring{}:it->second.text;
    }
    if ((column==7 || column==8) && p.scan->mediaFilter && !p.loading) {
        const auto it=p.media.find(&item);
        if (it==p.media.end()) return {};
        return column==7?it->second.dimensionsText():it->second.durationText();
    }
    if (p.scrolling) return {};
    if (!properties) properties=std::make_shared<PropertyQueue>();
    auto& cache=properties->cache;
    const auto path=item.path();
    const auto it=cache.find(path);
    const bool media=!p.scan->mediaFilter && (p.current().columns&(32|64))!=0;
    const auto& tab=p.current();
    const int sorted=tab.sort>=9?1<<(tab.sort-2):0;
    const int requested=tab.columns&extraMask&~sorted;
    const bool reuse=it!=cache.end() && item.attributes==it->second->attributes &&
                     !CompareFileTime(&item.modified,&it->second->modified);
    if (reuse && (!media || it->second->mediaRequested) && !(requested&~it->second->requested)) {
        const auto& value=*it->second;
        if (!value.ready) return {};
        if (column==5) return value.created;
        if (column>=9) return value.fields[column-9];
        return column==7?value.info.dimensionsText():value.info.durationText();
    }
    auto value=std::make_shared<FileMetadata>();
    value->path=path;
    value->attributes=item.attributes;
    value->mediaRequested=media || (reuse && it->second->mediaRequested);
    value->requested=requested|(reuse?it->second->requested:0);
    if (cache.size()>=512) cache.clear();
    value->modified=item.modified;
    cache[path]=value;
    std::lock_guard guard(properties->lock);
    properties->pending.push_front(value);
    if (properties->pending.size()>512) std::erase_if(properties->pending,[](const auto& slot){return slot.expired();});
    if (properties->running) return {};
    properties->running=true;
    std::thread([owner=std::weak_ptr(properties),window=hwnd] {
        const auto status=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
        SetThreadErrorMode(SEM_FAILCRITICALERRORS,nullptr);
        while (const auto queue=owner.lock()) {
            std::shared_ptr<FileMetadata> next;
            {
                std::lock_guard lock(queue->lock);
                if (queue->pending.empty()) {
                    queue->running=false;
                    break;
                }
                next=queue->pending.front().lock();
                queue->pending.pop_front();
            }
            if (!next) continue;
            next->read(next->mediaRequested);
            next->ready=true;
            PostMessageW(window,MetadataReady,0,0);
        }
        if (SUCCEEDED(status)) CoUninitialize();
    }).detach();
    return {};
}
