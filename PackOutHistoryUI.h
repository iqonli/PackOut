// PackIn restores the successful files of selected AutoDel roots, never their overwritten predecessors.
static U64 historyCount(const HistoryRoot& r,wchar_t state){U64 n=0;for(auto& v:r.files)if(v.second.state==state)++n;return n;}
static U64 historyPending(const HistoryRoot& r){return historyCount(r,L'S');}
static bool historyUncertain(const HistoryRoot& r){return historyCount(r,L'P')||historyCount(r,L'Q');}
static bool historyRootDone(const HistoryRoot& r){return historyCount(r,L'U')&&!historyPending(r)&&!historyUncertain(r);}
static bool historyOperationDone(const HistoryOperation& o){
    bool any=false;for(auto& v:o.roots){auto& r=v.second;any|=historyCount(r,L'U')!=0;if(historyPending(r)||historyUncertain(r))return false;}return any;
}
static const wchar_t* historyStatus(wchar_t s){
    switch(s){case L'S':return L"SUCCESS";case L'F':return L"FAILED";case L'D':return L"DUPLICATE";case L'K':return L"SKIPPED";case L'U':return L"RESTORED";case L'C':return L"CANCELLED";case L'P':case L'Q':return L"UNKNOWN";default:return L"NOT_PROCESSED";}
}
static bool packInParents(const fs::path& output,const fs::path& target){
    if(!beneath(target,output)||normalizedKey(target)==normalizedKey(output))return false;
    auto rel=target.parent_path().lexically_relative(output);auto p=output;
    if(!safeParents(p)||attr(p)==INVALID_FILE_ATTRIBUTES||!(attr(p)&FILE_ATTRIBUTE_DIRECTORY)||(attr(p)&FILE_ATTRIBUTE_REPARSE_POINT))return false;
    for(auto& c:rel){
        if(c==L".")continue;if(!validPart(c.wstring())||c==L"..")return false;p/=c;
        DWORD a=attr(p);if(a==INVALID_FILE_ATTRIBUTES){if(!CreateDirectoryW(longPath(p).c_str(),nullptr))return false;a=attr(p);}
        if(a==INVALID_FILE_ATTRIBUTES||!(a&FILE_ATTRIBUTE_DIRECTORY)||(a&FILE_ATTRIBUTE_REPARSE_POINT))return false;
    }
    return safeParents(target);
}
using PackInSelection=std::set<std::pair<std::wstring,std::wstring>>;
static int executePackIn(HistoryStore& store,const PackInSelection& selected){
    Progress g(Mode::PackIn);if(!g.create())return 1;g.history=&store;g.undoing=true;
    std::vector<HistoryOperation*> ops;for(auto& v:store.operations)ops.push_back(&v.second);
    std::sort(ops.begin(),ops.end(),[](auto a,auto b){return std::tie(a->ms,a->id)>std::tie(b->ms,b->id);});
    for(auto* o:ops)for(auto& v:o->roots)if(selected.count({o->id,v.first}))for(auto& fv:v.second.files)if(fv.second.state==L'S')g.total+=fv.second.size;
    g.start();
    for(auto* o:ops){
        if(g.cancel)break;
        for(auto& rv:o->roots){
            if(g.cancel)break;auto& r=rv.second;if(!selected.count({o->id,rv.first})||!historyPending(r))continue;
            g.histOp=o;g.histRoot=&r;
            if(!r.source.is_absolute()||r.source==r.source.root_path()||!safeParents(r.source)){g.err(r.source,L"原父目录不可用。");continue;}
            if(r.output.empty()){
                auto output=uniqueName(r.source.parent_path(),r.source.filename().wstring()+L" (PackIn)",g,r.source,nullptr,false,true);
                if(output.empty())continue;
                if(!CreateDirectoryW(longPath(output).c_str(),nullptr)){g.err(output,errorText(GetLastError()));continue;}
                r.output=output;store.save(*o,r);
            }
            if(normalizedKey(r.output.parent_path())!=normalizedKey(r.source.parent_path())||normalizedKey(r.output)==normalizedKey(r.source)||!safeParents(r.output)||attr(r.output)==INVALID_FILE_ATTRIBUTES||!(attr(r.output)&FILE_ATTRIBUTE_DIRECTORY)||(attr(r.output)&FILE_ATTRIBUTE_REPARSE_POINT)){
                g.err(r.output,L"既定恢复目录不存在或已不安全。");continue;
            }
            g.addDest(r.output);
            for(auto& fv:r.files){
                if(g.cancel)break;auto& f=fv.second;if(f.state!=L'S')continue;g.histFile=&f;g.forceApproved=false;
                auto rel=f.source.lexically_relative(r.source);auto target=r.output/rel;
                size_t before=g.log.size();bool ok=false;
                if(rel.empty()||rel.is_absolute()||!beneath(f.source,r.source)||!beneath(target,r.output)||!f.dest.is_absolute()||!beneath(f.dest,r.source.parent_path())||normalizedKey(f.dest)==normalizedKey(target)){
                    g.err(f.source,L"历史路径无效。");
                }else if(!safeParents(f.dest)||attr(f.dest)==INVALID_FILE_ATTRIBUTES||(attr(f.dest)&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))){
                    g.err(f.dest,L"文件不存在或已不是普通文件。");
                }else if(!packInParents(r.output,target)){
                    g.err(target,L"无法建立原相对目录结构。");
                }else if(attr(target)!=INVALID_FILE_ATTRIBUTES||!missing(GetLastError())){
                    g.err(target,L"恢复目标已存在或无法访问，不覆盖。");
                }else{
                    Node n;n.path=f.dest;n.size=f.size;n.weight=f.size;ok=transfer(n,target,Mode::AutoDel,false,g);
                }
                if(ok){++g.success;f.state=L'U';f.error.clear();}
                else{f.state=L'S';f.error=g.log.substr(before);if(f.error.empty())f.error=g.cancel?L"撤销已取消。":L"恢复未完成。";}
                store.save(*o,r,f);g.histFile=nullptr;
                if(!g.cancel)g.finishFile(f.size);
            }
        }
    }
    g.histOp=nullptr;g.histRoot=nullptr;g.histFile=nullptr;
    for(auto it=store.operations.begin();it!=store.operations.end();){if(historyOperationDone(it->second))it=store.operations.erase(it);else ++it;}
    store.compact();
    return g.finish({});
}
struct PackInDetail {
    HWND wnd{},edit{};std::wstring content;
    static LRESULT CALLBACK proc(HWND w,UINT m,WPARAM wp,LPARAM lp){
        auto* d=reinterpret_cast<PackInDetail*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(m==WM_NCCREATE){d=static_cast<PackInDetail*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(d));d->wnd=w;}
        if(!d)return DefWindowProcW(w,m,wp,lp);
        if(m==WM_CREATE){
            d->edit=control(w,L"EDIT",L"",ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|ES_AUTOHSCROLL|WS_VSCROLL|WS_HSCROLL|WS_TABSTOP,12,12,704,330,101,WS_EX_CLIENTEDGE);
            SendMessageW(d->edit,EM_SETLIMITTEXT,0x7ffffffe,0);SetWindowTextW(d->edit,d->content.c_str());
            control(w,L"BUTTON",L"复制记录",WS_TABSTOP,618,352,98,28,102);return 0;
        }
        if(m==WM_COMMAND&&LOWORD(wp)==102){SendMessageW(d->edit,EM_SETSEL,0,-1);SendMessageW(d->edit,WM_COPY,0,0);SendMessageW(d->edit,EM_SETSEL,0,0);return 0;}
        if(m==WM_CLOSE){DestroyWindow(w);return 0;}return DefWindowProcW(w,m,wp,lp);
    }
    void run(HWND owner){
        WNDCLASSW c{};c.lpfnWndProc=proc;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=L"PackOut.PackIn.Detail";c.hCursor=LoadCursorW(nullptr,IDC_ARROW);c.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);RegisterClassW(&c);
        RECT rect{0,0,uiScale(728),uiScale(392)};AdjustWindowRectEx(&rect,WS_CAPTION|WS_SYSMENU,FALSE,WS_EX_DLGMODALFRAME);
        wnd=CreateWindowExW(WS_EX_DLGMODALFRAME,c.lpszClassName,L"PackOut PackIn 详细信息",WS_CAPTION|WS_SYSMENU|WS_VISIBLE,CW_USEDEFAULT,CW_USEDEFAULT,rect.right-rect.left,rect.bottom-rect.top,owner,nullptr,c.hInstance,this);
        if(!wnd)return;EnableWindow(owner,FALSE);SetForegroundWindow(wnd);MSG msg;while(IsWindow(wnd)&&GetMessageW(&msg,nullptr,0,0)>0)if(!IsDialogMessageW(wnd,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}EnableWindow(owner,TRUE);SetForegroundWindow(owner);
    }
};
struct PackInWindow {
    struct Row{HistoryOperation* op=nullptr;HistoryRoot* root=nullptr;HTREEITEM item=nullptr;};
    HistoryStore& store;HWND wnd{},tree{},summary{},details{},execute{};HIMAGELIST states=nullptr;std::deque<Row> rows;PackInSelection selected;bool busy=false;
    explicit PackInWindow(HistoryStore& s):store(s){}
    ~PackInWindow(){if(IsWindow(wnd))DestroyWindow(wnd);if(states){using Fn=BOOL(WINAPI*)(HIMAGELIST);auto f=reinterpret_cast<Fn>(GetProcAddress(controlsModule(),"ImageList_Destroy"));if(f)f(states);}}
    static std::wstring shortName(const fs::path& p){auto s=p.filename().wstring();if(s.size()>28)s=s.substr(0,27)+L"…";return s;}
    bool makeStates(){
        using Create=HIMAGELIST(WINAPI*)(int,int,UINT,int,int);using Add=int(WINAPI*)(HIMAGELIST,HBITMAP,COLORREF);
        auto create=reinterpret_cast<Create>(GetProcAddress(controlsModule(),"ImageList_Create"));auto add=reinterpret_cast<Add>(GetProcAddress(controlsModule(),"ImageList_AddMasked"));
        if(!create||!add)return false;int sz=uiScale(16);states=create(sz,sz,ILC_COLOR24|ILC_MASK,3,1);if(!states)return false;
        HDC screen=GetDC(wnd),dc=CreateCompatibleDC(screen);BITMAPINFO bi{};bi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);bi.bmiHeader.biWidth=sz;bi.bmiHeader.biHeight=-sz;bi.bmiHeader.biPlanes=1;bi.bmiHeader.biBitCount=24;bi.bmiHeader.biCompression=BI_RGB;void* pixels=nullptr;HBITMAP b=CreateDIBSection(screen,&bi,DIB_RGB_COLORS,&pixels,nullptr,0);if(!dc||!b){if(b)DeleteObject(b);if(dc)DeleteDC(dc);ReleaseDC(wnd,screen);return false;}auto old=SelectObject(dc,b);HBRUSH mask=CreateSolidBrush(RGB(255,0,255));
        for(int i=0;i<3;++i){RECT rc{0,0,sz,sz};FillRect(dc,&rc,mask);InflateRect(&rc,-1,-1);DrawFrameControl(dc,&rc,DFC_BUTTON,i==2?(DFCS_BUTTON3STATE|DFCS_CHECKED):DFCS_BUTTONCHECK|(i?DFCS_CHECKED:0));if(add(states,b,RGB(255,0,255))<0){SelectObject(dc,old);DeleteObject(mask);DeleteObject(b);DeleteDC(dc);ReleaseDC(wnd,screen);return false;}}
        SelectObject(dc,old);DeleteObject(mask);DeleteObject(b);DeleteDC(dc);ReleaseDC(wnd,screen);SendMessageW(tree,TVM_SETIMAGELIST,TVSIL_STATE,reinterpret_cast<LPARAM>(states));return true;
    }
    std::vector<HistoryRoot*> selectable(const Row& row){
        std::vector<HistoryRoot*> v;if(row.root){if(historyPending(*row.root))v.push_back(row.root);}
        else for(auto& x:row.op->roots)if(historyPending(x.second))v.push_back(&x.second);return v;
    }
    std::pair<std::wstring,std::wstring> key(const Row& row,const HistoryRoot& r){return {row.op->id,normalizedKey(r.source)};}
    int state(const Row& row){
        auto v=selectable(row);size_t n=0;for(auto* r:v)if(selected.count(key(row,*r)))++n;
        return !n?1:n==v.size()?2:3;
    }
    void sync(){
        U64 count=0,files=0;for(auto& k:selected){auto oi=store.operations.find(k.first);if(oi==store.operations.end())continue;auto ri=oi->second.roots.find(k.second);if(ri!=oi->second.roots.end()&&historyPending(ri->second)){++count;files+=historyPending(ri->second);}}
        for(auto& row:rows){TVITEMW i{};i.mask=TVIF_STATE;i.hItem=row.item;i.stateMask=TVIS_STATEIMAGEMASK;i.state=INDEXTOSTATEIMAGEMASK(state(row));SendMessageW(tree,TVM_SETITEMW,0,reinterpret_cast<LPARAM>(&i));}
        SetWindowTextW(summary,(L"已选择 "+std::to_wstring(count)+L" 个文件夹，共 "+std::to_wstring(files)+L" 个待恢复文件").c_str());EnableWindow(execute,files!=0&&!busy);InvalidateRect(tree,nullptr,TRUE);
    }
    void toggle(Row& row){
        if(busy)return;auto v=selectable(row);bool check=state(row)!=2;for(auto* r:v){auto k=key(row,*r);if(check)selected.insert(k);else selected.erase(k);}sync();
    }
    Row* itemRow(HTREEITEM h){
        if(!h)return nullptr;TVITEMW i{};i.mask=TVIF_PARAM;i.hItem=h;if(!SendMessageW(tree,TVM_GETITEMW,0,reinterpret_cast<LPARAM>(&i)))return nullptr;return reinterpret_cast<Row*>(i.lParam);
    }
    void insert(HistoryOperation& op,HistoryRoot* r,HTREEITEM parent,const std::wstring& label){
        rows.push_back({&op,r,nullptr});auto& row=rows.back();TVINSERTSTRUCTW v{};v.hParent=parent;v.hInsertAfter=TVI_LAST;v.item.mask=TVIF_TEXT|TVIF_PARAM|TVIF_STATE;v.item.pszText=const_cast<wchar_t*>(label.c_str());v.item.lParam=reinterpret_cast<LPARAM>(&row);v.item.stateMask=TVIS_STATEIMAGEMASK;v.item.state=INDEXTOSTATEIMAGEMASK(1);
        row.item=reinterpret_cast<HTREEITEM>(SendMessageW(tree,TVM_INSERTITEMW,0,reinterpret_cast<LPARAM>(&v)));
    }
    void reload(){
        SendMessageW(tree,TVM_DELETEITEM,0,reinterpret_cast<LPARAM>(TVI_ROOT));rows.clear();selected.clear();
        std::vector<HistoryOperation*> ops;for(auto& x:store.operations)ops.push_back(&x.second);std::sort(ops.begin(),ops.end(),[](auto a,auto b){return std::tie(a->ms,a->id)>std::tie(b->ms,b->id);});
        for(auto* op:ops){
            if(op->roots.size()==1){auto& r=op->roots.begin()->second;if(!historyRootDone(r))insert(*op,&r,TVI_ROOT,historyTime(op->ms)+L"  "+shortName(r.source));}
            else {size_t n=0;for(auto& x:op->roots)if(!historyRootDone(x.second))++n;if(!n)continue;
                insert(*op,nullptr,TVI_ROOT,historyTime(op->ms)+L"  "+std::to_wstring(n)+L" 个文件夹");auto parent=rows.back().item;
                for(auto& x:op->roots)if(!historyRootDone(x.second))insert(*op,&x.second,parent,shortName(x.second.source));}
        }
        auto first=reinterpret_cast<HTREEITEM>(SendMessageW(tree,TVM_GETNEXTITEM,TVGN_ROOT,0));if(first)SendMessageW(tree,TVM_SELECTITEM,TVGN_CARET,reinterpret_cast<LPARAM>(first));EnableWindow(details,first!=nullptr);sync();
    }
    void showDetails(){
        auto* row=itemRow(reinterpret_cast<HTREEITEM>(SendMessageW(tree,TVM_GETNEXTITEM,TVGN_CARET,0)));if(!row)return;
        PackInDetail d;d.content=historyTime(row->op->ms,true)+L"\r\n\r\n";
        for(auto& rv:row->op->roots){auto& r=rv.second;if(row->root&&row->root!=&r)continue;d.content+=L"原始目录："+r.source.wstring()+L"\r\n恢复目录："+(r.output.empty()?L"未分配":r.output.wstring())+L"\r\n";
            d.content+=L"SUCCESS="+std::to_wstring(historyCount(r,L'S')+historyCount(r,L'U'))+L"  FAILED="+std::to_wstring(historyCount(r,L'F'))+L"  WARNING="+std::to_wstring(r.warnings)+L"  RESTORED="+std::to_wstring(historyCount(r,L'U'))+L"\r\n\r\n";
            for(auto& fv:r.files){auto& f=fv.second;d.content+=std::wstring(historyStatus(f.state))+L"  "+f.source.wstring()+L"\r\n";if(!f.dest.empty())d.content+=L"    → "+f.dest.wstring()+L"\r\n";if(!f.error.empty())d.content+=L"    "+f.error+L"\r\n";}d.content+=L"\r\n";
        }d.run(wnd);
    }
    void runSelected(){
        if(selected.empty()||busy)return;auto copy=selected;
        if(links(wnd,L"PackOut PackIn",L"执行撤销",getText(summary)+L"\r\n恢复到各原父目录中的新 PackIn 文件夹。",{L"执行撤销"})!=0)return;
        busy=true;ShowWindow(wnd,SW_HIDE);
        try{executePackIn(store,copy);reload();}
        catch(...){MessageBoxW(wnd,L"历史日志或恢复操作失败。未确认的文件不会自动再次移动，请检查文件和日志。",L"PackOut PackIn",MB_OK|MB_ICONERROR);DestroyWindow(wnd);return;}
        busy=false;sync();ShowWindow(wnd,SW_SHOW);SetForegroundWindow(wnd);
    }
    LRESULT draw(NMTVCUSTOMDRAW* n){
        switch(n->nmcd.dwDrawStage){
        case CDDS_PREPAINT:return CDRF_NOTIFYITEMDRAW;
        case CDDS_ITEMPREPAINT:return CDRF_NOTIFYPOSTPAINT;
        case CDDS_ITEMPOSTPAINT:{
            auto* row=reinterpret_cast<Row*>(n->nmcd.lItemlParam);if(!row)return CDRF_DODEFAULT;
            U64 s=0,f=0,w=0;for(auto& rv:row->op->roots){auto& r=rv.second;if(row->root&&row->root!=&r)continue;s+=historyCount(r,L'S')+historyCount(r,L'U');f+=historyCount(r,L'F')+historyCount(r,L'P')+historyCount(r,L'Q');w+=r.warnings;}
            HDC dc=n->nmcd.hdc;auto font=SelectObject(dc,uiFont());int old=SetBkMode(dc,OPAQUE);auto bg=SetBkColor(dc,GetSysColor(COLOR_WINDOW));auto prev=GetTextColor(dc);
            U64 vals[]={s,f,w};COLORREF colors[]={RGB(0,128,0),RGB(192,0,0),RGB(184,153,0)};
            for(int i=0;i<3;i++){RECT rc{uiScale(430+i*84),n->nmcd.rc.top,uiScale(430+(i+1)*84),n->nmcd.rc.bottom};FillRect(dc,&rc,GetSysColorBrush(COLOR_WINDOW));SetTextColor(dc,vals[i]?colors[i]:GetSysColor(COLOR_WINDOWTEXT));auto text=std::to_wstring(vals[i]);DrawTextW(dc,text.c_str(),-1,&rc,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);}
            SetTextColor(dc,prev);SetBkColor(dc,bg);SetBkMode(dc,old);SelectObject(dc,font);return CDRF_DODEFAULT;
        }}return CDRF_DODEFAULT;
    }
    static LRESULT CALLBACK proc(HWND w,UINT m,WPARAM wp,LPARAM lp){
        auto* d=reinterpret_cast<PackInWindow*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(m==WM_NCCREATE){d=static_cast<PackInWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(d));d->wnd=w;}
        if(!d)return DefWindowProcW(w,m,wp,lp);
        if(m==WM_CREATE){
            control(w,L"STATIC",L"历史记录",0,14,12,684,22);
            control(w,L"STATIC",L"操作时间 / 原始文件夹",0,20,39,414,22);
            for(int i=0;i<3;i++)control(w,L"STATIC",i==0?L"SUCCESS":i==1?L"FAILED":L"WARNING",SS_CENTER,446+i*84,39,84,22);
            d->tree=control(w,WC_TREEVIEWW,L"",TVS_HASBUTTONS|TVS_HASLINES|TVS_LINESATROOT|TVS_SHOWSELALWAYS|TVS_NOHSCROLL|WS_TABSTOP,14,62,686,276,301,WS_EX_CLIENTEDGE);
            d->summary=control(w,L"STATIC",L"",0,14,349,686,22);
            d->details=control(w,L"BUTTON",L"查看详情",WS_TABSTOP,490,380,98,28,302);
            d->execute=control(w,L"BUTTON",L"执行撤销",WS_TABSTOP|BS_DEFPUSHBUTTON,600,380,100,28,303);
            if(!d->tree||!d->makeStates())return -1;d->reload();return 0;
        }
        if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(lp)->hwndFrom==d->tree){
            auto code=reinterpret_cast<NMHDR*>(lp)->code;
            if(code==NM_CUSTOMDRAW)return d->draw(reinterpret_cast<NMTVCUSTOMDRAW*>(lp));
            if(code==NM_CLICK){TVHITTESTINFO hit{};GetCursorPos(&hit.pt);ScreenToClient(d->tree,&hit.pt);SendMessageW(d->tree,TVM_HITTEST,0,reinterpret_cast<LPARAM>(&hit));if(hit.flags&TVHT_ONITEMSTATEICON){if(auto* r=d->itemRow(hit.hItem))d->toggle(*r);return 1;}}
            if(code==TVN_KEYDOWN&&reinterpret_cast<NMTVKEYDOWN*>(lp)->wVKey==VK_SPACE){if(auto* r=d->itemRow(reinterpret_cast<HTREEITEM>(SendMessageW(d->tree,TVM_GETNEXTITEM,TVGN_CARET,0))))d->toggle(*r);return 1;}
            if(code==NM_DBLCLK){d->showDetails();return 0;}
        }
        if(m==WM_COMMAND){if(LOWORD(wp)==302)d->showDetails();else if(LOWORD(wp)==303)d->runSelected();return 0;}
        if(m==WM_CLOSE){if(!d->busy)DestroyWindow(w);return 0;}
        return DefWindowProcW(w,m,wp,lp);
    }
    int run(){
        WNDCLASSW c{};c.lpfnWndProc=proc;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=L"PackOut.PackIn";c.hCursor=LoadCursorW(nullptr,IDC_ARROW);c.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);RegisterClassW(&c);
        RECT r{0,0,uiScale(714),uiScale(420)};AdjustWindowRectEx(&r,WS_CAPTION|WS_SYSMENU,FALSE,WS_EX_DLGMODALFRAME);
        wnd=CreateWindowExW(WS_EX_DLGMODALFRAME,c.lpszClassName,L"PackOut PackIn",WS_CAPTION|WS_SYSMENU|WS_VISIBLE,CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,nullptr,nullptr,c.hInstance,this);
        if(!wnd)return 1;SetForegroundWindow(wnd);SetFocus(tree);MSG msg;while(IsWindow(wnd)&&GetMessageW(&msg,nullptr,0,0)>0)if(!IsDialogMessageW(wnd,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}return 0;
    }
};
static int packInWindow(){
    try{HistoryStore history;PackInWindow ui(history);return ui.run();}
    catch(...){MessageBoxW(nullptr,L"无法读取历史日志，或另一个 PackOut 正在使用日志。",L"PackOut PackIn",MB_OK|MB_ICONERROR);return 1;}
}
