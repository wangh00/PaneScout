#include "ui/shell_menu.h"
#include <unordered_set>

vector<Archiver> installedArchivers() {
    struct Tool {
        LPCWSTR name,folder,program,extension,registry,value;
    };
    static constexpr Tool tools[]{
        {L"WinRAR",L"WinRAR",L"WinRAR.exe",L".rar",L"SOFTWARE\\WinRAR",L"exe64"},
        {L"7-Zip",L"7-Zip",L"7zG.exe",L".7z",L"SOFTWARE\\7-Zip",L"Path"},
        {L"Bandizip",L"Bandizip",L"Bandizip.exe",L".7z",L"SOFTWARE\\Bandizip",L"ProgramPath"}
    };
    static const Path roots[]{knownFolder(FOLDERID_ProgramFiles),knownFolder(FOLDERID_ProgramFilesX86),
                              knownFolder(FOLDERID_LocalAppData)/L"Programs"};
    static vector<Archiver> result;
    static ULONGLONG expires=0;
    const auto now=GetTickCount64();
    if (now<expires) return result;
    result.clear();
    for (const auto& tool:tools) {
        const auto key=wstring(L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\")+tool.program;
        const auto locate=[&]() -> Path {
            const auto exists=[&](const Path& path) {
                if (!path.is_absolute() || _wcsicmp(path.filename().c_str(),tool.program)) return false;
                const auto attributes=GetFileAttributesW(path.c_str());
                return attributes!=INVALID_FILE_ATTRIBUTES && !(attributes&FILE_ATTRIBUTE_DIRECTORY);
            };
            for (const auto hive:{HKEY_CURRENT_USER,HKEY_LOCAL_MACHINE}) {
                for (const bool appPath:{true,false}) {
                    WCHAR value[1024];
                    DWORD size=sizeof(value);
                    if (RegGetValueW(hive,appPath?key.c_str():tool.registry,appPath?nullptr:tool.value,
                                     RRF_RT_REG_SZ|RRF_RT_REG_EXPAND_SZ,nullptr,value,&size)!=ERROR_SUCCESS) continue;
                    PathUnquoteSpacesW(value);
                    Path path=value;
                    if (!appPath && !path.has_extension()) path/=tool.program;
                    if (exists(path)) return path;
                }
            }
            for (const auto& root:roots) {
                const auto path=root/tool.folder/tool.program;
                if (exists(path)) return path;
            }
            return {};
        };
        const auto program=locate();
        if (!program.empty()) result.push_back({program,tool.name,tool.extension});
    }
    expires=now+30000;
    return result;
}

Path duplicateArchiveName(const vector<Path>& paths) {
    if (paths.size()<2) return {};
    std::unordered_set<wstring> names;
    for (const auto& path:paths)
        if (!names.insert(lower(path.filename().native())).second) return path;
    return {};
}

void compressWith(Window& owner,const Archiver& app,int option,const vector<Path>& paths,const wstring& stem) {
    if (!duplicateArchiveName(paths).empty()) return showError(owner.hwnd,tr(Text::ZipDuplicates));
    const std::wstring_view name=app.name;
    const bool dialog=option==0;
    const auto parent=paths.front().parent_path();
    auto args=L"\""+app.program.native()+L"\" ";
    const bool rarDialog=name==L"WinRAR" && dialog;
    if (rarDialog) args+=L"a -ep1 -scul -r0 -iext -- .";
    if (!rarDialog) {
        const auto extension=option==2?L".zip":app.extension;
        auto target=parent/(stem+extension);
        // “添加”命令会更新已有压缩包。快速压缩只使用未占用的文件名。
        for (unsigned n=2;GetFileAttributesW(target.c_str())!=INVALID_FILE_ATTRIBUTES;++n)
            target=parent/(stem+L" ("+to_wstring(n)+L")"+extension);
        const auto error=GetLastError();
        if (error!=ERROR_FILE_NOT_FOUND) return showError(owner.hwnd,errorText(error));
        if (name==L"WinRAR") args+=option==2?L"a -ep1 -afzip ":L"a -ep1 -afrar ";
        if (name==L"7-Zip") args+=dialog?L"a -ad -- ":L"a -- ";
        if (name==L"Bandizip") args+=dialog?L"cd ":L"a ";
        args+=L"\""+target.native()+L"\"";
    }
    for (const auto& path:paths) args+=L" \""+path.native()+L"\"";
    if (args.size()>=32767) return showError(owner.hwnd,tr(Text::ZipLongNames));
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION info{};
    if (!CreateProcessW(app.program.c_str(),args.data(),nullptr,nullptr,FALSE,0,nullptr,
                        parent.c_str(),&startup,&info)) return showError(owner.hwnd,errorText(GetLastError()));
    CloseHandle(info.hThread);
    CloseHandle(info.hProcess);
}
