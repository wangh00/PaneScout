#include "window.h"
#include <wincodec.h>
#include <list>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

struct FileIcons {
    struct Item {
        Path key;
        bool byPath=false,loaded=false,stale=false;
        wstring type,detectedType;
        int slot=0;
        std::list<Item*>::iterator position;
        HICON icon{};
        ~Item() { if (icon) DestroyIcon(icon); }
    };

    static constexpr size_t limit=192;
    std::map<Path,std::shared_ptr<Item>,PathOrder> cache;
    std::list<Item*> recent;
    std::mutex lock;
    std::deque<std::weak_ptr<Item>> pending;
    vector<std::shared_ptr<Item>> ready;
    bool running=false;

    ComPtr<IWICImagingFactory> factory;
    int width,height,size;
    HBITMAP bitmap;
    void* pixels=nullptr;

    FileIcons(int side,int rowHeight):width(side+side/3),height(rowHeight),size(side) {
        CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
        BITMAPINFO info{};
        info.bmiHeader={sizeof(BITMAPINFOHEADER),width,-height,1,32,BI_RGB};
        bitmap=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    }
    ~FileIcons() { DeleteObject(bitmap); }

    bool install(HIMAGELIST images,int slot,HICON icon) {
        ComPtr<IWICBitmap> source;
        if (!factory || !bitmap || FAILED(factory->CreateBitmapFromHICON(icon,&source))) return false;
        ComPtr<IWICBitmapScaler> scaler;
        if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(source.Get(),size,size,WICBitmapInterpolationModeFant))) return false;
        ComPtr<IWICBitmapSource> converted;
        if (FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA,scaler.Get(),&converted))) return false;
        const int stride=width*4;
        const int top=(height-size)/2;
        auto* first=static_cast<BYTE*>(pixels)+top*stride;
        if (FAILED(converted->CopyPixels(nullptr,stride,stride*size,first))) return false;

        // Each normal icon is followed by its cut variant in the same padded row.
        if (slot>=ImageList_GetImageCount(images)) ImageList_SetImageCount(images,slot+16);
        if (!ImageList_Replace(images,slot,bitmap,nullptr)) return false;
        for (int y=0;y<size;++y) {
            auto* row=reinterpret_cast<RGBQUAD*>(first+y*stride);
            for (int x=0;x<size;++x) row[x].rgbReserved=BYTE(row[x].rgbReserved*42/100);
        }
        return ImageList_Replace(images,slot+1,bitmap,nullptr)!=FALSE;
    }

    void request(HWND hwnd,const std::shared_ptr<Item>& item,const std::weak_ptr<FileIcons>& owner) {
        std::lock_guard guard(lock);
        if (pending.size()>=limit) std::erase_if(pending,[](const auto& task){return task.expired();});
        pending.push_front(item);
        if (running) return;
        running=true;
        std::thread([owner,hwnd] {
            const auto hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
            SetThreadErrorMode(SEM_FAILCRITICALERRORS,nullptr);
            while (auto state=owner.lock()) {
                std::shared_ptr<Item> next;
                {
                    std::lock_guard guard(state->lock);
                    if (state->pending.empty()) {
                        state->running=false;
                        break;
                    }
                    next=state->pending.front().lock();
                    state->pending.pop_front();
                }
                if (!next) continue;
                SHFILEINFOW info{};
                UINT flags=SHGFI_ICON|SHGFI_LARGEICON|SHGFI_TYPENAME;
                if (!next->byPath) flags|=SHGFI_USEFILEATTRIBUTES;
                if (next->byPath && !_wcsicmp(PathFindExtensionW(next->key.c_str()),L".lnk"))
                    flags|=SHGFI_LINKOVERLAY;
                SHGetFileInfoW(next->key.c_str(),FILE_ATTRIBUTE_NORMAL,&info,sizeof(info),flags);
                next->detectedType=info.szTypeName;
                next->icon=info.hIcon;
                std::lock_guard guard(state->lock);
                state->ready.push_back(std::move(next));
                if (state->ready.size()==1) PostMessageW(hwnd,IconsReady,0,0);
            }
            if (SUCCEEDED(hr)) CoUninitialize();
        }).detach();
    }
};

void Window::resetIcons() {
    thumbnails.reset();
    clearListFrame();
    fileIcons=std::make_shared<FileIcons>(px(22),px(compact?24:36));
    const auto old=images;
    images=ImageList_Create(fileIcons->width,fileIcons->height,ILC_COLOR32,16,16);
    ImageList_SetImageCount(images,4);
    for (const auto id:{SIID_FOLDER,SIID_DOCNOASSOC}) {
        SHSTOCKICONINFO stock{sizeof(stock)};
        if (FAILED(SHGetStockIconInfo(id,SHGSI_ICON|SHGSI_LARGEICON,&stock))) continue;
        fileIcons->install(images,id==SIID_FOLDER?0:2,stock.hIcon);
        DestroyIcon(stock.hIcon);
    }
    for (const auto list:{panes[0].list,panes[1].list,results})
        ListView_SetImageList(list,images,LVSIL_SMALL);
    if (old) ImageList_Destroy(old);
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::invalidateIcons(const ChangedPaths* paths) {
    if (!paths) {
        thumbnails.reset();
        properties.reset();
    }
    if (paths && thumbnails) invalidateTiles(*paths);
    if (paths && properties) invalidateProperties(*paths);
    for (const auto& [key,item]:fileIcons->cache) {
        if (!paths && (item->byPath || !item->loaded)) item->stale=true;
        if (paths && item->byPath && paths->contains(key.native())) item->stale=true;
    }
}

static bool customFileIcon(LPCWSTR ext,DWORD attributes) {
    return !(attributes&(FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_RECALL_ON_OPEN)) &&
        PathMatchSpecW(ext,L".exe;.lnk;.ico;.url;.cur;.scr;.cpl;.appref-ms");
}

wstring Window::typeName(const Path& path,DWORD attributes) {
    if (attributes&FILE_ATTRIBUTE_DIRECTORY) return tr(Text::Folder);
    const auto ext=PathFindExtensionW(path.c_str());
    if (!*ext) return tr(Text::File);
    const auto key=customFileIcon(ext,attributes)?path:Path(ext);
    auto& cache=fileIcons->cache;
    const auto found=cache.find(key);
    if (found==cache.end()) rowImage(path,attributes);
    if (found!=cache.end() && !found->second->type.empty()) return found->second->type;
    return wstring(ext+1)+tr(Text::FileSuffix);
}

int Window::rowImage(const Path& path,DWORD attributes) {
    const int cut=std::binary_search(cutPaths.begin(),cutPaths.end(),path,PathOrder{});
    const bool folder=attributes&FILE_ATTRIBUTE_DIRECTORY;
    const int fallback=(folder?0:2)+cut;
    const bool customFolder=folder && (attributes&(FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_READONLY));
    if (folder && !customFolder) return fallback;
    const auto ext=PathFindExtensionW(path.c_str());
    if (!folder && !*ext) return fallback;
    const bool byPath=folder?!(attributes&(FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|
                                           FILE_ATTRIBUTE_RECALL_ON_OPEN)):customFileIcon(ext,attributes);
    if (folder && !byPath) return fallback;
    const Path key=byPath?path:Path(ext);
    auto& state=*fileIcons;
    const auto found=state.cache.find(key);
    if (found!=state.cache.end() && !found->second->stale) {
        auto& item=*found->second;
        state.recent.splice(state.recent.begin(),state.recent,item.position);
        return item.loaded?item.slot+cut:fallback;
    }

    auto item=std::make_shared<FileIcons::Item>();
    item->key=key;
    item->byPath=byPath;
    if (found!=state.cache.end()) {
        item->slot=found->second->slot;
        item->type=std::move(found->second->type);
        state.recent.erase(found->second->position);
        state.cache.erase(found);
    }
    if (state.cache.size()==FileIcons::limit) {
        const auto oldest=state.recent.back();
        item->slot=oldest->slot;
        state.recent.pop_back();
        state.cache.erase(oldest->key);
    }
    if (!item->slot) item->slot=4+int(state.cache.size())*2;
    item->position=state.recent.insert(state.recent.begin(),item.get());
    state.cache.emplace(key,item);
    state.request(hwnd,item,fileIcons);
    return fallback;
}

void Window::applyIcons() {
    vector<std::shared_ptr<FileIcons::Item>> ready;
    {
        std::lock_guard guard(fileIcons->lock);
        ready.swap(fileIcons->ready);
    }
    if (ready.empty()) return;
    for (const auto& item:ready) {
        const auto current=fileIcons->cache.find(item->key);
        if (current==fileIcons->cache.end() || current->second!=item) continue;
        item->type=std::move(item->detectedType);
        if (!item->icon) continue;
        item->loaded=fileIcons->install(images,item->slot,item->icon);
        DestroyIcon(item->icon);
        item->icon=nullptr;
    }
    clearListFrame();
    for (const auto list:{panes[0].list,panes[1].list,results}) {
        if (!IsWindowVisible(list)) continue;
        RECT area;
        GetClientRect(list,&area);
        area.right=px(38);
        InvalidateRect(list,&area,FALSE);
        if (list==results && tool!=Tool::Tags) continue;
        RECT type{};
        const int column=list==results?1:2;
        if (ListView_GetSubItemRect(list,ListView_GetTopIndex(list),column,LVIR_BOUNDS,&type)) {
            type.bottom=area.bottom;
            InvalidateRect(list,&type,FALSE);
        }
    }
}
