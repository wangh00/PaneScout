#pragma once
#include "search/index.h"
#include "operations/folder_sizes.h"
#include <unordered_set>
#include <map>
#include <wrl/client.h>

constexpr Text tagNames[]{Text::TagRed,Text::TagOrange,Text::TagYellow,Text::TagGreen,
                          Text::TagBlue,Text::TagPurple,Text::TagGray,Text::AllTags};
constexpr int allTags=int(std::size(tagNames))-1;
constexpr UINT tagMenuBase=720;
struct PathOrder {
    bool operator()(const Path& a,const Path& b) const {return _wcsicmp(a.c_str(),b.c_str())<0;}
};
struct FileTag {
    unsigned mask=0;
    DWORD serial=0;
    Bytes id=0;
    bool replaced=false;
    bool operator==(const FileTag&) const = default;
};
using TagMap=std::map<Path,vector<FileTag>,PathOrder>;
using PinIDs=std::map<Path,FileTag,PathOrder>;
struct TagReview {
    TagMap before,after;
    vector<Path> pins,updated;
    PinIDs ids,resolved;
    std::atomic_bool ready=false;
};

enum Command {
    NewFolder = 100, Cut, Copy, Paste, Rename, Recycle, More, Dual, Preview, Tasks,
    Back, Forward, Up, Refresh, Search, ClearFilter, Pin, NewTab, CloseTab, SwitchTab,
    Place, SaveSpace, LoadSpace, RemoveSpace, Open, Reveal, Properties, CopyPath,
    CopyAcross, MoveAcross, NewWindow, Hidden, Extensions, Compact, Undo, Redo, Restore, PermanentDelete, Shortcut, Stop, CancelPending,
    Details, SmallIcons, MediumIcons, LargeIcons, ExtraIcons, ListMode, TilesMode, ContentMode, GroupDates, CrumbMenu, PauseJob, CancelJob,
    PreviousPage, NextPage, PlayMedia, SortName, SortDate, SortType, SortSize, ShowDate, ShowType, ShowSize,
    Splitter, PreviewSplitter, TabMenu, NewFile, Fast, Scope, Reindex, SearchHelp,
    TreeToggle, TreeOpen, DriveOpen, RefreshDrives, OpenWith, ChooseApp, ShellMenu, ShellAction, FolderAction, ArchiveAction,
    CompressZip, Extract, ExtractTo, Settings, MeasureFolder, ShowTool, PickRoot, PickRight, ScanAgain, CancelScan, FilterReport,
    LocateItem, CopyTagged, MoveTagged, RenameTagged,
    SpaceUp, SpaceDrill, SpaceThreshold, SpacePreview, SpaceSkipped, LocateRight, ShowTag, EditTags, RemoveTag, OpenTagged, ToggleTags,
    RecyclePage, ShellBack, BinRestore, BinDelete, BinEmpty, ZipCopy, ShellRefresh,
    DriveMenu, DriveEject, DriveDisconnect, DriveShell, DriveRename, DriveSpace, DriveSearch,
    NewMenu, Templates, CheckItems, SelectNone, InvertSelection, DropMenu, InfoPane,
    GroupNone, GroupName, GroupType, GroupSize, ShowCreated, ShowAttr, ShowPixels, ShowDuration,
    ShowTaken, ShowArtist, ShowAlbum, ShowBitrate, ShowAuthor, ShowTitle, ShowRating, ShowOwner, ShowAllocated, ShowCloud, ShowPath,
    ShowProtected, MapDrive, TerminalCmd, TerminalPS, TerminalWT, FullScreen, ColumnFilter, History, PortableDevices, NetworkPage, UsePane,
    NetworkPlaces, TabActions, RetryTask, ViewGeneral, ViewPictures, ViewMusic, ViewVideos,
    PasteLink, QueueMenu, UnlockDrive, ListOnly, EditQuickAccess, MoreResults, QuickMenu, GroupParent, ShareFiles, EditTitle, EditAuthor, EditRating,
    SaveSearch, LoadSearch, RemoveSearch, SyncFolders, FileHashes, RemoteConnections, RemoteUpload, RemoteDownload, EditColumnFilter, ClearCriterion,
    PairNav, SwapViews, FlatFiles, ExportRows, ExportPicked, FileTimes, HardLink, SymbolicLink, Junction, CompareOptions,
    FitImage, OriginalImage, RotateImage, PanImage, TextOptions, FindPreview, WrapPreview, NumberPreview
};

struct CommandOption {
    Command action;
    Text label;
    LPCWSTR name;
    WORD key=0;
    bool hidden=false;
};

inline constexpr auto defaultCommands=std::to_array<CommandOption>({
    {FileHashes,Text::FileHashes,L"hash",MAKEWORD('H',HOTKEYF_CONTROL|HOTKEYF_SHIFT)},
    {NewFolder,Text::NewFolder,L"newFolder",MAKEWORD('N',HOTKEYF_CONTROL|HOTKEYF_SHIFT)},
    {NewFile,Text::NewFile,L"newFile"},
    {Rename,Text::Rename,L"rename",VK_F2},
    {Preview,Text::QuickPreview,L"preview",MAKEWORD('P',HOTKEYF_ALT)},
    {InfoPane,Text::InfoPane,L"details",MAKEWORD('P',HOTKEYF_ALT|HOTKEYF_SHIFT)},
    {Properties,Text::Properties,L"properties",MAKEWORD(VK_RETURN,HOTKEYF_ALT)},
    {Reveal,Text::Reveal,L"reveal"},
    {ShareFiles,Text::ShareFiles,L"share"},
    {CompressZip,Text::Compress,L"zip"},
    {PasteLink,Text::PasteLink,L"pasteLink",MAKEWORD('V',HOTKEYF_CONTROL|HOTKEYF_SHIFT)},
    {Search,Text::FindRecursive,L"search",MAKEWORD('F',HOTKEYF_CONTROL|HOTKEYF_SHIFT)},
    {Fast,Text::QuickSearch,L"fast",MAKEWORD('K',HOTKEYF_CONTROL)},
    {SaveSearch,Text::SaveSearch,L"saveSearch",MAKEWORD('S',HOTKEYF_CONTROL)},
    {SaveSpace,Text::SaveWorkspaceMenu,L"saveSpace"},
    {InvertSelection,Text::Invert,L"invert",MAKEWORD('I',HOTKEYF_CONTROL)},
    {SelectNone,Text::SelectNone,L"selectNone"},
    {CheckItems,Text::CheckItems,L"checkItems"},
    {Hidden,Text::ShowHidden,L"hidden"},
    {ShowProtected,Text::ShowProtected,L"protected"},
    {Extensions,Text::ShowExtensions,L"extensions"},
    {Compact,Text::Compact,L"compact"}
});
wstring shortcutName(WORD key);
bool shortcutAllowed(WORD key);

inline constexpr Text extraHeaders[]{Text::Created,Text::Attributes,Text::Pixels,Text::Duration,Text::Taken,
    Text::Artist,Text::Album,Text::Bitrate,Text::Author,Text::DocTitle,Text::Rating,Text::FileOwner,
    Text::Allocated,Text::CloudStatus};
constexpr int columnCount=5+int(std::size(extraHeaders));
constexpr int pathColumnBit=1<<(columnCount-2);
constexpr int extraMask=pathColumnBit-128;
constexpr int lazyColumns=extraMask|104;

struct FolderView {
    bool operator==(const FolderView&) const = default;
    int sort=0;
    bool descending=false;
    int grid=0;
    int group=0;
    std::unordered_set<wstring> collapsed;
    std::array<int,columnCount> widths{};
    std::array<int,columnCount> positions{0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18};
    int columns=7;
};

struct OfflineDrive {
    Path root;
    DWORD serial;
};

struct Location : FolderView, RowFilters {
    std::shared_ptr<const OfflineDrive> offline;
    Path path;
    size_t resultLimit=searchPage;
    bool recursive = false, fast = false;
    wstring expression;
    int scope = 0;
    bool searching() const { return recursive || fast; }
    bool canSaveSearch() const { return searching() || !filter.empty() || !filters.empty(); }
    Query query;
    bool viewLoaded=false;
    std::unordered_set<wstring> selection;
    Path top;

    bool downloads=false;
};

struct SuspendedLocation {
    Location location;
    Path root;
    DWORD serial;
    bool reopen;
};

struct Tab : Location {
    bool pinned=false;
    std::shared_ptr<const SuspendedLocation> suspended;
    std::deque<Location> previous,next;
    explicit Tab(Path initial) { setPath(std::move(initial)); }
    void setPath(Path destination);
};

struct Pane {
    HWND list{}, address{}, filter{}, empty{};
    vector<Tab> tabs;
    vector<std::pair<RECT,Path>> crumbs;
    bool addressReady=false;
    int hotCrumb=-1;
    vector<RECT> arrows;
    std::deque<Entry> headings;
    Path renameNew;
    Bytes selectionBytes=0;
    int counted=0, lastCounted=-1;
    bool incomplete=false;
    void countSelection(bool restart);
    vector<int> groupRows;
    HIMAGELIST gridImages{};
    int gridSide=0,groupColumns=1;
    int gridColumns() const;
    bool scrolling=false,restoringResults=false;
    int tabWheel=0;
    void populateRows();
    void updateSizeRows();
    bool grouped() const;
    int firstVisible() const;
    int itemAt(POINT point) const;
    void checkpoint();
    vector<Tab> closed;
    int index = 0;
    Tab& current() { return tabs[index]; }
    std::shared_ptr<Scan> scan;
    std::shared_ptr<Analysis> sizing;
    bool manualSize=false, verifySizes=false;
    size_t lastSizeRow=0;
    ULONGLONG nextExpiry=0;
    std::shared_ptr<FastSearch> engine;
    vector<const Entry*> order, visible, nextPage;
    std::shared_ptr<Batch> remainder;
    bool beyondPage=false;
    void appendPage();
    void takeResults(Batch& batch);
    std::unordered_set<wstring> otherTypes;
    MediaValues media;
    bool loading = false, rebuilding = false, failed = false, entering = true;
    bool returning = false,searchBar=false, snapshotOnly=false;
    wstring summary;
    size_t scanned=0;
    unsigned skipped=0;
    bool limited=false, stopped=false;
    RECT area{}, addressBox{}, filterBox{};
    int width = 0;
    std::array<int,columnCount> columns{};
    vector<Path> selected(bool filesOnly=false) const;
    void remember();
    void snapshot(Location& location) const;
    void stopIndex();
    void stop(bool keepIndex = false);
    void rebuild(bool restore);
    void consume();
};

struct Workspace {
    bool computer=false;
    int active=0;
    wstring name;
    bool dual = false;
    int split = 50;
    std::array<vector<Tab>, 2> tabs;
    std::array<int, 2> index{};
};

struct PlaceItem {
    Text name;
    wstring icon;
    Path path;
};

constexpr UINT PlanReady=WM_APP+34;
constexpr UINT NetworkReady=WM_APP+30, PinsReady=WM_APP+31;
constexpr UINT ViewChanged=WM_APP+32, FileActionDone=WM_APP+33;
constexpr UINT SettingsChanged=WM_APP+26, TagRenamed=WM_APP+28, TagsReviewed=WM_APP+29;
void notifySettings(HWND source);
constexpr UINT DriveReady = WM_APP + 6;
constexpr UINT BranchReady = WM_APP + 7;
constexpr UINT AnimationFrame = WM_APP + 10;
constexpr UINT IconsReady = WM_APP + 12;
constexpr UINT AssociationsChanged = WM_APP + 13;

constexpr UINT MetadataReady=WM_APP+18, TemplatesReady=WM_APP+19;
constexpr UINT PrepareRename=WM_APP+14, RenameDone=WM_APP+15, CrumbsReady=WM_APP+16, GridReady=WM_APP+17;
struct CrumbResult {
    unsigned generation;
    POINT point;
    vector<Path> paths;
};

struct Volume {
    UINT kind=DRIVE_UNKNOWN;
    bool usb=false,locked=false;
    DWORD disk=MAXDWORD, serial=0, priorSerial=0;
    ULONGLONG started=GetTickCount64();
    Text type=Text::Disk;
    wstring name;
    Bytes total=0, free=0;
    HICON icon{};
    std::atomic_bool ready=false;
    ~Volume() { if (icon) DestroyIcon(icon); }
};

struct Drive {
    Path path;
    std::shared_ptr<Volume> volume;
    wstring title() const;
    DWORD serial() const {return volume->ready?volume->serial:volume->priorSerial;}
    UINT kind() const { return volume->ready?volume->kind:GetDriveTypeW(path.c_str()); }
};

struct Branch;
struct TreeItem {
    Path path;
    int depth=1, place=-1, drive=-1;
    bool link=false;
    std::shared_ptr<Branch> branch;
};

struct Branch {
    vector<TreeItem> children;
    Text status=Text::Reading;
    std::atomic_bool ready=false;
    bool inserted=false;
};

struct Hit {
    RECT rect;
    Command command;
    int side, index;
    bool enabled;
};

struct PreviewData {
    std::mutex lock;
    bool ready = false;
    wstring text;
    vector<DWORD> pixels;
    int width = 0, height = 0;
    unsigned page=0,pages=0;
    int sourceWidth=0,sourceHeight=0;
    bool media=false,textFile=false;
};
struct PreviewQueue;
struct Playback;
struct FileIcons;
struct GridCache;
struct PropertyQueue;
wstring fileDetails(const Entry& item,unsigned tags);

struct Change {
    Path before, after;
    DWORD volume=0;
    Bytes id=0;
    FILETIME written{};
    bool directory=false;
    std::shared_ptr<ITEMIDLIST> recycled;
    Bytes contents=0;
};
using Changes = vector<Change>;

struct FileEdit {
    Command action;
    Changes changes;
    TagMap tags;
    bool gap=false,blocked=false;
    HWND origin{};
};

struct Attachments {
    Microsoft::WRL::ComPtr<IAgileReference> data;
    vector<Bytes> sizes;
};

struct FolderSync {
    struct Item {
        Bytes size,oldSize;
        FILETIME modified,oldModified;
        bool directory,replace;
        std::string remoteTag;
    };
    Path root;
    vector<Item> items;
    Bytes bytes=0;
    size_t replacements=0;
};

struct Transfer;
struct TransferPlan;
struct Job {
    Command action;
    vector<Path> sources;
    Path target;
    DWORD clipboardSequence = 0;
    Command playback{};
    unsigned long long revision=0;
    size_t undoDepth=0;
    Changes expected;
    TagMap savedTags;
    bool disconnected=false;
    unsigned number=0;
    DWORD retryVolume=0;
    Bytes retryId=0;
    std::shared_ptr<Attachments> attachments;
    Path archiveMember;
    std::shared_ptr<FolderSync> sync;
    Bytes remoteRevision=0;
    bool retryRemote=false;
    bool started=false;
    std::shared_ptr<Transfer> progress;
    std::shared_ptr<TransferPlan> plan;
    bool uses(const Path& root) const;
    void paths(const std::function<void(const Path&,bool)>& visit) const;
    std::shared_ptr<void> reserve() const;
};
Job planSync(const Analysis& report,const vector<size_t>& rows,bool toRight,bool replace);
struct Result {
    Text state;
    Path source, actual;
    DWORD createError=ERROR_SUCCESS;
    wstring detail;
    std::shared_ptr<ITEMIDLIST> recycled;
    struct Retry {
        Command action;
        Path target;
        Bytes remoteRevision;
    };
    std::shared_ptr<const Retry> retry;
    DWORD volume=0;
    Bytes id=0;
    wstring message() const { return tr(state)+detail; }
};
bool shareBusy(const Path& path);
struct Transfer {
    std::shared_ptr<void> reservation;
    std::mutex lock;
    vector<Result> results;
    Changes moves;
    Changes created;
    std::atomic_size_t done = 0;
    std::mutex progressLock;
    wstring currentFile;
    void showFile(LPCWSTR path);
    std::atomic_bool paused=false,cancelled=false;
    std::atomic<Bytes> bytes=0,total=0,limit=0;
    Bytes lastLimit=0,remainder=0;
    ULONGLONG deadline=0;
    bool progress(Bytes value);
    std::atomic_uint work=0,completedWork=0;
    bool proceed() {
        paused.wait(true);
        return !cancelled;
    }
};
void runTransfer(HWND hwnd, Job job, std::shared_ptr<Transfer> transfer);
const Path& systemTar();
Path duplicateArchiveName(const vector<Path>& paths);
bool canExtract(const Path& source);
bool browsableArchive(const Path& path);
Result extractArchive(const Job& job,Transfer& transfer);

bool validName(const wstring& name);
DWORD createSymbolicLink(const Path& link,const Path& source,DWORD options);
bool applyNames(HWND parent, Changes& changes, bool reverse);
wstring prompt(HWND parent, LPCWSTR caption, const wstring& initial);

enum class Material;
struct Popup;
struct Menu;
struct ShellSession;

struct Transition {
    double start=0;
    int duration=0;
    float value=1;
};

struct ListSnapshot {
    ListSnapshot()=default;
    ListSnapshot(const ListSnapshot&)=delete;
    ListSnapshot& operator=(const ListSnapshot&)=delete;
    HDC dc{};
    RECT area{};
    void reset();
    void allocate(HDC source,RECT size);
    void capture(HWND list);
    ~ListSnapshot() { reset(); }
};

struct Window {
    HWND hwnd{}, previewText{}, log{}, results{}, tooltips{};
    HFONT font{}, strong{}, icons{}, captionFont{}, mono{}, titleFont{}, symbolSmall{};
    HIMAGELIST images{};
    std::shared_ptr<FileIcons> fileIcons;
    std::shared_ptr<GridCache> thumbnails;
    std::shared_ptr<PropertyQueue> properties;
    wstring metadataCell(Pane& p,const Entry& item,int column);
    UINT_PTR gridUpdate=0,metadataUpdate=0;
    void arrangeView(Pane& p);
    LRESULT drawGrid(Pane& p,NMLVCUSTOMDRAW& draw);
    void changeView(Command action);
    void filterMenu(int side,int column,POINT point);
    void setFilter(int option);
    int filterColumn=0;
    vector<wstring> choices;
    WINDOWPLACEMENT placement{sizeof(WINDOWPLACEMENT)};
    bool fullscreen=false;
    void terminal(Command action);
    Microsoft::WRL::ComPtr<ITaskbarList3> taskbar;
    void transferProgress();
    ULONG associationWatch{},renameWatch{};
    int dpi = 96, active = 0, split = 50, previewWidth = 300;
    Microsoft::WRL::ComPtr<IExplorerBrowser> browser;
    Microsoft::WRL::ComPtr<IShellItem> shellRoot;
    Path archivePath, driveTarget;
    Tool shellReturn=Tool::Browse;
    Command shellPage=RecyclePage;
    wstring shellTitle() const;
    bool browseArchive(const Path& source);
    void openShell(const Path& zip={},Command page=RecyclePage,PCIDLIST_ABSOLUTE server=nullptr);
    struct NetworkRequest {
        Path path;
        int side;
        bool server,typed;
        Path shortcut;
        std::atomic_bool ready=false;
        HRESULT status=S_OK;
        DWORD attributes=0;
        std::atomic_bool unreachable=false;
        PIDLIST_ABSOLUTE id=nullptr;
        ~NetworkRequest() { CoTaskMemFree(id); }
    };
    std::shared_ptr<NetworkRequest> networkRequest;
    void networkReady();
    void networkPlaces();
    void connections(int choice=-1);
    bool remoteCommand(Command action);
    void rememberAddress(const Path& path);
    void closeShell();
    void shellCommand(Command action);
    void driveMenu(const Path& root,POINT screen);
    void driveCommand(Command action);
    void openLocation(Path path,bool typed=false,Path shortcut={});
    void openResolved(const Path& path,DWORD attributes,bool typed);
    void addressInput(wstring text);
    struct Template { wstring extension; Path source; vector<BYTE> bytes; wstring name; };
    struct TemplateList {
        unsigned generation;
        POINT origin;
        vector<Template> items;
    };
    vector<Template> templates;
    void templateMenu(POINT point);
    void showTemplates(TemplateList& list);
    void createItem(Command action,int index);
    inline static int theme=0;
    bool checkItems=false, infoPane=false;
    void drawCheck(HDC dc,RECT icon,bool selected);
    Path dropPath;
    vector<Path> dropSources;
    int hover = -1, drag = 0, scroll = 0, maxScroll = 0;
    bool dual = false, preview = false, tasks = false;
    unsigned hidden=0;
    bool extensions = true, compact = false, syncing = false, editing = false;
    SizeMode sizeMode=SizeMode::Smart;
    bool sizeHdd=false, sizeNetwork=false;
    Pane panes[2];
    RECT sidebar{}, previewRect{}, content{};
    vector<PlaceItem> places;
    inline static vector<Window*> liveWindows;
    inline static vector<Path> ejecting;
    vector<Path> fixedRoots() const;
    inline static DWORD pendingVolumes=0, removedVolumes=0;
    vector<Drive> drives;
    vector<TreeItem> tree;
    bool sidebarFocus=false;
    int treeCursor=-1, cardCursor=-1;
    int sideCursor=0; // Negative rows precede the tree, positive rows follow it.
    Path revealTree,expandChildren;
    void revealBranch();
    bool navigationKey(UINT key,bool shift);
    bool computerExpanded=false;
    bool tagsExpanded=true;
    int computerScroll=0, computerMaxScroll=0;
    vector<Path> pins, crumbChoices, addresses;
    int menuTab=0;
    void moveTab(int side,int index,Window* target,int to);
    void tabAction(int action);
    void quickMenu(const Path& path,POINT point);
    void togglePin(Path path);
    Path quickTarget;
    PinIDs pinIDs;
    bool pinUnavailable(const Path& path) const;
    void retryTask();
    unsigned nextJob=0;
    void paste(const Path& destination,bool link);
    void virtualPaste(const Path& destination);
    void pasteContent(const Path& destination);
    void exportRows(bool selected);
    void fileTimes();
    void createLink(Command type);
    void sidebarMenu(const Path& path,POINT screen,bool extended);
    std::map<Path,FolderView,PathOrder> views;
    std::array<CommandOption,defaultCommands.size()> commands=defaultCommands;
    std::map<Path,FolderView,PathOrder> pendingViews;
    void applyViews(const std::map<Path,FolderView,PathOrder>& previous);
    void saveView(Pane* changed=nullptr);
    void flushViews();
    void openTab(Path path);
    void crumbMenu(int side,int index);
    unsigned crumbGeneration=0;
    void showCrumbs(CrumbResult& result);
    void finishDrag(POINT point);
    int dragSide=0, dragIndex=0, dragTarget=-1;
    POINT dragStart{};
    bool moving=false;
    Change inlineName;
    void beginRename(int side,int row);
    void finishRename(int side,LPCWSTR name,int next=-1);
    void shareFiles(const vector<Path>& paths);
    std::shared_ptr<struct ShareSession> sharing;
    void editProperty(const Path& path,Command action);
    void fileHashes(vector<Path> paths);
    void multiProperties(const vector<Path>& paths);
    vector<Workspace> spaces;
    using Presets=std::map<wstring,vector<wstring>>;
    Presets renameRules,compareRules;
    void preset(HWND dialog,int action,bool rename);
    bool quickCompare=false;
    wstring exclusions;
    void compareOptions();
    wstring startSpace;
    Path newTabPath;
    wstring indexExclusions;
    bool paired=false;
    Path pairRoot[2], following[2];
    void followPane();
    void swapPanes();
    vector<std::pair<wstring,Tab>> searches;
    vector<Hit> hits;
    std::shared_ptr<PreviewQueue> previews;
    std::shared_ptr<PreviewData> detail,previousImage;
    wstring previewName, previewInfo;
    HWND mediaHost{};
    std::shared_ptr<Playback> player;
    bool mediaPlaying=false;
    unsigned previewPage=0;
    void toggleMedia();
    void checkMedia();
    void stopMedia();
    std::deque<Job> jobs;
    std::shared_ptr<Transfer> transfer;
    ULONGLONG sampleTime=0;
    Bytes sampledBytes=0,rate=0,transferLimit=0;
    std::array<Bytes,48> speeds{};
    bool notifyTransfers=false,queueErrors=false;
    void transferNotice(bool show);
    bool revealTransfer=false;
    vector<Result> history;
    inline static std::deque<FileEdit> undo, redo;
    inline static unsigned long long editRevision=0;
    static bool historyBusy();
    void recordEdit(FileEdit edit);
    void replay(Command direction);
    void recordCreated(const Path& path);
    inline static Path data;
    inline static bool resume=false, restoreStartup=false, independent=false;
    inline static vector<Workspace> startup;
    bool reopenWindows=false;
    void saveWindows(bool shutdown);
    void loadWindows();
    void applyWorkspace(Workspace space);
    Workspace captureSpace() const;
    bool saveSession() const;
    bool restoreSession();
    static bool initializeData(const Path& profile);
    wstring configError;
    FILETIME settingsModified{};
    Tool tool=Tool::Browse;
    TagMap tags;
    int tagFilter=allTags;
    DWORD tagVolume(const Path& path) const;
    std::shared_ptr<TagReview> tagReview;
    std::map<Path,Path,PathOrder> tagRenames;
    void reviewTags();
    void scheduleTags();
    void finishTags();
    unsigned tagMask(const Path& path) const;
    void tagChoices(Popup& popup,const vector<Path>& paths) const;
    void tagMenu(POINT point,bool context);
    void changeTags(int color,bool remove=false);
    std::shared_ptr<Analysis> report;
    vector<size_t> rowIndex;
    int reportFilter=0, reportY=0;
    bool scanning=false;
    inline static std::deque<std::shared_ptr<Analysis>> spaceHistory;
    inline static vector<Window*> spaceWindows;
    void releaseReport(bool keepHistory=false);
    void separateSpaceResult();
    RankedFiles spaceFiles;
    int spaceGroup=-1, threshold=0;
    bool cachedSpace=false;
    bool fileRanking() const { return reportFilter==1 || spaceGroup>=0; }
    size_t countedFolders=0, totalFolders=0;
    ULONGLONG scanStarted=0;
    wstring tip;
    Transition tabMotion, hoverMotion, sideMotion, reveal, graphMotion, focusMotion, pressMotion, filterMotion;
    Transition rowMotion,scrollMotion,wheelMotion,tabSizeMotion,dragMotion,paneMotion,imageMotion;
    int scrollFrom=0,scrollTo=0,wheelDistance=0;
    float wheelRemainder=0;
    int wheelOffset() const;
    bool scrollTree=false;
    int tabChange=-1,tabSide=0,dragPrevious=-1;
    bool closingTab=false;
    wstring closingName;
    int motionLevel=2,accentIndex=0;
    COLORREF selectionTint() const;
    void setMotion();
    void switchPane(int side);
    Transition previewMotion, taskMotion, treeMotion, pathMotion, launchMotion;
    bool firstFrame=true;
    POINT launchPosition{};
    void finishLaunch();
    int foldIndex=-2, foldCount=0, pathSide=0;
    bool opening=false;
    float foldFrom=0;
    void finishFold();
    float previewPart=0, taskPart=0, previewFrom=0, taskFrom=0;
    POINT pointer{-1000,-1000};
    RGBQUAD* surface{};
    int stride=0;
    RECT bounds{};
    RECT backdropLayout{};
    bool backdropHome=false;
    vector<RGBQUAD> backdropPixels;
    Path wallpaperFile;
    std::shared_ptr<PreviewData> wallpaper;
    static constexpr std::array<int,3> defaultTransparency{65,75,18};
    std::array<int,3> transparency=defaultTransparency;
    bool setWallpaper(const Path& file);
    void refreshBackground();
    void paintPaper(HWND child,HDC dc,RECT area);
    vector<RGBQUAD> samples;
    void glass(HDC dc,RECT rect,Material style,float opacity=1);
    void frostBackdrop(HDC dc,RECT area);
    int frameHover=0, framePressed=0;
    bool ticking=false, frameTimerChecked=false;
    HANDLE frameTimer{}, frameWait{};
    double framePeriod=0, nextFrame=0;
    void requestFrame();
    int frameButton(POINT client) const;
    void drawFrame(HDC dc,int width);
    RECT pressBox{};
    float tabFrom=0, filterFrom=0;
    int motionSide=0, previousHover=-1;
    int sideTarget=-1, sideFrom=-1;
    HWND enteringList{};
    ListSnapshot previousList, listFrame;
    HWND hotBar{};
    void holdList(HWND list);
    void endListMotion();
    int slideDirection=1;
    void clearListFrame() { listFrame.reset(); }
    vector<Path> cutPaths;
    DWORD pendingClipboard=0;
    vector<Path> remainingCut;
    void syncCutPaths();
    void updateCutClipboard();
    void resetIcons();
    void invalidateIcons(const ChangedPaths* paths=nullptr);
    void trimImages(bool minimized);
    void invalidateTiles(const ChangedPaths& paths);
    void invalidateProperties(const ChangedPaths& paths);
    wstring typeName(const Path& path,DWORD attributes);
    void applyIcons();
    int rowImage(const Path& path,DWORD attributes);
    HWND hoverList{},previousListHover{};
    int previousRow=-1;
    POINT listPointer{};
    int hoverRow=-1;
    void trackRow(HWND list,POINT point);
    bool animate=false;

    void play(Transition& motion,int milliseconds);
    void tick();
    void enterList(HWND list,bool returning=false);
    std::array<RECT,columnCount> cells{};
    LRESULT styleRows(NMLVCUSTOMDRAW& drawing);

    int px(int value) const { return MulDiv(value, dpi, 96); }
    Pane& pane() { return panes[active]; }
    Tab& tab() { return pane().current(); }
    void create(const Path& initial,const Tab* detached);
    void setFonts();
    void layout();
    void paint(HDC dc);
    void button(HDC dc, RECT r, Command cmd, int side, int index, const wstring& icon,
                const wstring& name, bool selected=false, bool enabled=true);
    void focus(int side);
    void start(int side, bool rebuildIndex = false, std::shared_ptr<Scan> previousScan = {});
    void prepareScan(Pane& pane);
    void queryIndex(int side,bool rebuild=false);
    void refreshTagSearch();
    void scheduleSizes(int side,bool viewChanged=true);
    void measureSizes(int side,SizeWork work);
    wstring sizeText(Pane& pane,const Entry& entry);
    void resetSizes(bool clear);
    bool editQuery(Query& query);
    void scopeMenu();
    void refresh(int side);
    void navigate(Path path, bool historyStep = false, Path select = {});
    void selectTab(int index,bool created=false);
    void toggleDual();
    void schedulePreview();
    void showPreview();
    int quarterTurns=0;
    double imageScale=0,fitScale=1;
    POINT pan{};
    bool highResolution=false;
    bool wrapText=false,numberLines=false;
    UINT codePage=0;
    wstring previewFind;
    vector<int> lineStarts;
    void previewAction(Command action,int index=0);
    void updatePreviewText();
    void zoomPreview(double factor,POINT cursor);
    void setupTextView();
    void drop(HDROP files);
    void registerDrops();
    void dragSelection(int side);
    void showTool(Tool next,Path left={},Path right={});
    void beginReport(Path root, Path right={});
    void displayRows();
    void updateSpace();
    void skippedItems();
    void applySpaceRetry(const Analysis& retry,const vector<size_t>& indices);
    void displaySpace(bool reset);
    void drawSpace(HDC dc);
    LRESULT spaceNotify(NMHDR* header);
    void refreshDrives(bool force=false,DWORD changedMask=0);
    void disconnectTasks(const Path& root);
    void releaseDrive(const Path& root,DWORD serial,bool eject);
    void resumeDrives(bool rollback=false);
    static bool conflicts(const Job& job,const Window* owner);
    void resetTree();
    void toggleBranch(int index);
    void insertBranches();
    void drawSidebar(HDC dc);
    void drawComputer(HDC dc);
    void layoutTool();
    void drawTool(HDC dc);
    void toolCommand(Command action,int index);
    LRESULT toolNotify(NMHDR* header);
    vector<Path> toolSelection(bool right=false) const;
    void renameSelection(const vector<Path>& paths);
    void updateTagPaths(const Changes& changes,bool reverse);
    void hint(Command action);
    void command(Command action, int index = 0);
    void menu(POINT point, bool context);
    std::shared_ptr<Menu> popupMenu;
    std::shared_ptr<ShellSession> shellSession;
    void pollShell();
    int shellWorkers=0;
    bool closing=false;
    void openMenu(Popup popup,POINT point,Command source,vector<Path> selection={});
    void chooseMenu(Command source,int result,POINT point);
    void shellMenu(POINT point,bool extended);
    bool menuKey(WPARAM key);
    bool menuMessage(UINT msg,WPARAM w,LPARAM l);
    bool key(MSG& msg);
    LRESULT notify(NMHDR* header);
    LRESULT message(UINT msg, WPARAM w, LPARAM l);
    void queue(Job job);
    void runNext();
    void finishJob(unsigned number);
    void loadSettings(bool refreshSettings=false);
    void settings();
    void editQuickAccess();
    auto pinAt(const Path& path) const {
        return std::ranges::find_if(pins,[&](const Path& pin){return !_wcsicmp(pin.c_str(),path.c_str());});
    }
    auto placeAt(const Path& path) const {
        return std::ranges::find_if(places,[&](const PlaceItem& place){return !_wcsicmp(place.path.c_str(),path.c_str());});
    }
    void updateLanguage();
    void saveSettings(std::wstring_view key,const wstring& name={},const std::function<bool()>& editTags={});
    void workspace(Command action, int index);
    ~Window();
};

wstring controlText(HWND control);
bool clipboard(HWND owner,Command action,const vector<Path>& sources,DWORD expected=0);
vector<Path> droppedPaths(HDROP drop);
Path chooseFolder(HWND owner,LPCWSTR title,const Path& initial={});
void showError(HWND owner, const wstring& message);
void updateWindowsLanguage();
bool launch(const Path& path,const Tab* detached=nullptr);
LRESULT CALLBACK windowProcedure(HWND hwnd, UINT msg, WPARAM w, LPARAM l);
