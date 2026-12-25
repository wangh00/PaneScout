#include "glass.h"
#include "menu.h"
#include "ids.h"
#include <commdlg.h>
#include <uxtheme.h>
#include "filesystem/remote.h"
#include <curl/curl.h>
#include <winrt/base.h>

namespace {
struct ConnectionDialog {
    Window& owner;
    RemoteProfile profile;
    DialogShade shade;
    wstring certificate;
    wstring privateKey;

    void fields(HWND dialog) {
        const bool bucket=profile.protocol==Protocol::S3;
        const bool ssh=profile.protocol==Protocol::Sftp;
        const bool tls=profile.protocol==Protocol::Ftps;
        const bool extra=ssh || tls || bucket;
        const LPCWSTR examples[]{L"ftp://192.168.1.100:21/files",L"ftp://host:21 (TLS)   /   ftps://host:990",
            L"sftp://192.168.1.100:22/",L"https://host/dav",L"https://s3.us-east-1.amazonaws.com/bucket"};
        SetDlgItemTextW(dialog,ID_HINT,examples[int(profile.protocol)]);
        SetDlgItemTextW(dialog,ID_REMOTE_USER_LABEL,bucket?L"Access Key ID":tr(Text::RemoteUser));
        SetDlgItemTextW(dialog,ID_REMOTE_SECRET_LABEL,bucket?L"Secret Access Key":tr(Text::RemotePassword));
        SetDlgItemTextW(dialog,ID_REMOTE_EXTRA_LABEL,tr(tls?Text::RemoteCA:bucket?Text::RemoteRegion:Text::RemoteKey));
        const auto& extraValue=bucket?profile.region:tls?certificate:privateKey;
        SetDlgItemTextW(dialog,ID_REMOTE_EXTRA,extraValue.c_str());
        for (const int id:{ID_REMOTE_EXTRA_LABEL,ID_REMOTE_EXTRA})
            ShowWindow(GetDlgItem(dialog,id),extra?SW_SHOWNA:SW_HIDE);
        ShowWindow(GetDlgItem(dialog,ID_REMOTE_BROWSE),ssh || tls?SW_SHOWNA:SW_HIDE);

        RECT layout{0,0,324,extra?262:222};
        MapDialogRect(dialog,&layout);
        SetWindowPos(dialog,nullptr,0,0,layout.right,layout.bottom,SWP_NOMOVE|SWP_NOZORDER|SWP_NOACTIVATE);
        clipFrame(dialog,dialog);
        InvalidateRect(shade.layer,nullptr,FALSE);
        const auto place=[&](int id,RECT box) {
            MapDialogRect(dialog,&box);
            MoveWindow(GetDlgItem(dialog,id),box.left,box.top,box.right-box.left,box.bottom-box.top,FALSE);
        };
        const int y=extra?230:190;
        place(ID_REMOTE_EXTRA,{21,202,bucket?303:237,213});
        place(IDCANCEL,{140,y,202,y+20});
        place(IDOK,{208,y,310,y+20});
        for (int id=ID_REMOTE_FTP;id<=ID_REMOTE_S3;++id)
            BufferedPaintStopAllAnimations(GetDlgItem(dialog,id));
        RedrawWindow(dialog,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
    }

    void drawButton(const NMCUSTOMDRAW& draw) {
        const auto id=draw.hdr.idFrom;
        const auto button=draw.hdr.hwndFrom;
        const bool active=id==IDOK || SendMessageW(button,BM_GETCHECK,0,0)==BST_CHECKED;
        const auto dc=draw.hdc;
        auto rect=draw.rc;
        fill(dc,rect,panel);
        SetBkMode(dc,TRANSPARENT);
        if (draw.uItemState&CDIS_SELECTED) InflateRect(&rect,-1,-1);
        if (id!=ID_QUERY_CLOSE) owner.glass(dc,rect,active?Material::MenuHighlight:Material::Input);
        if (draw.uItemState&CDIS_HOT) owner.glass(dc,rect,Material::Hover);
        if ((draw.uItemState&CDIS_FOCUS) && !(SendMessageW(button,WM_QUERYUISTATE,0,0)&UISF_HIDEFOCUS))
            owner.glass(dc,rect,Material::Focus);
        if (id==ID_QUERY_CLOSE) return label(dc,rect,L"\uE711",owner.symbolSmall,ink,DT_CENTER);
        label(dc,rect,controlText(button),active?owner.strong:owner.font,active?white:ink,DT_CENTER);
    }

    static RECT inputBox(HWND dialog,HWND edit) {
        RECT box;
        GetWindowRect(edit,&box);
        MapWindowPoints(nullptr,dialog,reinterpret_cast<POINT*>(&box),2);
        RECT padding{0,0,7,5};
        MapDialogRect(dialog,&padding);
        InflateRect(&box,padding.right,padding.bottom);
        return box;
    }

    void submit(HWND dialog) {
        const auto text=[&](int id){return controlText(GetDlgItem(dialog,id));};
        const auto name=text(ID_NAME);
        if (!validName(name)) return showError(dialog,tr(Text::InvalidFilename));
        auto url=text(ID_REMOTE_URL);
        while (url.ends_with(L'/')) url.pop_back();
        const auto type=profile.protocol;
        const bool bucket=type==Protocol::S3;
        const auto extra=text(ID_REMOTE_EXTRA);
        const bool validScheme=(type==Protocol::Ftp && url.starts_with(L"ftp://")) ||
            (type==Protocol::Ftps && (url.starts_with(L"ftp://") || url.starts_with(L"ftps://"))) ||
            (type==Protocol::Sftp && url.starts_with(L"sftp://")) ||
            ((type==Protocol::WebDav || bucket) && (url.starts_with(L"https://") || url.starts_with(L"http://")));
        const std::unique_ptr<CURLU,decltype(&curl_url_cleanup)> parsed(curl_url(),curl_url_cleanup);
        if (!validScheme || url.find_first_of(L"?#\\")!=wstring::npos ||
            curl_url_set(parsed.get(),CURLUPART_URL,winrt::to_string(url).c_str(),CURLU_DISALLOW_USER)!=CURLUE_OK ||
            (bucket && (url.find(L'/',url.find(L"://")+3)==wstring::npos || extra.empty() ||
                        text(ID_REMOTE_USER).empty() || text(ID_REMOTE_SECRET).empty())))
            return showError(dialog,tr(Text::RemoteUrlError));
        const bool file=type==Protocol::Sftp || type==Protocol::Ftps;
        if (file && !extra.empty() && !PathFileExistsW(extra.c_str()))
            return showError(dialog,errorText(ERROR_FILE_NOT_FOUND));
        try {
            if (profile.name.empty()) {
                for (const auto& existing:RemoteProfile::names())
                    if (!_wcsicmp(name.c_str(),existing.c_str())) return showError(dialog,tr(Text::NameTaken)+name);
            }
            if (profile.url!=url) profile.hostKey.clear();
            RemoteProfile saved{type,name,url,text(ID_REMOTE_USER),text(ID_REMOTE_SECRET),
                                file?extra:L"",bucket?extra:L"",profile.hostKey};
            saved.save();
            profile=std::move(saved);
            EndDialog(dialog,IDOK);
        } catch (const RemoteError& error) {
            showError(dialog,error.message);
        }
    }

    static INT_PTR CALLBACK procedure(HWND dialog,UINT msg,WPARAM w,LPARAM l) {
        if (msg==WM_INITDIALOG) {
            SetWindowLongPtrW(dialog,DWLP_USER,l);
            auto& sheet=*reinterpret_cast<ConnectionDialog*>(l);
            const auto& item=sheet.profile;
            RECT bounds;
            GetClientRect(dialog,&bounds);
            centerDialog(dialog,bounds.right,bounds.bottom);
            sheet.shade.open(dialog);
            SetLayeredWindowAttributes(dialog,0,255,LWA_ALPHA);
            EnumChildWindows(dialog,[](HWND child,LPARAM font)->BOOL {
                SendMessageW(child,WM_SETFONT,font,FALSE);
                return TRUE;
            },reinterpret_cast<LPARAM>(sheet.owner.font));
            SendDlgItemMessageW(dialog,ID_REMOTE_TITLE,WM_SETFONT,reinterpret_cast<WPARAM>(sheet.owner.titleFont),FALSE);
            SendDlgItemMessageW(dialog,ID_HINT,WM_SETFONT,reinterpret_cast<WPARAM>(sheet.owner.captionFont),FALSE);
            wstring title=tr(item.name.empty()?Text::AddRemote:Text::EditRemote);
            if (title.ends_with(L'…')) title.pop_back();
            SetWindowTextW(dialog,title.c_str());
            SetDlgItemTextW(dialog,ID_REMOTE_TITLE,title.c_str());
            SetDlgItemTextW(dialog,ID_REMOTE_NAME_LABEL,tr(Text::RemoteName));
            SetDlgItemTextW(dialog,ID_REMOTE_URL_LABEL,tr(Text::RemoteUrl));
            SetDlgItemTextW(dialog,ID_REMOTE_BROWSE,tr(Text::RemoteBrowse));
            SetDlgItemTextW(dialog,ID_QUERY_CLOSE,tr(Text::Close));
            SetDlgItemTextW(dialog,IDOK,tr(Text::RemoteConnect));
            SetDlgItemTextW(dialog,IDCANCEL,tr(Text::Cancel));
            SetDlgItemTextW(dialog,ID_NAME,item.name.c_str());
            SendDlgItemMessageW(dialog,ID_NAME,EM_SETREADONLY,!item.name.empty(),0);
            SetDlgItemTextW(dialog,ID_REMOTE_URL,item.url.c_str());
            SetDlgItemTextW(dialog,ID_REMOTE_USER,item.user.c_str());
            SetDlgItemTextW(dialog,ID_REMOTE_SECRET,item.secret.c_str());
            CheckRadioButton(dialog,ID_REMOTE_FTP,ID_REMOTE_S3,ID_REMOTE_FTP+int(item.protocol));
            if (item.protocol==Protocol::Sftp) sheet.privateKey=item.key;
            if (item.protocol==Protocol::Ftps) sheet.certificate=item.key;
            sheet.fields(dialog);
            SetFocus(GetDlgItem(dialog,item.name.empty()?ID_NAME:ID_REMOTE_URL));
            return FALSE;
        }
        auto* sheet=reinterpret_cast<ConnectionDialog*>(GetWindowLongPtrW(dialog,DWLP_USER));
        if (!sheet) return FALSE;
        if (msg==WM_NOTIFY) {
            const auto& header=*reinterpret_cast<NMHDR*>(l);
            if (header.code!=NM_CUSTOMDRAW) return FALSE;
            const auto& draw=*reinterpret_cast<NMCUSTOMDRAW*>(l);
            if (draw.dwDrawStage!=CDDS_PREPAINT) return FALSE;
            sheet->drawButton(draw);
            SetWindowLongPtrW(dialog,DWLP_MSGRESULT,CDRF_SKIPDEFAULT);
            return TRUE;
        }
        if (msg==WM_CTLCOLORSTATIC || msg==WM_CTLCOLOREDIT) {
            const auto dc=reinterpret_cast<HDC>(w);
            const int id=GetDlgCtrlID(reinterpret_cast<HWND>(l));
            const auto background=msg==WM_CTLCOLOREDIT || id==ID_NAME?white:panel;
            SetTextColor(dc,msg==WM_CTLCOLOREDIT || id==ID_REMOTE_TITLE?ink:muted);
            SetBkColor(dc,background);
            SetDCBrushColor(dc,background);
            return reinterpret_cast<INT_PTR>(GetStockObject(DC_BRUSH));
        }
        if (msg==WM_PAINT || msg==WM_LBUTTONDOWN) {
            PAINTSTRUCT paint{};
            const auto dc=msg==WM_PAINT?BeginPaint(dialog,&paint):nullptr;
            if (dc) fill(dc,paint.rcPaint,panel);
            const POINT point{SHORT(LOWORD(l)),SHORT(HIWORD(l))};
            for (int id:{ID_NAME,ID_REMOTE_URL,ID_REMOTE_USER,ID_REMOTE_SECRET,ID_REMOTE_EXTRA}) {
                const auto edit=GetDlgItem(dialog,id);
                if (!IsWindowVisible(edit)) continue;
                const auto box=inputBox(dialog,edit);
                if (dc) {
                    sheet->owner.glass(dc,box,Material::Input);
                    if (GetFocus()==edit) sheet->owner.glass(dc,box,Material::Focus);
                }
                if (!dc && PtInRect(&box,point)) SetFocus(edit);
            }
            if (dc) EndPaint(dialog,&paint);
            return TRUE;
        }
        if (msg!=WM_COMMAND) return FALSE;
        const int id=LOWORD(w);
        if (HIWORD(w)==EN_SETFOCUS || HIWORD(w)==EN_KILLFOCUS) {
            const auto box=inputBox(dialog,reinterpret_cast<HWND>(l));
            InvalidateRect(dialog,&box,FALSE);
            return TRUE;
        }
        if (id==ID_REMOTE_EXTRA && HIWORD(w)==EN_CHANGE && sheet->profile.protocol==Protocol::Sftp) {
            const auto secret=GetWindowTextLengthW(GetDlgItem(dialog,id))?Text::RemoteSecret:Text::RemotePassword;
            SetDlgItemTextW(dialog,ID_REMOTE_SECRET_LABEL,tr(secret));
        }
        if (id>=ID_REMOTE_FTP && id<=ID_REMOTE_S3 && HIWORD(w)==BN_CLICKED) {
            const auto protocol=Protocol(id-ID_REMOTE_FTP);
            if (protocol==sheet->profile.protocol) return TRUE;
            const auto extra=controlText(GetDlgItem(dialog,ID_REMOTE_EXTRA));
            if (sheet->profile.protocol==Protocol::S3) sheet->profile.region=extra;
            if (sheet->profile.protocol==Protocol::Sftp) sheet->privateKey=extra;
            if (sheet->profile.protocol==Protocol::Ftps) sheet->certificate=extra;
            sheet->profile.protocol=protocol;
            sheet->fields(dialog);
        }
        if (id==ID_REMOTE_BROWSE) {
            wchar_t file[32768]{};
            OPENFILENAMEW picker{sizeof(picker)};
            picker.hwndOwner=dialog;
            picker.lpstrFile=file;
            picker.nMaxFile=std::size(file);
            picker.Flags=OFN_FILEMUSTEXIST|OFN_NOCHANGEDIR|OFN_DONTADDTORECENT;
            if (GetOpenFileNameW(&picker)) SetDlgItemTextW(dialog,ID_REMOTE_EXTRA,file);
        }
        if (id==IDOK) sheet->submit(dialog);
        if (id==IDCANCEL || id==ID_QUERY_CLOSE) EndDialog(dialog,IDCANCEL);
        return TRUE;
    }
};
}

void Window::connections(int choice) {
    try {
        if (choice<0) {
            Popup popup;
            popup.add(1,tr(Text::AddRemote),L"\uE710");
            crumbChoices.clear();
            const auto names=RemoteProfile::names();
            if (!names.empty()) {
                popup.divider();
                for (const auto& name:names) {
                    crumbChoices.push_back(Path(L"remote:")/name);
                    popup.add(UINT(crumbChoices.size()*3),name,L"\uE968");
                }
                popup.divider();
                for (int action:{1,2}) {
                    auto& group=popup.group(tr(action==1?Text::EditRemote:Text::RemoveRemote),action==1?L"\uE70F":L"\uE74D");
                    for (size_t i=0;i<names.size();++i) group.add(UINT((i+1)*3+action),names[i],L"");
                }
            }
            POINT point;
            GetCursorPos(&point);
            return openMenu(std::move(popup),point,RemoteConnections);
        }
        ConnectionDialog dialog{*this};
        dialog.profile.protocol=Protocol::Sftp;
        dialog.profile.region=L"us-east-1";
        if (choice!=1) {
            const auto path=crumbChoices[choice/3-1];
            if (choice%3==0) return navigate(path);
            if (choice%3==2) {
                const auto name=path.filename().native();
                if (MessageBoxW(hwnd,tr(Text::RemoteRemovePrompt),name.c_str(),MB_YESNO|MB_DEFBUTTON2)==IDYES)
                    RemoteProfile::remove(name);
                return;
            }
            dialog.profile=RemoteProfile::load(path);
            if (dialog.profile.region.empty()) dialog.profile.region=L"us-east-1";
        }
        if (DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(ID_REMOTE),hwnd,ConnectionDialog::procedure,
                            reinterpret_cast<LPARAM>(&dialog))==IDOK)
            navigate(Path(L"remote:")/dialog.profile.name);
    } catch (const RemoteError& error) {
        showError(hwnd,error.message);
    }
}

bool Window::remoteCommand(Command action) {
    const auto& path=tab().path;
    switch (action) {
    case Stop:
        if (!pane().loading) return false;
        if (tab().previous.empty()) {
            navigate(places.front().path);
            return true;
        }
        command(Back);
        return true;
    case Up:
        if (path!=remoteRoot(path)) return false;
        connections();
        return true;
    case Recycle:
        command(PermanentDelete);
        return true;
    case NewFile:
    case NewFolder:
    case Rename: {
        const auto selected=pane().selected();
        if (action==Rename && selected.size()!=1) return true;
        const auto initial=action==Rename?selected.front().filename().native():wstring{};
        const auto name=prompt(hwnd,tr(action==Rename?Text::Rename:action==NewFile?Text::NewFile:Text::NewFolder),initial);
        if (name.empty() || name==initial) return true;
        if (!validName(name)) {
            showError(hwnd,tr(Text::InvalidFilename));
            return true;
        }
        queue({action,{action==Rename?selected.front():path/name},path/name});
        return true;
    }
    case RemoteUpload: {
        vector<wchar_t> files(65536);
        OPENFILENAMEW picker{sizeof(picker)};
        picker.hwndOwner=hwnd;
        picker.lpstrFile=files.data();
        picker.nMaxFile=DWORD(files.size());
        picker.Flags=OFN_FILEMUSTEXIST|OFN_ALLOWMULTISELECT|OFN_EXPLORER|OFN_NOCHANGEDIR;
        if (!GetOpenFileNameW(&picker)) return true;
        const Path first=files.data();
        vector<Path> sources;
        for (auto name=files.data()+first.native().size()+1;*name;name+=wcslen(name)+1)
            sources.push_back(first/name);
        if (sources.empty()) sources.push_back(first);
        queue({Copy,std::move(sources),path});
        return true;
    }
    case Open:
    case RemoteDownload: {
        auto selected=pane().selected();
        if (selected.empty()) return true;
        if (action==Open && selected.size()==1 && pane().visible[ListView_GetNextItem(pane().list,-1,LVNI_SELECTED)]->directory()) {
            navigate(selected.front());
            return true;
        }
        const auto destination=chooseFolder(hwnd,tr(Text::RemoteDownload));
        if (!destination.empty()) queue({Copy,std::move(selected),destination});
        return true;
    }
    case MoveAcross:
    case Cut: showError(hwnd,tr(Text::RemoteBusy));return true;
    case Fast: case Search: case Properties: case FileHashes: case PasteLink: case ShareFiles:
    case CompressZip: case Templates: case TerminalCmd: case TerminalPS: case TerminalWT:
    case ShellMenu: case MeasureFolder: case Pin: case SaveSearch: case Reveal:
        showError(hwnd,tr(Text::RemoteUnsupported));
        return true;
    default: return false;
    }
}
