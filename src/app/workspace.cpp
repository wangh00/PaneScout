#include "ui/window.h"
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Json.h>
#include <fstream>

using namespace winrt::Windows::Data::Json;

void Window::loadSettings() {
    wchar_t exe[32768];
    GetModuleFileNameW(nullptr,exe,ARRAYSIZE(exe));
    data=Path(exe).parent_path()/L"Data";
    const auto file=data/L"settings.json";
    std::ifstream input(file,std::ios::binary);
    if (!input) return;
    const std::string bytes{std::istreambuf_iterator<char>(input),{}};
    try {
        const auto config=JsonObject::Parse(winrt::to_hstring(bytes));
        loadLanguage(config.GetNamedString(L"language",L"system").c_str());
        sizeMode=SizeMode(std::clamp(int(config.GetNamedNumber(L"folderSizes",0)),0,4));
        sizeHdd=config.GetNamedBoolean(L"sizeHdd",false);
        sizeNetwork=config.GetNamedBoolean(L"sizeNetwork",false);
        hidden=config.GetNamedBoolean(L"hidden");
        extensions=config.GetNamedBoolean(L"extensions");
        compact=config.GetNamedBoolean(L"compact");
        for (auto pin:config.GetNamedArray(L"pins")) pins.emplace_back(pin.GetString().c_str());
        for (auto item:config.GetNamedArray(L"workspaces")) {
            const auto object=item.GetObject();
            Workspace space;
            space.name=object.GetNamedString(L"name").c_str();
            space.dual=object.GetNamedBoolean(L"dual");
            space.split=std::clamp(int(object.GetNamedNumber(L"split")),35,65);
            for (int i=0;i<2;++i) {
                for (auto record:object.GetNamedArray(i?L"right":L"left")) {
                    const auto t=record.GetObject();
                    Tab saved(t.GetNamedString(L"path").c_str());
                    saved.filter=t.GetNamedString(L"filter").c_str();
                    saved.sort=std::clamp(int(t.GetNamedNumber(L"sort")),0,3);
                    saved.descending=t.GetNamedBoolean(L"descending");
                    space.tabs[i].push_back(std::move(saved));
                }
                if (space.tabs[i].empty()) throw winrt::hresult_invalid_argument();
                space.index[i]=std::clamp(int(object.GetNamedNumber(i?L"rightIndex":L"leftIndex")),0,int(space.tabs[i].size())-1);
            }
            spaces.push_back(std::move(space));
        }
    } catch (const winrt::hresult_error&) {
        configError=tr(Text::SettingsRead)+file.wstring();
    }
}

void Window::saveSettings() {
    if (!configError.empty()) return;
    JsonObject config;
    config.SetNamedValue(L"language",JsonValue::CreateStringValue(languageCodes[int(preference())]));
    config.SetNamedValue(L"folderSizes",JsonValue::CreateNumberValue(int(sizeMode)));
    config.SetNamedValue(L"sizeHdd",JsonValue::CreateBooleanValue(sizeHdd));
    config.SetNamedValue(L"sizeNetwork",JsonValue::CreateBooleanValue(sizeNetwork));
    config.SetNamedValue(L"hidden",JsonValue::CreateBooleanValue(hidden));
    config.SetNamedValue(L"extensions",JsonValue::CreateBooleanValue(extensions));
    config.SetNamedValue(L"compact",JsonValue::CreateBooleanValue(compact));
    JsonArray favorites;
    for (const auto& path:pins) favorites.Append(JsonValue::CreateStringValue(path.c_str()));
    config.SetNamedValue(L"pins",favorites);
    JsonArray list;
    for (const auto& space:spaces) {
        JsonObject object;
        object.SetNamedValue(L"name",JsonValue::CreateStringValue(space.name));
        object.SetNamedValue(L"dual",JsonValue::CreateBooleanValue(space.dual));
        object.SetNamedValue(L"split",JsonValue::CreateNumberValue(space.split));
        for (int i=0;i<2;++i) {
            JsonArray tabs;
            for (const auto& tab:space.tabs[i]) {
                JsonObject t;
                t.SetNamedValue(L"path",JsonValue::CreateStringValue(tab.path.c_str()));
                t.SetNamedValue(L"filter",JsonValue::CreateStringValue(tab.filter));
                t.SetNamedValue(L"sort",JsonValue::CreateNumberValue(tab.sort));
                t.SetNamedValue(L"descending",JsonValue::CreateBooleanValue(tab.descending));
                tabs.Append(t);
            }
            object.SetNamedValue(i?L"right":L"left",tabs);
            object.SetNamedValue(i?L"rightIndex":L"leftIndex",JsonValue::CreateNumberValue(space.index[i]));
        }
        list.Append(object);
    }
    config.SetNamedValue(L"workspaces",list);
    CreateDirectoryW(data.c_str(),nullptr);
    const auto tmp=data/L"settings.tmp";
    std::ofstream output(tmp,std::ios::binary);
    output<<winrt::to_string(config.Stringify());
    output.close();
    if (!output || !MoveFileExW(tmp.c_str(),(data/L"settings.json").c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))
        showError(hwnd,tr(Text::SettingsWrite)+data.wstring());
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
        spaces.erase(spaces.begin()+index);
        scroll=0;
    }
    if (action==SaveSpace) {
        Workspace space;
        space.name=prompt(hwnd,tr(Text::SaveWorkspace),tab().path.filename().wstring());
        if (space.name.empty()) return;
        space.dual=dual;
        space.split=split;
        for (int i=0;i<2;++i) {
            space.index[i]=panes[i].index;
            for (const auto& t:panes[i].tabs) {
                Tab saved(t.path);
                saved.filter=t.filter;
                saved.sort=t.sort==4?0:t.sort;
                saved.descending=t.descending;
                space.tabs[i].push_back(std::move(saved));
            }
        }
        const auto same=std::find_if(spaces.begin(),spaces.end(),[&](auto& item){return item.name==space.name;});
        if (same!=spaces.end() && MessageBoxW(hwnd,tr(Text::UpdateWorkspace),space.name.c_str(),MB_YESNO)!=IDYES) return;
        auto& target=same==spaces.end()?spaces.emplace_back():*same;
        target=std::move(space);
    }
    saveSettings();
    InvalidateRect(hwnd,nullptr,FALSE);
}
