#include "ui/window.h"
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <fstream>

using namespace winrt::Windows::Data::Json;

namespace {
void readView(const JsonObject& obj,FolderView& view) {
    view.sort=std::clamp(int(obj.GetNamedNumber(L"sort")),0,3);
    view.descending=obj.GetNamedBoolean(L"descending");
    view.grid=std::clamp(int(obj.GetNamedNumber(L"grid",0)),0,3);
    view.groupDates=obj.GetNamedBoolean(L"groupDates",view.groupDates);
    view.columns=std::clamp(int(obj.GetNamedNumber(L"columns",7)),0,7);
}

JsonObject writeView(const FolderView& view) {
    JsonObject value;
    value.SetNamedValue(L"grid",JsonValue::CreateNumberValue(view.grid));
    value.SetNamedValue(L"columns",JsonValue::CreateNumberValue(view.columns));
    value.SetNamedValue(L"groupDates",JsonValue::CreateBooleanValue(view.groupDates));
    value.SetNamedValue(L"sort",JsonValue::CreateNumberValue(view.sort));
    value.SetNamedValue(L"descending",JsonValue::CreateBooleanValue(view.descending));
    return value;
}

Workspace readSpace(const JsonObject& object) {
    Workspace space;
    space.name=object.GetNamedString(L"name").c_str();
    space.dual=object.GetNamedBoolean(L"dual");
    space.split=std::clamp(int(object.GetNamedNumber(L"split")),35,65);
    for (int i=0;i<2;++i) {
        for (auto record:object.GetNamedArray(i?L"right":L"left")) {
            const auto t=record.GetObject();
            Tab saved(t.GetNamedString(L"path").c_str());
            saved.filter=t.GetNamedString(L"filter").c_str();
            readView(t,saved);
            saved.viewLoaded=true;
            saved.normalSort=std::clamp(int(t.GetNamedNumber(L"normalSort",0)),0,3);
            saved.normalDescending=t.GetNamedBoolean(L"normalDescending",false);
            space.tabs[i].push_back(std::move(saved));
        }
        if (space.tabs[i].empty()) throw winrt::hresult_invalid_argument();
        space.index[i]=std::clamp(int(object.GetNamedNumber(i?L"rightIndex":L"leftIndex")),0,int(space.tabs[i].size())-1);
    }
    return space;
}

JsonObject writeSpace(const Workspace& space) {
    JsonObject object;
    object.SetNamedValue(L"name",JsonValue::CreateStringValue(space.name));
    object.SetNamedValue(L"dual",JsonValue::CreateBooleanValue(space.dual));
    object.SetNamedValue(L"split",JsonValue::CreateNumberValue(space.split));
    for (int i=0;i<2;++i) {
        JsonArray tabs;
        for (const auto& tab:space.tabs[i]) {
            auto t=writeView(tab);
            t.SetNamedValue(L"path",JsonValue::CreateStringValue(tab.path.c_str()));
            t.SetNamedValue(L"filter",JsonValue::CreateStringValue(tab.filter));
            if (tab.downloads) {
                t.SetNamedValue(L"normalSort",JsonValue::CreateNumberValue(tab.normalSort));
                t.SetNamedValue(L"normalDescending",JsonValue::CreateBooleanValue(tab.normalDescending));
            }
            tabs.Append(t);
        }
        object.SetNamedValue(i?L"right":L"left",tabs);
        object.SetNamedValue(i?L"rightIndex":L"leftIndex",JsonValue::CreateNumberValue(space.index[i]));
    }
    return object;
}

void readLists(const JsonObject& config,Window& window) {
    vector<Path> pins;
    vector<Workspace> spaces;
    for (auto pin:config.GetNamedArray(L"pins")) pins.emplace_back(pin.GetString().c_str());
    for (auto item:config.GetNamedArray(L"workspaces")) {
        const auto object=item.GetObject();
        spaces.push_back(readSpace(object));
    }
    window.views.clear();
    if (config.HasKey(L"views")) {
        for (const auto& pair:config.GetNamedObject(L"views"))
            readView(pair.Value().GetObject(),window.views[Path(pair.Key().c_str())]);
    }
    window.pins=std::move(pins);
    window.spaces=std::move(spaces);
    TagMap tags;
    if (config.HasKey(L"tags")) {
        for (const auto& item:config.GetNamedObject(L"tags")) {
            const int mask=int(item.Value().GetNumber());
            if (mask>0 && mask<(1<<allTags)) tags.emplace(item.Key().c_str(),unsigned(mask));
        }
    }
    if (window.tags!=tags) {
        window.tags=std::move(tags);
        if (window.tool==Tool::Tags) window.beginReport(window.tab().path);
    }
}

JsonObject readConfig(const Path& file) {
    std::ifstream input(file,std::ios::binary);
    if (!input && errno==ENOENT) return nullptr;
    if (!input) throw winrt::hresult_error(E_FAIL);
    const std::string bytes{std::istreambuf_iterator<char>(input),{}};
    return JsonObject::Parse(winrt::to_hstring(bytes));
}

void mergeItem(JsonObject& latest,const JsonArray& source,std::wstring_view key,const wstring& name) {
    const auto target=latest.GetNamedArray(key);
    const auto matches=[&](const auto& item) {
        if (key==L"pins") return item.GetString()==name;
        return item.GetObject().GetNamedString(L"name")==name;
    };
    const auto updated=std::find_if(source.begin(),source.end(),matches);
    for (uint32_t i=0;i<target.Size();++i) {
        if (!matches(target.GetAt(i))) continue;
        if (updated==source.end()) return target.RemoveAt(i);
        return target.SetAt(i,*updated);
    }
    if (updated!=source.end()) target.Append(*updated);
}
}

void Window::initializeData(const Path& profile) {
    data=profile/L".panescout";
    if (!CreateDirectoryW(data.c_str(),nullptr)) {
        if (GetLastError()!=ERROR_ALREADY_EXISTS) showError(nullptr,tr(Text::SettingsWrite)+data.wstring());
        return;
    }

    wchar_t exe[32768];
    GetModuleFileNameW(nullptr,exe,ARRAYSIZE(exe));
    const auto legacy=Path(exe).parent_path()/L"Data";
    const auto local=[](const Path& path) {
        const auto flags=GetFileAttributesW(path.c_str());
        return flags!=INVALID_FILE_ATTRIBUTES && !(flags&FILE_ATTRIBUTE_REPARSE_POINT);
    };
    if (!local(legacy)) return;
    namespace fs=std::filesystem;
    const auto copy=[&](const Path& relative) {
        const auto target=data/relative;
        fs::create_directories(target.parent_path());
        fs::copy_file(legacy/relative,target,fs::copy_options::skip_existing);
    };
    try {
        const auto settings=legacy/L"settings.json";
        if (local(settings)) {
            const auto config=readConfig(settings);
            if (config && config.HasKey(L"pins") && config.HasKey(L"workspaces"))
                copy(L"settings.json");
        }
        if (local(legacy/L"FolderSize") && local(legacy/L"FolderSize"/L"totals.bin"))
            copy(Path(L"FolderSize")/L"totals.bin");
        for (const Path dir:{L"Recovery",L"Index"}) {
            if (!local(legacy/dir)) continue;
            for (const auto& entry:fs::directory_iterator(legacy/dir)) {
                const auto& path=entry.path();
                const auto name=path.stem().wstring();
                if (dir==L"Index" && (path.extension()!=L".mfi" || name.empty() ||
                    name.find_first_not_of(L"0123456789")!=wstring::npos)) continue;
                GUID guid;
                if (dir==L"Recovery" && (path.extension()!=L".tsv" || FAILED(IIDFromString(name.c_str(),&guid)))) continue;
                if (local(path) && entry.is_regular_file()) copy(dir/path.filename());
            }
        }
    } catch (const fs::filesystem_error& error) {
        showError(nullptr,tr(Text::MigrationError)+legacy.wstring()+L"\n"+errorText(error.code().value()));
    } catch (const winrt::hresult_error&) {
        showError(nullptr,tr(Text::MigrationError)+legacy.wstring());
    }
}

void Window::loadSettings(bool listsOnly) {
    const auto file=data/L"settings.json";
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(file.c_str(),GetFileExInfoStandard,&info) && GetLastError()==ERROR_FILE_NOT_FOUND) return;
    if (listsOnly && CompareFileTime(&settingsModified,&info.ftLastWriteTime)==0) return;
    try {
        const auto config=readConfig(file);
        if (!config) return;
        readLists(config,*this);
        if (config.HasKey(L"appearance")) {
            const auto style=config.GetNamedObject(L"appearance");
            const auto values=style.GetNamedArray(L"transparency");
            if (values.Size()==transparency.size()) {
                for (int i=0;i<3;++i) transparency[i]=std::clamp(int(values.GetNumberAt(i)),0,100);
            }
            const Path image(style.GetNamedString(L"wallpaper").c_str());
            if (image!=wallpaperFile && !setWallpaper(image)) setWallpaper({});
            backdropLayout={};
        }
        settingsModified=info.ftLastWriteTime;
        if (listsOnly) {
            hits.clear();
            RedrawWindow(hwnd,nullptr,nullptr,RDW_INVALIDATE|RDW_UPDATENOW|RDW_ALLCHILDREN);
            return;
        }
        loadLanguage(config.GetNamedString(L"language",L"system").c_str());
        sizeMode=SizeMode(std::clamp(int(config.GetNamedNumber(L"folderSizes",0)),0,4));
        sizeHdd=config.GetNamedBoolean(L"sizeHdd",false);
        sizeNetwork=config.GetNamedBoolean(L"sizeNetwork",false);
        hidden=config.GetNamedBoolean(L"hidden");
        extensions=config.GetNamedBoolean(L"extensions");
        compact=config.GetNamedBoolean(L"compact");
    } catch (const winrt::hresult_error&) {
        configError=tr(Text::SettingsRead)+file.wstring();
    }
}

void Window::saveView() {
    if (tab().searching()) return;
    const auto& current=tab();
    views[current.path]=current;
    pendingViews[current.path]=current;
    if (!SetTimer(hwnd,73,300,nullptr)) flushViews();
}

void Window::flushViews() {
    if (!pendingViews.empty()) saveSettings(L"views");
}

void Window::saveSettings(std::wstring_view key,const wstring& name) {
    KillTimer(hwnd,73);
    if (!configError.empty()) return;
    const auto file=data/L"settings.json";
    const auto write=[&] {
        winrt::handle mutex(CreateMutexW(nullptr,FALSE,L"Local\\PaneScout.Settings"));
        const auto wait=WaitForSingleObject(mutex.get(),2000);
        if (wait!=WAIT_OBJECT_0 && wait!=WAIT_ABANDONED) return false;
        const auto unlock=[](HANDLE handle){ReleaseMutex(handle);};
        const std::unique_ptr<void,decltype(unlock)> owner(mutex.get(),unlock);
        CreateDirectoryW(data.c_str(),nullptr);
        WIN32_FILE_ATTRIBUTE_DATA info{};
        const bool changed=GetFileAttributesExW(file.c_str(),GetFileExInfoStandard,&info) &&
            CompareFileTime(&settingsModified,&info.ftLastWriteTime)!=0;
        try {
            auto config=readConfig(file);
            const bool fresh=!config;
            if (fresh) config=JsonObject();
            if (fresh || key==L"language")
                config.SetNamedValue(L"language",JsonValue::CreateStringValue(languageCodes[int(preference())]));
            if (fresh || key==L"folderSizes")
                config.SetNamedValue(L"folderSizes",JsonValue::CreateNumberValue(int(sizeMode)));
            const auto flag=[&](std::wstring_view field,bool value) {
                if (fresh || key==field) config.SetNamedValue(field,JsonValue::CreateBooleanValue(value));
            };
            flag(L"sizeHdd",sizeHdd);
            flag(L"sizeNetwork",sizeNetwork);
            flag(L"hidden",hidden);
            flag(L"extensions",extensions);
            flag(L"compact",compact);
            if (fresh || key==L"appearance") {
                JsonObject style;
                JsonArray values;
                for (const int value:transparency) values.Append(JsonValue::CreateNumberValue(value));
                style.SetNamedValue(L"transparency",values);
                style.SetNamedValue(L"wallpaper",JsonValue::CreateStringValue(wallpaperFile.c_str()));
                config.SetNamedValue(L"appearance",style);
            }
            if (!pendingViews.empty()) {
                auto folders=config.GetNamedObject(L"views",JsonObject());
                for (const auto& [path,view]:pendingViews) folders.SetNamedValue(path.c_str(),writeView(view));
                config.SetNamedValue(L"views",folders);
            }
            if (fresh || key==L"tags") {
                JsonObject colors;
                for (const auto& [path,mask]:tags) colors.SetNamedValue(path.c_str(),JsonValue::CreateNumberValue(mask));
                config.SetNamedValue(L"tags",colors);
            }
            if (fresh || key==L"pins") {
                JsonArray favorites;
                for (const auto& path:pins) favorites.Append(JsonValue::CreateStringValue(path.c_str()));
                if (fresh || name.empty()) config.SetNamedValue(L"pins",favorites);
                if (!fresh && !name.empty()) mergeItem(config,favorites,key,name);
            }
            if (fresh || key==L"workspaces") {
                JsonArray list;
                for (const auto& space:spaces) list.Append(writeSpace(space));
                if (fresh) config.SetNamedValue(L"workspaces",list);
                if (!fresh) mergeItem(config,list,key,name);
            }
            if (changed) readLists(config,*this);
            const auto tmp=data/L"settings.tmp";
            std::ofstream output(tmp,std::ios::binary);
            output<<winrt::to_string(config.Stringify());
            output.close();
            if (!output || !MoveFileExW(tmp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
                return false;
            if (!changed && GetFileAttributesExW(file.c_str(),GetFileExInfoStandard,&info))
                settingsModified=info.ftLastWriteTime;
            pendingViews.clear();
            return true;
        } catch (const winrt::hresult_error&) {
            return false;
        }
    };
    if (!write()) showError(hwnd,tr(Text::SettingsWrite)+data.wstring());
    if (key!=L"views") InvalidateRect(hwnd,nullptr,FALSE);
}

Workspace Window::captureSpace() const {
    Workspace space;
    space.dual=dual;
    space.split=split;
    for (int i=0;i<2;++i) {
        space.index[i]=panes[i].index;
        for (const auto& t:panes[i].tabs) {
            Tab saved(t.path);
            static_cast<FolderView&>(saved)=t;
            saved.viewLoaded=true;
            saved.filter=t.filter;
            saved.sort=t.sort==4?0:t.sort;
            saved.descending=t.descending;
            saved.normalSort=t.normalSort;
            saved.normalDescending=t.normalDescending;
            space.tabs[i].push_back(std::move(saved));
        }
    }
    return space;
}

bool Window::saveSession() const {
    auto session=writeSpace(captureSpace());
    session.SetNamedValue(L"computer",JsonValue::CreateBooleanValue(tool==Tool::Computer));
    session.SetNamedValue(L"active",JsonValue::CreateNumberValue(active));
    std::ofstream stream(data/L"Updates"/L"session.json",std::ios::binary);
    stream<<winrt::to_string(session.Stringify());
    stream.close();
    return bool(stream);
}

bool Window::restoreSession() {
    const auto path=data/L"Updates"/L"session.json";
    try {
        const auto session=readConfig(path);
        if (!session) return false;
        auto space=readSpace(session);
        const auto computer=session.GetNamedBoolean(L"computer");
        active=space.dual && session.GetNamedNumber(L"active")==1?1:0;
        dual=space.dual;
        split=space.split;
        for (int i=0;i<2;++i) {
            panes[i].tabs=std::move(space.tabs[i]);
            panes[i].index=space.index[i];
        }
        return !computer;
    } catch (const winrt::hresult_error&) {
        return false;
    }
}

void Window::workspace(Command action,int index) {
    if (action==LoadSpace) {
        const auto& space=spaces[index];
        dual=space.dual;
        split=space.split;
        for (int i=0;i<2;++i) {
            panes[i].stop();
            panes[i].tabs=space.tabs[i];
            panes[i].index=space.index[i];
            KillTimer(hwnd,10+i);
        }
        active=0;
        layout();
        for (int i=0;i<=int(dual);++i) start(i);
        focus(0);
        return;
    }
    if (action==RemoveSpace) {
        const auto name=spaces[index].name;
        spaces.erase(spaces.begin()+index);
        scroll=0;
        return saveSettings(L"workspaces",name);
    }
    if (action==SaveSpace) {
        auto space=captureSpace();
        space.name=prompt(hwnd,tr(Text::SaveWorkspace),tab().path.filename().wstring());
        if (space.name.empty()) return;
        const auto same=std::find_if(spaces.begin(),spaces.end(),[&](auto& item){return item.name==space.name;});
        if (same!=spaces.end() && MessageBoxW(hwnd,tr(Text::UpdateWorkspace),space.name.c_str(),MB_YESNO)!=IDYES) return;
        auto& target=same==spaces.end()?spaces.emplace_back():*same;
        target=std::move(space);
        saveSettings(L"workspaces",target.name);
    }
}
