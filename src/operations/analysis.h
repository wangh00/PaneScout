#pragma once
#include "filesystem/directory.h"
#include <functional>

enum class Tool { Browse, Compare, Space, Computer, Tags, Shell, TextDiff };
enum class Difference { Equal, Left, Right, Content, Type, Unreadable };

enum class SizeState { Pending, Counting, Complete, Partial };

struct ToolRow {
    Path path, other;
    Bytes size=0, second=0;
    DWORD attributes=0;
    unsigned skipped=0;
    Difference difference=Difference::Equal;
    SizeState state=SizeState::Complete;
    unsigned links=0;
    FILETIME modified{},otherModified{};

    bool directory() const { return (attributes&FILE_ATTRIBUTE_DIRECTORY)!=0; }
};

struct SpaceUpdate {
    size_t index;
    Bytes bytes=0;
    unsigned files=0;
    size_t skipped=0;
    SizeState state=SizeState::Counting;
    size_t links=0;
};

enum class SpaceKind {
    Video, Image, Audio, Archive, Installer, Document, Code, Program, Other,
    OldInstaller, LargeArchive, OldLarge, Temporary, Logs, OldDownload, Dependencies, Count
};

struct SpaceFile {
    Path path;
    Bytes size;
    FILETIME modified;
};
using RankedFiles=vector<std::shared_ptr<const SpaceFile>>;

struct SpaceGroup {
    Bytes bytes=0;
    size_t count=0;
    RankedFiles ranked;
    void add(const std::shared_ptr<const SpaceFile>& file,size_t limit);
    void merge(const SpaceGroup& group,size_t limit);
};

struct SpaceStats {
    static constexpr size_t topLimit=200, groupLimit=50;
    SpaceGroup all;
    std::array<SpaceGroup,size_t(SpaceKind::Count)> groups;
    void merge(const SpaceStats& stats);
};

struct SpaceCollector;
bool lowSeekCost(const Path& root);
std::mutex* diskReadGate(const Path& path);

struct SkippedPath {
    Path path;
    DWORD error=0, tag=0;
    bool partial=false;
};

struct SkipDetails {
    static constexpr size_t limit=8192;
    vector<std::shared_ptr<const SkippedPath>> items;
    void append(const SkipDetails& other);
};

struct SpaceBatch {
    vector<ToolRow> added;
    vector<SpaceUpdate> changes;
    size_t skipped=0;
    Bytes capacity=0, free=0;
    SpaceStats stats;
    SkipDetails details;
};

struct TextComparison {
    struct Row {
        int left,right;
        bool changed;
    };
    wstring content[2];
    vector<std::wstring_view> lines[2];
    vector<Row> rows;
    int inserted=0,removed=0,modified=0;

    Text read(int side,const Path& path,const std::atomic_bool& cancelled);
    void align(const std::atomic_bool& cancelled);
};

struct Analysis {
    std::unique_ptr<TextComparison> text;
    Tool tool;
    Path root, right;
    bool quick=false;
    wstring exclude;
    Bytes remoteRevision=0;
    std::unordered_map<Path,std::string> remoteTags;
    unsigned hidden=0;
    std::atomic_bool cancelled=false, ready=false;
    std::atomic_size_t scanned=0, checked=0;
    vector<ToolRow> rows;
    size_t skipped=0, differences=0;
    Bytes total=0, capacity=0, free=0;
    wstring issue;
    std::mutex batchLock;
    SpaceBatch pending;
    SpaceStats stats;
    SkipDetails details;
    size_t links=0;
    ULONGLONG measured=0;
    vector<std::shared_ptr<Analysis>> children;

    void measure(const Path& startFolder,SpaceUpdate& update,const std::function<void()>& send,SpaceCollector* collector=nullptr);
    void retryFolders(vector<Path> paths);
    void run();
};
