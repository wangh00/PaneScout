#include "remote.h"
#include "ui/window.h"
#include <curl/curl.h>
#include <wincred.h>
#include <wincrypt.h>
#include <winrt/Windows.Data.Json.h>
#include <xmllite.h>
#include <sstream>
#include <ctime>

namespace {
using namespace winrt::Windows::Data::Json;
constexpr wchar_t credentialPrefix[]=L"Wclar.Remote/";
using std::string;

wstring wide(std::string_view text) {
    const auto length=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,text.data(),int(text.size()),nullptr,0);
    if (!length && !text.empty()) throw RemoteError{errorText(ERROR_NO_UNICODE_TRANSLATION)};
    wstring value(length,0);
    MultiByteToWideChar(CP_UTF8,0,text.data(),int(text.size()),value.data(),length);
    return value;
}

string encode(std::string_view value,bool path=false) {
    constexpr char digits[]="0123456789ABCDEF";
    string result;
    for (const unsigned char c:value) {
        if ((c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') ||
            c=='-' || c=='_' || c=='.' || c=='~' || (path && c=='/')) {
            result+=char(c);
            continue;
        }
        result+='%';
        result+=digits[c>>4];
        result+=digits[c&15];
    }
    return result;
}

string decode(const string& text) {
    int size;
    const std::unique_ptr<char,decltype(&curl_free)> value(curl_easy_unescape(nullptr,text.c_str(),int(text.size()),&size),curl_free);
    return string(value.get(),size);
}

string urlPath(const string& url) {
    const auto pos=url.find('/',url.find("://")+3);
    return pos==string::npos?"/":url.substr(pos);
}

Microsoft::WRL::ComPtr<IXmlReader> xmlReader(const string& data) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IStream> input;
    input.Attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(data.data()),UINT(data.size())));
    ComPtr<IXmlReader> reader;
    if (FAILED(CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(reader.GetAddressOf()),nullptr)) ||
        FAILED(reader->SetInput(input.Get()))) throw RemoteError{errorText(ERROR_INVALID_DATA)};
    return reader;
}

void checkDavStatus(LPCWSTR value,const wstring& href) {
    int code;
    if (swscanf_s(value,L"HTTP/%*s %d",&code)!=1) throw RemoteError{errorText(ERROR_INVALID_DATA)};
    if (code<200 || code>=300) throw RemoteError{wstring(value)+L"\n"+href};
}

void checkMultiStatus(const string& data) {
    const auto reader=xmlReader(data);
    XmlNodeType type;
    HRESULT status;
    wstring field,href;
    bool checked=false;
    while ((status=reader->Read(&type))==S_OK) {
        LPCWSTR value;
        if (type==XmlNodeType_Element) {
            reader->GetLocalName(&value,nullptr);
            field=value;
            if (field==L"response") checked=false;
        }
        if (type==XmlNodeType_Text || type==XmlNodeType_CDATA) {
            reader->GetValue(&value,nullptr);
            if (field==L"href") href=value;
            if (field==L"status") {
                checkDavStatus(value,href);
                checked=true;
            }
        }
        if (type==XmlNodeType_EndElement) {
            reader->GetLocalName(&value,nullptr);
            if (!wcscmp(value,L"response") && !checked) throw RemoteError{errorText(ERROR_INVALID_DATA)};
            field.clear();
        }
    }
    if (FAILED(status) || !checked) throw RemoteError{errorText(ERROR_INVALID_DATA)};
}

struct Exchange {
    const std::function<bool()>& running;
    RemoteProfile& profile;
    bool interactive;
    HANDLE file;
    bool upload;
    Transfer* progress;
    bool* equal;
    string data;
    wstring error;
    bool trust=false;
    Bytes start=0;

    static int verify(void* opaque,int,const char* key,size_t length) {
        auto& self=*static_cast<Exchange*>(opaque);
        BYTE hash[32];
        DWORD size=sizeof(hash);
        if (!CryptHashCertificate2(L"SHA256",0,nullptr,reinterpret_cast<const BYTE*>(key),DWORD(length),hash,&size))
            return CURLKHMATCH_MISMATCH;
        wchar_t base64[48];
        DWORD chars=std::size(base64);
        if (!CryptBinaryToStringW(hash,size,CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF,base64,&chars)) return CURLKHMATCH_MISMATCH;
        const auto fingerprint=L"SHA256:"+wstring(base64,wcscspn(base64,L"="));
        if (self.profile.hostKey==fingerprint) return CURLKHMATCH_OK;
        self.error=tr(Text::RemoteHostKey);
        if (!self.interactive || !self.profile.hostKey.empty() || !self.running()) return CURLKHMATCH_MISMATCH;
        const auto question=self.profile.url+L"\n\n"+fingerprint+L"\n\n"+tr(Text::TrustHost);
        if (MessageBoxW(nullptr,question.c_str(),tr(Text::RemoteConnections),MB_YESNO|MB_DEFBUTTON2|MB_ICONQUESTION)!=IDYES)
            return CURLKHMATCH_MISMATCH;
        self.profile.hostKey=fingerprint;
        self.error.clear();
        self.trust=true;
        return CURLKHMATCH_OK;
    }

    static size_t receive(char* data,size_t size,size_t count,void* opaque) {
        auto& self=*static_cast<Exchange*>(opaque);
        const auto length=size*count;
        if (self.equal) {
            BYTE buffer[CURL_MAX_WRITE_SIZE];
            DWORD read;
            if (!ReadFile(self.file,buffer,DWORD(length),&read,nullptr) || read!=length) return CURL_WRITEFUNC_ERROR;
            if (memcmp(buffer,data,length)) *self.equal=false;
            return length;
        }
        if (self.file && !self.upload) {
            DWORD written;
            if (WriteFile(self.file,data,DWORD(length),&written,nullptr)) return written;
            self.error=errorText(GetLastError());
            return CURL_WRITEFUNC_ERROR;
        }
        if (self.data.size()+length>64*1024*1024) return CURL_WRITEFUNC_ERROR;
        self.data.append(data,length);
        return length;
    }

    static size_t send(char* data,size_t size,size_t count,void* opaque) {
        auto& self=*static_cast<Exchange*>(opaque);
        if (!self.file) return 0;
        DWORD read;
        if (ReadFile(self.file,data,DWORD(size*count),&read,nullptr)) return read;
        self.error=errorText(GetLastError());
        return CURL_READFUNC_ABORT;
    }

    static int tick(void* opaque,curl_off_t,curl_off_t downloaded,curl_off_t,curl_off_t uploaded) {
        auto& self=*static_cast<Exchange*>(opaque);
        if (self.progress && !self.progress->progress(self.start+std::max(downloaded,uploaded))) return 1;
        return !self.running();
    }
};
}

vector<wstring> RemoteProfile::names() {
    DWORD count;
    PCREDENTIALW* entries;
    if (!CredEnumerateW((wstring(credentialPrefix)+L"*").c_str(),0,&count,&entries)) {
        const auto code=GetLastError();
        if (code==ERROR_NOT_FOUND) return {};
        throw RemoteError{errorText(code)};
    }
    vector<wstring> names;
    for (DWORD i=0;i<count;++i)
        if (entries[i]->Type==CRED_TYPE_GENERIC) names.emplace_back(entries[i]->TargetName+std::size(credentialPrefix)-1);
    CredFree(entries);
    std::sort(names.begin(),names.end());
    return names;
}

void RemoteProfile::remove(const wstring& name) {
    if (!CredDeleteW((credentialPrefix+name).c_str(),CRED_TYPE_GENERIC,0)) throw RemoteError{errorText(GetLastError())};
}

void RemoteProfile::save() const {
    JsonObject settings;
    settings.SetNamedValue(L"protocol",JsonValue::CreateNumberValue(int(protocol)));
    settings.SetNamedValue(L"url",JsonValue::CreateStringValue(url));
    settings.SetNamedValue(L"secret",JsonValue::CreateStringValue(secret));
    settings.SetNamedValue(L"key",JsonValue::CreateStringValue(key));
    settings.SetNamedValue(L"region",JsonValue::CreateStringValue(region));
    settings.SetNamedValue(L"pin",JsonValue::CreateStringValue(hostKey));
    auto bytes=winrt::to_string(settings.Stringify());
    auto target=credentialPrefix+name;
    CREDENTIALW credential{};
    credential.Type=CRED_TYPE_GENERIC;
    credential.TargetName=target.data();
    credential.UserName=const_cast<LPWSTR>(user.c_str());
    credential.CredentialBlobSize=DWORD(bytes.size());
    credential.CredentialBlob=reinterpret_cast<BYTE*>(bytes.data());
    credential.Persist=CRED_PERSIST_LOCAL_MACHINE;
    if (!CredWriteW(&credential,0)) throw RemoteError{errorText(GetLastError())};
}

RemoteProfile RemoteProfile::load(const Path& path) {
    RemoteProfile profile;
    profile.name=remoteRoot(path).filename().native();
    PCREDENTIALW entry;
    if (!CredReadW((credentialPrefix+profile.name).c_str(),CRED_TYPE_GENERIC,0,&entry)) throw RemoteError{errorText(GetLastError())};
    std::unique_ptr<CREDENTIALW,decltype(&CredFree)> owner(entry,CredFree);
    profile.revision=(Bytes(entry->LastWritten.dwHighDateTime)<<32)|entry->LastWritten.dwLowDateTime;
    if (entry->UserName) profile.user=entry->UserName;
    try {
        const auto json=JsonObject::Parse(winrt::to_hstring(std::string_view(reinterpret_cast<char*>(entry->CredentialBlob),entry->CredentialBlobSize)));
        const auto protocol=json.GetNamedNumber(L"protocol");
        if (protocol<0 || protocol>4 || int(protocol)!=protocol) throw RemoteError{errorText(ERROR_INVALID_DATA)};
        profile.protocol=Protocol(int(protocol));
        profile.url=json.GetNamedString(L"url");
        profile.secret=json.GetNamedString(L"secret");
        profile.key=json.GetNamedString(L"key");
        profile.region=json.GetNamedString(L"region");
        profile.hostKey=json.GetNamedString(L"pin");
    } catch (const winrt::hresult_error&) {
        throw RemoteError{errorText(ERROR_INVALID_DATA)};
    }
    return profile;
}

Remote::Remote(const Path& path,std::function<bool()> running,bool ask)
    :profile(RemoteProfile::load(path)),root(remoteRoot(path)),handle(curl_easy_init(),curl_easy_cleanup),
     proceed(std::move(running)),interactive(ask),base(winrt::to_string(profile.url)) {
    if (!handle) throw RemoteError{errorText(ERROR_NOT_ENOUGH_MEMORY)};
}

string Remote::location(const Path& path) const {
    const auto relative=path.lexically_relative(root);
    if (relative==L".") return base;
    return base+"/"+encode(winrt::to_string(relative.generic_wstring()),true);
}

string Remote::request(const string& url,const char* method,vector<string> headers,const string& body,
                       HANDLE file,Bytes length,Transfer* progress,bool* equal) {
    if (!proceed()) throw RemoteError{tr(Text::Cancelled)};
    auto curl=handle.get();
    curl_easy_reset(curl);
    const auto protocol=profile.protocol;
    const bool web=protocol==Protocol::WebDav || protocol==Protocol::S3;
    const bool upload=!strcmp(method,"PUT");
    const bool quote=!strcmp(method,"QUOTE");
    Exchange exchange{proceed,profile,interactive,file,upload,progress,equal};
    if (progress) exchange.start=progress->bytes;
    char error[CURL_ERROR_SIZE]{};
    curl_easy_setopt(curl,CURLOPT_ERRORBUFFER,error);
    curl_easy_setopt(curl,CURLOPT_URL,url.c_str());
    curl_easy_setopt(curl,CURLOPT_PROTOCOLS_STR,web?"http,https":protocol==Protocol::Sftp?"sftp":"ftp,ftps");
    curl_easy_setopt(curl,CURLOPT_CONNECTTIMEOUT,20L);
    if (!progress) {
        curl_easy_setopt(curl,CURLOPT_LOW_SPEED_LIMIT,1L);
        curl_easy_setopt(curl,CURLOPT_LOW_SPEED_TIME,90L);
    }
    curl_easy_setopt(curl,CURLOPT_NOSIGNAL,1L);
    curl_easy_setopt(curl,CURLOPT_FAILONERROR,1L);
    curl_easy_setopt(curl,CURLOPT_XFERINFOFUNCTION,Exchange::tick);
    curl_easy_setopt(curl,CURLOPT_XFERINFODATA,&exchange);
    curl_easy_setopt(curl,CURLOPT_NOPROGRESS,0L);
    curl_easy_setopt(curl,CURLOPT_WRITEFUNCTION,Exchange::receive);
    curl_easy_setopt(curl,CURLOPT_WRITEDATA,&exchange);
    if (!profile.user.empty()) curl_easy_setopt(curl,CURLOPT_USERNAME,winrt::to_string(profile.user).c_str());
    curl_easy_setopt(curl,CURLOPT_PASSWORD,winrt::to_string(profile.secret).c_str());
    if (protocol==Protocol::Ftps) curl_easy_setopt(curl,CURLOPT_USE_SSL,long(CURLUSESSL_ALL));
    if (protocol==Protocol::Ftps && !profile.key.empty())
        curl_easy_setopt(curl,CURLOPT_CAINFO,winrt::to_string(profile.key).c_str());
    if (protocol==Protocol::Sftp) {
        curl_easy_setopt(curl,CURLOPT_SSH_HOSTKEYFUNCTION,Exchange::verify);
        curl_easy_setopt(curl,CURLOPT_SSH_HOSTKEYDATA,&exchange);
        curl_easy_setopt(curl,CURLOPT_SSH_AUTH_TYPES,profile.key.empty()?CURLSSH_AUTH_PASSWORD:CURLSSH_AUTH_PUBLICKEY);
        if (!profile.key.empty()) {
            curl_easy_setopt(curl,CURLOPT_SSH_PRIVATE_KEYFILE,winrt::to_string(profile.key).c_str());
            curl_easy_setopt(curl,CURLOPT_KEYPASSWD,winrt::to_string(profile.secret).c_str());
        }
    }
    if (protocol==Protocol::S3) {
        const auto signature="aws:amz:"+winrt::to_string(profile.region)+":s3";
        if (curl_easy_setopt(curl,CURLOPT_AWS_SIGV4,signature.c_str())!=CURLE_OK)
            throw RemoteError{errorText(ERROR_NOT_SUPPORTED)};
        headers.emplace_back("x-amz-content-sha256: UNSIGNED-PAYLOAD");
    }
    if (upload) {
        curl_easy_setopt(curl,CURLOPT_UPLOAD,1L);
        curl_easy_setopt(curl,CURLOPT_INFILESIZE_LARGE,curl_off_t(length));
        curl_easy_setopt(curl,CURLOPT_READFUNCTION,Exchange::send);
        curl_easy_setopt(curl,CURLOPT_READDATA,&exchange);
        if (web) headers.emplace_back("Expect:");
    }
    if (quote) curl_easy_setopt(curl,CURLOPT_NOBODY,1L);
    if (!body.empty()) curl_easy_setopt(curl,CURLOPT_POSTFIELDS,body.c_str());
    if (!upload && !quote && strcmp(method,"GET")) curl_easy_setopt(curl,CURLOPT_CUSTOMREQUEST,method);
    curl_slist* list=nullptr;
    for (auto& header:headers) list=curl_slist_append(list,header.c_str());
    const std::unique_ptr<curl_slist,decltype(&curl_slist_free_all)> cleanup(list,curl_slist_free_all);
    const auto commands=protocol==Protocol::Sftp?CURLOPT_QUOTE:CURLOPT_POSTQUOTE;
    if (list) curl_easy_setopt(curl,quote?commands:CURLOPT_HTTPHEADER,list);
    const auto status=curl_easy_perform(curl);
    long response=0;
    curl_easy_getinfo(curl,CURLINFO_RESPONSE_CODE,&response);
    if (!exchange.error.empty()) throw RemoteError{exchange.error};
    if (exchange.trust) {
        if (RemoteProfile::load(root).revision!=profile.revision) throw RemoteError{tr(Text::RemoteChanged)};
        profile.save();
    }
    if (!strcmp(method,"MLSD") && response>=500 && response<=504)
        return request(url,"GET");
    if (web && response==412) throw RemoteError{tr(Text::SyncChanged)};
    if (status!=CURLE_OK) {
        const auto message=wide(*error?error:curl_easy_strerror(status));
        throw RemoteError{message+L"\n"+wide(decode(urlPath(url)))};
    }
    if (web && (response<200 || response>=300)) throw RemoteError{L"HTTP "+to_wstring(response)};
    if (profile.protocol==Protocol::WebDav && response==207 && strcmp(method,"PROPFIND")) checkMultiStatus(exchange.data);
    return std::move(exchange.data);
}

namespace {
FILETIME timestamp(const wstring& value) {
    SYSTEMTIME time{};
    FILETIME result{};
    if (swscanf_s(value.c_str(),L"%4hu-%2hu-%2huT%2hu:%2hu:%2hu",&time.wYear,&time.wMonth,&time.wDay,
                  &time.wHour,&time.wMinute,&time.wSecond)==6 ||
        swscanf_s(value.c_str(),L"%4hu%2hu%2hu%2hu%2hu%2hu",&time.wYear,&time.wMonth,&time.wDay,
                  &time.wHour,&time.wMinute,&time.wSecond)==6) {
        SystemTimeToFileTime(&time,&result);
        return result;
    }
    const auto seconds=curl_getdate(winrt::to_string(value).c_str(),nullptr);
    if (seconds<0) return {};
    const ULONGLONG ticks=(seconds+11644473600ULL)*10000000;
    return {DWORD(ticks),DWORD(ticks>>32)};
}

void parseLine(const wstring& line,Entry& row) {
    const auto space=line.find(L' ');
    if (space==wstring::npos) return;
    const auto facts=lower(line.substr(0,space));
    if (facts.find(L"type=")!=wstring::npos) {
        const auto field=[&](LPCWSTR key) {
            const auto pos=facts.find(key);
            if (pos==wstring::npos) return wstring{};
            const auto start=pos+wcslen(key);
            return facts.substr(start,facts.find(L';',start)-start);
        };
        const auto type=field(L"type=");
        if (type!=L"dir" && type!=L"file") return;
        row.name=line.substr(space+1);
        row.attributes=type==L"dir"?FILE_ATTRIBUTE_DIRECTORY:FILE_ATTRIBUTE_NORMAL;
        row.size=_wcstoui64(field(L"size=").c_str(),nullptr,10);
        row.modified=timestamp(field(L"modify="));
        return;
    }
    std::wistringstream fields(line);
    wstring first,second,third;
    if (!(fields>>first>>second>>third)) return;
    if (first[0]==L'd' || first[0]==L'-') {
        wstring group,month,day,year;
        if (!(fields>>group>>row.size>>month>>day>>year)) return;
        row.attributes=first[0]==L'd'?FILE_ATTRIBUTE_DIRECTORY:FILE_ATTRIBUTE_NORMAL;
        const bool recent=year.find(L':')!=wstring::npos;
        SYSTEMTIME now;
        GetSystemTime(&now);
        const auto date=day+L" "+month+L" ";
        row.modified=timestamp(date+(recent?to_wstring(now.wYear)+L" "+year:year));
        FILETIME current;
        SystemTimeToFileTime(&now,&current);
        if (recent && CompareFileTime(&row.modified,&current)>0)
            row.modified=timestamp(date+to_wstring(now.wYear-1)+L" "+year);
        fields.get();
        std::getline(fields,row.name);
        return;
    }
    if (!iswdigit(first[0])) return;
    row.attributes=third==L"<DIR>"?FILE_ATTRIBUTE_DIRECTORY:FILE_ATTRIBUTE_NORMAL;
    row.size=_wcstoui64(third.c_str(),nullptr,10);
    row.modified=timestamp(first+L" "+second);
    std::getline(fields>>std::ws,row.name);
}

string entityTag(LPCWSTR value) {
    auto tag=winrt::to_string(value);
    if (tag.size()>=2 && tag.front()=='"' && tag.back()=='"') tag=tag.substr(1,tag.size()-2);
    if (tag.empty() || tag.find_first_of("\"\r\n")!=string::npos) return {};
    return "\""+tag+"\"";
}

string copiedTag(const string& data) {
    const auto reader=xmlReader(data);
    XmlNodeType type;
    HRESULT status;
    wstring field;
    string tag;
    while ((status=reader->Read(&type))==S_OK) {
        LPCWSTR value;
        if (type==XmlNodeType_Element) {
            reader->GetLocalName(&value,nullptr);
            field=value;
            if (field==L"Error") throw RemoteError{errorText(ERROR_WRITE_FAULT)};
        }
        if (field==L"ETag" && (type==XmlNodeType_Text || type==XmlNodeType_CDATA)) {
            reader->GetValue(&value,nullptr);
            tag=entityTag(value);
        }
    }
    if (FAILED(status) || tag.empty()) throw RemoteError{errorText(ERROR_WRITE_FAULT)};
    return tag;
}

wstring readListing(const string& data,bool bucket,const wstring& prefix,const std::function<void(RemoteEntry)>& add) {
    const auto reader=xmlReader(data);
    XmlNodeType type;
    HRESULT status;
    wstring field,href,token;
    RemoteEntry row{};
    bool inside=false,complete=false,truncated=false,properties=false;
    while ((status=reader->Read(&type))==S_OK) {
        LPCWSTR value;
        if (type==XmlNodeType_Element) {
            reader->GetLocalName(&value,nullptr);
            field=value;
            if (field==L"propstat") properties=true;
            if (field==L"multistatus" || field==L"ListBucketResult") complete=true;
            if (field==L"response" || field==L"Contents" || field==L"CommonPrefixes") {
                inside=true;
                row={};
                href.clear();
            }
            if (field==L"collection" || field==L"CommonPrefixes") row.attributes=FILE_ATTRIBUTE_DIRECTORY;
            continue;
        }
        if (type==XmlNodeType_Text || type==XmlNodeType_CDATA) {
            reader->GetValue(&value,nullptr);
            if (field==L"NextContinuationToken") token+=value;
            if (field==L"IsTruncated") truncated=!wcscmp(value,L"true");
            if (!inside) continue;
            if (field==L"status" && !properties) checkDavStatus(value,href);
            if (field==L"href" || field==L"Key" || field==L"Prefix") href+=value;
            if (field==L"getcontentlength" || field==L"Size") row.size=_wcstoui64(value,nullptr,10);
            if (field==L"getlastmodified" || field==L"LastModified") row.modified=timestamp(value);
            if (field==L"getetag" || field==L"ETag") row.etag=entityTag(value);
            continue;
        }
        if (type!=XmlNodeType_EndElement) continue;
        reader->GetLocalName(&value,nullptr);
        if (!wcscmp(value,L"propstat")) properties=false;
        field.clear();
        if (!inside || (wcscmp(value,L"response") && wcscmp(value,L"Contents") && wcscmp(value,L"CommonPrefixes"))) continue;
        inside=false;
        if (!bucket) {
            auto encoded=winrt::to_string(href);
            if (encoded.find("://")!=string::npos) encoded=urlPath(encoded);
            href=wide(decode(encoded));
            if (!href.starts_with(L"/")) href=prefix+href;
        }
        if (!href.starts_with(prefix) || href.size()<=prefix.size()) continue;
        row.name=href.substr(prefix.size());
        add(std::move(row));
    }
    if (FAILED(status) || !complete || (truncated && token.empty())) throw RemoteError{errorText(ERROR_INVALID_DATA)};
    return token;
}
}

void Remote::listBucket(const string& prefix,bool recursive,const std::function<void(RemoteEntry)>& add) {
    const auto query=base+(recursive?"?":"?delimiter=%2F&")+"list-type=2&prefix="+encode(prefix);
    const auto strip=recursive?wstring{}:wide(prefix);
    wstring token;
    do {
        const auto page=query+(token.empty()?"":"&continuation-token="+encode(winrt::to_string(token)));
        const auto next=readListing(request(page,"GET"),true,strip,add);
        if (!token.empty() && next==token) throw RemoteError{errorText(ERROR_INVALID_DATA)};
        token=next;
    } while (!token.empty());
}

vector<RemoteEntry> Remote::list(const Path& path) {
    const auto folder=std::make_shared<Path>(path);
    vector<RemoteEntry> entries;
    std::unordered_set<wstring> names;
    const auto add=[&](RemoteEntry row) {
        if (row.name.ends_with(L'/') && row.directory()) row.name.pop_back();
        if (row.name==L"." || row.name==L".." || row.name.empty()) return;
        if (!validName(row.name)) throw RemoteError{wstring(tr(Text::InvalidFilename))+L" "+row.name};
        if (!names.insert(lower(row.name)).second) throw RemoteError{wstring(tr(Text::RemoteCollision))+row.name};
        if (row.name.front()==L'.') row.attributes|=FILE_ATTRIBUTE_HIDDEN;
        if (row.directory()) row.size=0;
        row.folder=folder;
        entries.push_back(std::move(row));
    };
    const auto url=location(path)+"/";
    if (profile.protocol==Protocol::WebDav) {
        const auto xml=request(url,"PROPFIND",{"Depth: 1","Content-Type: application/xml; charset=utf-8"},
            R"(<propfind xmlns="DAV:"><prop><resourcetype/><getcontentlength/><getlastmodified/><getetag/></prop></propfind>)");
        readListing(xml,false,wide(decode(urlPath(url))),add);
        return entries;
    }
    if (profile.protocol==Protocol::S3) {
        listBucket(decode(url.substr(base.size()+1)),false,add);
        return entries;
    }
    std::wistringstream lines(wide(request(url,profile.protocol==Protocol::Sftp?"GET":"MLSD")));
    for (wstring line;std::getline(lines,line);) {
        if (line.ends_with(L'\r')) line.pop_back();
        RemoteEntry row{};
        parseLine(line,row);
        if (row.name.empty() && !line.empty() && !line.starts_with(L"total ") && line[0]!=L'l' &&
            line.find(L"type=")==wstring::npos && line.find(L"Type=")==wstring::npos)
            throw RemoteError{errorText(ERROR_INVALID_DATA)+line};
        add(std::move(row));
    }
    return entries;
}

void Remote::fetch(const Path& path,HANDLE output,Transfer* progress) {
    request(location(path),"GET",{},{},output,0,progress);
}

bool Remote::matches(const Path& path,HANDLE input,Bytes length) {
    bool equal=true;
    request(location(path),"GET",{},{},input,0,nullptr,&equal);
    LARGE_INTEGER offset;
    if (!SetFilePointerEx(input,{},&offset,FILE_CURRENT) || Bytes(offset.QuadPart)!=length)
        throw RemoteError{errorText(ERROR_HANDLE_EOF)};
    return equal;
}

void Remote::change(const Path& path,const char* operation,const Path& target) {
    const bool ssh=profile.protocol==Protocol::Sftp;
    const auto argument=[&](const Path& item) {
        if (!ssh) return "./"+winrt::to_string(item.filename().native());
        const auto raw=decode(urlPath(location(item)));
        if (raw.find_first_of("\r\n\0",0,3)!=string::npos) throw RemoteError{tr(Text::InvalidFilename)};
        string quoted="\"";
        for (const auto c:raw) {
            if (c=='\\' || c=='"') quoted+='\\';
            quoted+=c;
        }
        return quoted+"\"";
    };
    vector<string> commands{string(operation)+" "+argument(path)};
    if (!target.empty()) {
        if (ssh) commands.front()+=" "+argument(target);
        if (!ssh) commands.push_back("RNTO "+argument(target));
    }
    // FTP POSTQUOTE runs after libcurl has entered the same directory as LIST and STOR.
    request((ssh?base:location(path.parent_path()))+"/","QUOTE",commands);
}

void Remote::mkdir(const Path& path) {
    switch (profile.protocol) {
    case Protocol::WebDav: request(location(path)+"/","MKCOL");return;
    case Protocol::S3: request(location(path)+"/","PUT",{"If-None-Match: *"});return;
    case Protocol::Sftp: return change(path,"mkdir");
    default: return change(path,"MKD");
    }
}

void Remote::erase(const Path& path,bool folder) {
    if (folder) for (const auto& child:list(path)) erase(child.path(),child.directory());
    switch (profile.protocol) {
    case Protocol::WebDav:
    case Protocol::S3: request(location(path)+(folder?"/":""),"DELETE");return;
    case Protocol::Sftp: return change(path,folder?"rmdir":"rm");
    default: return change(path,folder?"RMD":"DELE");
    }
}

void Remote::renameObjects(const string& source,const string& destination,bool folder,const string& etag) {
    struct Object {
        string suffix,original,copied;
    };
    vector<Object> objects;
    if (!folder) objects.push_back({"",etag});
    if (folder) {
        const auto prefix=decode(source.substr(base.size()+1))+"/";
        listBucket(prefix,true,[&](RemoteEntry row) {
            const auto key=winrt::to_string(row.name);
            if (!key.starts_with(prefix)) throw RemoteError{errorText(ERROR_INVALID_DATA)};
            for (const auto& part:Path(row.name)) {
                if (!part.empty() && !validName(part.native())) throw RemoteError{tr(Text::InvalidFilename)+row.name};
            }
            objects.push_back({"/"+encode(key.substr(prefix.size()),true),std::move(row.etag)});
        });
    }
    if (objects.empty()) throw RemoteError{tr(Text::SourceChanged)};
    try {
        for (auto& object:objects) {
            if (object.original.empty()) throw RemoteError{tr(Text::SourceChanged)};
            const auto response=request(destination+object.suffix,"PUT",{
                "If-None-Match: *","x-amz-copy-source: "+urlPath(source)+object.suffix,
                "x-amz-copy-source-if-match: "+object.original});
            object.copied=copiedTag(response);
        }
    } catch (const RemoteError& error) {
        const auto running=proceed;
        proceed=[]{return true;};
        wstring message=error.message;
        for (const auto& object:objects) {
            if (object.copied.empty()) break;
            try {
                request(destination+object.suffix,"DELETE",{"If-Match: "+object.copied});
            } catch (const RemoteError& cleanup) {
                message+=L"\n"+wide(destination+object.suffix)+L" "+cleanup.message;
            }
        }
        proceed=running;
        throw RemoteError{std::move(message)};
    }
    // Once deletion starts the destination is the only complete copy.
    try {
        for (const auto& object:objects)
            request(source+object.suffix,"DELETE",{"If-Match: "+object.original});
    } catch (const RemoteError& error) {
        throw RemoteError{wstring(tr(Text::RemoteCleanup))+L"\n"+wide(destination)+L"\n"+error.message};
    }
}

void Remote::rename(const Path& path,const Path& target,bool folder,const string& etag) {
    const auto source=location(path);
    const auto destination=location(target);
    if (profile.protocol==Protocol::WebDav) {
        const string suffix=folder?"/":"";
        request(source+suffix,"MOVE",{"Destination: "+destination+suffix,"Overwrite: F"});
        return;
    }
    if (profile.protocol==Protocol::S3) return renameObjects(source,destination,folder,etag);
    change(path,profile.protocol==Protocol::Sftp?"rename":"RNFR",target);
}

void Remote::put(const Path& path,HANDLE input,Bytes length,Transfer& progress,const RemoteEntry* previous) {
    if (profile.protocol==Protocol::S3) {
        if (previous && previous->etag.empty()) throw RemoteError{tr(Text::SyncChanged)};
        const auto condition=previous?"If-Match: "+previous->etag:"If-None-Match: *";
        request(location(path),"PUT",{condition},{},input,length,&progress);
        return;
    }
    GUID id;
    CoCreateGuid(&id);
    wchar_t uuid[40];
    StringFromGUID2(id,uuid,40);
    const auto stem=L".wclar-"+wstring(uuid);
    const auto pending=path.parent_path()/(stem+L".part");
    const auto backup=path.parent_path()/(stem+L".bak");
    const auto running=proceed;
    bool backedUp=false;
    try {
        request(location(pending),"PUT",{},{},input,length,&progress);
        if (previous) {
            const auto entries=list(path.parent_path());
            const auto current=std::ranges::find(entries,previous->name,&Entry::name);
            if (current==entries.end() || current->directory() || current->size!=previous->size ||
                current->etag!=previous->etag || CompareFileTime(&current->modified,&previous->modified))
                throw RemoteError{tr(Text::SyncChanged)};
        }
        if (!proceed()) throw RemoteError{tr(Text::Cancelled)};
        proceed=[]{return true;};
        if (profile.protocol==Protocol::WebDav) {
            const auto destination=location(path);
            vector<string> headers{"Destination: "+destination,previous?"Overwrite: T":"Overwrite: F"};
            if (previous && !previous->etag.empty())
                headers.emplace_back("If: <"+destination+"> (["+previous->etag+"])");
            request(location(pending),"MOVE",headers);
        }
        if (profile.protocol!=Protocol::WebDav) {
            if (previous) {
                rename(path,backup,false);
                backedUp=true;
            }
            rename(pending,path,false);
        }
    } catch (const RemoteError& error) {
        proceed=[]{return true;};
        try {
            if (backedUp) rename(backup,path,false);
            // An interrupted PUT releases its server-side write lock after the data connection closes.
            if (progress.cancelled && profile.protocol==Protocol::WebDav) Sleep(250);
            erase(pending,false);
        } catch (const RemoteError& cleanup) {
            proceed=running;
            throw RemoteError{error.message+L"\n"+cleanup.message+L" "+(backedUp?backup:pending).native()};
        }
        proceed=running;
        throw;
    }
    proceed=running;
    if (backedUp) erase(backup,false);
}

void remoteDirectory(HWND hwnd,int side,const std::shared_ptr<Scan>& scan,const Path& path,unsigned hidden,int sort,bool descending) {
    Batch batch;
    batch.finished=true;
    try {
        Remote client(path,[&]{return WaitForSingleObject(scan->cancelled,0)==WAIT_TIMEOUT;},true);
        auto entries=client.list(path);
        batch.items.reserve(entries.size());
        for (auto& entry:entries) batch.items.push_back(std::move(entry));
        for (const auto& item:batch.items)
            if (!(visibilityOf(item.attributes)&~hidden)) batch.order.push_back(&item);
        batch.scanned=batch.items.size();
        sortRows(batch.order,sort,descending,scan->cancelled);
    } catch (const RemoteError& error) {
        batch.status=error.message;
        batch.error=ERROR_BAD_NET_RESP;
    }
    scan->send(hwnd,side,std::move(batch));
}
