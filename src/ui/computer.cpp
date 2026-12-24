#include "glass.h"
#include "app/update.h"
#include <objidl.h>
#include <gdiplus.h>

wstring Drive::title() const {
    const auto ready=volume->ready.load();
    const wstring name=ready && !volume->name.empty()?volume->name:tr(ready?volume->type:Text::Disk);
    return name+L" ("+path.root_name().native()+L")";
}

void Window::refreshDrives() {
    const DWORD mask=GetLogicalDrives();
    vector<Drive> updated;
    for (int i=0;i<26;++i) {
        if (!(mask & (1u<<i))) continue;
        const Path root=wstring(1,wchar_t(L'A'+i))+L":\\";
        const auto previous=std::find_if(drives.begin(),drives.end(),[&](const Drive& drive) {
            return drive.path==root;
        });
        if (previous!=drives.end() && !previous->volume->ready) {
            updated.push_back(*previous);
            continue;
        }
        auto volume=std::make_shared<Volume>();
        updated.push_back({root,volume});
        std::thread([window=hwnd,root,volume] {
            SetThreadErrorMode(SEM_FAILCRITICALERRORS,nullptr);
            const auto type=GetDriveTypeW(root.c_str());
            wchar_t name[MAX_PATH+1]{};
            GetVolumeInformationW(root.c_str(),name,ARRAYSIZE(name),nullptr,nullptr,nullptr,nullptr,0);
            volume->name=name;
            if (volume->name.empty()) {
                switch (type) {
                case DRIVE_REMOTE: volume->type=Text::Network; break;
                case DRIVE_REMOVABLE: volume->type=Text::Removable; break;
                case DRIVE_CDROM: volume->type=Text::Optical; break;
                default: volume->type=Text::LocalDisk;
                }
            }
            ULARGE_INTEGER available{},capacity{};
            if (GetDiskFreeSpaceExW(root.c_str(),&available,&capacity,nullptr)) {
                volume->total=capacity.QuadPart;
                volume->free=available.QuadPart;
            }
            if (volume->total && SUCCEEDED(CoInitializeEx(nullptr,COINIT_MULTITHREADED))) {
                SHFILEINFOW info{};
                SHGetFileInfoW(root.c_str(),0,&info,sizeof(info),SHGFI_ICON|SHGFI_LARGEICON);
                if (info.hIcon) volume->icon=monochromeIcon(info.hIcon);
                CoUninitialize();
            }
            volume->ready=true;
            PostMessageW(window,DriveReady,0,0);
        }).detach();
    }
    const bool changed=!std::equal(drives.begin(),drives.end(),updated.begin(),updated.end(),
        [](const Drive& a,const Drive& b) {return a.path==b.path;});
    drives=std::move(updated);
    if (changed || tree.empty()) resetTree();
    InvalidateRect(hwnd,nullptr,FALSE);
}

void Window::resetTree() {
    treeMotion={};
    foldIndex=-2;
    tree.clear();
    for (int i=1;i<int(places.size());++i)
        if (!places[i].path.empty()) tree.push_back({places[i].path,1,i});
    for (int i=0;i<int(drives.size());++i) tree.push_back({drives[i].path,1,-1,i});
    hits.clear();
    previousHover=hover=-1;
}

void Window::finishFold() {
    if (foldIndex==-1 && !opening) computerExpanded=false;
    if (foldIndex>=0 && !opening) {
        tree[foldIndex].branch.reset();
        const auto first=tree.begin()+foldIndex+1;
        tree.erase(first,first+foldCount);
    }
    foldIndex=-2;
    treeMotion={};
    hits.clear();
    previousHover=hover=-1;
}

void Window::toggleBranch(int index) {
    hits.clear();
    previousHover=hover=-1;
    InvalidateRect(hwnd,&sidebar,FALSE);
    if (index==foldIndex) {
        foldFrom=foldFrom+(float(opening)-foldFrom)*treeMotion.value;
        opening=!opening;
        play(treeMotion,270);
        return;
    }
    if (foldIndex!=-2) {
        if (!opening && foldIndex>=0 && index>foldIndex) {
            if (index<=foldIndex+foldCount) opening=true;
            if (!opening) index-=foldCount;
        }
        finishFold();
    }
    foldIndex=index;
    opening=index<0?!computerExpanded:!tree[index].branch;
    foldFrom=opening?0.f:1.f;
    play(treeMotion,300);
    if (index<0) {
        computerExpanded=true;
        foldCount=int(tree.size());
        if (!animate) finishFold();
        return;
    }
    auto& node=tree[index];
    const int depth=node.depth+1;
    const auto first=tree.begin()+index+1;
    if (!opening) {
        const auto end=std::find_if(first,tree.end(),[depth](const TreeItem& child) {
            return child.depth<depth;
        });
        foldCount=int(end-first);
        if (!animate) finishFold();
        return;
    }
    foldCount=1;
    auto branch=std::make_shared<Branch>();
    node.branch=branch;
    std::thread([window=hwnd,path=node.path,depth,showHidden=hidden,branch] {
        SetThreadErrorMode(SEM_FAILCRITICALERRORS,nullptr);
        WIN32_FIND_DATAW data{};
        const auto handle=FindFirstFileExW((path/L"*").c_str(),FindExInfoBasic,&data,
                                            FindExSearchLimitToDirectories,nullptr,FIND_FIRST_EX_LARGE_FETCH);
        DWORD error=ERROR_SUCCESS;
        if (handle==INVALID_HANDLE_VALUE) error=GetLastError();
        if (handle!=INVALID_HANDLE_VALUE) {
            do {
                if (branch.use_count()==1) {
                    FindClose(handle);
                    return;
                }
                const auto attr=data.dwFileAttributes;
                if (!(attr&FILE_ATTRIBUTE_DIRECTORY) || (visibilityOf(attr)&~showHidden)) continue;
                if (wcscmp(data.cFileName,L".")==0 || wcscmp(data.cFileName,L"..")==0) continue;
                branch->children.push_back({path/data.cFileName,depth,-1,-1,bool(attr&FILE_ATTRIBUTE_REPARSE_POINT)});
            } while (FindNextFileW(handle,&data));
            error=GetLastError();
            FindClose(handle);
        }
        const bool complete=error==ERROR_NO_MORE_FILES || error==ERROR_FILE_NOT_FOUND;
        branch->status=complete?Text::NoChildren:Text::Unreadable;
        std::sort(branch->children.begin(),branch->children.end(),[](const TreeItem& a,const TreeItem& b) {
            return StrCmpLogicalW(a.path.c_str(),b.path.c_str())<0;
        });
        branch->ready=true;
        PostMessageW(window,BranchReady,0,0);
    }).detach();
    tree.insert(first,TreeItem{{},depth});
    if (!animate) finishFold();
}

void Window::insertBranches() {
    for (int i=int(tree.size())-1;i>=0;--i) {
        const auto branch=tree[i].branch;
        if (!branch || branch->inserted || !branch->ready) continue;
        branch->inserted=true;
        auto& children=branch->children;
        if (children.empty()) continue;
        const int added=int(children.size())-1;
        if (foldIndex==-1 || (i>=foldIndex && i<=foldIndex+foldCount && foldIndex>=0)) foldCount+=added;
        if (foldIndex>i) foldIndex+=added;
        const auto first=tree.begin()+i+1;
        *first=std::move(children.front());
        tree.insert(first+1,std::make_move_iterator(children.begin()+1),std::make_move_iterator(children.end()));
        vector<TreeItem>().swap(children);
    }
    hits.clear();
    previousHover=hover=-1;
    InvalidateRect(hwnd,&sidebar,FALSE);
}

void Window::drawSidebar(HDC dc) {
    const int step=px(34), height=px(32), gap=px(10), right=sidebar.right-px(8);
    const int quick=px(39);
    const RECT view{0,0,sidebar.right,sidebar.bottom-px(52)};
    const int computer=quick+step*(1+int(pins.size()))+gap;
    const int count=computerExpanded?int(tree.size()):0;
    const float progress=foldFrom+(float(opening)-foldFrom)*treeMotion.value;
    const int folded=treeMotion.duration?foldCount:0;
    const int extent=std::min(folded*step,int(view.bottom));
    const int shown=int(progress*extent);
    const int hiddenHeight=folded*step-shown;
    const int foldTop=computer+(foldIndex+2)*step;
    const int tagsTop=computer+(1+count)*step+gap+height-hiddenHeight;
    const int tools=tagsTop+(tagsExpanded?(allTags+1)*step:0)+gap+height;
    const int workspaces=tools+3*step+gap+height;
    maxScroll=std::max(0,workspaces+(1+int(spaces.size()))*step+gap-int(view.bottom));
    scroll=std::min(scroll,maxScroll);
    const int begin=std::max(0,(scroll-computer-step)/step);
    const int end=std::min(count,(scroll+int(view.bottom)-computer+hiddenHeight)/step);
    const auto treeY=[&](int i) {
        return computer+(1+i)*step-(i>foldIndex+folded?hiddenHeight:0);
    };
    const auto nextRow=[&](int i) {
        if (folded && i>foldIndex && i<=foldIndex+folded && treeY(i)+step>=foldTop+shown)
            return foldIndex+folded+1;
        return i+1;
    };
    const int saved=SaveDC(dc);
    const auto first=hits.size();
    IntersectClipRect(dc,0,0,sidebar.right,view.bottom);
    int selected=-1;
    if (tool==Tool::Computer) selected=computer;
    if (tool==Tool::Tags && tagsExpanded) selected=tagsTop+tagFilter*step;
    if (tool==Tool::Compare) selected=tools;
    if (tool==Tool::Space) selected=tools+step;
    if (tool==Tool::Shell && archivePath.empty()) selected=tools+2*step;
    if (tool==Tool::Browse) {
        const auto current=[&](const Path& path) {return !_wcsicmp(path.c_str(),tab().path.c_str());};
        if (current(places[0].path)) selected=quick;
        for (int i=0;i<int(pins.size()) && selected<0;++i)
            if (current(pins[i])) selected=quick+(1+i)*step;
        int ancestor=-1;
        for (int i=begin;i<end && selected<0;i=nextRow(i)) {
            const auto& path=tree[i].path;
            if (current(path)) selected=treeY(i);
            if (!path.empty() && PathIsPrefixW(path.c_str(),tab().path.c_str())) ancestor=treeY(i);
        }
        if (selected<0) selected=ancestor;
    }
    if (selected!=sideTarget) {
        sideFrom=sideTarget<0?selected-px(12):sideFrom+int((sideTarget-sideFrom)*sideMotion.value);
        sideTarget=selected;
        if (treeMotion.duration) sideFrom=selected;
        if (selected>=0 && sideFrom!=selected) play(sideMotion,430);
    }
    const int lensTop=sideFrom+int((selected-sideFrom)*sideMotion.value);
    if (selected>=0) {
        const int y=lensTop-scroll;
        const float pulse=tool==Tool::Browse?4*pathMotion.value*(1-pathMotion.value):0;
        const int inset=int(px(4)*std::max(pulse,4*sideMotion.value*(1-sideMotion.value)));
        if (y+height>0 && y<sidebar.bottom)
            glass(dc,{px(8)+inset,y-inset,right-inset,y+height+inset},Material::Selection);
    }
    const auto group=[&](int top,LPCWSTR name) {
        label(dc,{px(20),top-height-scroll,right,top-scroll},name,captionFont,muted);
    };
    const auto row=[&](int top,Command cmd,int index,const wstring& icon,const wstring& name,int left) {
        const int y=top-scroll;
        if (y+height<=0 || y>=sidebar.bottom) return;
        button(dc,{left,y,right,y+height},cmd,active,index,icon,name,top==selected);
    };
    const auto arrow=[&](int top,int left,int index,bool expanded,Command command=TreeToggle) {
        const int y=top-scroll;
        if (y+height<=0 || y>=sidebar.bottom) return;
        RECT box{left-px(20),y,left,y+height};
        const bool hot=hover==int(hits.size());
        auto target=box;
        if (command==ToggleTags) target.left=gap;
        hits.push_back({target,command,active,index,true});
        const float amount=command==TreeToggle && index==foldIndex?progress:float(expanded);
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.TranslateTransform((box.left+box.right)*.5f,(box.top+box.bottom)*.5f);
        g.RotateTransform(90.f*amount);
        g.ScaleTransform(dpi/96.f,dpi/96.f);
        Gdiplus::Pen pen(Gdiplus::Color(night?0xffd2d6dc:hot || top==selected?0xff151515:0xff737373),1.55f);
        pen.SetLineJoin(Gdiplus::LineJoinRound);
        const Gdiplus::Point shape[]{{-2,-4},{2,0},{-2,4}};
        g.DrawLines(&pen,shape,3);
    };
    group(quick,tr(Text::QuickAccess));
    row(quick,Place,0,places[0].icon,tr(places[0].name),gap);
    for (int i=0;i<int(pins.size());++i) {
        const auto& path=pins[i];
        row(quick+(i+1)*step,Place,int(places.size())+i,L"\uE840",
            path.has_filename()?path.filename().native():path.native(),gap);
    }

    arrow(computer,px(28),-1,computerExpanded);
    row(computer,ShowTool,int(Tool::Computer),L"\uE7F4",tr(Text::Computer),px(28));
    for (int i=begin;i<end;i=nextRow(i)) {
        const auto& item=tree[i];
        const int top=treeY(i);
        const bool revealing=folded && i>foldIndex && i<=foldIndex+folded;
        if (revealing && top+height>foldTop+shown) continue;
        const int slide=revealing?int((1-progress)*px(16)):0;
        const int left=px(28+std::min(item.depth,5)*14)+slide;
        if (item.path.empty()) {
            const auto& parent=*tree[i-1].branch;
            label(dc,{left,top-scroll,right,top-scroll+height},
                  tr(parent.inserted?parent.status:Text::Reading),captionFont,muted);
            continue;
        }
        if (!item.link) arrow(top,left,i,bool(item.branch));
        if (item.place>=0) {
            const auto& place=places[item.place];
            row(top,Place,item.place,place.icon,tr(place.name),left);
            continue;
        }
        if (item.drive>=0) {
            row(top,DriveOpen,item.drive,L"\uEDA2",drives[item.drive].title(),left);
            continue;
        }
        row(top,TreeOpen,i,L"\uE8B7",item.path.filename().native(),left);
    }

    group(tagsTop,tr(Text::Tags));
    arrow(tagsTop-height,right-px(4),0,tagsExpanded,ToggleTags);
    if (tagsExpanded) {
        for (int i=0;i<=allTags;++i)
            row(tagsTop+i*step,ShowTag,i,L"\uE8EC",tr(tagNames[i]),gap);
    }
    group(tools,tr(Text::Tools));
    row(tools,ShowTool,int(Tool::Compare),L"\uE8AB",tr(Text::Compare),gap);
    row(tools+step,ShowTool,int(Tool::Space),L"\uEB05",tr(Text::Space),gap);
    row(tools+2*step,RecyclePage,0,L"\uE74D",tr(Text::Bin),gap);
    group(workspaces,tr(Text::Workspaces));
    for (int i=0;i<int(spaces.size());++i)
        row(workspaces+step*i,LoadSpace,i,L"\uE8B7",spaces[i].name,gap);
    row(workspaces+step*int(spaces.size()),SaveSpace,0,L"\uE74E",tr(Text::SaveWorkspace),gap);
    for (size_t n=first;n<hits.size();++n) IntersectRect(&hits[n].rect,&hits[n].rect,&view);
    if (maxScroll>0) {
        const int length=MulDiv(view.bottom,view.bottom,view.bottom+maxScroll);
        const int top=MulDiv(scroll,view.bottom-length,maxScroll);
        fill(dc,{sidebar.right-px(4),top,sidebar.right-px(1),top+length},RGB(192,192,192));
    }
    RestoreDC(dc,saved);
    fill(dc,{px(16),view.bottom,sidebar.right-px(16),view.bottom+1},line);
    button(dc,{gap,view.bottom+px(8),right,sidebar.bottom-px(8)},Settings,active,0,L"\uE713",tr(Text::Settings));
    static const wstring version=L"v"+wstring(currentVersion());
    const bool hasUpdate=updates.notify();
    label(dc,{px(106),view.bottom,right-px(hasUpdate?30:14),sidebar.bottom},version,captionFont,muted,DT_RIGHT);
    if (hasUpdate) tagDot(dc,right-px(18),(view.bottom+sidebar.bottom)/2,px(9),0);
}

void Window::drawComputer(HDC dc) {
    const int left=content.left+px(26), right=content.right-px(26), width=right-left;
    const int top=px(58), bottom=content.bottom+px(32);
    const int gap=px(16), step=px(116);
    const int columns=std::clamp((width+gap)/px(314),1,4);
    const int rows=(int(drives.size())+columns-1)/columns;
    const int folders=std::clamp(width/px(166),2,3);
    const int folderRows=(int(places.size())-2+folders)/folders;
    const int needed=px(122)+rows*step+folderRows*px(60);
    computerMaxScroll=std::max(0,needed-(bottom-top));
    computerScroll=std::min(computerScroll,computerMaxScroll);
    const int saved=SaveDC(dc);
    const auto first=hits.size();
    const RECT view{content.left,top,content.right,bottom};
    IntersectClipRect(dc,view.left,top,view.right,bottom);
    const int heading=top+px(16)-computerScroll;
    label(dc,{left,heading,right,heading+px(32)},tr(Text::Devices),strong,ink);
    button(dc,{right-px(206),heading,right,heading+px(32)},MapDrive,active,0,L"\uE8CE",tr(Text::MapDrive));
    const int grid=heading+px(40);
    for (int i=0;i<int(drives.size());++i) {
        const int y=grid+(i/columns)*step;
        if (y>=bottom || y+step<=top) continue;
        const int x=left+(width+gap)*(i%columns)/columns;
        const int edge=left+(width+gap)*(i%columns+1)/columns-gap;
        const RECT card{x,y,edge,y+step-gap};
        const auto& drive=drives[i];
        const auto& volume=*drive.volume;
        const bool ready=volume.ready;
        const bool hot=hover==int(hits.size());
        hits.push_back({card,DriveOpen,active,i,true});
        glass(dc,card,Material::Card);
        if (hot) glass(dc,card,Material::Hover,hoverMotion.value*.55f);
        const bool narrow=edge-x<px(284);
        const int start=x+px(narrow?52:64), end=edge-px(narrow?10:16);
        if (ready && volume.icon)
            DrawIconEx(dc,x+px(narrow?8:15),y+px(30),volume.icon,px(38),px(38),0,nullptr,DI_NORMAL);
        if (!ready || !volume.icon)
            label(dc,{x,y,start,y+px(100)},L"\uEDA2",titleFont,accent,DT_CENTER);
        if (!ready || !volume.total) {
            label(dc,{start,y+px(16),end,y+px(48)},drive.title(),strong,ink);
            label(dc,{start,y+px(48),end,y+px(80)},ready?tr(Text::NoCapacity):tr(Text::Reading),captionFont,muted);
            continue;
        }
        const double used=1.-double(volume.free)/volume.total;
        const bool low=used>=.9;
        label(dc,{start,y+px(10),end-px(46),y+px(40)},drive.title(),strong,ink);
        label(dc,{end-px(46),y+px(10),end,y+px(40)},to_wstring(int(used*100+.5))+L"%",
              low?strong:captionFont,low?accent:muted,DT_RIGHT);
        {
            using namespace Gdiplus;
            Graphics graphics(dc);
            graphics.SetSmoothingMode(SmoothingModeAntiAlias);
            const float thickness=float(px(8)), radius=thickness/2;
            const float lineY=float(y+px(50));
            Pen track(Color(night?0xff414348:0xffe6e6e6),thickness);
            Pen bar(night?Color(0xffe3e4e6):low?Color(0xff000000):Color(0xff282828),thickness);
            for (auto pen:{&track,&bar}) pen->SetLineCap(LineCapRound,LineCapRound,DashCapRound);
            graphics.DrawLine(&track,start+radius,lineY,end-radius,lineY);
            if (used>0) graphics.DrawLine(&bar,start+radius,lineY,
                start+radius+float(used)*(end-start-thickness),lineY);
        }
        const auto capacity=low?tr(Text::LowSpace)+formatSize(volume.free)+L" / "+formatSize(volume.total):
            formatSize(volume.free)+tr(Text::FreeOf)+formatSize(volume.total);
        label(dc,{start,y+px(59),end,y+px(88)},capacity,captionFont,low?accent:muted);
    }
    const int folderTop=grid+rows*step+px(15);
    label(dc,{left,folderTop,right,folderTop+px(32)},tr(Text::Folders),strong,ink);
    for (int i=1;i<int(places.size());++i) {
        const int col=(i-1)%folders;
        const int x=left+(width+gap)*col/folders;
        const int edge=left+(width+gap)*(col+1)/folders-gap;
        const int y=folderTop+px(40)+(i-1)/folders*px(60);
        const RECT box{x,y,edge,y+px(46)};
        glass(dc,box,Material::Card);
        button(dc,box,Place,active,i,places[i].icon,tr(places[i].name));
    }
    for (size_t i=first;i<hits.size();++i) IntersectRect(&hits[i].rect,&hits[i].rect,&view);
    if (computerMaxScroll) {
        const int length=MulDiv(bottom-top,bottom-top,needed);
        const int y=top+MulDiv(computerScroll,bottom-top-length,computerMaxScroll);
        fill(dc,{content.right-px(6),y,content.right-px(2),y+length},RGB(192,192,192));
    }
    RestoreDC(dc,saved);
}
