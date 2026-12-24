#include "window.h"
#include <propkey.h>
#include <propsys.h>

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
struct FileMetadata {
    Path path;
    FILETIME modified{};
    DWORD attributes{};
    bool mediaRequested=false;
    int requested=0;
    std::array<wstring,columnCount-9> fields;
    wstring created;
    MediaInfo info;
    std::atomic_bool ready=false;

    void read(bool media=true) {
        WIN32_FILE_ATTRIBUTE_DATA data{};
        if (GetFileAttributesExW(path.c_str(),GetFileExInfoStandard,&data)) created=formatTime(data.ftCreationTime);
        if (media) info.read(path,attributes);
        if (!requested) return;
        constexpr int allocated=1<<15,sync=1<<16;
        constexpr DWORD remote=FILE_ATTRIBUTE_RECALL_ON_OPEN|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_OFFLINE;
        if ((requested&allocated) && !(attributes&FILE_ATTRIBUTE_DIRECTORY)) {
            const auto handle=CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
            if (handle!=INVALID_HANDLE_VALUE) {
                FILE_STANDARD_INFO standard{};
                if (GetFileInformationByHandleEx(handle,FileStandardInfo,&standard,sizeof(standard)))
                    fields[8]=formatSize(standard.AllocationSize.QuadPart);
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

wstring Window::metadataCell(Pane& p,const Entry& item,int column) {
    if (column==5 && (item.created.dwHighDateTime || item.created.dwLowDateTime)) return formatTime(item.created);
    if ((column==7 || column==8) && !p.media.empty()) {
        const auto it=p.media.find(&item);
        if (it==p.media.end()) return {};
        return column==7?it->second.dimensionsText():it->second.durationText();
    }
    if (p.scrolling) return {};
    if (!properties) properties=std::make_shared<PropertyQueue>();
    auto& cache=properties->cache;
    const auto path=item.path();
    const auto it=cache.find(path);
    const bool media=(p.current().columns&(32|64))!=0;
    const int requested=p.current().columns&extraMask;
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
