#include "size_tree.h"
// Early 26100 SDK headers use this type but hide its declaration for Windows 10 targets.
using sqlite3_filename = const char*;
#include <winsqlite/winsqlite3.h>
#include <winioctl.h>

namespace {
constexpr int maxRoots=30000;
constexpr int pageLimit=8192; // 32 MiB at 4 KiB per page.

void checkSql(int code) {
    if (code!=SQLITE_OK) throw SizeTree::Error{code};
}

struct TreeQuery {
    sqlite3_stmt* stmt;
    TreeQuery(sqlite3_stmt* statement,std::initializer_list<Bytes> values={}):stmt(statement) {
        int i=0;
        for (const auto value:values) checkSql(sqlite3_bind_int64(stmt,++i,sqlite3_int64(value)));
    }
    ~TreeQuery() { sqlite3_reset(stmt); }
    bool next() {
        const auto code=sqlite3_step(stmt);
        if (code==SQLITE_ROW) return true;
        if (code!=SQLITE_DONE) throw SizeTree::Error{code};
        return false;
    }
    Bytes value(int i=0) const { return Bytes(sqlite3_column_int64(stmt,i)); }
};
}

SizeTree::~SizeTree() { close(); }

void SizeTree::close() {
    for (auto& entry:statements) sqlite3_finalize(entry.second);
    statements.clear();
    cursors.clear();
    if (db) sqlite3_close(db);
    db=nullptr;
}

void SizeTree::exec(const char* sql) {
    checkSql(sqlite3_exec(db,sql,nullptr,nullptr,nullptr));
}

sqlite3_stmt* SizeTree::statement(const char* sql) {
    auto& stmt=statements[sql];
    if (!stmt) checkSql(sqlite3_prepare_v2(db,sql,-1,&stmt,nullptr));
    return stmt;
}

void SizeTree::begin(const Path& file,DWORD serial,unsigned hidden) {
    if (!db) {
        std::error_code error;
        std::filesystem::create_directories(file.parent_path(),error);
        if (error) throw Error{SQLITE_CANTOPEN};
        checkSql(sqlite3_open16(file.c_str(),&db));
        exec("PRAGMA page_size=4096; PRAGMA max_page_count=8192; PRAGMA cache_size=-1024;"
             "PRAGMA temp_store=MEMORY; PRAGMA synchronous=NORMAL;"
             "CREATE TABLE IF NOT EXISTS volumes(scope INTEGER PRIMARY KEY,journal INTEGER,cursor INTEGER);"
             "CREATE TABLE IF NOT EXISTS dirs(scope INTEGER,id INTEGER,parent INTEGER,direct INTEGER,"
             "total INTEGER,state INTEGER,PRIMARY KEY(scope,id)) WITHOUT ROWID;"
             "CREATE INDEX IF NOT EXISTS lineage ON dirs(scope,parent);"
             "CREATE TABLE IF NOT EXISTS roots(scope INTEGER,id INTEGER,PRIMARY KEY(scope,id));");
    }
    scope=(Bytes(serial)<<8)|hidden;
    exec("BEGIN IMMEDIATE");
}

void SizeTree::rollback() {
    if (db && !sqlite3_get_autocommit(db)) sqlite3_exec(db,"ROLLBACK",nullptr,nullptr,nullptr);
}

CachedDirectory SizeTree::get(Bytes id) {
    TreeQuery row(statement("SELECT parent,direct,total,state FROM dirs WHERE scope=? AND id=?"),{scope,id});
    if (!row.next()) return {};
    return {row.value(),row.value(1),row.value(2),CachedDirectory::State(row.value(3))};
}

void SizeTree::children(Bytes id,vector<Bytes>& result) {
    TreeQuery rows(statement("SELECT id FROM dirs WHERE scope=? AND parent=?"),{scope,id});
    while (rows.next()) result.push_back(rows.value());
}

void SizeTree::invalidate(Bytes id,CachedDirectory::State state) {
    while (id) {
        const auto node=get(id);
        if (node.state>=state) return;
        TreeQuery(statement("UPDATE dirs SET state=? WHERE scope=? AND id=?"),{Bytes(state),scope,id}).next();
        id=node.parent;
        state=CachedDirectory::Descendants;
    }
}

bool SizeTree::sync(HANDLE volume,Catalog& journal,LONGLONG first,const Pulse& proceed) {
    linkedParents.clear();
    Bytes version=0;
    LONGLONG start=0;
    {
        TreeQuery row(statement("SELECT journal,cursor FROM volumes WHERE scope=?"),{scope});
        if (row.next()) {
            version=row.value();
            start=LONGLONG(row.value(1));
        }
    }
    const auto end=journal.cursor;
    before=sqlite3_total_changes(db);
    persisted=start;
    if (version==journal.journal) start=std::max(start,cursors[scope]);
    bool covered=version==journal.journal && start>=first && start<=end;
    if (covered && start!=end) {
        journal.cursor=start;
        std::unordered_set<Bytes> parents,checked;
        const auto links=[&](Bytes id) {
            if (checked.size()>=2048) checked.clear();
            if (!checked.insert(id).second) return;
            FILE_ID_DESCRIPTOR key{};
            key.dwSize=sizeof(key);
            key.Type=FileIdType;
            key.FileId.QuadPart=id;
            const auto file=OpenFileById(volume,&key,FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,
                                         nullptr,FILE_FLAG_OPEN_REPARSE_POINT|FILE_FLAG_BACKUP_SEMANTICS);
            if (file==INVALID_HANDLE_VALUE) return;
            BY_HANDLE_FILE_INFORMATION info{};
            const bool multiple=GetFileInformationByHandle(file,&info) && info.nNumberOfLinks>1;
            if (!multiple) {
                CloseHandle(file);
                return;
            }
            wstring name(32768,0);
            const auto length=GetFinalPathNameByHandleW(file,name.data(),DWORD(name.size()),0);
            CloseHandle(file);
            if (!length || length>=name.size()) return;
            DWORD size=DWORD(name.size());
            vector<wchar_t> link(size);
            const auto search=FindFirstFileNameW(name.c_str(),0,&size,link.data());
            if (search==INVALID_HANDLE_VALUE) return;
            do {
                size=DWORD(link.size());
                const Path filePath=journal.root.root_name().native()+link.data();
                DWORD serial;
                Bytes current;
                // Open each name before enumerating its directory. NTFS can retain the old length on other links.
                if (!identity(filePath,serial,current) || serial!=info.dwVolumeSerialNumber || current!=id) continue;
                const auto path=filePath.parent_path();
                Bytes parent;
                if (!identity(path,serial,parent) || !parents.insert(parent).second) continue;
                invalidate(parent,CachedDirectory::Contents);
                linkedParents.push_back(path);
            } while (FindNextFileNameW(search,&size,link.data()));
            FindClose(search);
        };
        const auto note=[&](Bytes parent,Bytes id,LONGLONG,DWORD attributes,DWORD reason) {
            if (parents.size()>=2048) parents.clear();
            if (parents.insert(parent).second) invalidate(parent,CachedDirectory::Contents);
            constexpr DWORD changed=USN_REASON_FILE_DELETE|USN_REASON_REPARSE_POINT_CHANGE|USN_REASON_SECURITY_CHANGE;
            if (!(attributes&FILE_ATTRIBUTE_DIRECTORY)) {
                constexpr DWORD data=USN_REASON_DATA_EXTEND|USN_REASON_DATA_TRUNCATION|USN_REASON_DATA_OVERWRITE;
                if ((reason&USN_REASON_HARD_LINK_CHANGE) || ((reason&data) && !(reason&USN_REASON_FILE_CREATE)))
                    links(id);
                return;
            }
            if (reason&changed) invalidate(id,CachedDirectory::Contents);
            if (reason&(USN_REASON_RENAME_OLD_NAME|USN_REASON_RENAME_NEW_NAME|USN_REASON_FILE_DELETE)) {
                const auto node=get(id);
                if (node.parent) {
                    invalidate(node.parent,CachedDirectory::Contents);
                    attach(id,0);
                }
            }
        };
        covered=readJournal(volume,journal,note,proceed);
        if (!proceed(0)) return false;
    }
    if (!covered) {
        TreeQuery(statement("DELETE FROM dirs WHERE scope=?"),{scope}).next();
        TreeQuery(statement("DELETE FROM roots WHERE scope=?"),{scope}).next();
        journal.cursor=end;
        persisted=-1;
    }
    return true;
}

void SizeTree::attach(Bytes id,Bytes parent) {
    TreeQuery(statement("UPDATE dirs SET parent=? WHERE scope=? AND id=?"),{parent,scope,id}).next();
    if (parent) {
        TreeQuery(statement("DELETE FROM roots WHERE scope=? AND id=?"),{scope,id}).next();
        return;
    }
    TreeQuery(statement("INSERT OR IGNORE INTO roots VALUES(?,?)"),{scope,id}).next();
}

void SizeTree::prepare(Bytes id,Bytes parent,const CachedDirectory& previous,const vector<Bytes>& current) {
    // Pending parents stay dirty across cancellation. Completed children can still be reused.
    if (previous.state==CachedDirectory::Missing) {
        TreeQuery(statement("INSERT INTO dirs VALUES(?,?,?,0,0,2)"),{scope,id,parent}).next();
        if (!parent) TreeQuery(statement("INSERT INTO roots VALUES(?,?)"),{scope,id}).next();
        return;
    }
    invalidate(id,CachedDirectory::Contents);
    if (parent!=previous.parent) attach(id,parent);
    vector<Bytes> old;
    children(id,old);
    for (const auto child:old) {
        if (!std::binary_search(current.begin(),current.end(),child)) attach(child,0);
    }
}

void SizeTree::put(Bytes id,Bytes parent,Bytes direct,Bytes total) {
    TreeQuery(statement("INSERT OR REPLACE INTO dirs VALUES(?,?,?,?,?,0)"),{scope,id,parent,direct,total}).next();
}

void SizeTree::propagate(Bytes parent) {
    while (parent) {
        const auto node=get(parent);
        if (node.state!=CachedDirectory::Descendants) return;
        Bytes total=node.direct;
        {
            TreeQuery rows(statement("SELECT total,state FROM dirs WHERE scope=? AND parent=?"),{scope,parent});
            while (rows.next()) {
                if (rows.value(1)!=CachedDirectory::Clean) return;
                total+=rows.value();
            }
        }
        put(parent,node.parent,node.direct,total);
        parent=node.parent;
    }
}

void SizeTree::commit(const Catalog& journal) {
    // Never persist a new tree with a cursor older than its initial enumeration.
    if (persisted<0 || sqlite3_total_changes(db)!=before || journal.cursor-persisted>=4*1024*1024)
        TreeQuery(statement("INSERT OR REPLACE INTO volumes VALUES(?,?,?)"),
                  {scope,journal.journal,Bytes(journal.cursor)}).next();
    const auto scalar=[&](const char* sql) {
        TreeQuery row(statement(sql));
        row.next();
        return int(row.value());
    };
    // Drop entire old trees so a retained parent can never lose just one of its children.
    int roots=scalar("SELECT count(*) FROM roots");
    while (roots>maxRoots || (roots && scalar("PRAGMA page_count")-scalar("PRAGMA freelist_count")>pageLimit-512)) {
        const auto count=std::max(1,roots/8);
        {
            TreeQuery oldest(statement("SELECT scope,id FROM roots ORDER BY rowid LIMIT ?"),{Bytes(count)});
            while (oldest.next()) {
                TreeQuery(statement("WITH RECURSIVE old(id) AS (SELECT ?2 UNION ALL "
                                    "SELECT d.id FROM dirs d JOIN old ON d.parent=old.id WHERE d.scope=?1) "
                                    "DELETE FROM dirs WHERE scope=?1 AND id IN (SELECT id FROM old)"),
                          {oldest.value(),oldest.value(1)}).next();
            }
        }
        TreeQuery(statement("DELETE FROM roots WHERE rowid IN (SELECT rowid FROM roots ORDER BY rowid LIMIT ?)"),
                  {Bytes(count)}).next();
        roots-=count;
    }
    exec("COMMIT");
    cursors[scope]=journal.cursor;
}
