#include "index.h"
#include "ids.h"
#include <regex>
#include <chrono>
#include <cmath>
#include <bit>

namespace {
struct Characters {
    wchar_t folded[65536];
    char initials[65536]{};
    const char* syllables[65536]{};
    BYTE alternate[65536]{};
    struct Reading { wchar_t ch; const char* text; };
    static constexpr Reading readings[]{
        {0,nullptr},{L'辟',"bi"},{L'泊',"bo"},{L'长',"chang"},{L'匙',"chi"},{L'脯',"fu"},
        {L'蛤',"ge"},{L'槛',"jian"},{L'咯',"ka"},{L'咳',"ke"},{L'埔',"pu"},{L'茄',"qie"},
        {L'伺',"si"},{L'厦',"xia"},{L'畜',"xu"},{L'吁',"yu"},{L'曾',"zeng"},{L'轧',"zha"},
        {L'長',"chang"},{L'檻',"jian"},{L'廈',"xia"},{L'軋',"zha"},{L'重',"chong"},
        {L'行',"hang"},{L'乐',"yue"},{L'樂',"yue"}
    };

    Characters() {
        for (unsigned i=0; i<65536; ++i) folded[i]=wchar_t(i);
        CharLowerBuffW(folded,65536);
        // Unicode 17 Unihan kMandarin, U+3400..9FFF. Low bytes, high bits, then 7-byte syllables.
        const auto resource=FindResourceW(nullptr,MAKEINTRESOURCEW(ID_MANDARIN),RT_RCDATA);
        const auto codes=static_cast<const BYTE*>(LockResource(LoadResource(nullptr,resource)));
        constexpr unsigned count=0xa000-0x3400;
        const auto words=reinterpret_cast<const char*>(codes+count+count/8);
        for (unsigned i=0;i<count;++i) {
            const auto id=codes[i]+256*((codes[count+i/8]>>(i%8))&1);
            if (!id) continue;
            syllables[i+0x3400]=words+7*id;
            initials[i+0x3400]=words[7*id];
        }
        for (BYTE id=1;id<std::size(readings);++id) alternate[readings[id].ch]=id;
    }

    bool initial(wchar_t ch,wchar_t letter) const {
        return initials[ch]==letter || (alternate[ch] && *readings[alternate[ch]].text==letter);
    }

    template<class Append>
    void spell(std::wstring_view name,bool other,Append append) const {
        for (const auto ch:name) {
            const auto syllable=other && alternate[ch]?readings[alternate[ch]].text:syllables[ch];
            if (!syllable) {
                append(folded[ch]);
                continue;
            }
            for (auto p=syllable;*p;++p) append(*p);
        }
    }
};

const Characters& characters() {
    static const Characters table;
    return table;
}

uint32_t signature(std::wstring_view name,bool indexed=false) {
    const auto& table=characters();
    uint32_t mask=0,previous=0;
    const auto addPair=[&](uint32_t first,uint32_t second) {
        mask|=1u<<((((first<<16)|second)*2654435761u)>>27);
    };
    const auto append=[&](uint32_t current) {
        if (previous) addPair(previous,current);
        previous=current;
    };
    bool chinese=false;
    for (const auto ch:name) {
        chinese|=table.initials[ch]!=0;
        append(table.initials[ch]?table.initials[ch]:table.folded[ch]);
    }
    if (!indexed || !chinese) return mask;
    previous=0;
    table.spell(name,false,append);
    if (std::ranges::any_of(name,[&](wchar_t ch){return table.alternate[ch];})) {
        previous=0;
        table.spell(name,true,append);
        uint32_t last=0,other=0;
        for (const auto ch:name) {
            const auto current=table.initials[ch]?table.initials[ch]:table.folded[ch];
            const auto alternate=table.alternate[ch]?*table.readings[table.alternate[ch]].text:0;
            if (other) addPair(other,current);
            if (last && alternate) addPair(last,alternate);
            if (other && alternate) addPair(other,alternate);
            last=current;
            other=alternate;
        }
    }
    return mask;
}

struct Term {
    wstring word;
    bool exclude;
    bool initials;
    bool wildcard=false;
    bool fuzzy=false;
};

bool wildcardMatch(std::wstring_view name,std::wstring_view pattern,const Characters& table) {
    size_t pos=0,next=0,star=wstring::npos,retry=0;
    while (pos<name.size()) {
        if (next<pattern.size() && pattern[next]==L'*') {
            star=++next;
            retry=pos;
            continue;
        }
        if (next<pattern.size() && (pattern[next]==L'?' || pattern[next]==table.folded[name[pos]])) {
            ++pos;
            ++next;
            continue;
        }
        if (star==wstring::npos) return false;
        next=star;
        pos=++retry;
    }
    return pattern.find_first_not_of(L'*',next)==wstring::npos;
}

size_t drivePrefix(const wstring& token) {
    if (token.size()<2 || token[1]!=L':' || token[0]>127 || !iswalpha(token[0])) return 0;
    return token.size()>2 && token[2]==L'\\'?3:2;
}

void forSearchTokens(const wstring& query,const auto& visit) {
    bool quoted=false;
    wstring token;
    for (const auto c:std::wstring_view(query).substr(query.starts_with(L"'")?1:0)) {
        if (c==L'"') {
            quoted=!quoted;
            continue;
        }
        if (!quoted && iswspace(c)) {
            visit(std::move(token));
            token.clear();
            continue;
        }
        token+=c;
    }
    visit(std::move(token));
}

struct Expression {
    vector<Term> terms;
    vector<wstring> extensions;
    wstring drive,content;
    vector<std::wstring_view> kinds;
    bool exact=false;
    uint32_t mask=0;
    bool folders=false, files=false, includeFolders=false;
    Bytes minimum=0, maximum=ULLONG_MAX;
    FILETIME since{},until{};
    wstring parentText;
    unsigned colors=0;

    bool dateRange(const wstring& value) {
        using namespace std::chrono;
        SYSTEMTIME local{};
        GetLocalTime(&local);
        const sys_days today=year{local.wYear}/month{local.wMonth}/day{local.wDay};
        auto first=today,through=today;
        if (value.ends_with(L"d")) {
            if (value.size()<2 || value.size()>6 || value.find_first_not_of(L"0123456789")!=value.size()-1) return false;
            const auto count=wcstoul(value.c_str(),nullptr,10);
            if (!count) return false;
            first=today-days{int(count)-1};
        }
        if (value==L"yesterday") first=through=today-days{1};
        if (value==L"week") first=today-days{weekday{today}.iso_encoding()-1};
        if (value==L"month") first=sys_days{year{local.wYear}/month{local.wMonth}/1};
        if (!value.ends_with(L"d") && value!=L"today" && value!=L"yesterday" && value!=L"week" && value!=L"month") {
            const auto parseDay=[](std::wstring_view text,sys_days& result) {
                if (text.size()!=10 || text[4]!=L'-' || text[7]!=L'-') return false;
                unsigned fields[3]{};
                int field=0;
                for (size_t i=0;i<text.size();++i) {
                    if (i==4 || i==7) {++field;continue;}
                    if (text[i]<L'0' || text[i]>L'9') return false;
                    fields[field]=10*fields[field]+text[i]-L'0';
                }
                const auto date=year{int(fields[0])}/month{fields[1]}/day{fields[2]};
                if (!date.ok() || fields[0]<1601) return false;
                result=sys_days{date};
                return true;
            };
            const auto split=value.find(L"..");
            const std::wstring_view text=value;
            if (!parseDay(text.substr(0,split),first)) return false;
            through=first;
            if (split!=wstring::npos && !parseDay(text.substr(split+2),through)) return false;
            if (first>through) return false;
        }
        const auto midnight=[](sys_days date,FILETIME& output) {
            const year_month_day ymd{date};
            SYSTEMTIME time{},utc{};
            time.wYear=WORD(int(ymd.year()));
            time.wMonth=WORD(unsigned(ymd.month()));
            time.wDay=WORD(unsigned(ymd.day()));
            return TzSpecificLocalTimeToSystemTime(nullptr,&time,&utc) && SystemTimeToFileTime(&utc,&output);
        };
        return midnight(first,since) && midnight(through+days{1},until);
    }
    vector<std::wregex> patterns;
    wstring error;

    void term(wstring text, bool exclude) {
        if (text.find_first_of(L"*?")!=wstring::npos) {
            if (text==L"*.*") text=L"*";
            terms.push_back({std::move(text),exclude,false,true});
            return;
        }
        if (!exclude && text.size()>1 && text.front()==L'~') {
            terms.push_back({text.substr(1),false,false,false,true});
            return;
        }
        const bool initials=text.size()>=2 && text.find_first_of(L"abcdefghijklmnopqrstuvwxyz")!=wstring::npos;
        if (!exclude) mask|=signature(text);
        terms.push_back({std::move(text),exclude,initials});
    }

    void sizeFilter(const wstring& value) {
        const auto pos=value.find_first_not_of(L"<>=");
        if (pos==wstring::npos) {
            error=tr(Text::SizeRequired);
            return;
        }
        const auto op=value.substr(0,pos);
        wchar_t* end;
        const auto number=wcstod(value.c_str()+pos,&end);
        const wstring unit=end;
        Bytes multiplier=0;
        if (unit.empty() || unit==L"b") multiplier=1;
        if (unit==L"kb" || unit==L"k") multiplier=1024;
        if (unit==L"mb" || unit==L"m") multiplier=1024*1024;
        if (unit==L"gb" || unit==L"g") multiplier=1024*1024*1024;
        if (unit==L"tb" || unit==L"t") multiplier=1ULL<<40;
        if (end==value.c_str()+pos || !multiplier || !std::isfinite(number) || number<0 || number*multiplier>=double(LLONG_MAX)) {
            error=tr(Text::SizeInvalid);
            return;
        }
        files=true;
        const Bytes amount=Bytes(number*multiplier);
        if (op==L">" || op==L">=") {
            minimum=std::max(minimum,amount+(op==L">"));
            return;
        }
        if (op==L"<" || op==L"<=") {
            if (!amount && op==L"<") minimum=1;
            maximum=std::min(maximum,amount-(op==L"<" && amount>0));
            return;
        }
        if (!op.empty() && op!=L"=") error=tr(Text::SizeOperator);
        minimum=maximum=amount;
    }

    void parse(wstring token) {
        if (token.empty()) return;
        if (lower(token.substr(0,6))==L"regex:") {
            if (token.size()==6) {
                error=tr(Text::EnterRegex);
                return;
            }
            patterns.emplace_back(token.substr(6),std::regex_constants::icase|std::regex_constants::nosubs);
            return;
        }
        token=lower(std::move(token));
        if (const auto prefix=drivePrefix(token)) {
            drive=token.substr(0,2);
            token.erase(0,prefix);
            if (token.empty()) return;
        }
        if (token.starts_with(L"content:")) {
            content=token.substr(8);
            if (content.empty()) error=tr(Text::ContentHint);
            files=true;
            return;
        }
        if (token.starts_with(L"type:")) {
            static constexpr std::pair<std::wstring_view,std::wstring_view> groups[]{
                {L"image",L".jpg.jpeg.png.gif.webp.bmp.ico.heic.heif.avif.jxl.tif.tiff.svg.dng.raw.cr2.cr3.nef.arw."},
                {L"video",L".mp4.mkv.mov.avi.webm.wmv.m4v.ts.mpg.mpeg.flv."},
                {L"audio",L".mp3.wav.ogg.flac.aac.m4a.wma.opus.mid."},
                {L"document",L".pdf.doc.docx.xls.xlsx.ppt.pptx.odt.ods.odp.txt.rtf.md.csv.epub."},
                {L"archive",L".zip.7z.rar.tar.gz.bz2.xz.zst.tgz.cab.iso."},
                {L"code",L".c.cpp.cc.h.hpp.cs.rs.go.py.java.kt.swift.js.ts.jsx.tsx.vue.php.html.css.json.xml.sql.sh.cmd.ps1."},
                {L"app",L".exe.msi.msix.appx.com.bat.cmd."}
            };
            for (size_t i=5;i<=token.size();) {
                const auto end=token.find_first_of(L",;，；",i);
                const auto value=token.substr(i,end-i);
                if (value==L"folder") includeFolders=true;
                if (value!=L"folder") {
                    const auto kind=std::ranges::find_if(groups,[&](auto group){return group.first==value;});
                    if (kind==std::end(groups)) {
                        error=tr(Text::TypeHint);
                        return;
                    }
                    kinds.push_back(kind->second);
                }
                if (end==wstring::npos) break;
                i=end+1;
            }
            return;
        }
        if (token.starts_with(L"ext:")) {
            files=true;
            size_t pos=4;
            while (pos<token.size()) {
                const auto end=token.find_first_of(L";,，；|",pos);
                auto part=token.substr(pos,end-pos);
                if (part.starts_with(L".")) part.erase(0,1);
                if (!part.empty()) extensions.push_back(std::move(part));
                if (end==wstring::npos) break;
                pos=end+1;
            }
            if (extensions.empty()) error=tr(Text::EnterExtension);
            return;
        }
        if (token.starts_with(L"size:")) {
            const auto split=token.find(L"..",5);
            if (split==wstring::npos) return sizeFilter(token.substr(5));
            sizeFilter(L">="+token.substr(5,split-5));
            sizeFilter(L"<="+token.substr(split+2));
            if (minimum>maximum) error=tr(Text::SizeInvalid);
            return;
        }
        if (token.starts_with(L"dm:")) {
            if (!dateRange(token.substr(3))) error=tr(Text::ModifiedHint);
            return;
        }
        if (token.starts_with(L"path:")) {
            parentText=token.substr(5);
            std::replace(parentText.begin(),parentText.end(),L'/',L'\\');
            if (parentText.empty()) error=tr(Text::PathHint);
            return;
        }
        if (token.starts_with(L"tag:")) {
            constexpr LPCWSTR names[][3]={{L"red",L"红",L"紅"},{L"orange",L"橙",L"橙"},{L"yellow",L"黄",L"黃"},
                {L"green",L"绿",L"綠"},{L"blue",L"蓝",L"藍"},{L"purple",L"紫",L"紫"},{L"gray",L"灰",L"灰"}};
            auto color=token.substr(4);
            if (color.ends_with(L"色")) color.pop_back();
            for (unsigned i=0;i<std::size(names);++i) {
                if (std::ranges::find(names[i],color)!=std::end(names[i])) {
                    colors|=1u<<i;
                    return;
                }
            }
            error=tr(Text::TagHint);
            return;
        }
        if (token.starts_with(L"folder:")) {
            folders=true;
            token.erase(0,7);
        }
        if (token.starts_with(L"file:")) {
            files=true;
            token.erase(0,5);
        }
        const bool exclude=token.starts_with(L"!");
        if (exclude) token.erase(0,1);
        if (!token.empty()) term(std::move(token),exclude);
    }

    explicit Expression(const wstring& query) {
        exact=query.starts_with(L"'") || query.find(L'"')!=wstring::npos;
        forSearchTokens(query,[&](wstring token){parse(std::move(token));});
        if (includeFolders && kinds.empty()) folders=true;
        if (!includeFolders && !kinds.empty()) files=true;
        if (extensions.size()==1) mask|=signature(L"."+extensions.front());
        std::sort(terms.begin(),terms.end(),[](const Term& a,const Term& b) {
            return a.word.size()>b.word.size();
        });
    }

    bool matches(std::wstring_view name,const Characters& table,bool directory=false) const {
        if (!extensions.empty()) {
            const auto dot=extensions.size()==1?name.size()-extensions.front().size()-1:name.rfind(L'.');
            if (dot>=name.size() || name[dot]!=L'.') return false;
            const auto ext=name.substr(dot+1);
            const auto same=[&](const wstring& suffix) {
                if (suffix.size()!=ext.size()) return false;
                for (size_t i=0;i<ext.size();++i)
                    if (table.folded[ext[i]]!=suffix[i]) return false;
                return true;
            };
            if (std::none_of(extensions.begin(),extensions.end(),same)) return false;
        }
        if (!directory && !kinds.empty()) {
            const auto dot=name.rfind(L'.');
            if (dot==name.npos || dot+1==name.size()) return false;
            const auto length=name.size()-dot;
            if (length>8) return false;
            wchar_t suffix[9];
            for (size_t i=0;i<length;++i) suffix[i]=table.folded[name[dot+i]];
            suffix[length]=L'.';
            const std::wstring_view ext(suffix,length+1);
            if (std::ranges::none_of(kinds,[&](auto group){return group.find(ext)!=group.npos;})) return false;
        }
        for (const auto& term:terms) {
            const auto& word=term.word;
            if (term.wildcard) {
                if (wildcardMatch(name,word,table)==term.exclude) return false;
                continue;
            }
            if (term.fuzzy) {
                size_t matched=0;
                for (const auto c:name)
                    if (table.folded[c]==word[matched] && ++matched==word.size()) break;
                if (matched!=word.size()) return false;
                continue;
            }
            if (name.starts_with(word)) {
                if (term.exclude) return false;
                continue;
            }
            bool found=false;
            const auto firstLetter=word.front(),lastLetter=word.back();
            const bool firstInitial=term.initials && firstLetter>=L'a' && firstLetter<=L'z';
            const bool lastInitial=term.initials && lastLetter>=L'a' && lastLetter<=L'z';
            for (size_t end=word.size();end<=name.size();++end) {
                const auto last=name[end-1];
                if (table.folded[last]!=lastLetter && !(lastInitial && table.initial(last,lastLetter))) continue;
                const size_t i=end-word.size();
                const auto ch=name[i];
                if (table.folded[ch]!=firstLetter && !(firstInitial && table.initial(ch,firstLetter))) continue;
                size_t j=1;
                for (;j+1<word.size();++j) {
                    const auto next=name[i+j];
                    if (table.folded[next]!=word[j] && !(term.initials && table.initial(next,word[j]))) break;
                }
                if (j+1>=word.size()) {
                    found=true;
                    break;
                }
            }
            if (!found && term.initials && std::ranges::any_of(name,[&](wchar_t c){return table.syllables[c]!=nullptr;})) {
                thread_local wstring spelling;
                const auto matchesSpelling=[&](bool other) {
                    spelling.clear();
                    table.spell(name,other,[&](wchar_t ch){spelling+=ch;});
                    return spelling.find(word)!=wstring::npos;
                };
                found=matchesSpelling(false);
                if (!found && std::ranges::any_of(name,[&](wchar_t ch){return table.alternate[ch];}))
                    found=matchesSpelling(true);
            }
            if (found==term.exclude) return false;
        }
        for (const auto& pattern:patterns)
            if (!std::regex_search(name.begin(),name.end(),pattern)) return false;
        return true;
    }
};
}

void FolderIndex::add(std::wstring_view name,DWORD attributes,Bytes size,FILETIME modified) {
    items.push_back({size,modified,attributes,signature(name,true),uint32_t(names.size())});
    nameMask|=items.back().mask;
    names.insert(names.end(),name.begin(),name.end());
}

static wstring searchTime(std::chrono::steady_clock::time_point started) {
    const std::chrono::duration<double,std::milli> elapsed=std::chrono::steady_clock::now()-started;
    wchar_t timing[48];
    swprintf_s(timing,L"%.2f ms",elapsed.count());
    return timing;
}

Batch IndexMatches::page(const SearchRequest& request,const std::atomic_bool& stopping) const {
    const auto started=std::chrono::steady_clock::now();
    Batch result;
    const auto& scan=*request.scan;
    const auto limit=scan.resultLimit+scan.lookahead;
    result.items.reserve(limit);
    SearchPage ranking{result,scan,request.column,request.descending,false};
    Entry candidate;
    size_t position=0;
    for (const auto& group:groups) {
        const auto& folder=*group.folder;
        const auto parent=std::make_shared<const Path>(folder.path);
        const auto first=position;
        for (;position<group.end;++position) {
            if ((position&31)==0 && (stopping || scan.stopSearch)) return {};
            for (auto bits=positions[position];bits;bits&=bits-1) {
                const auto& item=folder.items[(position-first)*32+std::countr_zero(bits)];
                const auto name=folder.name(item);
                if (result.items.size()<limit) {
                    result.items.emplace_back(wstring(name),parent,item.modified,item.size,item.attributes);
                    continue;
                }
                if (result.limited && request.column==3 && !(item.attributes&FILE_ATTRIBUTE_DIRECTORY)) {
                    const auto worst=result.order.front();
                    if (worst->directory() || (request.descending?item.size<worst->size:item.size>worst->size)) {
                        ranking.noteType(name);
                        continue;
                    }
                }
                candidate.name=name;
                if (candidate.folder!=parent) candidate.folder=parent;
                candidate.modified=item.modified;
                candidate.size=item.size;
                candidate.attributes=item.attributes;
                ranking.consider(candidate);
            }
        }
    }
    if (!ranking.finish()) return {};
    result.finished=true;
    result.status=searchTime(started);
    return result;
}

bool SearchRequest::searchesContent() const {
    if (!StrStrIW(text.c_str(),L"content:")) return false;
    bool found=false;
    forSearchTokens(text,[&](const wstring& token) {
        if (!_wcsnicmp(token.c_str()+drivePrefix(token),L"content:",8)) found=true;
    });
    return found;
}

void searchContent(HWND window,int side,Path root,SearchRequest request) {
    auto& scan=*request.scan;
    if (WaitForSingleObject(scan.cancelled,300)!=WAIT_TIMEOUT) return;
    Batch invalid;
    invalid.finished=true;
    try {
        const Expression query(request.text);
        if (!query.error.empty() || query.content.empty()) {
            invalid.hint=query.error.empty()?tr(Text::ContentHint):query.error;
            scan.send(window,side,std::move(invalid));
            return;
        }
        const auto& table=characters();
        scan.contentFilter=[&](const Entry& entry) {
            if (entry.directory() || query.folders || entry.size<query.minimum || entry.size>query.maximum) return false;
            if (query.since.dwHighDateTime && (CompareFileTime(&entry.modified,&query.since)<0 ||
                CompareFileTime(&entry.modified,&query.until)>=0)) return false;
            if (!query.drive.empty() && lower(root.root_name().native())!=query.drive) return false;
            if (!query.parentText.empty() && !StrStrIW(entry.folder->c_str(),query.parentText.c_str())) return false;
            if (query.colors) {
                const auto group=scan.tagged.find(lower(entry.folder->native()));
                if (group==scan.tagged.end()) return false;
                const auto color=group->second.find(lower(entry.name));
                if (color==group->second.end() || (color->second&query.colors)!=query.colors) return false;
            }
            return query.matches(entry.name,table);
        };
        Query recursive;
        recursive.content=query.content;
        readDirectory(window,side,request.scan,root,request.hidden,request.column,request.descending,true,recursive,false);
        scan.contentFilter={};
    } catch (const std::regex_error&) {
        invalid.hint=tr(Text::InvalidRegex);
        scan.send(window,side,std::move(invalid));
    }
}

Batch findNames(const vector<Catalog>& indexes,const SearchRequest& request,const std::atomic_bool& stopping,
                const FastSearch::Client* initial,NarrowSearch* previous) {
    request.scan->matches.reset();
    Batch result;
    result.finished=true;
    if (request.text.find_first_not_of(L" \t")==wstring::npos) {
        result.hint=tr(Text::SearchHint);
        return result;
    }
    const auto started=std::chrono::steady_clock::now();
    const auto& table=characters();
    try {
        const Expression query(request.text);
        if (!query.error.empty()) {
            result.hint=query.error;
            return result;
        }
        const bool readCreated=request.column==5 || request.scan->criteria.filters.contains(5);
        const bool materialize=readCreated || request.column>=7 || request.scan->mediaFilter ||
            std::ranges::any_of(indexes,[](const Catalog& index){return index.mft;});
        SearchPage page{result,*request.scan,request.column,request.descending,materialize};
        IndexMatches matches;
        const bool checkDate=query.since.dwHighDateTime || query.since.dwLowDateTime;
        const auto excluded=~request.hidden;
        const auto mask=query.mask;
        const auto limit=request.scan->resultLimit+request.scan->lookahead;
        const auto& criteria=request.scan->criteria;
        const bool filtered=!criteria.filters.empty() || !criteria.filter.empty();
        const bool simple=previous && request.text.size()>=2 && query.terms.size()==1 &&
            !query.terms.front().exclude && !query.terms.front().wildcard && query.terms.front().word==lower(request.text);
        const bool narrow=simple && !previous->text.empty() && request.hidden==previous->hidden &&
            request.text.starts_with(previous->text);
        NarrowSearch found;
        size_t group=0;
        Entry candidate;
        for (const auto& index:indexes) {
            if (!query.drive.empty() && lower(index.root.root_name().wstring())!=query.drive) continue;
            for (const auto& folder:index.folders) {
                size_t startAt=0,count=folder.items.size();
                if (narrow) {
                    if (group==previous->groups.size() || previous->groups[group].folder!=&folder) continue;
                    startAt=group?previous->groups[group-1].end:0;
                    count=previous->groups[group++].end-startAt;
                }
                if ((folder.nameMask&mask)!=mask || (folder.hidden&excluded)) continue;
                if (!query.parentText.empty() && !StrStrIW(folder.path.c_str(),query.parentText.c_str())) continue;
                const auto& tagged=request.scan->tagged;
                const auto colors=query.colors?tagged.find(lower(folder.path.native())):tagged.end();
                if (query.colors && colors==tagged.end()) continue;
                std::shared_ptr<const Path> parent;
                uint32_t* bits=nullptr;
                constexpr size_t chunk=1024;
                for (size_t start=0;start<count;start+=chunk) {
                    if (stopping || request.scan->stopSearch) return {};
                    const auto end=folder.items.data()+std::min(start+chunk,count);
                    auto next=folder.items.data()+start;
                    while (next!=end) {
                        if (!narrow && (next->mask&mask)!=mask) {
                            ++next;
                            while (end-next>=4 && (next[0].mask&mask)!=mask && (next[1].mask&mask)!=mask &&
                                   (next[2].mask&mask)!=mask && (next[3].mask&mask)!=mask) next+=4;
                            while (next!=end && (next->mask&mask)!=mask) ++next;
                        }
                        if (next==end) break;
                        const auto& item=narrow?folder.items[previous->positions[startAt+(next-folder.items.data())]]:*next;
                        ++next;
                        if (narrow && (item.mask&mask)!=mask) continue;
                        if (visibilityOf(item.attributes)&excluded) continue;
                        const bool directory=(item.attributes&FILE_ATTRIBUTE_DIRECTORY)!=0;
                        if ((query.files && directory) || (query.folders && !directory)) continue;
                        const auto name=folder.name(item);
                        if (!query.matches(name,table,directory)) continue;
                        if (simple && found.positions.size()<=65536) {
                            if (found.groups.empty() || found.groups.back().folder!=&folder) found.groups.push_back({&folder});
                            found.positions.push_back(uint32_t(&item-folder.items.data()));
                            found.groups.back().end=found.positions.size();
                        }
                        if (query.colors) {
                            const auto color=colors->second.find(lower(wstring(name)));
                            if (color==colors->second.end() || (color->second&query.colors)!=query.colors) continue;
                        }
                        auto size=item.size;
                        auto modified=item.modified;
                        auto attributes=item.attributes;
                        FILETIME created{};
                        if (size==ULLONG_MAX || readCreated) {
                            WIN32_FILE_ATTRIBUTE_DATA data;
                            if (!GetFileAttributesExW((folder.path/name).c_str(),GetFileExInfoStandard,&data)) continue;
                            created=data.ftCreationTime;
                            size=(Bytes(data.nFileSizeHigh)<<32)|data.nFileSizeLow;
                            modified=data.ftLastWriteTime;
                            attributes=data.dwFileAttributes;
                        }
                        if (size<query.minimum || size>query.maximum || (checkDate && (CompareFileTime(&modified,&query.since)<0 ||
                            CompareFileTime(&modified,&query.until)>=0))) continue;
                        if (!parent) {
                            parent=std::make_shared<const Path>(folder.path);
                            if (!materialize) {
                                const auto first=matches.positions.size();
                                matches.positions.resize(first+(folder.items.size()+31)/32);
                                matches.groups.push_back({&folder,matches.positions.size()});
                                bits=matches.positions.data()+first;
                            }
                        }
                        const auto offset=size_t(&item-folder.items.data());
                        if (bits && !filtered) bits[offset/32]|=1u<<(offset%32);
                        if (!filtered && result.items.size()<limit) {
                            if (result.items.size()==256) result.items.reserve(std::min(limit,searchPage));
                            result.items.emplace_back(wstring(name),parent,modified,size,attributes,created);
                            continue;
                        }
                        if (!filtered && result.limited && request.column==3 && !directory && !result.remainder) {
                            const auto worst=result.order.front();
                            if (worst->directory() || (request.descending?size<worst->size:size>worst->size)) {
                                page.noteType(name);
                                continue;
                            }
                        }
                        candidate.name=name;
                        if (candidate.folder!=parent) candidate.folder=parent;
                        candidate.modified=modified;
                        candidate.size=size;
                        candidate.attributes=attributes;
                        candidate.created=created;
                        if (filtered && !page.accepts(candidate)) continue;
                        if (bits && filtered) bits[offset/32]|=1u<<(offset%32);
                        if (result.items.size()<limit) {
                            result.items.push_back(std::move(candidate));
                            continue;
                        }
                        if (request.column>=7 && request.scan->stopSearch) return {};
                        if (!result.limited && initial && limit==searchPage && request.column<7 && !request.scan->mediaFilter) {
                            Batch preview;
                            preview.items.assign(result.items.begin(),result.items.begin()+256);
                            for (const auto& row:preview.items) preview.order.push_back(&row);
                            if (!sortRows(preview.order,request.column,request.descending,request.scan->cancelled) ||
                                !request.scan->send(initial->window,initial->side,std::move(preview))) return {};
                        }
                        page.consider(candidate);
                    }
                }
            }
        }
        if (!page.finish()) return {};
        if (result.order.empty() && !stopping && !request.scan->stopSearch && !query.exact &&
            query.terms.size()==1 && !query.terms.front().wildcard && !query.terms.front().exclude &&
            request.text.size()>=3 && query.terms.front().word==lower(request.text)) {
            auto similar=request;
            similar.text=L"~"+request.text;
            auto fallback=findNames(indexes,similar,stopping,initial);
            if (!fallback.order.empty()) fallback.status=tr(Text::Similar)+wstring(L"    ")+fallback.status;
            return fallback;
        }
        if (simple && found.positions.size()<=65536) {
            found.text=request.text;
            found.hidden=request.hidden;
            *previous=std::move(found);
        }
        if (result.limited && !materialize) request.scan->matches=std::make_shared<IndexMatches>(std::move(matches));
    } catch (const std::regex_error&) {
        result.items.clear();
        result.hint=tr(Text::InvalidRegex);
        return result;
    }
    result.status=searchTime(started);
    if (result.items.empty()) result.hint=tr(Text::NoMatch);
    return result;
}
