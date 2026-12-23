#include "ui/window.h"
#include <wincodec.h>
#include <wrl/client.h>
#include <fstream>
#include <utility>

using Microsoft::WRL::ComPtr;

struct PreviewQueue {
    std::mutex lock;
    std::function<void()> next;
    bool running=false;
};

using PreviewTarget=std::weak_ptr<PreviewData>;

static HRESULT decode(const Path& path,int width,int height,PreviewData& result,PreviewTarget& target,
                      REFWICPixelFormatGUID format=GUID_WICPixelFormat32bppBGR) {
    ComPtr<IWICImagingFactory> factory;
    HRESULT hr=CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory));
    if (FAILED(hr)) return hr;
    ComPtr<IWICBitmapDecoder> decoder;
    hr=factory->CreateDecoderFromFilename(path.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder);
    if (FAILED(hr)) return hr;
    if (target.expired()) return E_ABORT;
    ComPtr<IWICBitmapCodecProgressNotification> progress;
    if (SUCCEEDED(decoder.As(&progress))) {
        progress->RegisterProgressNotification([](void* context,ULONG,WICProgressOperation,double) -> HRESULT {
            return static_cast<PreviewTarget*>(context)->expired()?E_ABORT:S_OK;
        },&target,DWORD(WICProgressOperationCopyPixels)|DWORD(WICProgressNotificationFrequent));
    }
    ComPtr<IWICBitmapFrameDecode> frame;
    hr=decoder->GetFrame(0,&frame);
    if (FAILED(hr)) return hr;
    UINT w,h;
    hr=frame->GetSize(&w,&h);
    if (FAILED(hr) || !w || !h) return E_FAIL;
    const double ratio=std::min({1.,double(std::min(2048,width))/w,double(std::min(2048,height))/h});
    const UINT outW=std::max(1u,UINT(w*ratio)), outH=std::max(1u,UINT(h*ratio));
    ComPtr<IWICBitmapScaler> scaler;
    hr=factory->CreateBitmapScaler(&scaler);
    if (FAILED(hr)) return hr;
    hr=scaler->Initialize(frame.Get(),outW,outH,WICBitmapInterpolationModeFant);
    if (FAILED(hr)) return hr;
    ComPtr<IWICBitmapSource> converted;
    hr=WICConvertBitmapSource(format,scaler.Get(),&converted);
    if (FAILED(hr)) return hr;
    if (target.expired()) return E_ABORT;
    vector<DWORD> pixels(outW*outH);
    hr=converted->CopyPixels(nullptr,outW*4,outW*outH*4,reinterpret_cast<BYTE*>(pixels.data()));
    if (FAILED(hr)) return hr;
    result.width=outW;
    result.height=outH;
    result.pixels=std::move(pixels);
    return S_OK;
}

bool Window::setWallpaper(const Path& file) {
    std::shared_ptr<PreviewData> image;
    if (!file.empty()) {
        image=std::make_shared<PreviewData>();
        PreviewTarget target=image;
        if (FAILED(decode(file,1600,1600,*image,target,GUID_WICPixelFormat32bppPBGRA))) return false;
    }
    wallpaper=std::move(image);
    wallpaperFile=file;
    refreshBackground();
    return true;
}

static wstring readText(const Entry& entry) {
    std::ifstream file(entry.path(),std::ios::binary);
    if (!file) return tr(Text::ReadError);
    constexpr size_t limit=256*1024;
    std::string raw(limit,0);
    file.read(raw.data(),limit);
    raw.resize(size_t(file.gcount()));
    if (raw.empty()) return tr(Text::EmptyFile);
    wstring text;
    if (raw.starts_with("\xff\xfe")) {
        text.resize((raw.size()-2)/2);
        memcpy(text.data(),raw.data()+2,text.size()*2);
    }
    if (!raw.starts_with("\xff\xfe")) {
        if (raw.find('\0')!=std::string::npos) return tr(Text::BinaryFile);
        if (raw.starts_with("\xef\xbb\xbf")) raw.erase(0,3);
        text.resize(raw.size());
        const int n=static_cast<int>(raw.size());
        const int utf=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,raw.data(),n,text.data(),n);
        text.resize(utf?utf:MultiByteToWideChar(CP_ACP,0,raw.data(),n,text.data(),n));
    }
    wstring lines;
    if (entry.size>limit) lines=tr(Text::PreviewLimit);
    for (auto c:text) {
        if (c==L'\n' && !lines.ends_with(L'\r')) lines+=L'\r';
        lines+=c;
    }
    return lines;
}

static void loadPreview(HWND hwnd,PreviewTarget target,const Entry& item,int width,int height) {
    if (target.expired()) return;
    PreviewData result;
    const auto ext=lower(item.extension());
    if (item.attributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN))
        result.text=tr(Text::DownloadFirst);
    if (result.text.empty() && item.directory()) result.text=item.path().wstring();
    if (result.text.empty() && ext==L".pdf") result.text=tr(Text::Pdf)+item.path().wstring();
    const bool image=ext==L".png" || ext==L".jpeg" || ext==L".jpg" || ext==L".gif" || ext==L".bmp" || ext==L".tif" || ext==L".ico";
    if (result.text.empty() && image) {
        const auto status=decode(item.path(),width,height,result,target);
        if (FAILED(status)) result.text=tr(Text::DecodeError)+errorText(status);
    }
    if (result.text.empty() && !image) result.text=readText(item);
    const auto data=target.lock();
    if (!data) return;
    std::lock_guard guard(data->lock);
    data->text=std::move(result.text);
    data->pixels=std::move(result.pixels);
    data->width=result.width;
    data->height=result.height;
    data->ready=true;
    PostMessageW(hwnd,PreviewReady,0,0);
}

void Window::schedulePreview() {
    KillTimer(hwnd,20);
    detail.reset();
    ShowWindow(previewText,SW_HIDE);
    previewName.clear();
    previewInfo.clear();
    if (preview) SetTimer(hwnd,20,150,nullptr);
}

void Window::showPreview() {
    const auto count=ListView_GetSelectedCount(pane().list);
    previewName=count?tr(Text::Selected)+to_wstring(count)+tr(count==1?Text::Item:Text::Items):tr(Text::SelectFile);
    if (count==1) {
        const auto& item=*pane().visible[ListView_GetNextItem(pane().list,-1,LVNI_SELECTED)];
        previewName=item.name;
        previewInfo=(item.directory()?tr(Text::Folder):formatSize(item.size))+L"    "+formatTime(item.modified);
        detail=std::make_shared<PreviewData>();
        if (!previews) previews=std::make_shared<PreviewQueue>();
        const auto width=previewRect.right-previewRect.left-px(28);
        const auto height=previewRect.bottom-px(181);
        std::lock_guard guard(previews->lock);
        previews->next=[window=hwnd,target=PreviewTarget(detail),item,width,height] {
            loadPreview(window,target,item,width,height);
        };
        if (!previews->running) {
            previews->running=true;
            std::thread([queue=previews] {
                const auto status=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
                std::unique_lock lock(queue->lock);
                while (queue->next) {
                    const auto task=std::exchange(queue->next,{});
                    lock.unlock();
                    task();
                    lock.lock();
                }
                queue->running=false;
                lock.unlock();
                if (SUCCEEDED(status)) CoUninitialize();
            }).detach();
        }
    }
    InvalidateRect(hwnd,nullptr,FALSE);
}
