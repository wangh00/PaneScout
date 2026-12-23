#pragma once
#include "filesystem/directory.h"
#include <functional>

enum class Tool { Browse, Basket, Compare, Space, Computer };
enum class Difference { Equal, Left, Right, Content, Type, Unreadable };

enum class SizeState { Pending, Counting, Complete, Partial };

struct ToolRow {
    Path path, other;
    Bytes size=0, second=0;
    DWORD attributes=0;
    unsigned count=0;
    Difference difference=Difference::Equal;
    SizeState state=SizeState::Complete;

    bool directory() const { return (attributes&FILE_ATTRIBUTE_DIRECTORY)!=0; }
};

struct SpaceUpdate {
    size_t index;
    Bytes bytes=0;
    unsigned files=0;
    size_t skipped=0;
    SizeState state=SizeState::Counting;
};

struct SpaceBatch {
    vector<ToolRow> added;
    vector<SpaceUpdate> changes;
    size_t skipped=0;
};

struct FolderIds {
    static constexpr size_t limit=8192;
    DWORD volume=0;
    vector<Bytes> ids;
    void record(const Path& path);
};

struct Analysis {
    Tool tool;
    Path root, right;
    bool hidden=false;
    std::atomic_bool cancelled=false, ready=false;
    std::atomic_size_t scanned=0, checked=0;
    vector<ToolRow> rows;
    size_t skipped=0, differences=0, files=0;
    Bytes total=0, capacity=0, free=0;
    wstring issue;
    std::mutex batchLock;
    SpaceBatch pending;

    void measure(const Path& startFolder,SpaceUpdate& update,const std::function<void()>& send,FolderIds* folders=nullptr);
    void run();
};
