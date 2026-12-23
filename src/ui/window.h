#pragma once
#include "search/index.h"
#include "operations/folder_sizes.h"
#include <unordered_set>
#include <map>

constexpr Text tagNames[]{Text::TagRed,Text::TagOrange,Text::TagYellow,Text::TagGreen,
                          Text::TagBlue,Text::TagPurple,Text::TagGray,Text::AllTags};
constexpr int allTags=int(std::size(tagNames))-1;
constexpr UINT tagMenuBase=720;
struct PathOrder {
    bool operator()(const Path& a,const Path& b) const {return _wcsicmp(a.c_str(),b.c_str())<0;}
};
using TagMap=std::map<Path,unsigned,PathOrder>;

enum Command {
    NewFolder = 100, Cut, Copy, Paste, Rename, Recycle, More, Dual, Preview, Tasks,
    Back, Forward, Up, Refresh, Search, ClearFilter, Pin, NewTab, CloseTab, SwitchTab,
    Place, SaveSpace, LoadSpace, RemoveSpace, Open, Reveal, Properties, CopyPath,
    CopyAcross, MoveAcross, NewWindow, Hidden, Extensions, Compact, Undo, Stop, CancelPending,
    Splitter, PreviewSplitter, TabMenu, NewFile, Fast, Scope, Reindex, SearchHelp,
    TreeToggle, TreeOpen, DriveOpen, RefreshDrives, OpenWith, ChooseApp, ShellMenu, ShellAction, FolderAction,
    CompressZip, Extract, ExtractTo, Settings, MeasureFolder, ShowTool, PickRoot, PickRight, ScanAgain, CancelScan, FilterReport,
    LocateItem, CopyTagged, MoveTagged, RenameTagged,
    SpaceUp, SpaceDrill, SpaceThreshold, SpacePreview, SpaceSkipped, LocateRight, ShowTag, EditTags, RemoveTag, OpenTagged, ToggleTags
};

struct Tab {
    Path path;
    vector<Path> previous, next;
    wstring filter;
    bool recursive = false, fast = false;
    wstring expression;
    int scope = 0;
    bool searching() const { return recursive || fast; }
    Query query;
    int sort = 0;
    bool descending = false;
    std::unordered_set<wstring> selection;
    Path top;

    bool downloads=false;
    int normalSort=0;
    bool normalDescending=false;

    explicit Tab(Path initial) { setPath(std::move(initial)); }
    void setPath(Path destination);
};

struct Pane {
    HWND list{}, address{}, filter{}, empty{};
    vector<Tab> tabs;
    vector<Tab> closed;
    int index = 0;
    Tab& current() { return tabs[index]; }
    std::shared_ptr<Scan> scan;
    std::shared_ptr<Analysis> sizing;
    bool manualSize=false;
    size_t lastSizeRow=0;
    ULONGLONG nextExpiry=0;
    std::shared_ptr<FastSearch> engine;
    vector<const Entry*> order, visible;
    bool loading = false, rebuilding = false, failed = false, entering = true;
    bool returning = false;
    wstring summary;
    size_t scanned=0;
    unsigned skipped=0;
    bool limited=false, stopped=false;
    RECT area{}, addressBox{}, filterBox{};
    int width = 0;
    std::array<int, 5> columns{};
    vector<Path> selected() const;
    void remember();
    void stop(bool keepIndex = false);
    void rebuild(bool restore);
    void consume();
};

struct Workspace {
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

constexpr UINT DriveReady = WM_APP + 6;
constexpr UINT BranchReady = WM_APP + 7;
constexpr UINT ShellActionsReady = WM_APP + 8;
constexpr UINT ShellActionsFinished = WM_APP + 9;
constexpr UINT AnimationFrame = WM_APP + 10;

struct Volume {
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
};
struct PreviewQueue;

struct Change {
    Path before, after;
    DWORD volume;
    Bytes id;
};
using Changes = vector<Change>;

struct Job {
    Command action;
    vector<Path> sources;
    Path target;
    DWORD clipboardSequence = 0;
};
struct Result {
    Text state;
    Path source, actual;
    DWORD createError=ERROR_SUCCESS;
    wstring detail;
    wstring message() const { return tr(state)+detail; }
};
struct Transfer {
    std::mutex lock;
    vector<Result> results;
    Changes moves;
    std::atomic_size_t done = 0;
};
void runTransfer(HWND hwnd, Job job, std::shared_ptr<Transfer> transfer);
const Path& systemTar();
bool canExtract(const Path& source);
Result extractArchive(const Job& job);

bool validName(const wstring& name);
bool editNames(HWND parent, const vector<Path>& paths, Changes& changes);
bool applyNames(HWND parent, Changes& changes, bool reverse);
wstring prompt(HWND parent, LPCWSTR caption, const wstring& initial);

enum class Material;
struct Popup;
struct Menu;

struct Transition {
    double start=0;
    int duration=0;
    float value=1;
};

struct Window {
    HWND hwnd{}, previewText{}, log{}, results{}, tooltips{};
    HFONT font{}, strong{}, icons{}, captionFont{}, mono{}, titleFont{}, symbolSmall{};
    HIMAGELIST images{};
    int dpi = 96, active = 0, split = 50, previewWidth = 300;
    int hover = -1, drag = 0, scroll = 0, maxScroll = 0;
    bool dual = false, preview = false, tasks = false, hidden = false;
    bool extensions = true, compact = false, syncing = false, editing = false;
    SizeMode sizeMode=SizeMode::Smart;
    bool sizeHdd=false, sizeNetwork=false;
    Pane panes[2];
    RECT sidebar{}, previewRect{}, content{};
    vector<PlaceItem> places;
    vector<Drive> drives;
    vector<TreeItem> tree;
    bool computerExpanded=false;
    bool tagsExpanded=true;
    int computerScroll=0, computerMaxScroll=0;
    vector<Path> pins;
    vector<Workspace> spaces;
    vector<Hit> hits;
    std::shared_ptr<PreviewQueue> previews;
    std::shared_ptr<PreviewData> detail;
    wstring previewName, previewInfo;
    std::deque<Job> jobs;
    std::shared_ptr<Transfer> transfer;
    vector<Result> history;
    vector<Changes> undo;
    inline static Path data;
    inline static bool resume=false;
    Workspace captureSpace() const;
    bool saveSession() const;
    bool restoreSession();
    static void initializeData(const Path& profile);
    wstring configError;
    FILETIME settingsModified{};
    Tool tool=Tool::Browse;
    TagMap tags;
    int tagFilter=allTags;
    unsigned tagMask(const Path& path) const;
    void tagChoices(Popup& popup,const vector<Path>& paths) const;
    void tagMenu(POINT point,bool context);
    void changeTags(int color,bool remove=false);
    std::shared_ptr<Analysis> report;
    vector<size_t> rowIndex;
    int reportFilter=0, reportY=0;
    bool scanning=false;
    std::deque<std::shared_ptr<Analysis>> spaceHistory;
    RankedFiles spaceFiles;
    int spaceGroup=-1, threshold=0;
    bool cachedSpace=false;
    bool fileRanking() const { return reportFilter==1 || spaceGroup>=0; }
    size_t countedFolders=0, totalFolders=0;
    ULONGLONG scanStarted=0;
    wstring tip;
    Transition tabMotion, hoverMotion, sideMotion, reveal, graphMotion, focusMotion, pressMotion, filterMotion;
    Transition previewMotion, taskMotion, treeMotion, pathMotion, launchMotion;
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
    HDC listFrame{};
    int slideDirection=1;
    void clearListFrame();
    HWND hoverList{};
    POINT listPointer{};
    int hoverRow=-1;
    void trackRow(HWND list,POINT point);
    bool animate=false;

    void play(Transition& motion,int milliseconds);
    void tick();
    void enterList(HWND list,bool returning=false);
    LRESULT styleRows(NMLVCUSTOMDRAW& drawing);

    int px(int value) const { return MulDiv(value, dpi, 96); }
    Pane& pane() { return panes[active]; }
    Tab& tab() { return pane().current(); }
    void create(const Path& initial);
    void setFonts();
    void layout();
    void paint(HDC dc);
    void button(HDC dc, RECT r, Command cmd, int side, int index, const wstring& icon,
                const wstring& name, bool selected=false, bool enabled=true);
    void focus(int side);
    void start(int side, bool rebuildIndex = false);
    void queryIndex(int side);
    void scheduleSizes(int side);
    void measureSizes(int side,bool manual);
    wstring sizeText(Pane& pane,const Entry& entry);
    void resetSizes(bool clear);
    bool editQuery(Query& query);
    void scopeMenu();
    void refresh(int side);
    void navigate(Path path, bool historyStep = false, Path select = {});
    void selectTab(int index);
    void toggleDual();
    void schedulePreview();
    void showPreview();
    void drop(HDROP files);
    void showTool(Tool next);
    void beginReport(Path root, Path right={});
    void displayRows();
    void updateSpace();
    void skippedItems();
    void applySpaceRetry(const Analysis& retry,const vector<size_t>& indices);
    void displaySpace(bool reset);
    void drawSpace(HDC dc);
    LRESULT spaceNotify(NMHDR* header);
    void refreshDrives();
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
    void updateTagPaths(const Changes& changes,bool reverse);
    void hint(Command action);
    void command(Command action, int index = 0);
    void menu(POINT point, bool context);
    std::shared_ptr<Menu> popupMenu;
    int shellWorkers=0;
    bool closing=false;
    void openMenu(Popup popup,POINT point,Command source);
    void chooseMenu(Command source,int result,POINT point);
    void shellMenu(POINT point,bool extended);
    bool menuKey(WPARAM key);
    bool menuMessage(UINT msg,WPARAM w,LPARAM l);
    bool key(MSG& msg);
    LRESULT notify(NMHDR* header);
    LRESULT message(UINT msg, WPARAM w, LPARAM l);
    void queue(Job job);
    void runNext();
    void finishJob();
    void loadSettings(bool listsOnly=false);
    void settings();
    void updateLanguage();
    void saveSettings(std::wstring_view key,const wstring& name={});
    void workspace(Command action, int index);
    ~Window();
};

wstring controlText(HWND control);
bool clipboard(HWND owner,Command action,const vector<Path>& sources);
Path chooseFolder(HWND owner,LPCWSTR title,const Path& initial={});
void showError(HWND owner, const wstring& message);
void updateWindowsLanguage();
void launch(const Path& path);
LRESULT CALLBACK windowProcedure(HWND hwnd, UINT msg, WPARAM w, LPARAM l);
