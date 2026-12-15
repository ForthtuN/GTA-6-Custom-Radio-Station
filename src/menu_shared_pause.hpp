#pragma once
#include "menu_native.hpp"
#include "menu_settings_layout.hpp"
#include <windows.h>
#include <algorithm>
#include <atomic>
#include <mutex>
#include <thread>

namespace fm::pause_row {
// When another settings provider owns the game UI, leave its registrations intact.
// Only show this owned window while both the game clock AND pause HUD agree.
// The window receives copies. File operations, edits and saves stay on the script tick.
struct SharedPause {
    using Row=menu::NativeRow;
    enum Command { none, launch, tab, select, less, more, reset, all, back };
    struct Request {Command action=none; unsigned index=0,token=0;};
    bool open=false,refresh=false;
    unsigned category=0;

    static bool dispatch(menu::NativePane& model,Request req) {
        if(req.index>=model.items().size())return false;
        const auto& r=model.items()[req.index];
        if(r.token!=req.token)return false;
        if(req.action==back)return model.command(7,req.index,req.token);
        if(req.action==reset || req.action==all)
            return model.command(req.action==reset?8:9,req.index,req.token);
        if(!r.enabled)return false;
        if(req.action==select && (r.flags&Row::exact))
            return model.command(6,req.index,req.token);
        int value=1;
        if(r.kind==Row::toggle)value=!r.current;
        if(r.kind==Row::choice)value=(r.current+(req.action==less?r.maximum:1))%(r.maximum+1);
        if(r.kind==Row::slider)value=std::clamp(r.current+(req.action==less?-r.step:r.step),0,r.maximum);
        return model.apply(req.index,value,req.token);
    }

    bool tick(menu::NativePane& model,const menu::Actions& actions,bool paused,bool focused){
        Request req;
        {
            std::lock_guard lock(mu);
            visible=paused && focused;
            heartbeat=GetTickCount64();
            if(visible)req=pending;
            pending={};
            if(!paused && expanded){snapshot.clear();expanded=false;++revision;}
        }
        if(!paused){
            if(open)model.close();
            return open=false;
        }
        if(focused && !ui.joinable()){
            HWND game=GetForegroundWindow();
            DWORD pid=0;GetWindowThreadProcessId(game,&pid);
            if(!game || pid!=GetCurrentProcessId())return false;
            stopping=false;
            ui=std::thread([this,game]{run(game);});
        }
        if(!open && req.action==launch){
            model.open(actions);
            category=0;model.tab(category);open=true;
        }else if(open && req.action==tab && req.index<std::size(menu::stock::tabs)){
            category=req.index;model.tab(category);
        }else if(open && req.action!=none && !dispatch(model,req) && req.action==back){
            model.close();open=false;
        }
        if((open && model.update(GetTickCount64())) || refresh || req.action!=none){
            refresh=false;
            std::lock_guard lock(mu);
            expanded=open;current=category;snapshot=model.items();++revision;
        }
        return open;
    }
    void stop(){
        stopping=true;
        if(ui.joinable())ui.join();
        std::lock_guard lock(mu);
        pending={};snapshot.clear();visible=expanded=open=refresh=false;
    }
private:
    std::thread ui;
    std::atomic<bool> stopping{false};
    std::mutex mu;
    std::vector<Row> snapshot;
    Request pending;
    bool visible=false,expanded=false;
    unsigned current=0,revision=0;
    ULONGLONG heartbeat=0;

    // The fields below are private to the UI thread.
    HWND panel{},list{},description{},tabs{};
    std::vector<Row> view;
    bool full=false,editing=false;
    unsigned rendered=0;
    static std::wstring wide(const std::string& s){
        int n=MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,nullptr,0);
        std::wstring w(n,0);
        if(n)MultiByteToWideChar(CP_UTF8,0,s.c_str(),-1,w.data(),n);
        if(n)w.pop_back();
        return w;
    }
    int index(){
        const auto selected=SendMessageW(list,LB_GETCURSEL,0,0);
        return selected==LB_ERR?-1:int(SendMessageW(list,LB_GETITEMDATA,selected,0));
    }
    void detail(){
        const int i=index();
        if(i<0 || size_t(i)>=view.size())return;
        const auto& row=view[i];
        SetWindowTextW(description,wide(row.section+"\n"+row.help).c_str());
        for(auto id:{less,more,select,reset,all}){
            const bool enabled=id==reset?(row.flags&Row::reset)!=0:id==all?(row.flags&Row::reset_all)!=0:
                row.enabled && (id==select || row.kind!=Row::action);
            EnableWindow(GetDlgItem(panel,id),enabled);
        }
    }
    void send(Command action){
        const int i=index();
        Request req{action};
        if(action==tab)req.index=unsigned(SendMessageW(tabs,CB_GETCURSEL,0,0));
        else if(action!=launch){
            if(i<0 || size_t(i)>=view.size())return;
            req.index=unsigned(i);req.token=view[i].token;
        }
        std::lock_guard lock(mu);
        if(visible && pending.action==none && rendered==revision)pending=req;
    }
    static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM w,LPARAM l){
        auto self=reinterpret_cast<SharedPause*>(GetWindowLongPtrW(h,GWLP_USERDATA));
        if(self && m==WM_CLOSE){
            if(GetKeyState(VK_MENU)<0)PostMessageW(GetWindow(h,GW_OWNER),WM_CLOSE,0,0);
            else if(self->full && !self->editing)self->send(back);
            return 0;
        }
        if(self && m==WM_COMMAND){
            if(!l && LOWORD(w)==IDCANCEL){if(self->full && !self->editing)self->send(back);return 0;}
            if(!l && LOWORD(w)==IDOK){if(!self->editing)self->send(self->full?select:launch);return 0;}
            if(HWND(l)==self->list){
                if(HIWORD(w)==LBN_SELCHANGE)self->detail();
                if(HIWORD(w)==LBN_DBLCLK)self->send(select);
            }else if(HWND(l)==self->tabs){
                if(HIWORD(w)==CBN_SELCHANGE)self->send(tab);
            }else if(HIWORD(w)==BN_CLICKED && LOWORD(w)>=launch && LOWORD(w)<=back)
                self->send(Command(LOWORD(w)));
            return 0;
        }
        return DefWindowProcW(h,m,w,l);
    }
    void draw(HWND game){
        const int old=index();
        const auto prior=old>=0 && size_t(old)<view.size()?view[old].id:std::string{};
        const auto token=old>=0 && size_t(old)<view.size()?view[old].token:0u;
        bool show,large,changed;
        unsigned t;
        {
            std::lock_guard lock(mu);
            show=visible && GetTickCount64()-heartbeat<750;
            large=expanded;t=current;
            changed=rendered!=revision;
            if(show && changed){view=snapshot;rendered=revision;}
        }
        if(!show || IsIconic(game)){
            if(IsWindowVisible(panel))ShowWindow(panel,SW_HIDE);
            return;
        }
        const bool entering=!full && large;
        if(full!=large || changed){
            full=large;
            for(HWND c=GetWindow(panel,GW_CHILD);c;c=GetWindow(c,GW_HWNDNEXT))
                ShowWindow(c,((GetDlgCtrlID(c)==launch)!=full)?SW_SHOWNA:SW_HIDE);
            if(full){
                SendMessageW(tabs,CB_SETCURSEL,t,0);
                SendMessageW(list,WM_SETREDRAW,FALSE,0);
                SendMessageW(list,LB_RESETCONTENT,0,0);
                editing=!view.empty() && (view.back().flags&(Row::typing|Row::recording));
                const bool child=!view.empty() && (view.back().flags&Row::child);
                std::string name(menu::stock::tabs[t].title);
                for(char& c:name)if(c>='a' && c<='z')c-=32;
                int chosen=0;
                for(unsigned i=0;i<view.size();++i){
                    const auto& row=view[i];
                    if(row.tab!=name || bool(row.flags&Row::child)!=child)continue;
                    auto text=row.label;
                    if(row.kind==Row::toggle)text+=row.current?"   On":"   Off";
                    if(row.kind==Row::slider && text.find(": ")==std::string::npos)
                        text+="   "+std::to_string(row.minimum+row.current);
                    if(!row.enabled)text+="   (locked)";
                    auto at=SendMessageW(list,LB_ADDSTRING,0,LPARAM(wide(text).c_str()));
                    if(at<0)continue;
                    SendMessageW(list,LB_SETITEMDATA,at,i);
                    if(row.token==token?row.id==prior:bool(row.flags&Row::focus))chosen=int(at);
                }
                SendMessageW(list,LB_SETCURSEL,chosen,0);
                SendMessageW(list,WM_SETREDRAW,TRUE,0);
                InvalidateRect(list,nullptr,TRUE);detail();
            }
        }
        RECT rc{};GetClientRect(game,&rc);
        POINT p{};ClientToScreen(game,&p);
        int x=full?(rc.right-640)/2:20,y=full?(rc.bottom-448)/2:rc.bottom-82;
        const int left=p.x+std::max(0,x),top=p.y+std::max(0,y);
        const int width=full?640:224,height=full?448:42;
        RECT before{};GetWindowRect(panel,&before);
        if(!IsWindowVisible(panel) || before.left!=left || before.top!=top ||
           before.right-left!=width || before.bottom-top!=height)
            SetWindowPos(panel,HWND_TOP,left,top,width,height,SWP_NOACTIVATE|SWP_SHOWWINDOW);
        if(entering)SetFocus(list);
    }
    void run(HWND game){
        WNDCLASSW wc{};
        wc.hInstance=GetModuleHandleW(nullptr);wc.lpfnWndProc=proc;
        wc.lpszClassName=L"GTA6CR_SharedPause";
        wc.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);
        wc.hCursor=LoadCursorW(nullptr,MAKEINTRESOURCEW(32512));
        if(!RegisterClassW(&wc))return;
        panel=CreateWindowExW(WS_EX_TOOLWINDOW,wc.lpszClassName,L"FortuN Enhanced Radio",
            WS_POPUP|WS_BORDER,0,0,224,42,game,nullptr,wc.hInstance,nullptr);
        if(!panel){UnregisterClassW(wc.lpszClassName,wc.hInstance);return;}
        SetWindowLongPtrW(panel,GWLP_USERDATA,LONG_PTR(this));
        auto add=[&](int id,const wchar_t* type,const wchar_t* text,DWORD style,int x,int y,int w,int h){
            HWND wnd=CreateWindowExW(0,type,text,WS_CHILD|style,x,y,w,h,panel,HMENU(INT_PTR(id)),wc.hInstance,nullptr);
            SendMessageW(wnd,WM_SETFONT,WPARAM(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
            return wnd;
        };
        add(launch,L"BUTTON",L"FortuN Enhanced Radio",WS_VISIBLE|WS_TABSTOP,0,0,221,39);
        tabs=add(tab,L"COMBOBOX",L"",CBS_DROPDOWNLIST|WS_TABSTOP|WS_VSCROLL,12,12,612,232);
        for(auto& t:menu::stock::tabs)SendMessageW(tabs,CB_ADDSTRING,0,LPARAM(wide(std::string(t.title)).c_str()));
        list=add(40,L"LISTBOX",L"",LBS_NOTIFY|LBS_NOINTEGRALHEIGHT|WS_VSCROLL|WS_BORDER|WS_TABSTOP,12,46,612,212);
        description=add(41,L"STATIC",L"",SS_NOPREFIX,14,268,608,119);
        auto button=[&](int id,const wchar_t* text,int x,int w){add(id,L"BUTTON",text,WS_TABSTOP,x,397,w,34);};
        button(less,L"-",12,42);button(more,L"+",60,42);button(select,L"Select",108,99);
        button(reset,L"Restore default",213,130);button(all,L"Restore tab",349,122);button(back,L"Back",477,147);
        while(!stopping && IsWindow(game) && IsWindow(panel)){
            MSG msg{};
            while(PeekMessageW(&msg,panel,0,0,PM_REMOVE)){
                if(msg.message==WM_KEYDOWN && msg.hwnd==list && full && !editing &&
                   (msg.wParam==VK_RETURN || msg.wParam==VK_LEFT || msg.wParam==VK_RIGHT)){
                    send(msg.wParam==VK_RETURN?select:msg.wParam==VK_LEFT?less:more);continue;
                }
                if(!IsDialogMessageW(panel,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}
            }
            draw(game);Sleep(20);
        }
        DestroyWindow(panel);UnregisterClassW(wc.lpszClassName,wc.hInstance);
    }
};
} // namespace fm::pause_row
