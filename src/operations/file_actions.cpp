#include "ui/window.h"
#include "filesystem/remote.h"
#include "ids.h"
#include <winioctl.h>
#include <commdlg.h>
#include <objidl.h>
#include <gdiplus.h>
#include <winrt/base.h>
#include <fstream>

void Window::pasteContent(const Path& destination) {
    const bool image=IsClipboardFormatAvailable(CF_BITMAP);
    if (isRemote(destination) || (!image && !IsClipboardFormatAvailable(CF_UNICODETEXT)))
        return showError(hwnd,tr(Text::NothingToPaste));
    if (!OpenClipboard(hwnd)) return showError(hwnd,tr(Text::ClipboardBusy));
    HBITMAP bitmap{};
    wstring text;
    if (image) bitmap=static_cast<HBITMAP>(CopyImage(GetClipboardData(CF_BITMAP),IMAGE_BITMAP,0,0,LR_CREATEDIBSECTION));
    if (!image) {
        const auto contents=GetClipboardData(CF_UNICODETEXT);
        const auto value=static_cast<LPCWSTR>(GlobalLock(contents));
        if (value) {
            text.assign(value,wcsnlen(value,GlobalSize(contents)/sizeof(wchar_t)));
            GlobalUnlock(contents);
        }
    }
    CloseClipboard();
    if (!bitmap && text.empty()) return showError(hwnd,tr(Text::NothingToPaste));
    SYSTEMTIME now;
    GetLocalTime(&now);
    wchar_t stamp[40];
    swprintf_s(stamp,L" %04d-%02d-%02d %02d%02d%02d",now.wYear,now.wMonth,now.wDay,now.wHour,now.wMinute,now.wSecond);
    const auto base=wstring(tr(image?Text::ShotName:Text::TextName))+stamp;
    Microsoft::WRL::ComPtr<IStream> output;
    Path path;
    HRESULT status;
    for (int i=1;;++i) {
        path=destination/(base+(i>1?L" ("+to_wstring(i)+L")":L"")+(image?L".png":L".txt"));
        status=SHCreateStreamOnFileEx(path.c_str(),STGM_WRITE|STGM_SHARE_EXCLUSIVE|STGM_FAILIFTHERE,
                                     FILE_ATTRIBUTE_NORMAL,TRUE,nullptr,&output);
        if (status!=STG_E_FILEALREADYEXISTS && status!=HRESULT_FROM_WIN32(ERROR_FILE_EXISTS)) break;
    }
    const bool created=SUCCEEDED(status);
    if (created && image) {
        const CLSID png{0x557cf406,0x1a04,0x11d3,{0x9a,0x73,0,0,0xf8,0x1e,0xf3,0x2e}};
        Gdiplus::Bitmap capture(bitmap,nullptr);
        if (capture.Save(output.Get(),&png)!=Gdiplus::Ok) status=E_FAIL;
    }
    if (bitmap) DeleteObject(bitmap);
    if (created && !image) {
        const auto bytes=winrt::to_string(text);
        ULONG written{};
        status=output->Write(bytes.data(),ULONG(bytes.size()),&written);
        if (SUCCEEDED(status) && written!=bytes.size()) status=STG_E_WRITEFAULT;
    }
    if (SUCCEEDED(status)) status=output->Commit(STGC_DEFAULT);
    output.Reset();
    if (FAILED(status)) {
        if (created) DeleteFileW(path.c_str());
        return showError(hwnd,errorText(status));
    }
    recordCreated(path);
    refresh(active);
}

void Window::exportRows(bool selected) {
    vector<Entry> rows;
    const auto& p=pane();
    rows.reserve(selected?ListView_GetSelectedCount(p.list):p.visible.size());
    if (selected) {
        for (int row=ListView_GetNextItem(p.list,-1,LVNI_SELECTED);row>=0;row=ListView_GetNextItem(p.list,row,LVNI_SELECTED))
            rows.push_back(*p.visible[row]);
    }
    if (!selected) {
        for (const auto& item:p.visible)
            if (item->folder) rows.push_back(*item);
    }
    if (rows.empty()) return showError(hwnd,tr(Text::NoMatch));
    wchar_t path[32768]{};
    wcscpy_s(path,tr(Text::FileListName));
    OPENFILENAMEW picker{sizeof(picker)};
    picker.hwndOwner=hwnd;
    picker.lpstrFilter=L"CSV (*.csv)\0*.csv\0TXT (*.txt)\0*.txt\0";
    picker.lpstrDefExt=L"csv";
    if (!isRemote(tab().path)) picker.lpstrInitialDir=tab().path.c_str();
    picker.lpstrFile=path;
    picker.nMaxFile=ARRAYSIZE(path);
    picker.Flags=OFN_NOCHANGEDIR|OFN_PATHMUSTEXIST|OFN_OVERWRITEPROMPT|OFN_EXPLORER;
    if (!GetSaveFileNameW(&picker)) return;
    ++shellWorkers;
    std::thread([owner=hwnd,file=Path(path),rows=std::move(rows)] {
        const bool csv=lower(file.extension().native())!=L".txt";
        std::ofstream out(file,std::ios::binary);
        out<<"\xef\xbb\xbf";
        const auto field=[&](const wstring& value) {
            const auto bytes=winrt::to_string(value);
            if (!csv) {
                out<<bytes;
                return;
            }
            out<<'"';
            if (!bytes.empty() && strchr("=+-@\t\r",bytes.front())) out<<'\'';
            for (char c:bytes) {
                if (c=='"') out<<'"';
                out<<c;
            }
            out<<'"';
        };
        const auto row=[&](const wstring& name,const wstring& full,const wstring& size,const wstring& modified) {
            const char sep=csv?',':'\t';
            field(name);
            out<<sep;
            field(full);
            out<<sep;
            field(size);
            out<<sep;
            field(modified);
            out<<"\r\n";
        };
        row(tr(Text::Name),tr(Text::SkipPath),tr(Text::Size)+wstring(L" (B)"),tr(Text::Modified));
        for (const auto& item:rows)
            row(item.name,item.path().native(),item.directory()?L"":to_wstring(item.size),formatTime(item.modified));
        out.close();
        auto issue=new wstring;
        if (!out) *issue=tr(Text::WriteError)+file.native();
        PostMessageW(owner,FileActionDone,0,LPARAM(issue));
    }).detach();
}

struct AttributeEdit {
    FILE_BASIC_INFO dates{};
    DWORD clear=0,set=0;
};

static INT_PTR CALLBACK attributeProc(HWND dialog,UINT msg,WPARAM w,LPARAM l) {
    if (msg==WM_INITDIALOG) {
        SetWindowLongPtrW(dialog,DWLP_USER,l);
        SetWindowTextW(dialog,tr(Text::TimeAttrs));
        SetDlgItemTextW(dialog,ID_LABEL_LEFT,tr(Text::Created));
        SetDlgItemTextW(dialog,ID_LABEL_RIGHT,tr(Text::Modified));
        SetDlgItemTextW(dialog,ID_READ_ONLY,tr(Text::ReadOnlyFlag));
        SetDlgItemTextW(dialog,ID_HIDE_FILE,tr(Text::HiddenFlag));
        SetDlgItemTextW(dialog,ID_HINT,tr(Text::KeepAttr));
        SetDlgItemTextW(dialog,IDOK,tr(Text::Apply));
        SetDlgItemTextW(dialog,IDCANCEL,tr(Text::Cancel));
        for (int id:{ID_CREATED_AT,ID_MODIFIED_AT}) {
            SendDlgItemMessageW(dialog,id,DTM_SETFORMATW,0,LPARAM(L"yyyy-MM-dd HH:mm:ss"));
            SendDlgItemMessageW(dialog,id,DTM_SETSYSTEMTIME,GDT_NONE,0);
        }
        for (int id:{ID_READ_ONLY,ID_HIDE_FILE}) CheckDlgButton(dialog,id,BST_INDETERMINATE);
        return TRUE;
    }
    if (msg!=WM_COMMAND) return FALSE;
    if (LOWORD(w)==IDCANCEL) EndDialog(dialog,IDCANCEL);
    if (LOWORD(w)!=IDOK) return TRUE;
    AttributeEdit edit;
    for (int id:{ID_CREATED_AT,ID_MODIFIED_AT}) {
        SYSTEMTIME local{},utc{};
        if (SendDlgItemMessageW(dialog,id,DTM_GETSYSTEMTIME,0,LPARAM(&local))!=GDT_VALID) continue;
        FILETIME value;
        local.wMilliseconds=0;
        if (!TzSpecificLocalTimeToSystemTime(nullptr,&local,&utc) || !SystemTimeToFileTime(&utc,&value)) {
            showError(dialog,errorText(GetLastError()));
            return TRUE;
        }
        auto& field=id==ID_CREATED_AT?edit.dates.CreationTime:edit.dates.LastWriteTime;
        field.LowPart=value.dwLowDateTime;
        field.HighPart=value.dwHighDateTime;
    }
    for (int id:{ID_READ_ONLY,ID_HIDE_FILE}) {
        const DWORD flag=id==ID_READ_ONLY?FILE_ATTRIBUTE_READONLY:FILE_ATTRIBUTE_HIDDEN;
        const auto state=IsDlgButtonChecked(dialog,id);
        if (state==BST_CHECKED) edit.set|=flag;
        if (state==BST_UNCHECKED) edit.clear|=flag;
    }
    *reinterpret_cast<AttributeEdit*>(GetWindowLongPtrW(dialog,DWLP_USER))=edit;
    EndDialog(dialog,IDOK);
    return TRUE;
}

void Window::fileTimes() {
    auto items=pane().selected();
    if (items.empty()) return;
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_DATE_CLASSES};
    InitCommonControlsEx(&controls);
    AttributeEdit edit;
    if (DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(ID_TIMES),hwnd,attributeProc,LPARAM(&edit))!=IDOK) return;
    if (!edit.set && !edit.clear && !edit.dates.CreationTime.QuadPart && !edit.dates.LastWriteTime.QuadPart) return;
    ++shellWorkers;
    std::thread([owner=hwnd,items=std::move(items),edit] {
        auto issue=new wstring;
        size_t errors=0;
        for (const auto& path:items) {
            winrt::handle handle(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES|FILE_WRITE_ATTRIBUTES,
                FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,
                FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
            FILE_BASIC_INFO info{};
            if (handle && GetFileInformationByHandleEx(handle.get(),FileBasicInfo,&info,sizeof(info))) {
                auto update=edit.dates;
                if (edit.set || edit.clear) {
                    update.FileAttributes=(info.FileAttributes&~(edit.clear|FILE_ATTRIBUTE_NORMAL))|edit.set;
                    if (!update.FileAttributes) update.FileAttributes=FILE_ATTRIBUTE_NORMAL;
                }
                if (SetFileInformationByHandle(handle.get(),FileBasicInfo,&update,sizeof(update))) continue;
            }
            const auto code=GetLastError();
            if (++errors<=5) *issue+=L"\n"+path.native()+L"  "+errorText(code);
        }
        if (errors) *issue=tr(Text::AttrFailed)+wstring(L"  ")+to_wstring(errors)+*issue;
        PostMessageW(owner,FileActionDone,1,LPARAM(issue));
    }).detach();
}

static DWORD createJunction(const Path& link,const Path& source) {
    if (PathIsNetworkPathW(source.c_str()) || PathIsNetworkPathW(link.c_str())) return ERROR_NOT_SUPPORTED;
    const auto target=L"\\??\\"+source.native();
    const auto bytes=(target.size()+source.native().size()+2)*sizeof(wchar_t);
    if (bytes+16>MAXIMUM_REPARSE_DATA_BUFFER_SIZE) return ERROR_BUFFER_OVERFLOW;
    struct MountPoint {
        DWORD tag;
        WORD length,reserved,substituteOffset,substituteLength,printOffset,printLength;
        wchar_t names[(MAXIMUM_REPARSE_DATA_BUFFER_SIZE-16)/sizeof(wchar_t)];
    } buffer{};
    buffer.tag=IO_REPARSE_TAG_MOUNT_POINT;
    buffer.length=WORD(8+bytes);
    buffer.substituteLength=WORD(target.size()*2);
    buffer.printOffset=buffer.substituteLength+2;
    buffer.printLength=WORD(source.native().size()*2);
    std::copy(target.begin(),target.end(),buffer.names);
    std::copy(source.native().begin(),source.native().end(),buffer.names+target.size()+1);
    if (!CreateDirectoryW(link.c_str(),nullptr)) return GetLastError();
    const auto handle=CreateFileW(link.c_str(),GENERIC_WRITE,0,nullptr,OPEN_EXISTING,
                                  FILE_FLAG_BACKUP_SEMANTICS|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
    DWORD written{};
    const bool ok=handle!=INVALID_HANDLE_VALUE && DeviceIoControl(handle,FSCTL_SET_REPARSE_POINT,
        &buffer,16+DWORD(bytes),nullptr,0,&written,nullptr);
    const auto error=ok?ERROR_SUCCESS:GetLastError();
    if (handle!=INVALID_HANDLE_VALUE) CloseHandle(handle);
    if (!ok) RemoveDirectoryW(link.c_str());
    return error;
}

DWORD createSymbolicLink(const Path& link,const Path& source,DWORD options) {
    const DWORD attributes=GetFileAttributesW(source.c_str());
    if (attributes==INVALID_FILE_ATTRIBUTES) return GetLastError();
    const bool directory=attributes&FILE_ATTRIBUTE_DIRECTORY;
    const DWORD flags=directory?SYMBOLIC_LINK_FLAG_DIRECTORY:0;
    if (!CreateSymbolicLinkW(link.c_str(),source.c_str(),flags|options)) {
        const DWORD error=GetLastError();
        if (!options || error!=ERROR_INVALID_PARAMETER) return error;
        if (!CreateSymbolicLinkW(link.c_str(),source.c_str(),flags)) return GetLastError();
    }
    SHChangeNotify(directory?SHCNE_MKDIR:SHCNE_CREATE,SHCNF_PATHW,link.c_str(),nullptr);
    return ERROR_SUCCESS;
}

static DWORD elevatedSymbolicLink(HWND owner,const Path& link,const Path& source) {
    wchar_t image[32768];
    if (!GetModuleFileNameW(nullptr,image,ARRAYSIZE(image))) return GetLastError();
    const auto parameters=L"--create-symlink \""+link.native()+L"\" \""+source.native()+L"\"";
    const auto directory=Path(image).parent_path();
    SHELLEXECUTEINFOW request{sizeof(request)};
    request.hwnd=owner;
    request.fMask=SEE_MASK_NOCLOSEPROCESS|SEE_MASK_NOASYNC|SEE_MASK_FLAG_NO_UI;
    request.lpVerb=L"runas";
    request.lpFile=image;
    request.lpParameters=parameters.c_str();
    request.lpDirectory=directory.c_str();
    request.nShow=SW_HIDE;
    if (!ShellExecuteExW(&request)) return GetLastError();
    winrt::handle process(request.hProcess);
    if (WaitForSingleObject(process.get(),INFINITE)==WAIT_FAILED) return GetLastError();
    DWORD result;
    return GetExitCodeProcess(process.get(),&result)?result:GetLastError();
}

void Window::createLink(Command type) {
    const auto paths=pane().selected();
    if (paths.size()!=1) return;
    const auto& source=paths.front();
    const auto folder=chooseFolder(hwnd,tr(Text::NewLinkHint),source.parent_path());
    if (folder.empty()) return;
    const auto name=prompt(hwnd,tr(Text::LinkTarget),source.filename().native());
    if (name.empty()) return;
    if (!validName(name)) return showError(hwnd,tr(Text::InvalidFilename));
    const auto link=folder/name;
    DWORD error=0;
    if (type==HardLink && !CreateHardLinkW(link.c_str(),source.c_str(),nullptr)) error=GetLastError();
    if (type==Junction) error=createJunction(link,source);
    if (type==SymbolicLink) {
        error=createSymbolicLink(link,source,SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE);
        if (error==ERROR_PRIVILEGE_NOT_HELD && !IsUserAnAdmin()) {
            if (GetFileAttributesW(link.c_str())!=INVALID_FILE_ATTRIBUTES)
                return showError(hwnd,errorText(ERROR_ALREADY_EXISTS));
            const DWORD reason=GetLastError();
            if (reason!=ERROR_FILE_NOT_FOUND) return showError(hwnd,errorText(reason));
            ++shellWorkers;
            std::thread([owner=hwnd,link,source] {
                const auto status=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
                const DWORD result=elevatedSymbolicLink(owner,link,source);
                if (SUCCEEDED(status)) CoUninitialize();
                auto issue=new wstring;
                if (result && result!=ERROR_CANCELLED) *issue=errorText(result);
                PostMessageW(owner,FileActionDone,result==ERROR_SUCCESS,LPARAM(issue));
            }).detach();
            return;
        }
    }
    if (error) return showError(hwnd,errorText(error));
    if (type!=SymbolicLink)
        SHChangeNotify(type==Junction?SHCNE_MKDIR:SHCNE_CREATE,SHCNF_PATHW,link.c_str(),nullptr);
    for (int i=0;i<=int(dual);++i)
        if (panes[i].current().path==folder) refresh(i);
}
