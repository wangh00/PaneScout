#include "ui/window.h"
#include <wincodec.h>
#include <mfplay.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Foundation.h>
#include <bit>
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

struct TextReader {
    std::ifstream file;
    Bytes remaining;
    std::string raw;
    wstring text;
    bool first=true,wide=false,swap=false,utf8=false;
    explicit TextReader(const Entry& entry):file(entry.path(),std::ios::binary),remaining(entry.size) {}
    Text next();
};

Text TextReader::next() {
    if (!file) return Text::ReadError;
    raw.resize(size_t(std::min<Bytes>(remaining,256*1024)));
    if (!file.read(raw.data(),raw.size())) return Text::ReadError;
    if (raw.empty()) return Text::EmptyFile;
    remaining-=raw.size();
    const bool truncated=remaining!=0;
    const bool le=first && raw.starts_with("\xff\xfe");
    const bool be=first && raw.starts_with("\xfe\xff");
    if (first) utf8=raw.starts_with("\xef\xbb\xbf");
    if (first && (raw.starts_with("PK\x03\x04") || raw.starts_with("\xd0\xcf\x11\xe0") ||
        raw.starts_with("\x7f" "ELF") || raw.starts_with("Rar!\x1a\x07") ||
        raw.starts_with("7z\xbc\xaf\x27\x1c"))) return Text::BinaryFile;
    if (le || be) {
        wide=true;
        swap=be;
    }
    if (first && !wide && raw.find('\0')!=std::string::npos) {
        if (utf8 || raw.starts_with("MZ") || raw.size()%2) return Text::BinaryFile;
        const auto pairs=std::min(size_t(2048),raw.size()/2);
        size_t even=0,odd=0;
        for (size_t i=0;i<pairs*2;i+=2) {
            even+=raw[i]==0;
            odd+=raw[i+1]==0;
        }
        if (std::max(even,odd)*4<pairs || std::min(even,odd)*10>std::max(even,odd)) return Text::BinaryFile;
        wide=true;
        swap=even>odd;
    }
    int carry=0;
    if (wide) {
        const size_t skip=le || be?2:0;
        text.resize((raw.size()-skip)/2);
        memcpy(text.data(),raw.data()+skip,text.size()*2);
        if (swap) for (auto& c:text) c=wchar_t(_byteswap_ushort(c));
        if (truncated && IS_HIGH_SURROGATE(text.back())) {
            text.pop_back();
            carry=2;
        }
    }
    if (!wide) {
        if (first && utf8) raw.erase(0,3);
        if (raw.empty()) return Text::EmptyFile;
        text.resize(raw.size());
        const auto decodeText=[&](UINT code,int length) {
            return MultiByteToWideChar(code,MB_ERR_INVALID_CHARS,raw.data(),length,text.data(),int(text.size()));
        };
        const int length=int(raw.size());
        int count=decodeText(CP_UTF8,length);
        if (!count && truncated) {
            int start=length-1;
            while (start>length-4 && (raw[start]&0xc0)==0x80) --start;
            const auto lead=BYTE(raw[start]);
            const int expected=lead>=0xf0?4:lead>=0xe0?3:lead>=0xc2?2:1;
            if (start+expected>length) {
                count=decodeText(CP_UTF8,start);
                if (count) carry=length-start;
            }
        }
        const auto local=GetACP();
        if (!count && !utf8 && (local==950 || local==932 || local==949))
            count=decodeText(local,length);
        if (!count && !utf8) {
            count=decodeText(54936,length);
            for (int tail=1;!count && truncated && tail<=3;++tail) {
                count=decodeText(54936,length-tail);
                if (count) carry=tail;
            }
        }
        if (!count && !utf8) count=decodeText(local,length);
        if (!count) return Text::BinaryFile;
        text.resize(count);
    }
    first=false;
    if (carry) {
        file.seekg(-carry,std::ios::cur);
        remaining+=carry;
    }
    if (text.empty()) return Text::EmptyFile;
    size_t controls=0;
    for (const auto c:text) {
        if (!c) return Text::BinaryFile;
        if ((c<32 && c!=L'\t' && c!=L'\r' && c!=L'\n' && c!=L'\f') || c==127) ++controls;
    }
    return controls*50>text.size()?Text::BinaryFile:Text::Completed;
}

bool containsText(const Entry& entry,const wstring& content,const Scan& scan,unsigned& skipped) {
    if (entry.directory() || !entry.size) return false;
    if (entry.attributes&(FILE_ATTRIBUTE_OFFLINE|FILE_ATTRIBUTE_REPARSE_POINT|
                         FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS|FILE_ATTRIBUTE_RECALL_ON_OPEN)) {
        ++skipped;
        return false;
    }
    TextReader reader(entry);
    wstring overlap;
    while (reader.remaining && !scan.stopSearch && WaitForSingleObject(scan.cancelled,0)==WAIT_TIMEOUT) {
        const auto status=reader.next();
        if (status==Text::ReadError) ++skipped;
        if (status!=Text::Completed) return false;
        reader.text.insert(0,overlap);
        if (StrStrIW(reader.text.c_str(),content.c_str())) return true;
        if (reader.remaining)
            overlap=reader.text.substr(reader.text.size()-std::min(reader.text.size(),content.size()-1));
    }
    return false;
}

static wstring readText(const Entry& entry) {
    TextReader reader(entry);
    const auto status=reader.next();
    if (status!=Text::Completed) return tr(status);
    wstring lines;
    if (reader.remaining) lines=tr(Text::PreviewLimit);
    for (auto c:reader.text) {
        if (c==L'\n' && !lines.ends_with(L'\r')) lines+=L'\r';
        lines+=c;
    }
    return lines;
}

static void renderPdf(const Path& path,int width,int height,unsigned index,PreviewData& result,PreviewTarget& target) {
    using namespace winrt::Windows;
    using namespace Graphics::Imaging;
    try {
        const auto file=Storage::StorageFile::GetFileFromPathAsync(path.native()).get();
        const auto pdf=Data::Pdf::PdfDocument::LoadFromFileAsync(file).get();
        if (target.expired() || !pdf.PageCount()) return;
        result.pages=pdf.PageCount();
        result.page=std::min(index,result.pages-1);
        const auto page=pdf.GetPage(result.page);
        const auto size=page.Size();
        const double scale=std::min(std::clamp(width,1,2048)/double(size.Width),
                                    std::clamp(height-42,1,2048)/double(size.Height));
        Data::Pdf::PdfPageRenderOptions options;
        options.DestinationWidth(std::max(1u,unsigned(size.Width*scale)));
        options.DestinationHeight(std::max(1u,unsigned(size.Height*scale)));
        Storage::Streams::InMemoryRandomAccessStream stream;
        page.RenderToStreamAsync(stream,options).get();
        page.Close();
        if (target.expired()) return;
        stream.Seek(0);
        const auto decoder=BitmapDecoder::CreateAsync(stream).get();
        const auto pixels=decoder.GetPixelDataAsync(BitmapPixelFormat::Bgra8,BitmapAlphaMode::Ignore,
            BitmapTransform{},ExifOrientationMode::IgnoreExifOrientation,ColorManagementMode::DoNotColorManage).get().DetachPixelData();
        result.width=int(decoder.PixelWidth());
        result.height=int(decoder.PixelHeight());
        result.pixels.resize(pixels.size()/4);
        memcpy(result.pixels.data(),pixels.data(),pixels.size());
    } catch (const winrt::hresult_error& error) {
        result.text=tr(Text::DecodeError)+wstring(error.message().c_str());
    }
}

struct Playback {
    ComPtr<IMFPMediaPlayer> instance;
    ~Playback() { if (instance) instance->Shutdown(); }
};

void Window::stopMedia() {
    player.reset();
    mediaPlaying=false;
    ShowWindow(mediaHost,SW_HIDE);
    KillTimer(hwnd,67);
}

void Window::toggleMedia() {
    if (player) {
        const auto hr=mediaPlaying?player->instance->Pause():player->instance->Play();
        if (SUCCEEDED(hr)) mediaPlaying=!mediaPlaying;
        InvalidateRect(hwnd,nullptr,FALSE);
        return;
    }
    const auto files=pane().selected();
    if (files.size()!=1) return;
    static const auto library=LoadLibraryExW(L"mfplay.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    static const auto createPlayer=library?std::bit_cast<decltype(&MFPCreateMediaPlayer)>(
        GetProcAddress(library,"MFPCreateMediaPlayer")):nullptr;
    auto playback=std::make_shared<Playback>();
    if (!createPlayer || FAILED(createPlayer(files[0].c_str(),TRUE,0,nullptr,mediaHost,&playback->instance)))
        return showError(hwnd,tr(Text::MediaError));
    player=std::move(playback);
    mediaPlaying=true;
    ShowWindow(previewText,SW_HIDE);
    ShowWindow(mediaHost,SW_SHOWNA);
    SetTimer(hwnd,67,400,nullptr);
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::checkMedia() {
    MFP_MEDIAPLAYER_STATE state{};
    if (!player || FAILED(player->instance->GetState(&state))) return;
    if (state==MFP_MEDIAPLAYER_STATE_STOPPED) {
        stopMedia();
        InvalidateRect(hwnd,nullptr,FALSE);
    }
}

static void loadPreview(HWND hwnd,PreviewTarget target,const Entry& item,int width,int height,unsigned page,bool showInfo,unsigned tags) {
    if (target.expired()) return;
    PreviewData result;
    if (showInfo) result.text=fileDetails(item,tags);
    const auto ext=lower(item.extension());
    if (!showInfo && (item.attributes & (FILE_ATTRIBUTE_OFFLINE | FILE_ATTRIBUTE_RECALL_ON_DATA_ACCESS | FILE_ATTRIBUTE_RECALL_ON_OPEN)))
        result.text=tr(Text::DownloadFirst);
    if (result.text.empty() && item.directory()) result.text=item.path().wstring();
    if (result.text.empty()) {
        const bool image=PathMatchSpecW(ext.c_str(),L".png;.jpeg;.jpg;.gif;.bmp;.tif;.tiff;.ico;.webp;.heic;.heif;.avif;.jxr;.jfif;.dng;.svg");
        result.media=PathMatchSpecW(ext.c_str(),L".mp4;.mov;.avi;.wmv;.mkv;.webm;.m4v;.mp3;.m4a;.wav;.wma;.flac;.aac;.ogg");
        if (ext==L".pdf") renderPdf(item.path(),width,height,page,result,target);
        if (image) {
            const auto status=decode(item.path(),width,height,result,target);
            if (FAILED(status)) result.text=tr(Text::DecodeError)+errorText(status);
        }
        if (result.media || (image && result.pixels.empty())) {
            ComPtr<IShellItemImageFactory> factory;
            HBITMAP bitmap{};
            const int side=std::clamp(std::max(width,height),64,1024);
            if (SUCCEEDED(SHCreateItemFromParsingName(item.path().c_str(),nullptr,IID_PPV_ARGS(&factory))) &&
                SUCCEEDED(factory->GetImage({side,side},SIIGBF_THUMBNAILONLY,&bitmap))) {
                BITMAP info;
                GetObjectW(bitmap,sizeof(info),&info);
                result.width=info.bmWidth;
                result.height=info.bmHeight;
                result.pixels.resize(size_t(info.bmWidth)*info.bmHeight);
                BITMAPINFO out{};
                out.bmiHeader={sizeof(BITMAPINFOHEADER),info.bmWidth,-info.bmHeight,1,32,BI_RGB};
                auto dc=CreateCompatibleDC(nullptr);
                GetDIBits(dc,bitmap,0,info.bmHeight,result.pixels.data(),&out,DIB_RGB_COLORS);
                DeleteDC(dc);
                DeleteObject(bitmap);
                result.text.clear();
            }
        }
        if (!image && !result.media && ext!=L".pdf") result.text=readText(item);
    }
    const auto data=target.lock();
    if (!data) return;
    std::lock_guard guard(data->lock);
    data->text=std::move(result.text);
    data->pixels=std::move(result.pixels);
    data->media=result.media;
    data->page=result.page;
    data->pages=result.pages;
    data->width=result.width;
    data->height=result.height;
    data->ready=true;
    PostMessageW(hwnd,PreviewReady,0,0);
}

void Window::schedulePreview() {
    KillTimer(hwnd,20);
    stopMedia();
    previewPage=0;
    imageMotion={};
    if (detail && preview && !infoPane && animate) {
        std::lock_guard guard(detail->lock);
        if (detail->ready && !detail->pixels.empty()) previousImage=detail;
    }
    detail.reset();
    if (!preview || infoPane || !animate) previousImage.reset();
    ShowWindow(previewText,SW_HIDE);
    if (!previousImage) {
        previewName.clear();
        previewInfo.clear();
    }
    if (preview) SetTimer(hwnd,20,105,nullptr);
}

void Window::showPreview() {
    const auto count=ListView_GetSelectedCount(pane().list);
    if (count!=1) previousImage.reset();
    previewInfo.clear();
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
        previews->next=[window=hwnd,target=PreviewTarget(detail),item,width,height,page=previewPage,
                         info=infoPane,tags=infoPane?tagMask(item.path()):0] {
            loadPreview(window,target,item,width,height,page,info,tags);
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
