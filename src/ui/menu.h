#pragma once
#include "window.h"

HRESULT sendToCompressedFolder(const vector<Path>& paths);

struct Popup {
    UINT id=0;
    wstring title,shortcut;
    LPCWSTR icon=L"";
    bool checked=false,disabled=false;
    vector<Popup> rows;
    HBITMAP bitmap=nullptr;

    void add(UINT command,const wstring& text,LPCWSTR symbol,LPCWSTR keys=L"",bool marked=false) {
        rows.push_back({command,text,keys,symbol,marked});
    }
    Popup& group(LPCWSTR text,LPCWSTR symbol) {
        add(0,text,symbol);
        return rows.back();
    }
    void divider() { rows.emplace_back(); }
};
