#pragma once
#include "directory.h"
#include <functional>

inline bool isRemote(const Path& path) {
    return path.native().starts_with(L"remote:\\");
}

inline Path remoteRoot(const Path& path) {
    return path.native().substr(0,path.native().find(L'\\',8));
}

enum class Protocol { Ftp, Ftps, Sftp, WebDav, S3 };
struct RemoteProfile {
    Protocol protocol{};
    wstring name,url,user,secret,key,region,hostKey;
    Bytes revision=0;
    void save() const;
    static RemoteProfile load(const Path& path);
    static vector<wstring> names();
    static void remove(const wstring& name);
};

struct RemoteError {
    wstring message;
};
struct RemoteEntry : Entry {
    std::string etag;
};
struct Transfer;
struct Job;
inline CLIPFORMAT remoteFormat() {
    static const auto format=CLIPFORMAT(RegisterClipboardFormatW(L"Wclar.RemotePaths"));
    return format;
}
HGLOBAL selectionData(const vector<Path>& sources,bool text);
class Remote {
    RemoteProfile profile;
    Path root;
    std::shared_ptr<void> handle;
    std::function<bool()> proceed;
    bool interactive;
    std::string base;
    std::string location(const Path& path) const;
    std::string request(const std::string& url,const char* method,vector<std::string> headers={},
                        const std::string& body={},HANDLE file=nullptr,Bytes length=0,Transfer* progress=nullptr,bool* equal=nullptr);
    void change(const Path& path,const char* operation,const Path& target={});
    void listBucket(const std::string& prefix,bool recursive,const std::function<void(RemoteEntry)>& add);
    void renameObjects(const std::string& source,const std::string& destination,bool folder,const std::string& etag);
public:
    Remote(const Path& path,std::function<bool()> running,bool ask=false);
    Bytes revision() const {return profile.revision;}
    vector<RemoteEntry> list(const Path& path);
    void fetch(const Path& path,HANDLE output,Transfer* progress=nullptr);
    bool matches(const Path& path,HANDLE input,Bytes length);
    void put(const Path& path,HANDLE input,Bytes length,Transfer& progress,const RemoteEntry* previous=nullptr);
    void mkdir(const Path& path);
    void erase(const Path& path,bool folder);
    void rename(const Path& path,const Path& target,bool folder,const std::string& etag={});
};

void remoteDirectory(HWND hwnd,int side,const std::shared_ptr<Scan>& scan,const Path& path,unsigned hidden,int sort,bool descending);
void remoteTransfer(const Job& job,Transfer& transfer);
