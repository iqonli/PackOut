// PackIn restores the successful files of selected AutoDel roots, never their overwritten predecessors.
static U64 historyCount(const HistoryRoot& r,wchar_t state){U64 n=0;for(auto& v:r.files)if(v.second.state==state)++n;return n;}
static U64 historyPending(const HistoryRoot& r){return historyCount(r,L'S');}
static bool historyUncertain(const HistoryRoot& r){return historyCount(r,L'P')||historyCount(r,L'Q');}
static bool historyNeedsFinalize(const HistoryRoot& r){
    if(r.finalized||historyPending(r)||historyUncertain(r))return false;
    return historyCount(r,L'U')>0||(r.snapshot&&r.complete&&r.files.empty()&&!r.directories.empty());
}
static bool historyActionable(const HistoryRoot& r){return historyPending(r)||historyNeedsFinalize(r);}
// A failed or skipped original remains reviewable until explicitly cleared.
// A fully restored root is removed independently of other roots in its batch.
static bool historyRootDone(const HistoryRoot& r){
    if(!r.finalized)return false;
    if(r.files.empty())return r.snapshot&&r.complete&&!r.directories.empty();
    for(const auto& f:r.files)if(f.second.state!=L'U')return false;
    return true;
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
static bool restoreSnapshotDirs(HistoryRoot& r,Progress& g){
    if(!r.snapshot||!r.complete)return false;
    for(auto& fv:r.files)if(fv.second.state!=L'U')return false;
    for(auto& d:r.directories){
        if(g.cancel||!beneath(d,r.source))return false;
        if(normalizedKey(d)==normalizedKey(r.source))continue;
        auto rel=d.lexically_relative(r.source);
        if(rel.empty()||rel.is_absolute()||!packInParents(r.output,r.output/rel/L".PackIn-directory-check"))return false;
    }return true;
}
static bool verifySnapshot(HistoryRoot& r,Progress& g){
    if(!r.snapshot||!r.complete||!restoreSnapshotDirs(r,g)||g.cancel)return false;
    auto n=scan(r.output,g);
    if(!validTree(n)||g.cancel)return false;
    std::set<std::wstring> dirs,files;
    std::map<std::wstring,const HistoryFile*> expected;
    for(auto& d:r.directories)dirs.insert(d.lexically_relative(r.source).wstring());
    for(auto& fv:r.files){auto& f=fv.second;if(!f.originalHashed||f.state!=L'U')return false;expected.emplace(f.source.lexically_relative(r.source).wstring(),&f);}
    std::vector<const Node*> todo{&n};
    while(!todo.empty()){
        if(g.cancel)return false;
        auto* x=todo.back();todo.pop_back();auto rel=x->path.lexically_relative(r.output).wstring();
        if(x->dir()){
            if(!dirs.erase(rel))return false;
            for(auto& c:x->children)todo.push_back(&c);
        }else{
            auto it=expected.find(rel);if(it==expected.end()||!files.insert(rel).second||!safeParents(x->path)||!noExtraStreams(x->path))return false;
            auto& f=*it->second;Handle h(openRead(x->path));Hash k{};BY_HANDLE_FILE_INFORMATION before{},after{};
            if(!h.ok()||!identity(h.h,before)||!hashFile(h.h,k,g)||!identity(h.h,after)||!unchanged(before,after)||k.size!=f.originalSize||k.lo!=f.originalLo||k.hi!=f.originalHi)return false;
        }
    }
    return !g.cancel&&dirs.empty()&&files.size()==expected.size();
}
static bool otherHistoryNeeds(const HistoryStore& store,const HistoryFile& f){
    for(auto& ov:store.operations)for(auto& rv:ov.second.roots)for(auto& fv:rv.second.files){
        auto& x=fv.second;if(&x!=&f&&(x.state==L'S'||x.state==L'P'||x.state==L'Q')&&!x.dest.empty()&&normalizedKey(x.dest)==normalizedKey(f.dest))return true;
    }return false;
}
static void packInRenameError(Progress& g,const fs::path& from,const fs::path& to){
    links(g.wnd,L"恢复失败",L"恢复"+from.wstring()+L"到"+to.wstring()+L"失败。",L"",{L"行"});
    g.err(from,L"无法恢复目录名称。");
}
static void finalizePackIn(HistoryStore& store,HistoryOperation& o,HistoryRoot& r,Progress& g){
    if(!historyNeedsFinalize(r)||g.cancel)return;

    // A rename may have completed even if its final journal append was interrupted.
    if(r.renamePending){
        if(normalizedKey(r.output)==normalizedKey(r.source)){
            if(verifySnapshot(r,g)){r.finalized=true;store.save(o,r);}
            else if(!g.cancel)g.err(r.output,L"已恢复目录无法验证。");
            return;
        }
        DWORD existing=attr(r.output);
        if(existing==INVALID_FILE_ATTRIBUTES&&missing(GetLastError())){
            auto old=r.output;r.output=r.source;
            if(!verifySnapshot(r,g)){r.output=old;if(!g.cancel)packInRenameError(g,old,r.source);return;}
            store.save(o,r);r.finalized=true;store.save(o,r);g.addDest(r.output);return;
        }
    }
    if(!r.cleanup){
        bool equal=verifySnapshot(r,g);if(g.cancel)return;
        if(equal){
            int choice=links(g.wnd,L"恭喜",L"恭喜你！“"+r.output.filename().wstring()+L"”与原目录完全一致。",
                L"",{L"什么也不做",L"删除PackOut的文件，并恢复目录名称"});
            if(choice==1){r.cleanup=true;store.save(o,r);}
        }
        if(!r.cleanup){r.finalized=true;store.save(o,r);return;}
    }
    if(!verifySnapshot(r,g)){
        if(!g.cancel)g.err(r.output,L"恢复目录已变化，未删除PackOut文件。");
        return;
    }

    // Include cleanup comparisons in the existing PackIn byte progress.
    U64 remaining=0;for(const auto& fv:r.files)if(!fv.second.cleaned)remaining+=fv.second.size;
    g.total+=remaining;g.cleaning=true;SetWindowTextW(g.modeLabel,L"MODE=PackIn Cleanup");g.update(&r.output,true);
    for(auto& fv:r.files){
        if(g.cancel){g.cleaning=false;return;}
        auto& f=fv.second;if(f.cleaned)continue;
        g.update(&f.dest,true);
        auto target=r.output/f.source.lexically_relative(r.source);
        if(f.state!=L'U'||f.dest.empty()||!f.dest.is_absolute()||
           !beneath(f.dest,r.source.parent_path())||!beneath(target,r.output)||
           otherHistoryNeeds(store,f)||!noExtraStreams(target)){
            g.err(f.dest,L"无法确认PackOut文件可安全删除，已保留。");g.keep(f.dest);
        }else{
            DWORD a=attr(f.dest);
            if(a==INVALID_FILE_ATTRIBUTES&&missing(GetLastError())){
                // A deletion may have completed just before the previous process stopped.
                f.cleaned=true;store.save(o,r,f);
            }else if(removePackInCopy(f.dest,target,g)){
                f.cleaned=true;store.save(o,r,f);
            }else if(!g.cancel){g.err(f.dest,L"无法确认PackOut文件可安全删除，已保留。");g.keep(f.dest);}
        }
        if(!g.cancel)g.finishFile(f.size);
    }
    g.cleaning=false;if(g.cancel)return;
    for(const auto& fv:r.files)if(!fv.second.cleaned)return;

    // Delete empty output directories only if AutoDel explicitly journaled their creation.
    std::vector<fs::path> dirs(r.resultDirectories.begin(),r.resultDirectories.end());
    std::sort(dirs.begin(),dirs.end(),[](const fs::path& a,const fs::path& b){
        auto depth=[](const fs::path& p){return std::distance(p.begin(),p.end());};
        if(depth(a)!=depth(b))return depth(a)>depth(b);
        return a.wstring()>b.wstring();
    });
    for(const auto& dir:dirs){
        if(g.cancel)return;g.update(&dir,true);
        if(!safeParents(dir)||!beneath(dir,r.source.parent_path())||
           normalizedKey(dir)==normalizedKey(r.source.parent_path())){
            g.err(dir,L"无法安全清理PackOut目录。");return;
        }
        DWORD a=attr(dir);
        if(a==INVALID_FILE_ATTRIBUTES&&missing(GetLastError()))continue;
        if(a==INVALID_FILE_ATTRIBUTES||!(a&FILE_ATTRIBUTE_DIRECTORY)||(a&FILE_ATTRIBUTE_REPARSE_POINT)||
           !RemoveDirectoryW(longPath(dir).c_str())){
            g.err(dir,L"PackOut目录未清空或无法删除。");return;
        }
    }

    // Rename only after all recorded PackOut files and newly created empty directories are gone.
    if(!r.renamePending){r.renamePending=true;store.save(o,r);}
    const auto old=r.output;
    DWORD existing=attr(r.source);
    if(existing!=INVALID_FILE_ATTRIBUTES||!missing(GetLastError())||
       !safeParents(old)||!safeParents(r.source)||
       !MoveFileExW(longPath(old).c_str(),longPath(r.source).c_str(),MOVEFILE_WRITE_THROUGH)){
        if(!g.cancel)packInRenameError(g,old,r.source);
        return;
    }
    r.output=r.source;store.save(o,r);r.finalized=true;store.save(o,r);g.addDest(r.output);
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
            if(g.cancel)break;auto& r=rv.second;if(!selected.count({o->id,rv.first})||!historyActionable(r))continue;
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
                    Node n;n.path=f.dest;n.size=f.size;n.weight=f.size;ok=transfer(n,target,Mode::PackIn,false,g);
                }
                if(ok){++g.success;f.state=L'U';f.error.clear();}
                else{f.state=L'S';f.error=g.log.substr(before);if(f.error.empty())f.error=g.cancel?L"撤销已取消。":L"恢复未完成。";}
                store.save(*o,r,f);g.histFile=nullptr;
                if(!g.cancel)g.finishFile(f.size);
            }
            g.histFile=nullptr;finalizePackIn(store,*o,r,g);
        }
    }
    g.histOp=nullptr;g.histRoot=nullptr;g.histFile=nullptr;
    for(auto it=store.operations.begin();it!=store.operations.end();){
        auto& roots=it->second.roots;
        for(auto ri=roots.begin();ri!=roots.end();)if(historyRootDone(ri->second))ri=roots.erase(ri);else ++ri;
        if(roots.empty())it=store.operations.erase(it);else ++it;
    }
    store.compact();
    return g.finish({});
}
// Use the system Explorer TreeView theme for native disclosure arrows.
static void explorerTreeTheme(HWND tree){
    static HMODULE module=LoadLibraryW(L"uxtheme.dll");
    using Fn=HRESULT(WINAPI*)(HWND,LPCWSTR,LPCWSTR);
    auto set=module?reinterpret_cast<Fn>(GetProcAddress(module,"SetWindowTheme")):nullptr;
    if(tree&&set)set(tree,L"Explorer",nullptr);
}

struct PackInDetail {
    struct Entry {
        HTREEITEM item=nullptr; std::wstring label,prefix,suffix; wchar_t status=0;
        std::vector<Entry*> peers;
    };
    HWND wnd{},left{},right{},edit{}; HFONT boldFont=nullptr;
    HistoryOperation* op=nullptr; HistoryRoot* only=nullptr;
    std::wstring content,counts; std::deque<Entry> entries; bool syncing=false;
    ~PackInDetail(){if(IsWindow(wnd))DestroyWindow(wnd);if(boldFont)DeleteObject(boldFont);}
    static COLORREF statusColor(wchar_t state){
        if(state==L'S'||state==L'U')return RGB(0,128,0);
        if(state==L'F')return RGB(192,0,0);
        if(state==L'P'||state==L'Q')return RGB(184,153,0);
        return GetSysColor(COLOR_WINDOWTEXT);
    }
    Entry* add(HWND tree,HTREEITEM parent,const std::wstring& label,wchar_t status=0,const std::wstring& prefix={},const std::wstring& suffix={}){
        entries.push_back({nullptr,label,prefix,suffix,status,{}});auto& e=entries.back();
        TVINSERTSTRUCTW t{};t.hParent=parent;t.hInsertAfter=TVI_LAST;t.item.mask=TVIF_TEXT|TVIF_PARAM;
        t.item.pszText=const_cast<wchar_t*>(e.label.c_str());t.item.lParam=reinterpret_cast<LPARAM>(&e);
        if(!suffix.empty()){t.item.mask|=TVIF_STATE;t.item.stateMask=TVIS_BOLD;t.item.state=TVIS_BOLD;}
        e.item=reinterpret_cast<HTREEITEM>(SendMessageW(tree,TVM_INSERTITEMW,0,reinterpret_cast<LPARAM>(&t)));return &e;
    }
    using Branches=std::map<std::wstring,Entry*>;
    Entry* addPath(HWND tree,Entry* base,const fs::path& rel,wchar_t status,Branches& branches){
        auto p=base;fs::path key;
        for(auto it=rel.begin();it!=rel.end();++it){
            if(*it==L"."||*it==L"..")return nullptr;
            key/=*it;auto k=normalizedKey(key);auto last=std::next(it)==rel.end();
            auto found=branches.find(k);
            if(found!=branches.end()){p=found->second;if(last&&status)p->status=status;}
            else {p=add(tree,p->item,it->wstring(),last?status:0);branches[k]=p;}
        }return p==base?nullptr:p;
    }
    static void pair(Entry* a,Entry* b){if(a&&b){a->peers.push_back(b);b->peers.push_back(a);}}
    void fill(){
        if(!op)return;
        SendMessageW(left,WM_SETREDRAW,FALSE,0);SendMessageW(right,WM_SETREDRAW,FALSE,0);
        for(auto& rv:op->roots){
            auto& r=rv.second;if(only&&only!=&r)continue;
            auto parent=r.source.parent_path();auto original=r.source.wstring(),prefix=parent.wstring();
            // AutoDel always sends each root's children to that root's parent.
            // If a history entry does not satisfy that invariant, show plain text instead.
            bool comparable=!parent.empty()&&r.source!=parent&&original.size()>prefix.size()&&normalizedKey(fs::path(original.substr(0,prefix.size())))==normalizedKey(parent);
            for(auto& fv:r.files){auto& f=fv.second;if(!f.dest.empty()&&!beneath(f.dest,parent))comparable=false;}
            std::wstring suffix=comparable?original.substr(prefix.size()):L"";
            auto* src=add(left,TVI_ROOT,original,0,comparable?prefix:L"",suffix);
            auto* dst=add(right,TVI_ROOT,parent.wstring());pair(src,dst);Branches l,rp;
            for(auto& dir:r.directories)if(normalizedKey(dir)!=normalizedKey(r.source))addPath(left,src,dir.lexically_relative(r.source),0,l);
            for(auto& fv:r.files){
                auto& f=fv.second;auto rel=f.source.lexically_relative(r.source);
                auto* a=addPath(left,src,rel,f.state,l);
                // Only confirmed results are displayed on the right. Failed or
                // interrupted attempts are in the original tree and Log.
                if(f.state!=L'S'&&f.state!=L'D'&&f.state!=L'U')continue;
                if(f.dest.empty()||!beneath(f.dest,parent))continue;
                auto* b=addPath(right,dst,f.dest.lexically_relative(parent),f.state,rp);pair(a,b);
            }
            SendMessageW(left,TVM_EXPAND,TVE_EXPAND,reinterpret_cast<LPARAM>(src->item));
            SendMessageW(right,TVM_EXPAND,TVE_EXPAND,reinterpret_cast<LPARAM>(dst->item));
            // Expand nested branches too, so the initial comparison is visible.
            for(auto& b:l)SendMessageW(left,TVM_EXPAND,TVE_EXPAND,reinterpret_cast<LPARAM>(b.second->item));
            for(auto& b:rp)SendMessageW(right,TVM_EXPAND,TVE_EXPAND,reinterpret_cast<LPARAM>(b.second->item));
        }
        // Expanding later nodes can scroll a TreeView. Explicitly restore
        // both scroll positions to the first root after populating everything.
        for(HWND tree:{left,right}){
            auto first=SendMessageW(tree,TVM_GETNEXTITEM,TVGN_ROOT,0);
            if(first)SendMessageW(tree,TVM_SELECTITEM,TVGN_FIRSTVISIBLE,first);
            SendMessageW(tree,WM_HSCROLL,SB_LEFT,0);
        }
        SendMessageW(left,WM_SETREDRAW,TRUE,0);SendMessageW(right,WM_SETREDRAW,TRUE,0);
        InvalidateRect(left,nullptr,TRUE);InvalidateRect(right,nullptr,TRUE);
    }
    LRESULT draw(HWND tree,NMTVCUSTOMDRAW* d){
        auto stage=d->nmcd.dwDrawStage;
        if(stage==CDDS_PREPAINT)return CDRF_NOTIFYITEMDRAW;
        auto* e=reinterpret_cast<Entry*>(d->nmcd.lItemlParam);if(!e)return CDRF_DODEFAULT;
        bool selected=(d->nmcd.uItemState&CDIS_SELECTED)!=0;
        if(stage==CDDS_ITEMPREPAINT){
            if(!selected&&e->status)d->clrText=statusColor(e->status);
            if(tree==left&&!e->suffix.empty())return CDRF_NOTIFYPOSTPAINT;
            return CDRF_DODEFAULT;
        }
        if(stage==CDDS_ITEMPOSTPAINT&&tree==left&&!e->suffix.empty()&&boldFont){
            // TreeView reserves the full bold label width via TVIS_BOLD. Repaint
            // just that label, keeping its prefix normal and the differing suffix bold.
            RECT rc{};auto item=e->item;memcpy(&rc,&item,sizeof(item));
            if(!SendMessageW(tree,TVM_GETITEMRECT,TRUE,reinterpret_cast<LPARAM>(&rc)))return CDRF_DODEFAULT;
            HDC dc=d->nmcd.hdc;int saved=SaveDC(dc);IntersectClipRect(dc,rc.left,rc.top,rc.right,rc.bottom);
            COLORREF bg=selected?(GetFocus()==tree?GetSysColor(COLOR_HIGHLIGHT):GetSysColor(COLOR_BTNFACE)):GetSysColor(COLOR_WINDOW);
            COLORREF fg=selected&&GetFocus()==tree?GetSysColor(COLOR_HIGHLIGHTTEXT):GetSysColor(COLOR_WINDOWTEXT);
            HBRUSH brush=CreateSolidBrush(bg);FillRect(dc,&rc,brush);DeleteObject(brush);
            SetBkMode(dc,TRANSPARENT);SetTextColor(dc,fg);SelectObject(dc,uiFont());
            SIZE extent{};GetTextExtentPoint32W(dc,e->prefix.c_str(),static_cast<int>(e->prefix.size()),&extent);
            RECT a=rc;a.right=a.left+extent.cx;DrawTextW(dc,e->prefix.c_str(),-1,&a,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
            RECT b=rc;b.left=a.right;SelectObject(dc,boldFont);DrawTextW(dc,e->suffix.c_str(),-1,&b,DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
            if(selected&&GetFocus()==tree)DrawFocusRect(dc,&rc);RestoreDC(dc,saved);return CDRF_DODEFAULT;
        }
        return CDRF_DODEFAULT;
    }
    void synchronize(HWND from,NMTREEVIEWW* n){
        if(syncing)return;auto* e=reinterpret_cast<Entry*>(n->itemNew.lParam);if(!e||e->peers.empty())return;
        HWND other=from==left?right:left;syncing=true;
        auto peer=e->peers.front();SendMessageW(other,TVM_SELECTITEM,TVGN_CARET,reinterpret_cast<LPARAM>(peer->item));SendMessageW(other,TVM_ENSUREVISIBLE,0,reinterpret_cast<LPARAM>(peer->item));syncing=false;
    }
    static LRESULT CALLBACK proc(HWND w,UINT m,WPARAM wp,LPARAM lp){
        auto* d=reinterpret_cast<PackInDetail*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(m==WM_NCCREATE){d=static_cast<PackInDetail*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(d));d->wnd=w;}
        if(!d)return DefWindowProcW(w,m,wp,lp);
        if(m==WM_CREATE){
            LOGFONTW lf{};if(GetObjectW(uiFont(),sizeof(lf),&lf)){lf.lfWeight=FW_BOLD;d->boldFont=CreateFontIndirectW(&lf);}
            control(w,L"STATIC",historyTime(d->op->ms,true),0,14,12,732,22);
            control(w,L"STATIC",d->counts,0,14,36,732,22);
            control(w,L"STATIC",L"原目录结构",0,14,65,360,22);
            control(w,L"STATIC",L"RESULT目录结构",0,386,65,360,22);
            DWORD flags=TVS_HASBUTTONS|TVS_LINESATROOT|TVS_SHOWSELALWAYS|WS_TABSTOP;
            d->left=control(w,WC_TREEVIEWW,L"",flags,14,88,360,226,104,WS_EX_CLIENTEDGE);
            d->right=control(w,WC_TREEVIEWW,L"",flags,386,88,360,226,105,WS_EX_CLIENTEDGE);
            control(w,L"STATIC",L"Log",0,14,325,732,22);
            d->edit=control(w,L"EDIT",L"",ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|ES_AUTOHSCROLL|WS_VSCROLL|WS_HSCROLL|WS_TABSTOP,14,348,732,122,101,WS_EX_CLIENTEDGE);
            SendMessageW(d->edit,EM_SETLIMITTEXT,0x7ffffffe,0);SetWindowTextW(d->edit,d->content.c_str());
            control(w,L"BUTTON",L"复制记录",WS_TABSTOP,648,482,98,28,102);
            if(!d->left||!d->right||!d->edit)return -1;explorerTreeTheme(d->left);explorerTreeTheme(d->right);d->fill();return 0;
        }
        if(m==WM_NOTIFY){
            auto* n=reinterpret_cast<NMHDR*>(lp);if(n->hwndFrom==d->left||n->hwndFrom==d->right){
                if(n->code==NM_CUSTOMDRAW)return d->draw(n->hwndFrom,reinterpret_cast<NMTVCUSTOMDRAW*>(lp));
                if(n->code==TVN_SELCHANGEDW)d->synchronize(n->hwndFrom,reinterpret_cast<NMTREEVIEWW*>(lp));
            }
        }
        if(m==WM_COMMAND&&LOWORD(wp)==102){SendMessageW(d->edit,EM_SETSEL,0,-1);SendMessageW(d->edit,WM_COPY,0,0);SendMessageW(d->edit,EM_SETSEL,0,0);return 0;}
        if(m==WM_CLOSE){DestroyWindow(w);return 0;}return DefWindowProcW(w,m,wp,lp);
    }
    void run(HWND owner){
        WNDCLASSW c{};c.lpfnWndProc=proc;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=L"PackOut.PackIn.Detail";c.hCursor=LoadCursorW(nullptr,IDC_ARROW);c.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);RegisterClassW(&c);
        RECT rect{0,0,uiScale(760),uiScale(524)};AdjustWindowRectEx(&rect,WS_CAPTION|WS_SYSMENU,FALSE,WS_EX_DLGMODALFRAME);
        wnd=CreateWindowExW(WS_EX_DLGMODALFRAME,c.lpszClassName,L"PackOut - PackIn 详细信息",WS_CAPTION|WS_SYSMENU,CW_USEDEFAULT,CW_USEDEFAULT,rect.right-rect.left,rect.bottom-rect.top,owner,nullptr,c.hInstance,this);
        if(!wnd)return;centerPopup(wnd,popupMonitor(owner));EnableWindow(owner,FALSE);ShowWindow(wnd,SW_SHOW);SetForegroundWindow(wnd);MSG msg;while(IsWindow(wnd)&&GetMessageW(&msg,nullptr,0,0)>0)if(!IsDialogMessageW(wnd,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}EnableWindow(owner,TRUE);SetForegroundWindow(owner);
    }
};
struct PackInWindow {
    struct Row{HistoryOperation* op=nullptr;HistoryRoot* root=nullptr;HTREEITEM item=nullptr;};
    HistoryStore& store;HWND wnd{},tree{},summary{},details{},execute{},clear{};HIMAGELIST states=nullptr;WNDPROC originalTreeProc=nullptr;bool checkboxPressed=false;std::deque<Row> rows;PackInSelection selected;bool busy=false,modal=false,watchReady=false,hadHistory=false;U64 historyBytes=0,historyWrite=0;
    explicit PackInWindow(HistoryStore& s):store(s){}
    ~PackInWindow(){if(IsWindow(wnd))DestroyWindow(wnd);if(states){using Fn=BOOL(WINAPI*)(HIMAGELIST);auto f=reinterpret_cast<Fn>(GetProcAddress(controlsModule(),"ImageList_Destroy"));if(f)f(states);}}
    static std::wstring shortName(const fs::path& p){auto s=p.filename().wstring();if(s.size()>28)s=s.substr(0,27)+L"…";return s;}
    // Ask Common Controls itself to draw all three checkbox states.
    // Never mix TVS_CHECKBOXES with the extended checkbox style.
    bool makeStates(){
        SendMessageW(tree,TVM_SETEXTENDEDSTYLE,TVS_EX_PARTIALCHECKBOXES,TVS_EX_PARTIALCHECKBOXES);
        states=reinterpret_cast<HIMAGELIST>(SendMessageW(tree,TVM_GETIMAGELIST,TVSIL_STATE,0));
        using Count=int(WINAPI*)(HIMAGELIST);
        auto count=reinterpret_cast<Count>(GetProcAddress(controlsModule(),"ImageList_GetImageCount"));
        if(!states||!count||count(states)<3)return false;
        if(!SetPropW(tree,L"PackOut.PackIn.Owner",this))return false;
        originalTreeProc=reinterpret_cast<WNDPROC>(SetWindowLongPtrW(tree,GWLP_WNDPROC,reinterpret_cast<LONG_PTR>(treeProc)));
        if(!originalTreeProc){RemovePropW(tree,L"PackOut.PackIn.Owner");return false;}
        return true;
    }
    static LRESULT CALLBACK treeProc(HWND w,UINT m,WPARAM wp,LPARAM lp){
        auto* d=static_cast<PackInWindow*>(GetPropW(w,L"PackOut.PackIn.Owner"));
        if(!d)return DefWindowProcW(w,m,wp,lp);
        // Keep selection ownership in PackIn, not in the native default
        // two-state toggle. The native control only renders the state images.
        if(m==WM_LBUTTONDOWN||m==WM_LBUTTONDBLCLK){
            TVHITTESTINFO hit{};hit.pt.x=static_cast<short>(LOWORD(lp));hit.pt.y=static_cast<short>(HIWORD(lp));
            SendMessageW(w,TVM_HITTEST,0,reinterpret_cast<LPARAM>(&hit));
            if(hit.flags&TVHT_ONITEMSTATEICON){
                SetFocus(w);d->checkboxPressed=true;
                if(m==WM_LBUTTONDOWN)if(auto* r=d->itemRow(hit.hItem))d->toggle(*r);
                return 0;
            }
        }
        if(m==WM_LBUTTONUP&&d->checkboxPressed){d->checkboxPressed=false;return 0;}
        if(m==WM_KEYDOWN&&wp==VK_SPACE){
            if(!(lp&(1LL<<30)))if(auto* r=d->itemRow(reinterpret_cast<HTREEITEM>(SendMessageW(w,TVM_GETNEXTITEM,TVGN_CARET,0))))d->toggle(*r);
            return 0;
        }
        if((m==WM_CHAR||m==WM_KEYUP)&&wp==VK_SPACE)return 0;
        if(m==WM_NCDESTROY){auto proc=d->originalTreeProc;RemovePropW(w,L"PackOut.PackIn.Owner");return CallWindowProcW(proc,w,m,wp,lp);}
        return CallWindowProcW(d->originalTreeProc,w,m,wp,lp);
    }
    std::vector<HistoryRoot*> selectable(const Row& row){
        if(row.root)return {row.root};
        std::vector<HistoryRoot*> v;
        for(auto& x:row.op->roots)if(!historyRootDone(x.second))v.push_back(&x.second);
        return v;
    }
    std::pair<std::wstring,std::wstring> key(const Row& row,const HistoryRoot& r){return {row.op->id,normalizedKey(r.source)};}
    int state(const Row& row){
        auto v=selectable(row);size_t n=0;for(auto* r:v)if(selected.count(key(row,*r)))++n;
        return !n?1:n==v.size()?2:3;
    }
    void sync(){
        U64 count=0,files=0;bool canUndo=false;
        for(auto& k:selected){
            auto oi=store.operations.find(k.first);if(oi==store.operations.end())continue;
            auto ri=oi->second.roots.find(k.second);if(ri==oi->second.roots.end())continue;
            ++count;files+=historyPending(ri->second);canUndo|=historyActionable(ri->second);
        }
        for(auto& row:rows){TVITEMW i{};i.mask=TVIF_STATE;i.hItem=row.item;i.stateMask=TVIS_STATEIMAGEMASK;i.state=INDEXTOSTATEIMAGEMASK(state(row));SendMessageW(tree,TVM_SETITEMW,0,reinterpret_cast<LPARAM>(&i));}
        SetWindowTextW(summary,(L"已选择 "+std::to_wstring(count)+L" 个文件夹，共 "+std::to_wstring(files)+L" 个待恢复文件").c_str());
        EnableWindow(execute,canUndo&&!busy);EnableWindow(clear,count!=0&&!busy);InvalidateRect(tree,nullptr,TRUE);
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
    void historyStamp(bool& exists,U64& size,U64& stamp)const{
        WIN32_FILE_ATTRIBUTE_DATA d{};
        exists=GetFileAttributesExW(longPath(store.path).c_str(),GetFileExInfoStandard,&d)!=FALSE;
        if(!exists){size=0;stamp=0;return;}
        size=(static_cast<U64>(d.nFileSizeHigh)<<32)|d.nFileSizeLow;
        stamp=(static_cast<U64>(d.ftLastWriteTime.dwHighDateTime)<<32)|d.ftLastWriteTime.dwLowDateTime;
    }
    void recordHistoryStamp(){historyStamp(hadHistory,historyBytes,historyWrite);}
    void refreshHistory(){
        if(busy||modal||!watchReady||!IsWindowEnabled(wnd)||!IsWindowVisible(wnd))return;
        bool exists=false;U64 size=0,stamp=0;historyStamp(exists,size,stamp);
        if(exists==hadHistory&&size==historyBytes&&stamp==historyWrite)return;
        auto checked=selected;std::set<std::wstring> expanded;
        std::wstring caretOp,caretRoot;
        for(const auto& row:rows){
            if(!row.root){
                TVITEMW i{};i.mask=TVIF_STATE;i.hItem=row.item;i.stateMask=TVIS_EXPANDED;
                if(SendMessageW(tree,TVM_GETITEMW,0,reinterpret_cast<LPARAM>(&i))&&(i.state&TVIS_EXPANDED))expanded.insert(row.op->id);
            }
            if(row.item==reinterpret_cast<HTREEITEM>(SendMessageW(tree,TVM_GETNEXTITEM,TVGN_CARET,0))){
                caretOp=row.op->id;caretRoot=row.root?normalizedKey(row.root->source):L"";
            }
        }
        // Unbind TreeView row pointers before the history map is replaced.
        SendMessageW(tree,TVM_DELETEITEM,0,reinterpret_cast<LPARAM>(TVI_ROOT));
        rows.clear();selected.clear();
        try{
            store.acquire(); // A separate AutoDel has finished or made a new durable event.
            reload();
            for(const auto& k:checked){
                auto it=store.operations.find(k.first);
                if(it!=store.operations.end()&&it->second.roots.count(k.second))selected.insert(k);
            }
            for(const auto& row:rows){
                if(!row.root&&expanded.count(row.op->id))
                    SendMessageW(tree,TVM_EXPAND,TVE_EXPAND,reinterpret_cast<LPARAM>(row.item));
                if(row.op->id==caretOp&&((row.root?normalizedKey(row.root->source):L"")==caretRoot))
                    SendMessageW(tree,TVM_SELECTITEM,TVGN_CARET,reinterpret_cast<LPARAM>(row.item));
            }
            sync();store.release();recordHistoryStamp();
        }catch(...){
            store.release(); // A failed load retains the prior in-memory history.
            reload();
        }
    }
    void showDetails(){
        if(busy)return;
        auto* row=itemRow(reinterpret_cast<HTREEITEM>(SendMessageW(tree,TVM_GETNEXTITEM,TVGN_CARET,0)));if(!row)return;
        modal=true;
        PackInDetail d;d.op=row->op;d.only=row->root;d.content=historyTime(row->op->ms,true)+L"\r\n\r\n";
        U64 success=0,failed=0,duplicate=0,warning=0,restored=0;for(auto& rv:row->op->roots){auto& r=rv.second;if(row->root&&row->root!=&r)continue;success+=historyCount(r,L'S')+historyCount(r,L'U');failed+=historyCount(r,L'F');duplicate+=historyCount(r,L'D');warning+=r.warnings;restored+=historyCount(r,L'U');}
        d.counts=L"SUCCESS="+std::to_wstring(success)+L"  FAILED="+std::to_wstring(failed)+L"  DUPLICATE="+std::to_wstring(duplicate)+L"  WARNING="+std::to_wstring(warning)+L"  RESTORED="+std::to_wstring(restored);
        for(auto& rv:row->op->roots){auto& r=rv.second;if(row->root&&row->root!=&r)continue;d.content+=L"原始目录："+r.source.wstring()+L"\r\n恢复目录："+(r.output.empty()?L"未分配":r.output.wstring())+L"\r\n";
            d.content+=L"SUCCESS="+std::to_wstring(historyCount(r,L'S')+historyCount(r,L'U'))+L"  FAILED="+std::to_wstring(historyCount(r,L'F'))+L"  WARNING="+std::to_wstring(r.warnings)+L"  RESTORED="+std::to_wstring(historyCount(r,L'U'))+L"\r\n\r\n";
            for(auto& fv:r.files){auto& f=fv.second;d.content+=std::wstring(historyStatus(f.state))+L"  "+f.source.wstring()+L"\r\n";if(!f.dest.empty())d.content+=L"    → "+f.dest.wstring()+L"\r\n";if(!f.error.empty())d.content+=L"    "+f.error+L"\r\n";}d.content+=L"\r\n";
        }d.run(wnd);modal=false;
    }
    void clearHistory(){
        if(busy||selected.empty())return;
        auto checked=selected;busy=true;
        int approved=links(wnd,L"PackOut - PackIn",L"清除历史",L"",{L"CHECK"});
        if(approved!=0){busy=false;return;}
        SendMessageW(tree,TVM_DELETEITEM,0,reinterpret_cast<LPARAM>(TVI_ROOT));
        rows.clear();selected.clear();
        try{
            store.acquire();
            for(const auto& k:checked){
                auto o=store.operations.find(k.first);if(o==store.operations.end())continue;
                o->second.roots.erase(k.second);
                if(o->second.roots.empty())store.operations.erase(o);
            }
            store.compact();store.release();reload();recordHistoryStamp();
        }catch(...){
            store.release();
            centeredMessageBox(wnd,L"无法清除历史日志。",L"PackOut - PackIn",MB_OK|MB_ICONERROR);
            reload();
        }
        busy=false;sync();
    }
    void runSelected(){
        if(selected.empty()||busy)return;
        auto copy=selected;busy=true;
        int approved=links(wnd,L"PackOut - PackIn",L"执行撤销",L"",{L"CHECK"});
        if(approved!=0){busy=false;return;}
        ShowWindow(wnd,SW_HIDE);
        SendMessageW(tree,TVM_DELETEITEM,0,reinterpret_cast<LPARAM>(TVI_ROOT));
        rows.clear();selected.clear();
        try{store.acquire();executePackIn(store,copy);store.release();reload();recordHistoryStamp();}
        catch(...){
            store.release();
            centeredMessageBox(wnd,L"历史日志或恢复操作失败。未确认的文件不会自动再次移动，请检查文件和日志。",L"PackOut - PackIn",MB_OK|MB_ICONERROR);
            DestroyWindow(wnd);return;
        }
        busy=false;sync();centerPopup(wnd,MonitorFromWindow(wnd,MONITOR_DEFAULTTONEAREST));ShowWindow(wnd,SW_SHOW);SetForegroundWindow(wnd);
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
            control(w,L"STATIC",L"操作时间 原目录",0,20,39,414,22);
            for(int i=0;i<3;i++)control(w,L"STATIC",i==0?L"SUCCESS":i==1?L"FAILED":L"WARNING",SS_CENTER,446+i*84,39,84,22);
            d->tree=control(w,WC_TREEVIEWW,L"",TVS_HASBUTTONS|TVS_LINESATROOT|TVS_SHOWSELALWAYS|TVS_NOHSCROLL|WS_TABSTOP,14,62,686,276,301,WS_EX_CLIENTEDGE);
            d->summary=control(w,L"STATIC",L"",0,14,349,686,22);
            d->clear=control(w,L"BUTTON",L"清除历史",WS_TABSTOP,14,380,98,28,304);
            d->details=control(w,L"BUTTON",L"查看详情",WS_TABSTOP,490,380,98,28,302);
            d->execute=control(w,L"BUTTON",L"执行撤销",WS_TABSTOP|BS_DEFPUSHBUTTON,600,380,100,28,303);
            if(!d->tree)return -1;explorerTreeTheme(d->tree);if(!d->makeStates())return -1;d->reload();return 0;
        }
        if(m==WM_TIMER&&wp==1){d->refreshHistory();return 0;}
        if(m==WM_DESTROY){KillTimer(w,1);return 0;}
        if(m==WM_NOTIFY&&reinterpret_cast<NMHDR*>(lp)->hwndFrom==d->tree){
            auto code=reinterpret_cast<NMHDR*>(lp)->code;
            if(code==NM_CUSTOMDRAW)return d->draw(reinterpret_cast<NMTVCUSTOMDRAW*>(lp));
            if(code==NM_DBLCLK){d->showDetails();return 0;}
        }
        if(m==WM_COMMAND){if(LOWORD(wp)==302)d->showDetails();else if(LOWORD(wp)==303)d->runSelected();else if(LOWORD(wp)==304)d->clearHistory();return 0;}
        if(m==WM_CLOSE){if(!d->busy)DestroyWindow(w);return 0;}
        return DefWindowProcW(w,m,wp,lp);
    }
    int run(){
        WNDCLASSW c{};c.lpfnWndProc=proc;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=L"PackOut.PackIn";c.hCursor=LoadCursorW(nullptr,IDC_ARROW);c.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);RegisterClassW(&c);
        RECT r{0,0,uiScale(714),uiScale(420)};AdjustWindowRectEx(&r,WS_CAPTION|WS_SYSMENU,FALSE,WS_EX_DLGMODALFRAME);
        wnd=CreateWindowExW(WS_EX_DLGMODALFRAME,c.lpszClassName,L"PackOut - PackIn",WS_CAPTION|WS_SYSMENU,CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,nullptr,nullptr,c.hInstance,this);
        if(!wnd)return 1;recordHistoryStamp();store.release();watchReady=true;SetTimer(wnd,1,1200,nullptr);centerPopup(wnd);ShowWindow(wnd,SW_SHOW);SetForegroundWindow(wnd);SetFocus(tree);MSG msg;while(IsWindow(wnd)&&GetMessageW(&msg,nullptr,0,0)>0)if(!IsDialogMessageW(wnd,&msg)){TranslateMessage(&msg);DispatchMessageW(&msg);}return 0;
    }
};
static int packInWindow(){
    try{HistoryStore history;PackInWindow ui(history);return ui.run();}
    catch(...){centeredMessageBox(nullptr,L"无法读取历史日志，或另一个 PackOut 正在使用日志。",L"PackOut - PackIn",MB_OK|MB_ICONERROR);return 1;}
}
