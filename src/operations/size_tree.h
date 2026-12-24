#pragma once
#include "search/index.h"
#include <map>

struct sqlite3;
struct sqlite3_stmt;

struct CachedDirectory {
    Bytes parent=0, direct=0, total=0;
    enum State { Clean, Descendants, Contents, Missing } state=Missing;
};

// One connection, owned exclusively by the size worker. Only visible totals reach the UI.
class SizeTree {
    sqlite3* db=nullptr;
    std::map<std::string_view,sqlite3_stmt*> statements;
    Bytes scope=0;
    int before=0;
    LONGLONG persisted=0;
    std::map<Bytes,LONGLONG> cursors;
    void exec(const char* sql);
    sqlite3_stmt* statement(const char* sql);
    void invalidate(Bytes id,CachedDirectory::State state);
public:
    vector<Path> linkedParents;
    struct Error { int code; };
    ~SizeTree();
    void close();
    void begin(const Path& file,DWORD serial,unsigned hidden);
    bool sync(HANDLE volume,Catalog& journal,LONGLONG first,const Pulse& proceed);
    void commit(const Catalog& journal);
    void rollback();
    CachedDirectory get(Bytes id);
    void children(Bytes id,vector<Bytes>& result);
    void prepare(Bytes id,Bytes parent,const CachedDirectory& previous,const vector<Bytes>& children);
    void put(Bytes id,Bytes parent,Bytes direct,Bytes total);
    void attach(Bytes id,Bytes parent);
    void propagate(Bytes parent);
};
