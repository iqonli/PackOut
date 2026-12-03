// PackOut 2.2.1 file engine and native UI.
#include <deque>
#include <tuple>
#include <richedit.h>
#include <commdlg.h>
#include <map>
#include <set>
#include <memory>
#include <fstream>
#include <sstream>
#include <iomanip>
#include <cstring>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <cstddef>
#define XXH_INLINE_ALL
#include "third_party/xxhash.h"
#pragma comment(lib,"shlwapi.lib")
#pragma comment(lib,"gdi32.lib")
using U64 = unsigned long long;
static const wchar_t* modeName(Mode m) { return m==Mode::AutoDel?L"AutoDel":m==Mode::Copy?L"Copy":m==Mode::TakeOut?L"TakeOut":L"PackIn"; }
static std::wstring longPath(const fs::path& p) {
    auto s=p.wstring();
    if(s.rfind(L"\\\\?\\",0)==0) return s;
    if(s.rfind(L"\\\\",0)==0) return L"\\\\?\\UNC\\"+s.substr(2);
    return L"\\\\?\\"+s;
}
static DWORD attr(const fs::path& p) { return GetFileAttributesW(longPath(p).c_str()); }
static bool filePresent(const fs::path& p) { return attr(p)!=INVALID_FILE_ATTRIBUTES; }
static bool safeParents(const fs::path& p) {
    for(auto q=p.parent_path();!q.empty();q=q.parent_path()){
        DWORD a=attr(q);if(a==INVALID_FILE_ATTRIBUTES||!(a&FILE_ATTRIBUTE_DIRECTORY)||(a&FILE_ATTRIBUTE_REPARSE_POINT))return false;
        if(q==q.root_path())break;
    }return true;
}
static bool missing(DWORD e) { return e==ERROR_FILE_NOT_FOUND||e==ERROR_PATH_NOT_FOUND; }
static void selectShellResults(const std::vector<fs::path>& results);
static bool beneath(const fs::path& p,const fs::path& q) {
    auto a=normalizedKey(p),b=normalizedKey(q);
    return a==b || (!b.empty()&&a.size()>b.size()&&a.compare(0,b.size(),b)==0&&(b.back()==L'\\'||a[b.size()]==L'\\'));
}
static std::wstring bytes(U64 n) {
    static const wchar_t* units[]={L"B",L"KiB",L"MiB",L"GiB",L"TiB",L"PiB"};
    double v=static_cast<double>(n); unsigned u=0;
    while(v>=1024&&u<5){v/=1024;++u;}
    std::wostringstream s; s<<std::fixed<<std::setprecision(u?2:0)<<v<<L" "<<units[u];return s.str();
}
static std::wstring stamp(FILETIME t) {
    FILETIME l{}; SYSTEMTIME s{}; if(!FileTimeToLocalFileTime(&t,&l)||!FileTimeToSystemTime(&l,&s))return L"";
    wchar_t b[64]; swprintf_s(b,L"%u/%u/%u %02u:%02u:%02u",s.wYear,s.wMonth,s.wDay,s.wHour,s.wMinute,s.wSecond);return b;
}
static HFONT uiFont() {
    static HFONT f=[](){NONCLIENTMETRICSW n{};n.cbSize=sizeof(n);
        return SystemParametersInfoW(SPI_GETNONCLIENTMETRICS,sizeof(n),&n,0)?CreateFontIndirectW(&n.lfMessageFont):static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));}();
    return f;
}
static int uiScale(int value){static int dpi=[](){HDC dc=GetDC(nullptr);int d=dc?GetDeviceCaps(dc,LOGPIXELSX):96;if(dc)ReleaseDC(nullptr,dc);return d?d:96;}();return MulDiv(value,dpi,96);}
static HWND control(HWND p,const wchar_t* cls,const std::wstring& s,DWORD style,int x,int y,int w,int h,int id=0,DWORD ex=0) {
    HWND c=CreateWindowExW(ex,cls,s.c_str(),WS_CHILD|WS_VISIBLE|style,uiScale(x),uiScale(y),uiScale(w),uiScale(h),p,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
    if(c) SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(uiFont()),TRUE);
    return c;
}
static std::wstring getText(HWND w) {int n=GetWindowTextLengthW(w);std::wstring s(static_cast<size_t>(n)+1,L'\0');GetWindowTextW(w,s.data(),n+1);s.resize(n);return s;}
static void pump() {MSG msg;while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessageW(&msg);}}
static HMODULE controlsModule() {
    static HMODULE m=LoadLibraryW(L"comctl32.dll");
    return m;
}
static void initControls() {
    using Fn=BOOL(WINAPI*)(const INITCOMMONCONTROLSEX*);
    auto f=reinterpret_cast<Fn>(GetProcAddress(controlsModule(),"InitCommonControlsEx"));
    INITCOMMONCONTROLSEX c{sizeof(c),ICC_PROGRESS_CLASS|ICC_STANDARD_CLASSES|ICC_TREEVIEW_CLASSES|ICC_LISTVIEW_CLASSES};if(f)f(&c);
}
static int links(HWND parent,const wchar_t* title,const std::wstring& main,const std::wstring& detail,
                 const std::vector<std::wstring>& choices,const wchar_t* check=nullptr,bool* checked=nullptr,int defaultChoice=0) {
    std::vector<TASKDIALOG_BUTTON> b;for(size_t i=0;i<choices.size();++i)b.push_back({100+static_cast<int>(i),choices[i].c_str()});
    TASKDIALOGCONFIG c{};c.cbSize=sizeof(c);c.hwndParent=parent;c.pszWindowTitle=title;c.pszMainInstruction=main.c_str();
    c.pszContent=detail.empty()?nullptr:detail.c_str();c.dwFlags=TDF_USE_COMMAND_LINKS|TDF_ALLOW_DIALOG_CANCELLATION|TDF_POSITION_RELATIVE_TO_WINDOW;
    if(check){c.pszVerificationText=check;if(checked&&*checked)c.dwFlags|=TDF_VERIFICATION_FLAG_CHECKED;}
    c.pfCallback=centerTaskDialog;c.lpCallbackData=reinterpret_cast<LONG_PTR>(popupMonitor(parent));
    c.pButtons=b.data();c.cButtons=static_cast<UINT>(b.size());c.nDefaultButton=100+defaultChoice;
    // cxWidth is expressed in dialog units, not pixels.
    c.cxWidth=choices.size()==2&&!check?175:detail.empty()?215:245;
    using Fn=HRESULT(WINAPI*)(const TASKDIALOGCONFIG*,int*,int*,BOOL*);
    auto mod=controlsModule();auto f=mod?reinterpret_cast<Fn>(GetProcAddress(mod,"TaskDialogIndirect")):nullptr;
    if(!f&&mod){using V=HRESULT(CALLBACK*)(DLLVERSIONINFO*);auto v=reinterpret_cast<V>(GetProcAddress(mod,"DllGetVersion"));DLLVERSIONINFO i{};i.cbSize=sizeof(i);if(v&&SUCCEEDED(v(&i))&&(i.dwMajorVersion>6||(i.dwMajorVersion==6&&i.dwMinorVersion>=10)))f=reinterpret_cast<Fn>(GetProcAddress(mod,MAKEINTRESOURCEA(345)));}
    int result=IDCANCEL;BOOL v=FALSE;
    if(!f||FAILED(f(&c,&result,nullptr,&v))) {
        centeredMessageBox(parent,L"无法打开操作选项。",L"PackOut",MB_OK|MB_ICONERROR);return -1;
    }
    if(checked)*checked=v!=FALSE;
    return result>=100&&result<100+static_cast<int>(choices.size())?result-100:-1;
}
static bool validPart(const std::wstring& s) {
    if(s.empty()||s==L"."||s==L".."||s.back()==L' '||s.back()==L'.')return false;
    for(wchar_t c:s)if(c<32||wcschr(L"<>:\"/\\|?*",c))return false;
    auto n=s.substr(0,s.find(L'.'));for(auto& c:n)c=static_cast<wchar_t>(towupper(c));
    if(n==L"CON"||n==L"PRN"||n==L"AUX"||n==L"NUL"||n==L"CONIN$"||n==L"CONOUT$")return false;
    if(n.size()==4&&(n.substr(0,3)==L"COM"||n.substr(0,3)==L"LPT")&&wcschr(L"123456789¹²³",n[3]))return false;
    return true;
}
static bool separatorValid(const std::wstring& s) {
    for(wchar_t c:s)if(c<32||wcschr(L"<>:\"/\\|?*",c))return false;return true;
}
static std::wstring renderName(const std::wstring& pattern,const std::wstring& base,U64 n,bool* index=nullptr) {
    std::wstring out;bool has=false;
    for(size_t i=0;i<pattern.size();) {
        if(pattern.compare(i,10,L"%filename%")==0){out+=base;i+=10;continue;}
        if(pattern.compare(i,6,L"%index")==0) {
            size_t j=i+6;while(j<pattern.size()&&pattern[j]==L'0')++j;
            if(j<pattern.size()&&pattern[j]==L'%') {
                auto num=std::to_wstring(n);size_t width=j-i-6;
                if(width>num.size())out.append(width-num.size(),L'0');
                out+=num;i=j+1;has=true;continue;
            }
        }
        out+=pattern[i++];
    }
    if(index)*index=has;return out;
}
static bool templateValid(const std::wstring& t) {
    bool has=false;auto a=renderName(t,L"Music",1,&has);
    return has&&validPart(a)&&validPart(renderName(t,L"Music",2))&&a!=renderName(t,L"Music",2);
}
struct InputDialog {
    HWND wnd{},edit{},preview{},ok{}; bool pattern=false;int result=-1;std::wstring value;
    void update() {
        value=getText(edit);std::wstring p;
        if(pattern){p=L"Music.flac";for(U64 n:{1ULL,2ULL,34ULL,567ULL})p+=L"\r\n"+renderName(value,L"Music",n)+L".flac";}
        else p=L"Music/Album/01.flac → Music"+value+L"Album"+value+L"01.flac\r\nPictures/tag/01.png → Pictures"+value+L"tag"+value+L"01.png";
        SetWindowTextW(preview,p.c_str());EnableWindow(ok,pattern?templateValid(value):separatorValid(value));
    }
    static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        auto* d=reinterpret_cast<InputDialog*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(msg==WM_NCCREATE){d=static_cast<InputDialog*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(d));d->wnd=w;}
        if(!d)return DefWindowProcW(w,msg,wp,lp);
        if(msg==WM_CREATE){
            control(w,L"STATIC",d->pattern?L"设置重命名内容":L"设置路径分隔符",0,14,12,402,22);
            d->edit=control(w,L"EDIT",d->value,WS_TABSTOP|ES_AUTOHSCROLL,14,37,402,26,10,WS_EX_CLIENTEDGE);
            SendMessageW(d->edit,EM_LIMITTEXT,512,0);
            int y=75;
            if(d->pattern){
                // A read-only multiline edit expands real tabs using one common tab stop.
                HWND help=control(w,L"EDIT",L"",ES_MULTILINE|ES_READONLY|ES_LEFT,14,y,402,82);
                static HFONT helpFont=[](){
                    LOGFONTW lf{};
                    if(!GetObjectW(uiFont(),sizeof(lf),&lf))return uiFont();
                    wcscpy_s(lf.lfFaceName,LF_FACESIZE,L"Consolas");
                    lf.lfCharSet=DEFAULT_CHARSET;
                    HFONT f=CreateFontIndirectW(&lf);return f?f:uiFont();
                }();
                SendMessageW(help,WM_SETFONT,reinterpret_cast<WPARAM>(helpFont),FALSE);
                int tab=76;SendMessageW(help,EM_SETTABSTOPS,1,reinterpret_cast<LPARAM>(&tab));
                SetWindowTextW(help,L"%filename%\t文件名（不含扩展名）\r\n%index%\t1 2 34 567\r\n%index00%\t01 02 34 567\r\n%index000%\t001 002 034 567");
                y+=88;
            }
            control(w,L"STATIC",L"预览",0,14,y,402,21);
            d->preview=control(w,L"STATIC",L"",SS_LEFT,14,y+23,402,d->pattern?100:66);
            int by=y+(d->pattern?132:100);
            control(w,L"BUTTON",L"上一步",WS_TABSTOP,256,by,76,26,11);
            d->ok=control(w,L"BUTTON",L"确定",WS_TABSTOP|BS_DEFPUSHBUTTON,338,by,76,26,IDOK);
            d->update();return 0;
        }
        if(msg==WM_CTLCOLORSTATIC){
            HDC dc=reinterpret_cast<HDC>(wp);
            SetTextColor(dc,GetSysColor(COLOR_BTNTEXT));SetBkColor(dc,GetSysColor(COLOR_BTNFACE));
            return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));
        }
        if(msg==WM_COMMAND){if(LOWORD(wp)==10&&HIWORD(wp)==EN_CHANGE&&d->preview)d->update();
            else if(LOWORD(wp)==IDOK&&IsWindowEnabled(d->ok)){d->result=1;DestroyWindow(w);}
            else if(LOWORD(wp)==11){d->result=0;DestroyWindow(w);}
            else if(LOWORD(wp)==IDCANCEL)DestroyWindow(w);return 0;}
        if(msg==WM_CLOSE){DestroyWindow(w);return 0;}return DefWindowProcW(w,msg,wp,lp);
    }
    int run(bool p,std::wstring& v) {
        pattern=p;value=v;WNDCLASSW c{};c.lpfnWndProc=proc;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=L"PackOut.Input";c.hCursor=LoadCursorW(nullptr,IDC_ARROW);c.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);RegisterClassW(&c);
        RECT r{0,0,uiScale(430),uiScale(p?334:212)};AdjustWindowRectEx(&r,WS_CAPTION|WS_SYSMENU,FALSE,WS_EX_DLGMODALFRAME);
        wnd=CreateWindowExW(WS_EX_DLGMODALFRAME,L"PackOut.Input",L"重命名",WS_CAPTION|WS_SYSMENU,CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,nullptr,nullptr,c.hInstance,this);
        if(!wnd)return -1;centerPopup(wnd);ShowWindow(wnd,SW_SHOW);SetForegroundWindow(wnd);SetFocus(edit);MSG m;
        while(IsWindow(wnd)&&GetMessageW(&m,nullptr,0,0)>0)if(!IsDialogMessageW(wnd,&m)){TranslateMessage(&m);DispatchMessageW(&m);}
        if(result==1)v=value;return result;
    }
};
struct Options {
    int naming=0,fileRule=-1,dirRule=-1;bool merge=false,dedup=false,configured=false;int recursive=-1;bool shellSelect=false;
    std::wstring pattern=L"%filename% (%index%)",sep=L"_";fs::path report;
};
static constexpr wchar_t TAKE_SETTINGS[]=L"Software\\IQ Online Studio\\PackOut";
static bool recursiveSetting(){
    HKEY h=nullptr;DWORD value=0,size=sizeof(value),type=0;
    if(RegOpenKeyExW(HKEY_CURRENT_USER,TAKE_SETTINGS,0,KEY_QUERY_VALUE,&h)==ERROR_SUCCESS){
        if(RegQueryValueExW(h,L"RecursiveTarget",nullptr,&type,reinterpret_cast<BYTE*>(&value),&size)!=ERROR_SUCCESS||type!=REG_DWORD)value=0;
        RegCloseKey(h);
    }return value!=0;
}
static DWORD setRecursiveSetting(bool on){
    HKEY h=nullptr;DWORD err=RegCreateKeyExW(HKEY_CURRENT_USER,TAKE_SETTINGS,0,nullptr,0,KEY_SET_VALUE,nullptr,&h,nullptr);
    if(err!=ERROR_SUCCESS)return err;
    DWORD value=on?1:0;err=RegSetValueExW(h,L"RecursiveTarget",0,REG_DWORD,reinterpret_cast<const BYTE*>(&value),sizeof(value));RegCloseKey(h);return err;
}
static void loadTakeSettings(Options& o){
    HKEY h=nullptr;if(RegOpenKeyExW(HKEY_CURRENT_USER,TAKE_SETTINGS,0,KEY_QUERY_VALUE,&h)!=ERROR_SUCCESS)return;
    auto read=[&](const wchar_t* key,std::wstring& v){wchar_t b[513]{};DWORD type=0,n=sizeof(b);if(RegQueryValueExW(h,key,nullptr,&type,reinterpret_cast<BYTE*>(b),&n)==ERROR_SUCCESS&&type==REG_SZ){b[512]=0;v=b;}};
    read(L"Pattern",o.pattern);read(L"Separator",o.sep);DWORD v=0,n=sizeof(v);if(RegQueryValueExW(h,L"Dedup",nullptr,nullptr,reinterpret_cast<BYTE*>(&v),&n)==ERROR_SUCCESS)o.dedup=v!=0;RegCloseKey(h);
    if(!templateValid(o.pattern))o.pattern=L"%filename% (%index%)";if(!separatorValid(o.sep))o.sep=L"_";
}
static void saveTakeSettings(const Options& o){
    HKEY h=nullptr;if(RegCreateKeyExW(HKEY_CURRENT_USER,TAKE_SETTINGS,0,nullptr,0,KEY_SET_VALUE,nullptr,&h,nullptr)!=ERROR_SUCCESS)return;
    writeReg(h,L"Pattern",o.pattern);writeReg(h,L"Separator",o.sep);DWORD v=o.dedup?1:0;RegSetValueExW(h,L"Dedup",0,REG_DWORD,reinterpret_cast<const BYTE*>(&v),sizeof(v));RegCloseKey(h);
}
static bool takeOptions(Options& o,size_t count) {
    if(o.configured)return true;
    loadTakeSettings(o);
    if(count>1){int a=links(nullptr,L"PackOut - TakeOut",L"已选择 "+std::to_wstring(count)+L" 个文件夹",L"",{L"为每个文件夹分别处理",L"将所有文件夹合并Take"});if(a<0)return false;o.merge=a==1;}
    for(;;){
        int a=links(nullptr,L"PackOut - TakeOut",L"重命名每个文件到",L"",{L"原文件名，有同名文件时重命名",L"原文件名，有较深层同名文件时重命名到“相对路径/文件名”",L"相对路径/文件名"},L"若文件完全相同，仅保留第一个，其他跳过",&o.dedup);
        if(a<0)return false;o.naming=a;InputDialog d;int r=d.run(a==0,a==0?o.pattern:o.sep);if(r==1){saveTakeSettings(o);return true;}if(r<0)return false;
    }
}
// Append-only UTF-8 per-user AutoDel journal. Complete operations are compacted out.
struct HistoryFile {
    fs::path source,dest; wchar_t state=L'N'; U64 size=0,lo=0,hi=0; std::wstring error;
    bool originalHashed=false;U64 originalSize=0,originalLo=0,originalHi=0;bool cleaned=false;
};
struct HistoryRoot {fs::path source,output; U64 warnings=0;std::map<std::wstring,HistoryFile> files;std::set<fs::path> directories,resultDirectories;bool snapshot=false,complete=false,finalized=false,cleanup=false,renamePending=false;};
struct HistoryOperation {std::wstring id;U64 ms=0;std::map<std::wstring,HistoryRoot> roots;};
static std::string historyUtf8(const std::wstring& s){
    if(s.empty())return {};int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0,nullptr,nullptr);
    if(!n)throw std::runtime_error("history encoding");std::string out(n,'\0');WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),out.data(),n,nullptr,nullptr);return out;
}
static std::wstring historyWide(const std::string& s){
    if(s.empty())return {};int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);
    if(!n)throw std::runtime_error("history encoding");std::wstring out(n,L'\0');MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),out.data(),n);return out;
}
static U64 historyNow(){FILETIME ft{};GetSystemTimeAsFileTime(&ft);ULARGE_INTEGER n{};n.LowPart=ft.dwLowDateTime;n.HighPart=ft.dwHighDateTime;return (n.QuadPart-116444736000000000ULL)/10000ULL;}
static std::wstring historyTime(U64 ms,bool precise=false){
    ULARGE_INTEGER n{};n.QuadPart=ms*10000ULL+116444736000000000ULL;FILETIME ft{n.LowPart,n.HighPart};auto s=stamp(ft);
    if(precise){wchar_t b[8];swprintf_s(b,L".%03u",static_cast<unsigned>(ms%1000));s+=b;}return s;
}
static std::wstring historyClean(std::wstring s){for(auto& c:s)if(c==L'\r'||c==L'\n')c=L' ';return s;}
struct HistoryStore {
    fs::path path;HANDLE mutex=nullptr;bool locked=false;std::map<std::wstring,HistoryOperation> operations;
    HistoryStore(){
        wchar_t dir[MAX_PATH]{};if(FAILED(SHGetFolderPathW(nullptr,CSIDL_LOCAL_APPDATA|CSIDL_FLAG_CREATE,nullptr,SHGFP_TYPE_CURRENT,dir)))throw std::runtime_error("LocalAppData");
        path=fs::path(dir)/L"PackOut"/L"history.log";
        auto key=normalizedKey(path);auto h=XXH3_64bits(key.data(),key.size()*sizeof(wchar_t));
        auto name=L"Global\\PackOut.History."+std::to_wstring(h);mutex=CreateMutexW(nullptr,FALSE,name.c_str());
        if(!mutex)throw std::runtime_error("history lock");
        DWORD wait=WaitForSingleObject(mutex,0);locked=wait==WAIT_OBJECT_0||wait==WAIT_ABANDONED;
        if(!locked){CloseHandle(mutex);mutex=nullptr;throw std::runtime_error("history busy");}
        try{
            auto parent=path.parent_path();if(!CreateDirectoryW(parent.c_str(),nullptr)&&GetLastError()!=ERROR_ALREADY_EXISTS)throw std::runtime_error("history directory");
            if(!safeParents(path)||!(attr(parent)&FILE_ATTRIBUTE_DIRECTORY)||(attr(parent)&FILE_ATTRIBUTE_REPARSE_POINT))throw std::runtime_error("history path");
            auto flags=attr(path);if(flags!=INVALID_FILE_ATTRIBUTES){if(flags&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))throw std::runtime_error("history path");load();}
            else if(!missing(GetLastError()))throw std::runtime_error("history path");
        }catch(...){ReleaseMutex(mutex);CloseHandle(mutex);mutex=nullptr;throw;}
    }
    void release(){if(locked){ReleaseMutex(mutex);locked=false;}}
    void acquire(){
        if(locked)return;
        DWORD wait=WaitForSingleObject(mutex,0);
        if(wait!=WAIT_OBJECT_0&&wait!=WAIT_ABANDONED)throw std::runtime_error("history busy");
        locked=true;
        auto previous=std::move(operations);
        try{
            if(!safeParents(path))throw std::runtime_error("history path");
            auto flags=attr(path);
            if(flags!=INVALID_FILE_ATTRIBUTES){
                if(flags&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))throw std::runtime_error("history path");
                load();
            }else if(!missing(GetLastError()))throw std::runtime_error("history path");
        }catch(...){operations=std::move(previous);release();throw;}
    }
    ~HistoryStore(){if(mutex){release();CloseHandle(mutex);}}
    static std::wstring opLine(const HistoryOperation& o){std::wostringstream s;s<<L"B "<<std::quoted(o.id)<<L" "<<o.ms<<L"\n";return s.str();}
    static std::wstring rootLine(const HistoryOperation& o,const HistoryRoot& r){std::wostringstream s;s<<L"R "<<std::quoted(o.id)<<L" "<<std::quoted(r.source.wstring())<<L" "<<std::quoted(r.output.wstring())<<L" "<<r.warnings<<L" "<<r.snapshot<<L" "<<r.complete<<L" "<<r.finalized<<L" "<<r.cleanup<<L" "<<r.renamePending<<L"\n";return s.str();}
    static std::wstring directoryLine(const HistoryOperation& o,const HistoryRoot& r,const fs::path& p){std::wostringstream s;s<<L"D "<<std::quoted(o.id)<<L" "<<std::quoted(r.source.wstring())<<L" "<<std::quoted(p.wstring())<<L"\n";return s.str();}
    static std::wstring resultDirectoryLine(const HistoryOperation& o,const HistoryRoot& r,const fs::path& p){std::wostringstream s;s<<L"T "<<std::quoted(o.id)<<L" "<<std::quoted(r.source.wstring())<<L" "<<std::quoted(p.wstring())<<L"\n";return s.str();}
    static std::wstring fileLine(const HistoryOperation& o,const HistoryRoot& r,const HistoryFile& f){
        std::wostringstream s;s<<L"F "<<std::quoted(o.id)<<L" "<<std::quoted(r.source.wstring())<<L" "<<f.state<<L" "<<f.size<<L" "<<f.lo<<L" "<<f.hi<<L" "<<std::quoted(f.source.wstring())<<L" "<<std::quoted(f.dest.wstring())<<L" "<<std::quoted(historyClean(f.error))<<L" "<<f.originalHashed<<L" "<<f.originalSize<<L" "<<f.originalLo<<L" "<<f.originalHi<<L" "<<f.cleaned<<L"\n";return s.str();
    }
    static void write(const fs::path& p,const std::wstring& data,DWORD disposition,DWORD access){
        auto b=historyUtf8(data);HANDLE h=CreateFileW(longPath(p).c_str(),access,FILE_SHARE_READ,nullptr,disposition,FILE_ATTRIBUTE_NORMAL|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);
        if(h==INVALID_HANDLE_VALUE)throw std::runtime_error("history open");
        BY_HANDLE_FILE_INFORMATION i{};bool ok=GetFileInformationByHandle(h,&i)&&!(i.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));
        size_t off=0;while(ok&&off<b.size()){DWORD n=0;DWORD size=static_cast<DWORD>(std::min<size_t>(b.size()-off,1<<20));ok=WriteFile(h,b.data()+off,size,&n,nullptr)&&n==size;off+=n;}
        if(ok)ok=FlushFileBuffers(h)!=FALSE;CloseHandle(h);if(!ok)throw std::runtime_error("history write");
    }
    void append(const std::wstring& s){write(path,s,OPEN_ALWAYS,FILE_APPEND_DATA);}
    void load(){
        std::ifstream in(path,std::ios::binary);if(!in)throw std::runtime_error("history read");
        std::string line;bool torn=false;
        while(std::getline(in,line)){
            if(in.eof()){torn=true;break;} // incomplete last event: retain the last durable state
            if(line.empty())continue;
            std::wistringstream s(historyWide(line));wchar_t type=0;std::wstring id,root,out,src,dst,err;U64 ms=0,w=0;HistoryFile f;
            if(!(s>>type>>std::quoted(id)))throw std::runtime_error("history format");
            if(type==L'B'){if(!(s>>ms))throw std::runtime_error("history format");auto& o=operations[id];o.id=id;o.ms=ms;}
            else {
                auto it=operations.find(id);if(it==operations.end()||!(s>>std::quoted(root)))throw std::runtime_error("history format");
                if(type==L'R'){if(!(s>>std::quoted(out)>>w))throw std::runtime_error("history format");auto& r=it->second.roots[normalizedKey(root)];r.source=root;r.output=out;r.warnings=w;
                    // Old 2.2.0 journal lines have no snapshot suffix.
                    if(s>>r.snapshot){if(!(s>>r.complete>>r.finalized))throw std::runtime_error("history snapshot");if(!(s>>r.cleanup))s.clear();else if(!(s>>r.renamePending))s.clear();}
                }
                else if(type==L'D'||type==L'T'){
                    auto ri=it->second.roots.find(normalizedKey(root));std::wstring dir;
                    if(ri==it->second.roots.end()||!(s>>std::quoted(dir)))throw std::runtime_error("history directory");
                    fs::path p(dir);
                    if(type==L'D'){
                        if(!beneath(p,ri->second.source))throw std::runtime_error("history directory");
                        ri->second.directories.insert(p);
                    }else{
                        if(!p.is_absolute()||!beneath(p,ri->second.source.parent_path())||
                            normalizedKey(p)==normalizedKey(ri->second.source.parent_path()))throw std::runtime_error("history result directory");
                        ri->second.resultDirectories.insert(p);
                    }
                }
                else if(type==L'F'){
                    auto ri=it->second.roots.find(normalizedKey(root));
                    if(ri==it->second.roots.end()||!(s>>f.state>>f.size>>f.lo>>f.hi>>std::quoted(src)>>std::quoted(dst)>>std::quoted(err))||std::wstring(L"NPSFDKUCQ").find(f.state)==std::wstring::npos)throw std::runtime_error("history format");
                    if(s>>f.originalHashed){if(!(s>>f.originalSize>>f.originalLo>>f.originalHi))throw std::runtime_error("history original hash");if(!(s>>f.cleaned))s.clear();}
                    f.source=src;f.dest=dst;f.error=err;if(!beneath(f.source,ri->second.source))throw std::runtime_error("history source");
                    ri->second.files[normalizedKey(f.source)]=std::move(f);
                }else throw std::runtime_error("history format");
            }
        }
        if(in.bad())throw std::runtime_error("history read");in.close();if(torn)compact();
    }
    void compact(){
        if(operations.empty()){if(!DeleteFileW(path.c_str())&&!missing(GetLastError()))throw std::runtime_error("history delete");return;}
        std::wstring data;for(auto& kv:operations){auto& o=kv.second;data+=opLine(o);for(auto& rv:o.roots){auto& r=rv.second;data+=rootLine(o,r);for(auto& d:r.directories)data+=directoryLine(o,r,d);for(auto& d:r.resultDirectories)data+=resultDirectoryLine(o,r,d);for(auto& fv:r.files)data+=fileLine(o,r,fv.second);}}
        GUID id{};if(FAILED(CoCreateGuid(&id)))throw std::runtime_error("history temp");wchar_t b[40]{};StringFromGUID2(id,b,40);auto tmp=path.parent_path()/(std::wstring(L"history.")+b+L".tmp");
        try{write(tmp,data,CREATE_NEW,GENERIC_WRITE);if(!MoveFileExW(tmp.c_str(),path.c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH))throw std::runtime_error("history replace");}
        catch(...){DeleteFileW(tmp.c_str());throw;}
    }
    HistoryOperation& begin(const std::vector<fs::path>& roots){
        GUID guid{};if(FAILED(CoCreateGuid(&guid)))throw std::runtime_error("history id");wchar_t b[40]{};StringFromGUID2(guid,b,40);
        HistoryOperation o;o.ms=historyNow();o.id=std::to_wstring(o.ms)+L"-"+b;auto data=opLine(o);
        for(auto& p:roots){auto& r=o.roots[normalizedKey(p)];r.source=p;data+=rootLine(o,r);}append(data);auto key=o.id;return operations.emplace(key,std::move(o)).first->second;
    }
    void save(const HistoryOperation& o,const HistoryRoot& r,const HistoryFile& f){append(fileLine(o,r,f));}
    void save(const HistoryOperation& o,const HistoryRoot& r){append(rootLine(o,r));}
};

struct Progress {
    HWND wnd{},modeLabel{},current{},percent{},bar{},amount{},successLabel{},failureLabel{},summaryLabel{},duplicateLabel{},warningLabel{},reportBox{};
    Mode mode;U64 total=0,done=0,active=0,success=0,failed=0,duplicate=0,skipped=0,warnings=0;bool cancel=false,finished=false,scanning=true;
    std::wstring log;std::vector<fs::path> destinations,results,retained;int packDepth=0;ULONGLONG lastUpdate=0;
    bool deferDirRemoval=false,cleaning=false;
    fs::path sameNameRoot; // Only set while promoting a direct same-name child in AutoDel.
    HistoryStore* history=nullptr;HistoryOperation* histOp=nullptr;HistoryRoot* histRoot=nullptr;HistoryFile* histFile=nullptr;bool undoing=false;bool forceApproved=false;U64 forceSize=0,forceLo=0,forceHi=0;
    explicit Progress(Mode m):mode(m){}
    ~Progress(){if(IsWindow(wnd))DestroyWindow(wnd);}
    void clipboard() {
        if(!OpenClipboard(wnd))return;EmptyClipboard();
        auto s=getText(summaryLabel)+L"\r\n"+getText(successLabel)+L" "+getText(failureLabel)+L"\r\n"+getText(duplicateLabel)+L" "+getText(warningLabel)+L"\r\n"+log;
        HGLOBAL h=GlobalAlloc(GMEM_MOVEABLE,(s.size()+1)*sizeof(wchar_t));
        if(h){void* p=GlobalLock(h);if(p){memcpy(p,s.c_str(),(s.size()+1)*sizeof(wchar_t));GlobalUnlock(h);if(!SetClipboardData(CF_UNICODETEXT,h))GlobalFree(h);}else GlobalFree(h);}CloseClipboard();
    }
    static LRESULT CALLBACK proc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
        auto* d=reinterpret_cast<Progress*>(GetWindowLongPtrW(w,GWLP_USERDATA));
        if(msg==WM_NCCREATE){d=static_cast<Progress*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);SetWindowLongPtrW(w,GWLP_USERDATA,reinterpret_cast<LONG_PTR>(d));d->wnd=w;}
        if(!d)return DefWindowProcW(w,msg,wp,lp);
        if(msg==WM_CLOSE){if(d->finished)DestroyWindow(w);else{d->cancel=true;SetWindowTextW(d->current,L"正在取消…");}return 0;}
        if(msg==WM_CTLCOLORSTATIC){HWND child=reinterpret_cast<HWND>(lp);HDC dc=reinterpret_cast<HDC>(wp);
            COLORREF color=GetSysColor(COLOR_BTNTEXT);
            if(child==d->successLabel&&d->success>0)color=RGB(0,128,0);
            else if(child==d->failureLabel&&d->failed>0)color=RGB(192,0,0);
            else if(child==d->warningLabel&&d->warnings>0)color=RGB(184,153,0);
            SetTextColor(dc,color);
            SetBkMode(dc,TRANSPARENT);return reinterpret_cast<LRESULT>(GetSysColorBrush(COLOR_BTNFACE));}
        if(msg==WM_COMMAND&&d->finished){switch(LOWORD(wp)){
            case 201:d->clipboard();return 0;
            case 202:for(const auto& p:d->destinations)ShellExecuteW(w,L"open",p.c_str(),nullptr,nullptr,SW_SHOWNORMAL);return 0;
            case 203:selectShellResults(d->retained);return 0;
            case IDCLOSE:DestroyWindow(w);return 0;
        }}return DefWindowProcW(w,msg,wp,lp);
    }
    bool create() {
        WNDCLASSW c{};c.lpfnWndProc=proc;c.hInstance=GetModuleHandleW(nullptr);c.lpszClassName=L"PackOut.Progress";c.hCursor=LoadCursorW(nullptr,IDC_ARROW);c.hbrBackground=GetSysColorBrush(COLOR_BTNFACE);RegisterClassW(&c);
        wnd=CreateWindowExW(0,c.lpszClassName,L"PackOut",WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,CW_USEDEFAULT,CW_USEDEFAULT,uiScale(520),uiScale(230),nullptr,nullptr,c.hInstance,this);
        if(!wnd)return false;
        modeLabel=control(wnd,L"STATIC",std::wstring(L"MODE=")+modeName(mode),0,14,12,480,22);
        current=control(wnd,L"STATIC",L"正在扫描…",SS_PATHELLIPSIS,14,39,480,22);
        percent=control(wnd,L"STATIC",L"",0,14,65,480,20);
        bar=control(wnd,PROGRESS_CLASSW,L"",PBS_MARQUEE,14,86,474,20);
        if(bar)SendMessageW(bar,PBM_SETMARQUEE,TRUE,35);
        amount=control(wnd,L"STATIC",L"",0,14,116,474,20);
        successLabel=control(wnd,L"STATIC",L"SUCCESS=0",0,14,145,174,22);
        failureLabel=control(wnd,L"STATIC",L"FAILED=0",0,196,145,174,22);
        centerPopup(wnd);ShowWindow(wnd,SW_SHOW);SetForegroundWindow(wnd);return true;
    }
    void update(const fs::path* p=nullptr,bool force=false) {
        pump();if(!wnd||cancel)return;
        auto tick=GetTickCount64();if(!force&&tick-lastUpdate<50)return;lastUpdate=tick;
        if(p)SetWindowTextW(current,(L"处理"+p->wstring()).c_str());
        if(!scanning){
            double f=total?std::min(1.0,static_cast<double>(done+active)/static_cast<double>(total)):0;
            std::wostringstream s;s<<L"已完成 "<<std::fixed<<std::setprecision(1)<<100*f<<L"%";
            SetWindowTextW(percent,s.str().c_str());SendMessageW(bar,PBM_SETPOS,static_cast<WPARAM>(10000*f),0);
            SetWindowTextW(amount,(bytes(done+active)+L"/"+bytes(total)).c_str());
        }
        SetWindowTextW(successLabel,(L"SUCCESS="+std::to_wstring(success)).c_str());SetWindowTextW(failureLabel,(L"FAILED="+std::to_wstring(failed)).c_str());
        InvalidateRect(successLabel,nullptr,TRUE);InvalidateRect(failureLabel,nullptr,TRUE);
    }
    void start(){scanning=false;SendMessageW(bar,PBM_SETMARQUEE,FALSE,0);SetWindowLongPtrW(bar,GWL_STYLE,GetWindowLongPtrW(bar,GWL_STYLE)&~PBS_MARQUEE);SendMessageW(bar,PBM_SETRANGE32,0,10000);update(nullptr,true);}
    void err(const fs::path& p,const std::wstring& s){++failed;log+=L"FAILED "+p.wstring()+L"\r\n"+s+L"\r\n\r\n";}
    void warn(const fs::path& p,const std::wstring& s){++warnings;if(histRoot&&!undoing)++histRoot->warnings;log+=L"WARNING "+p.wstring()+L"\r\n"+s+L"\r\n\r\n";}
    void skip(const fs::path& p){++skipped;log+=L"SKIPPED "+p.wstring()+L"\r\n";}
    void finishFile(U64 n){active=0;done+=n;update(nullptr,true);}
    void keep(const fs::path& p){if(attr(p)==INVALID_FILE_ATTRIBUTES||!safeParents(p))return;for(const auto& q:retained)if(normalizedKey(q)==normalizedKey(p))return;retained.push_back(p);}
    void addResult(const fs::path& p){for(auto& q:results)if(normalizedKey(p)==normalizedKey(q))return;results.push_back(p);}
    void addDest(const fs::path& p){for(auto& q:destinations)if(normalizedKey(p)==normalizedKey(q))return;destinations.push_back(p);}
    int finish(const fs::path& out) {
        finished=true;active=0;if(cancel)log+=L"操作已被用户取消。\r\n";
        if(!cancel){done=total;update(nullptr,true);if(!total){SetWindowTextW(percent,L"已完成 100.0%");SendMessageW(bar,PBM_SETPOS,10000,0);}}
        auto counts=L"TOTAL="+std::to_wstring(success+failed+duplicate+skipped)+L"\r\nSUCCESS="+std::to_wstring(success)+L" FAILED="+std::to_wstring(failed)+L"\r\nDUPLICATE="+std::to_wstring(duplicate)+L" WARNING="+std::to_wstring(warnings)+L" SKIPPED="+std::to_wstring(skipped)+L"\r\n";
        if(!out.empty()){
            std::ofstream b(out,std::ios::binary|std::ios::trunc);auto s=counts+log;
            int n=WideCharToMultiByte(CP_UTF8,0,s.data(),static_cast<int>(s.size()),nullptr,0,nullptr,nullptr);
            std::string utf(static_cast<size_t>(n),'\0');if(n)WideCharToMultiByte(CP_UTF8,0,s.data(),static_cast<int>(s.size()),utf.data(),n,nullptr,nullptr);b.write(utf.data(),static_cast<std::streamsize>(utf.size()));
            if(!b){DestroyWindow(wnd);return 1;}
        }
        if(!out.empty()||(!failed&&!warnings&&!skipped&&!cancel)){DestroyWindow(wnd);return cancel?2:failed?1:0;}
        for(HWND c:{current,percent,bar,amount})ShowWindow(c,SW_HIDE);
        auto monitor=MonitorFromWindow(wnd,MONITOR_DEFAULTTONEAREST);
        SetWindowPos(wnd,nullptr,0,0,uiScale(560),uiScale(465),SWP_NOMOVE|SWP_NOZORDER);centerPopup(wnd,monitor);
        summaryLabel=control(wnd,L"STATIC",L"TOTAL="+std::to_wstring(success+failed+duplicate+skipped),0,14,39,520,22);
        MoveWindow(successLabel,uiScale(14),uiScale(65),uiScale(158),uiScale(22),TRUE);MoveWindow(failureLabel,uiScale(180),uiScale(65),uiScale(158),uiScale(22),TRUE);
        SetWindowTextW(successLabel,(L"SUCCESS="+std::to_wstring(success)).c_str());SetWindowTextW(failureLabel,(L"FAILED="+std::to_wstring(failed)).c_str());
        duplicateLabel=control(wnd,L"STATIC",L"DUPLICATE="+std::to_wstring(duplicate),0,14,91,158,22);
        warningLabel=control(wnd,L"STATIC",L"WARNING="+std::to_wstring(warnings),0,180,91,158,22);
        InvalidateRect(warningLabel,nullptr,TRUE);
        control(wnd,L"STATIC",L"SKIPPED="+std::to_wstring(skipped),0,346,91,180,22);
        control(wnd,L"STATIC",L"详细信息",0,14,118,520,20);
        static HMODULE rich=LoadLibraryW(L"Msftedit.dll");
        reportBox=control(wnd,rich?L"RICHEDIT50W":L"EDIT",log,ES_MULTILINE|ES_READONLY|ES_AUTOVSCROLL|WS_VSCROLL|WS_TABSTOP,14,142,518,222,0,WS_EX_CLIENTEDGE);
        if(rich&&reportBox){
            // RichEdit stores paragraph breaks differently from WM_GETTEXT.
            // Use its native search positions instead of indexing a CRLF string.
            SendMessageW(reportBox,EM_SETREADONLY,FALSE,0);
            for(const auto& status:std::vector<std::pair<std::wstring,COLORREF>>{{L"FAILED ",RGB(192,0,0)},{L"WARNING ",RGB(184,153,0)},{L"SUCCESS ",RGB(0,128,0)}}){
                LONG pos=0;
                for(;;){
                    FINDTEXTEXW find{};find.chrg.cpMin=pos;find.chrg.cpMax=-1;find.lpstrText=const_cast<wchar_t*>(status.first.c_str());
                    LRESULT hit=SendMessageW(reportBox,EM_FINDTEXTEXW,FR_DOWN|FR_MATCHCASE,reinterpret_cast<LPARAM>(&find));
                    if(hit<0)break;
                    CHARRANGE range{find.chrgText.cpMin,find.chrgText.cpMax-1};
                    SendMessageW(reportBox,EM_EXSETSEL,0,reinterpret_cast<LPARAM>(&range));
                    CHARFORMAT2W fmt{};fmt.cbSize=sizeof(fmt);fmt.dwMask=CFM_COLOR;fmt.dwEffects=0;fmt.crTextColor=status.second;
                    SendMessageW(reportBox,EM_SETCHARFORMAT,SCF_SELECTION,reinterpret_cast<LPARAM>(&fmt));
                    pos=find.chrgText.cpMax;
                }
            }
            CHARRANGE range{0,0};SendMessageW(reportBox,EM_EXSETSEL,0,reinterpret_cast<LPARAM>(&range));
            SendMessageW(reportBox,EM_SETREADONLY,TRUE,0);
            InvalidateRect(reportBox,nullptr,TRUE);
        }
        if(!retained.empty())control(wnd,L"BUTTON",L"手动删除",WS_TABSTOP,14,377,100,28,203);
        control(wnd,L"BUTTON",L"复制报告",WS_TABSTOP,226,377,92,28,201);
        auto open=control(wnd,L"BUTTON",L"打开文件夹",WS_TABSTOP,326,377,106,28,202);EnableWindow(open,!destinations.empty());
        control(wnd,L"BUTTON",L"关闭",BS_DEFPUSHBUTTON|WS_TABSTOP,440,377,92,28,IDCLOSE);
        MSG m;while(IsWindow(wnd)&&GetMessageW(&m,nullptr,0,0)>0)if(!IsDialogMessageW(wnd,&m)){TranslateMessage(&m);DispatchMessageW(&m);}
        return cancel?2:failed?1:0;
    }
};
struct Node {fs::path path;DWORD flags=0;U64 size=0,weight=0;FILETIME modified{};std::vector<Node> children;bool valid=true;bool dir()const{return (flags&FILE_ATTRIBUTE_DIRECTORY)!=0;}};
static Node scan(const fs::path& p,Progress& g) {
    Node n;n.path=p;WIN32_FILE_ATTRIBUTE_DATA a{};
    if(!GetFileAttributesExW(longPath(p).c_str(),GetFileExInfoStandard,&a)){g.err(p,errorText(GetLastError()));n.valid=false;return n;}
    n.flags=a.dwFileAttributes;n.modified=a.ftLastWriteTime;n.size=(static_cast<U64>(a.nFileSizeHigh)<<32)|a.nFileSizeLow;
    if(n.flags&FILE_ATTRIBUTE_REPARSE_POINT){g.warn(p,L"跳过重解析点。");n.valid=false;return n;}
    g.update(&p);if(g.cancel){n.valid=false;return n;}
    if(!n.dir()){n.weight=n.size;return n;}
    WIN32_FIND_DATAW d{};HANDLE h=FindFirstFileW((longPath(p)+L"\\*").c_str(),&d);
    if(h==INVALID_HANDLE_VALUE){DWORD e=GetLastError();if(e!=ERROR_FILE_NOT_FOUND){g.err(p,errorText(e));n.valid=false;}return n;}
    std::vector<std::pair<fs::path,bool>> names;
    do{if(wcscmp(d.cFileName,L".")&&wcscmp(d.cFileName,L".."))names.push_back({p/d.cFileName,(d.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)!=0});}while(FindNextFileW(h,&d));
    DWORD e=GetLastError();FindClose(h);if(e!=ERROR_NO_MORE_FILES){g.err(p,errorText(e));n.valid=false;return n;}
    std::stable_sort(names.begin(),names.end(),[](const auto& x,const auto& y){if(x.second!=y.second)return !x.second;auto a=x.first.filename().wstring(),b=y.first.filename().wstring();int c=StrCmpLogicalW(a.c_str(),b.c_str());return c?c<0:a<b;});
    for(auto& x:names){if(g.cancel)break;auto c=scan(x.first,g);n.weight+=c.weight;n.children.push_back(std::move(c));}return n;
}
struct Handle {HANDLE h=INVALID_HANDLE_VALUE;explicit Handle(HANDLE x=INVALID_HANDLE_VALUE):h(x){}~Handle(){if(h!=INVALID_HANDLE_VALUE)CloseHandle(h);}Handle(const Handle&)=delete;Handle& operator=(const Handle&)=delete;bool ok()const{return h!=INVALID_HANDLE_VALUE;}};
static HANDLE openRead(const fs::path& p,DWORD access=GENERIC_READ) {return CreateFileW(longPath(p).c_str(),access,FILE_SHARE_READ,nullptr,OPEN_EXISTING,FILE_FLAG_SEQUENTIAL_SCAN|FILE_FLAG_OPEN_REPARSE_POINT,nullptr);}
static bool identity(HANDLE a,BY_HANDLE_FILE_INFORMATION& i) {return GetFileInformationByHandle(a,&i)&&!(i.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));}
static bool sameId(const BY_HANDLE_FILE_INFORMATION& a,const BY_HANDLE_FILE_INFORMATION& b) {return a.dwVolumeSerialNumber==b.dwVolumeSerialNumber&&a.nFileIndexHigh==b.nFileIndexHigh&&a.nFileIndexLow==b.nFileIndexLow;}
static bool unchanged(const BY_HANDLE_FILE_INFORMATION& a,const BY_HANDLE_FILE_INFORMATION& b){return sameId(a,b)&&a.nFileSizeHigh==b.nFileSizeHigh&&a.nFileSizeLow==b.nFileSizeLow&&CompareFileTime(&a.ftLastWriteTime,&b.ftLastWriteTime)==0;}
struct Hash {U64 size=0,lo=0,hi=0;bool operator<(const Hash& b)const{return std::tie(size,lo,hi)<std::tie(b.size,b.lo,b.hi);}};
static bool seek0(HANDLE h){LARGE_INTEGER x{};return SetFilePointerEx(h,x,nullptr,FILE_BEGIN)!=FALSE;}
static bool hashFile(HANDLE h,Hash& k,Progress& g) {
    LARGE_INTEGER size{};if(!GetFileSizeEx(h,&size)||!seek0(h))return false;k.size=static_cast<U64>(size.QuadPart);
    std::unique_ptr<XXH3_state_t,decltype(&XXH3_freeState)> st(XXH3_createState(),XXH3_freeState);if(!st||XXH3_128bits_reset(st.get())!=XXH_OK)return false;
    std::vector<char> b(1<<20);DWORD n=0;U64 count=0;
    do{g.update();if(g.cancel||!ReadFile(h,b.data(),static_cast<DWORD>(b.size()),&n,nullptr))return false;if(XXH3_128bits_update(st.get(),b.data(),n)!=XXH_OK)return false;count+=n;}while(n);
    if(count!=k.size)return false;auto v=XXH3_128bits_digest(st.get());k.lo=v.low64;k.hi=v.high64;return true;
}
static bool historyBeforeMove(HANDLE source,const fs::path& target,Progress& g) {
    if(!g.history||!g.histFile)return true;
    auto& f=*g.histFile;Hash hash{};
    if(!hashFile(source,hash,g)){if(!g.cancel)g.err(f.source,L"无法读取文件校验值。");return false;}
    if(g.undoing){
        if(hash.size!=f.size||hash.lo!=f.lo||hash.hi!=f.hi){
            if(!g.forceApproved||g.forceSize!=hash.size||g.forceLo!=hash.lo||g.forceHi!=hash.hi){
                int choice=links(g.wnd,L"PackOut - PackIn",L"文件已修改，是否强制继续？",f.dest.wstring(),{L"跳过该文件",L"强制继续"},nullptr,nullptr,0);
                if(choice<0){g.cancel=true;return false;}
                if(choice!=1){g.err(f.dest,L"文件已修改，已跳过。");return false;}
                g.forceApproved=true;g.forceSize=hash.size;g.forceLo=hash.lo;g.forceHi=hash.hi;
            }
        }
        f.state=L'Q';
    }else{f.size=hash.size;f.lo=hash.lo;f.hi=hash.hi;f.dest=target;f.state=L'P';}
    g.history->save(*g.histOp,*g.histRoot,f);return !g.cancel;
}
static bool exact(HANDLE a,HANDLE b,Progress& g) {
    LARGE_INTEGER x{},y{};if(!GetFileSizeEx(a,&x)||!GetFileSizeEx(b,&y)||x.QuadPart!=y.QuadPart||!seek0(a)||!seek0(b))return false;
    std::vector<char> m(1<<20),n(m.size());DWORD i=0,j=0;U64 read=0;
    do{
        if(g.cleaning){g.active=read;g.update();}
        else g.update();
        if(g.cancel||!ReadFile(a,m.data(),static_cast<DWORD>(m.size()),&i,nullptr)||
           !ReadFile(b,n.data(),static_cast<DWORD>(n.size()),&j,nullptr)||i!=j||memcmp(m.data(),n.data(),i))return false;
        read+=i;
        if(g.cleaning){g.active=read;g.update();}
    }while(i);
    return true;
}
static bool sameContent(const fs::path& a,const fs::path& b,Progress& g) {
    Handle x(openRead(a)),y(openRead(b));BY_HANDLE_FILE_INFORMATION i{},j{};if(!x.ok()||!y.ok()||!identity(x.h,i)||!identity(y.h,j)||i.nFileSizeHigh!=j.nFileSizeHigh||i.nFileSizeLow!=j.nFileSizeLow)return false;
    Hash m,n;if(!hashFile(x.h,m,g)||!hashFile(y.h,n,g))return false;return !(m<n)&&!(n<m);
}
static bool noExtraStreams(const fs::path& p) {
    WIN32_FIND_STREAM_DATA d{};HANDLE h=FindFirstStreamW(longPath(p).c_str(),FindStreamInfoStandard,&d,0);
    if(h==INVALID_HANDLE_VALUE)return GetLastError()==ERROR_HANDLE_EOF;
    bool ok=true;do{if(wcscmp(d.cStreamName,L"::$DATA")!=0){ok=false;break;}}while(FindNextStreamW(h,&d));
    DWORD e=GetLastError();FindClose(h);return ok&&e==ERROR_HANDLE_EOF;
}
static bool removeVerified(const fs::path& a,const fs::path& b,const BY_HANDLE_FILE_INFORMATION* original,Progress& g,bool dedup) {
    if(!safeParents(a)||!safeParents(b)||(dedup&&!noExtraStreams(a)))return false;
    Handle x(openRead(a,GENERIC_READ|DELETE)),y(openRead(b));BY_HANDLE_FILE_INFORMATION i{},j{};
    if(!x.ok()||!y.ok()||!identity(x.h,i)||!identity(y.h,j)||sameId(i,j)||(original&&!unchanged(*original,i))||!exact(x.h,y.h,g))return false;
    if(dedup&&!historyBeforeMove(x.h,b,g))return false;
    FILE_DISPOSITION_INFO d{};d.DeleteFile=TRUE;return SetFileInformationByHandle(x.h,FileDispositionInfo,&d,sizeof(d))!=FALSE;
}
// Retry cleanup after a verified byte match. The fallback supports read-only
// files and files with extra streams without allowing deletion of changed data.
static bool removePackInCopy(const fs::path& copy,const fs::path& restored,Progress& g){
    if(removeVerified(copy,restored,nullptr,g,true))return true;
    if(g.cancel||!safeParents(copy)||!safeParents(restored))return false;
    DWORD flags=attr(copy);
    if(flags==INVALID_FILE_ATTRIBUTES||(flags&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))return false;
    {
        Handle x(openRead(copy)),y(openRead(restored));BY_HANDLE_FILE_INFORMATION a{},b{},after{};
        if(!x.ok()||!y.ok()||!identity(x.h,a)||!identity(y.h,b)||sameId(a,b)||!exact(x.h,y.h,g)||
           !identity(x.h,after)||!unchanged(a,after))return false;
    }
    bool readonly=(flags&FILE_ATTRIBUTE_READONLY)!=0;
    if(readonly&&!SetFileAttributesW(longPath(copy).c_str(),flags&~FILE_ATTRIBUTE_READONLY))return false;
    bool ok=DeleteFileW(longPath(copy).c_str())!=FALSE;
    if(!ok&&readonly)SetFileAttributesW(longPath(copy).c_str(),flags);
    return ok;
}
static void cleanTemp(const fs::path& p){auto s=longPath(p);DWORD a=GetFileAttributesW(s.c_str());if(a!=INVALID_FILE_ATTRIBUTES){if(a&FILE_ATTRIBUTE_READONLY)SetFileAttributesW(s.c_str(),a&~FILE_ATTRIBUTE_READONLY);DeleteFileW(s.c_str());}}
static DWORD CALLBACK copyProgress(LARGE_INTEGER,LARGE_INTEGER transferred,LARGE_INTEGER,LARGE_INTEGER,DWORD,DWORD,HANDLE,HANDLE,LPVOID ctx) {
    auto& g=*static_cast<Progress*>(ctx);g.active=std::min(static_cast<U64>(transferred.QuadPart),g.total>g.done?g.total-g.done:0ULL);g.update();return g.cancel?PROGRESS_CANCEL:PROGRESS_CONTINUE;
}
static fs::path tempPath(const fs::path& parent) {
    for(int n=0;n<100;++n){GUID id{};if(FAILED(CoCreateGuid(&id)))return {};wchar_t b[40]{};StringFromGUID2(id,b,40);auto p=parent/(std::wstring(L".PackOut-")+b+L".tmp");
        Handle h(CreateFileW(longPath(p).c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr));if(h.ok())return p;if(GetLastError()!=ERROR_FILE_EXISTS&&GetLastError()!=ERROR_ALREADY_EXISTS)return {};}
    return {};
}
static bool transfer(const Node& n,const fs::path& target,Mode mode,bool replace,Progress& g) {
    if(g.cancel)return false;g.update(&n.path,true);if(g.cancel)return false;
    if(!safeParents(n.path)||!safeParents(target)){g.err(n.path,L"路径包含无法访问的文件夹或重解析点。");return false;}
    if(normalizedKey(n.path)==normalizedKey(target)){g.err(n.path,L"源文件与目标文件相同。");return false;}
    if(attr(target)!=INVALID_FILE_ATTRIBUTES&&(attr(target)&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))){g.err(n.path,L"目标不是普通文件。");return false;}
    BY_HANDLE_FILE_INFORMATION before{};
    // A same-volume rename preserves streams and metadata without reading all bytes.
    if(mode==Mode::AutoDel&&!replace) {
        Handle source(openRead(n.path,GENERIC_READ|DELETE));
        if(source.ok()&&identity(source.h,before)){
            if(!historyBeforeMove(source.h,target,g))return false;
            auto dest=longPath(target);size_t length=offsetof(FILE_RENAME_INFO,FileName)+dest.size()*sizeof(wchar_t);
            std::vector<BYTE> buf(length+sizeof(wchar_t),0);auto* info=reinterpret_cast<FILE_RENAME_INFO*>(buf.data());
            info->ReplaceIfExists=FALSE;info->RootDirectory=nullptr;info->FileNameLength=static_cast<DWORD>(dest.size()*sizeof(wchar_t));memcpy(info->FileName,dest.data(),info->FileNameLength);
            if(SetFileInformationByHandle(source.h,FileRenameInfo,info,static_cast<DWORD>(length)))return true;
        }
    }
    fs::path temp;
    {
        Handle source(openRead(n.path));if(!source.ok()||!identity(source.h,before)){g.err(n.path,L"无法读取源文件："+errorText(GetLastError()));return false;}
        if((mode==Mode::AutoDel||mode==Mode::PackIn)&&!historyBeforeMove(source.h,target,g))return false;
        temp=tempPath(target.parent_path());if(temp.empty()){g.err(n.path,L"无法创建目标临时文件。");return false;}
        BOOL stop=FALSE;
        if(!CopyFileExW(longPath(n.path).c_str(),longPath(temp).c_str(),copyProgress,&g,&stop,0)){
            DWORD e=GetLastError();cleanTemp(temp);if(!g.cancel)g.err(n.path,errorText(e));return false;
        }
        if(g.cancel){cleanTemp(temp);return false;}
        BY_HANDLE_FILE_INFORMATION after{};if(!identity(source.h,after)||!unchanged(before,after)){cleanTemp(temp);g.err(n.path,L"源文件已更改。");return false;}
        // Recheck the target type and never replace a reparse point.
        DWORD a=attr(target);if(a!=INVALID_FILE_ATTRIBUTES&&(!replace||(a&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT)))){cleanTemp(temp);g.err(target,L"目标已存在或已更改。");return false;}
        if(!MoveFileExW(longPath(temp).c_str(),longPath(target).c_str(),MOVEFILE_WRITE_THROUGH|(replace?MOVEFILE_REPLACE_EXISTING:0))){
            DWORD e=GetLastError();cleanTemp(temp);g.err(target,errorText(e));return false;}
    }
    if(mode==Mode::AutoDel&&!removeVerified(n.path,target,&before,g,false)){if(!g.cancel)g.err(n.path,L"无法确认源文件可安全删除，已保留源文件。");return false;}
    return true;
}
static std::wstring flatten(const fs::path& relative,const std::wstring& sep) {std::wstring s;bool first=true;for(auto& x:relative){if(!first)s+=sep;s+=x.wstring();first=false;}return s;}
static std::wstring baseName(const fs::path& p){return p.stem().wstring();}
static std::wstring extension(const fs::path& p){return p.extension().wstring();}
static size_t componentLimit(const fs::path& parent){
    wchar_t volume[MAX_PATH]{};DWORD max=255;
    if(GetVolumePathNameW(parent.c_str(),volume,MAX_PATH)){DWORD n=0;if(GetVolumeInformationW(volume,nullptr,0,nullptr,&n,nullptr,nullptr,0)&&n)max=n;}
    size_t pathSize=longPath(parent).size();return std::min<size_t>(max,pathSize<32760?32760-pathSize-1:0);
}
static std::wstring fitName(const std::wstring& name,const std::wstring& suffix,const fs::path& parent,bool& truncated,bool preserveTail=false) {
    fs::path p(name);auto stem=p.stem().wstring(),ext=p.extension().wstring();size_t lim=componentLimit(parent);
    if(stem.size()+suffix.size()+ext.size()>lim){
        truncated=true;if(ext.size()+suffix.size()>=lim)return {};
        size_t keep=lim-ext.size()-suffix.size();if(keep<stem.size()&&keep&&stem[keep-1]>=0xD800&&stem[keep-1]<=0xDBFF)--keep;
        if(preserveTail&&keep<stem.size()){
            size_t start=stem.size()-keep;if(start<stem.size()&&stem[start]>=0xDC00&&stem[start]<=0xDFFF)++start;
            stem=stem.substr(start);
        }else stem.resize(keep);
    }
    auto result=stem+suffix+ext;if(!validPart(result))return {};return result;
}
static std::wstring fitDirName(const std::wstring& name,const std::wstring& suffix,const fs::path& parent,bool& truncated){
    auto s=name;size_t limit=componentLimit(parent);if(suffix.size()>=limit)return {};
    size_t keep=limit-suffix.size();if(s.size()>keep){truncated=true;if(keep&&s[keep-1]>=0xD800&&s[keep-1]<=0xDBFF)--keep;s.resize(keep);}
    auto result=s+suffix;while(!result.empty()&&(result.back()==L'.'||result.back()==L' '))result.pop_back();
    return validPart(result)?result:std::wstring{};
}
static fs::path uniqueName(const fs::path& parent,const std::wstring& desired,Progress& g,const fs::path& src,
                           std::set<std::wstring>* reserved=nullptr,bool numbered=false,bool directory=false,bool preserveTail=false) {
    for(U64 i=numbered?1:0;i<1000000;++i){
        bool trunc=false;auto suffix=i?L" ("+std::to_wstring(i)+L")":L"";auto name=directory?fitDirName(desired,suffix,parent,trunc):fitName(desired,suffix,parent,trunc,preserveTail);
        if(name.empty()){g.err(src,L"无法生成有效的文件名。");return {};}
        auto p=parent/name;auto k=normalizedKey(p);DWORD a=attr(p);
        if(a==INVALID_FILE_ATTRIBUTES&&!missing(GetLastError())){g.err(p,errorText(GetLastError()));return {};}
        if(a==INVALID_FILE_ATTRIBUTES&&(!reserved||!reserved->count(k))){
            if(reserved)reserved->insert(k);if(trunc)g.warn(src,L"文件名过长，已截断为 "+name);return p;}
    }g.err(src,L"无法分配唯一文件名。");return {};
}
static int fileChoice(const Node& n,const fs::path& target,Options& o,Progress& g,bool mixed) {
    if(o.fileRule>=0){if(mixed&&o.fileRule==0)return 1;return o.fileRule;}
    WIN32_FILE_ATTRIBUTE_DATA a{};GetFileAttributesExW(longPath(target).c_str(),GetFileExInfoStandard,&a);
    auto detail=L"源文件\r\n"+n.path.wstring()+L"\r\n大小："+bytes(n.size)+L"\r\n修改日期："+stamp(n.modified)+
        L"\r\n\r\n目标文件\r\n"+target.wstring()+L"\r\n大小："+bytes((static_cast<U64>(a.nFileSizeHigh)<<32)|a.nFileSizeLow)+L"\r\n修改日期："+stamp(a.ftLastWriteTime);
    bool all=false;std::vector<std::wstring> v={L"替换目标中的文件",L"保留这两个文件 (重命名)",L"若文件完全相同，跳过该文件，否则保留这两个文件 (重命名)",L"跳过该文件"};
    if(mixed)v={L"保留这两个文件 (重命名)",L"跳过该文件"};
    int c=links(g.wnd,L"替换或跳过文件",L"目标文件夹已有文件"+target.filename().wstring(),detail,v,L"对所有当前项目执行此操作",&all,mixed?0:1);
    if(c<0){g.cancel=true;return -1;}if(mixed)c=c?3:1;if(all)o.fileRule=c;return c;
}
static int dirChoice(const Node& n,const fs::path& target,Options& o,Progress& g,bool mixed) {
    if(o.dirRule>=0)return mixed&&o.dirRule==0?1:o.dirRule;
    bool all=false;std::vector<std::wstring> v={L"合并文件夹",L"保留这两个文件夹 (重命名)",L"跳过该文件夹"};
    if(mixed)v={L"保留这两个文件夹 (重命名)",L"跳过该文件夹"};
    int c=links(g.wnd,L"确认文件夹替换",L"目标已有文件夹"+target.filename().wstring(),n.path.wstring()+L"\r\n"+target.wstring(),v,L"对所有当前项目执行此操作",&all);
    if(c<0){g.cancel=true;return -1;}if(mixed)c=c?2:1;if(all)o.dirRule=c;return c;
}
static void skipTree(const Node& n,Progress& g){if(!n.valid)return;if(n.dir()){for(auto& c:n.children)skipTree(c,g);}else {g.skip(n.path);if(g.histRoot){auto i=g.histRoot->files.find(normalizedKey(n.path));if(i!=g.histRoot->files.end()){i->second.state=L'K';g.history->save(*g.histOp,*g.histRoot,i->second);}}}}
static bool allowedPackTarget(const Node& n,const fs::path& target,Mode mode,const Progress& g,const std::vector<fs::path>& roots){
    if(beneath(target,n.path))return false;
    for(auto& r:roots)if(beneath(target,r)){
        if(mode!=Mode::AutoDel||g.sameNameRoot.empty()||normalizedKey(r)!=normalizedKey(g.sameNameRoot)||!beneath(n.path,r))return false;
    }
    return true;
}
static void packNode(const Node& n,fs::path target,Mode mode,Options& o,Progress& g,const std::vector<fs::path>& roots);
static void packNodeImpl(const Node& n,fs::path target,Mode mode,Options& o,Progress& g,const std::vector<fs::path>& roots) {
    if(!n.valid||g.cancel)return;g.update(&n.path,true);if(g.cancel)return;
    if(g.history&&(beneath(g.history->path,n.path)||normalizedKey(target)==normalizedKey(g.history->path))){
        g.err(n.path,L"不能移动或覆盖正在使用的历史日志。");g.finishFile(n.weight);return;
    }
    if(!safeParents(target)||!safeParents(n.path)||!allowedPackTarget(n,target,mode,g,roots)){g.err(n.path,L"目标位于选中的源文件夹内。");g.finishFile(n.weight);return;}
    DWORD a=attr(target);
    if(a==INVALID_FILE_ATTRIBUTES&&!missing(GetLastError())){g.err(target,errorText(GetLastError()));g.finishFile(n.weight);return;}
    if(n.dir()){
        if(a!=INVALID_FILE_ATTRIBUTES){
            bool promote=mode==Mode::AutoDel&&!g.sameNameRoot.empty()&&normalizedKey(target)==normalizedKey(n.path.parent_path())&&
                (a&FILE_ATTRIBUTE_DIRECTORY)&&!(a&FILE_ATTRIBUTE_REPARSE_POINT);
            int c=promote?0:dirChoice(n,target,o,g,(a&FILE_ATTRIBUTE_DIRECTORY)==0||(a&FILE_ATTRIBUTE_REPARSE_POINT)!=0);
            if(c<0)return;if(c==2){skipTree(n,g);g.finishFile(n.weight);return;}
            if(c==1){target=uniqueName(target.parent_path(),target.filename().wstring(),g,n.path,nullptr,true,true);if(target.empty()){g.finishFile(n.weight);return;}a=INVALID_FILE_ATTRIBUTES;}
        }
        U64 successBefore=g.success,duplicateBefore=g.duplicate;
        bool created=a==INVALID_FILE_ATTRIBUTES;
        if(created&&!CreateDirectoryW(longPath(target).c_str(),nullptr)){g.err(target,errorText(GetLastError()));g.finishFile(n.weight);return;}
        if(created&&mode==Mode::AutoDel&&g.histRoot&&g.history){
            g.histRoot->resultDirectories.insert(target);
            g.history->append(HistoryStore::resultDirectoryLine(*g.histOp,*g.histRoot,target));
        }
        if(attr(target)&FILE_ATTRIBUTE_REPARSE_POINT){g.err(target,L"目标是重解析点。");g.finishFile(n.weight);return;}
        // Process ordinary siblings first. A same-name descendant is moved
        // into its parent only after the parent's original children have been handled.
        const Node* deferred=nullptr;
        for(auto& c:n.children){
            if(g.cancel)break;
            auto dest=target/c.path.filename();
            if(!g.sameNameRoot.empty()&&normalizedKey(dest)==normalizedKey(n.path)){deferred=&c;continue;}
            packNode(c,dest,mode,o,g,roots);
        }
        if(deferred&&!g.cancel)packNode(*deferred,target/deferred->path.filename(),mode,o,g,roots);
        if(created&&!g.cancel){
            DWORD flags=n.flags&(FILE_ATTRIBUTE_HIDDEN|FILE_ATTRIBUTE_SYSTEM|FILE_ATTRIBUTE_READONLY|FILE_ATTRIBUTE_ARCHIVE|FILE_ATTRIBUTE_NOT_CONTENT_INDEXED);
            if(flags&&!SetFileAttributesW(longPath(target).c_str(),flags))g.warn(target,L"无法保留文件夹属性："+errorText(GetLastError()));
        }
        if(g.packDepth==1&&(created||g.success>successBefore||g.duplicate>duplicateBefore))g.addResult(target);
        if(mode==Mode::AutoDel&&!g.deferDirRemoval&&!g.cancel&&safeParents(n.path)&&!(attr(n.path)&FILE_ATTRIBUTE_REPARSE_POINT)&&!RemoveDirectoryW(longPath(n.path).c_str())&&GetLastError()!=ERROR_DIR_NOT_EMPTY)g.err(n.path,errorText(GetLastError()));
        return;
    }
    bool replace=false;
    if(a!=INVALID_FILE_ATTRIBUTES){
        // The promoted directory may still contain a failed or skipped original.
        // Never replace or deduplicate an existing file in that directory.
        bool mixed=(a&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT))!=0||
            (!g.sameNameRoot.empty()&&beneath(target,g.sameNameRoot));
        int c=fileChoice(n,target,o,g,mixed);if(c<0)return;
        if(c==3){g.skip(n.path);g.finishFile(n.weight);return;}
        if(c==2&&!mixed&&sameContent(n.path,target,g)){
            if(mode!=Mode::AutoDel||removeVerified(n.path,target,nullptr,g,true)){++g.duplicate;if(g.packDepth==1)g.addResult(target);g.finishFile(n.weight);return;}
            // A hash match alone cannot authorize deleting an original.
            if(g.cancel)return;
        }
        if(c==0&&!mixed)replace=true;
        else{target=uniqueName(target.parent_path(),target.filename().wstring(),g,n.path,nullptr,true);if(target.empty()){g.finishFile(n.weight);return;}}
    }
    if(transfer(n,target,mode,replace,g)){++g.success;if(g.packDepth==1)g.addResult(target);}
    if(!g.cancel)g.finishFile(n.weight);
}
static void packNode(const Node& n,fs::path target,Mode mode,Options& o,Progress& g,const std::vector<fs::path>& roots){
    struct Depth{int& n;explicit Depth(int& v):n(v){++n;}~Depth(){--n;}} depth(g.packDepth);
    if(!g.histRoot||!n.valid||n.dir()||g.cancel){packNodeImpl(n,target,mode,o,g,roots);return;}
    auto& f=g.histRoot->files.at(normalizedKey(n.path));g.histFile=&f;
    U64 s=g.success,d=g.duplicate,k=g.skipped,fail=g.failed;size_t before=g.log.size();
    packNodeImpl(n,target,mode,o,g,roots);
    f.state=g.success>s?L'S':g.duplicate>d?L'D':g.skipped>k?L'K':g.cancel?L'C':L'F';
    if(g.failed>fail)f.error=g.log.substr(before);
    g.history->save(*g.histOp,*g.histRoot,f);g.histFile=nullptr;
}
static void historyRegister(const Node& n,HistoryRoot& r,HistoryOperation& o,std::wstring& lines,Progress& g){
    if(n.dir()){
        if(!n.valid){r.complete=false;return;}
        r.directories.insert(n.path);lines+=HistoryStore::directoryLine(o,r,n.path);
        for(auto& c:n.children)historyRegister(c,r,o,lines,g);return;
    }
    HistoryFile f;f.source=n.path;f.size=n.size;f.state=n.valid?L'N':L'F';if(!n.valid)f.error=L"扫描失败或已跳过。";
    if(n.valid&&!g.cancel&&safeParents(n.path)){
        Handle h(openRead(n.path));BY_HANDLE_FILE_INFORMATION before{},after{};Hash hash{};
        if(h.ok()&&identity(h.h,before)&&hashFile(h.h,hash,g)&&identity(h.h,after)&&unchanged(before,after)){
            f.originalHashed=true;f.originalSize=hash.size;f.originalLo=hash.lo;f.originalHi=hash.hi;
            f.size=hash.size;f.lo=hash.lo;f.hi=hash.hi;
            // The snapshot covers ordinary data. Do not claim equality when
            // named streams cannot be completely verified.
            if(!noExtraStreams(n.path))r.complete=false;
        }
    }
    if(!f.originalHashed)r.complete=false;
    auto& x=r.files[normalizedKey(n.path)];x=std::move(f);lines+=HistoryStore::fileLine(o,r,x);
}
static const Node& recursiveSource(const Node& n){
    auto* p=&n;
    while(p->valid&&p->dir()&&p->children.size()==1&&p->children[0].valid&&p->children[0].dir())p=&p->children[0];
    return *p;
}
static bool validTree(const Node& n){if(!n.valid)return false;for(auto& c:n.children)if(!validTree(c))return false;return true;}
static void removeOriginalDirs(const Node& n,Progress& g){
    if(!n.dir()||!n.valid)return;
    for(auto& c:n.children)removeOriginalDirs(c,g);
    auto a=attr(n.path);if(a==INVALID_FILE_ATTRIBUTES)return;
    if(safeParents(n.path)&&(a&FILE_ATTRIBUTE_DIRECTORY)&&!(a&FILE_ATTRIBUTE_REPARSE_POINT)&&!RemoveDirectoryW(longPath(n.path).c_str())){
        auto err=GetLastError();if(err!=ERROR_DIR_NOT_EMPTY)g.err(n.path,errorText(err));
    }
}
struct Flat {const Node* node;fs::path relative;std::wstring raw,desired;bool original=false;};
static std::vector<Flat> flattenTree(const std::vector<const Node*>& roots,bool merge,int naming,const std::wstring& sep) {
    struct Entry{const Node* n;fs::path rel;};std::deque<Entry> q;std::vector<Flat> out;
    for(auto* n:roots)if(n->valid)q.push_back({n,merge?n->path.filename():fs::path{}});
    while(!q.empty()){
        auto e=std::move(q.front());q.pop_front();
        if(!e.n->valid)continue;
        if(!e.n->dir()){auto raw=e.n->path.filename().wstring();out.push_back({e.n,e.rel,raw,flatten(e.rel,sep),false});continue;}
        if(naming==1){for(auto& c:e.n->children)q.push_back({&c,e.rel/c.path.filename()});}
        else{for(auto it=e.n->children.rbegin();it!=e.n->children.rend();++it)q.push_front({&*it,e.rel/it->path.filename()});}
    }return out;
}
static fs::path makeOutput(const fs::path& parent,const std::wstring& name,Progress& g,const fs::path& source,const std::wstring& tail) {
    for(U64 i=0;i<1000000;++i){bool trunc=false;auto fit=fitDirName(name,tail+(i?L" ("+std::to_wstring(i)+L")":L""),parent,trunc);
        if(fit.empty()){g.err(source,L"无法生成有效的文件夹名称。");return {};}
        auto p=parent/fit;if(CreateDirectoryW(longPath(p).c_str(),nullptr)){if(trunc)g.warn(source,L"文件夹名称过长，已截断为 "+fit);g.addDest(p);return p;}
        DWORD e=GetLastError();if(e!=ERROR_ALREADY_EXISTS&&e!=ERROR_FILE_EXISTS){g.err(p,errorText(e));return {};}
    }g.err(source,L"无法创建目标文件夹。");return {};
}
static void takeGroup(const std::vector<const Node*>& roots,bool merge,Options& o,Progress& g,const fs::path& receivedFirst={},size_t receivedCount=0) {
    if(roots.empty()||g.cancel)return;
    auto first=receivedFirst.empty()?roots.front()->path:receivedFirst;std::wstring name=first.filename().wstring();
    std::wstring tail=merge?L" and "+std::to_wstring((receivedCount?receivedCount:roots.size())-1)+L" folders (TakeOut)":L" (TakeOut)";
    if(!safeParents(first)){g.err(first,L"无法访问输出文件夹的上级目录。");for(auto* r:roots)g.finishFile(r->weight);return;}
    auto output=makeOutput(first.parent_path(),name,g,first,tail);
    if(output.empty()){for(auto* r:roots)g.finishFile(r->weight);return;}
    g.addResult(output);
    auto files=flattenTree(roots,merge,o.naming,o.sep);
    std::set<std::wstring> reserved,originals;
    // Reserve the first occurrence of every original name before assigning conflict names.
    if(o.naming!=2)for(auto& f:files){auto key=normalizedKey(fs::path(f.raw));if(originals.insert(key).second){f.original=true;bool truncated=false;auto fit=fitName(f.raw,L"",output,truncated);if(!fit.empty())reserved.insert(normalizedKey(output/fit));}}
    std::map<std::wstring,U64> sequence;std::map<Hash,std::vector<fs::path>> hashes;std::map<U64,size_t> sizes;
    if(o.dedup)for(auto& f:files)++sizes[f.node->size];
    for(auto& f:files){
        if(g.cancel)break;auto& n=*f.node;g.update(&n.path,true);if(g.cancel)break;
        Hash hash{};bool hashed=false,dup=false;
        if(o.dedup&&sizes[n.size]>1){Handle h(openRead(n.path));BY_HANDLE_FILE_INFORMATION info{};
            if(h.ok()&&identity(h.h,info)&&hashFile(h.h,hash,g)){hashed=true;auto it=hashes.find(hash);if(it!=hashes.end())for(auto& prev:it->second)if(sameContent(n.path,prev,g)){dup=true;break;}}
            else if(!g.cancel)g.warn(n.path,L"无法计算文件哈希，保留文件。");}
        if(g.cancel)break;if(dup){++g.duplicate;g.finishFile(n.weight);continue;}
        fs::path dest;
        if(o.naming!=2&&f.original){
            bool trunc=false;auto fit=fitName(f.raw,L"",output,trunc);if(!fit.empty()&&!filePresent(output/fit)){dest=output/fit;if(trunc)g.warn(n.path,L"文件名过长，已截断为 "+fit);}
            else dest=uniqueName(output,f.raw,g,n.path,&reserved,true);
        }else if(o.naming==0){
            auto& index=sequence[normalizedKey(fs::path(f.raw))];
            for(unsigned tries=0;tries<1000000;++tries){
                auto stem=baseName(fs::path(f.raw));auto ext=extension(fs::path(f.raw));++index;
                auto generated=renderName(o.pattern,stem,index)+ext;auto initial=generated;
                size_t limit=componentLimit(output);
                while(generated.size()>limit&&!stem.empty()){
                    size_t drop=std::min(stem.size(),generated.size()-limit);stem.resize(stem.size()-drop);
                    if(!stem.empty()&&stem.back()>=0xD800&&stem.back()<=0xDBFF)stem.pop_back();
                    generated=renderName(o.pattern,stem,index)+ext;
                }
                bool trunc=false;auto fit=fitName(generated,L"",output,trunc);
                if(fit.empty()){g.err(n.path,L"无法生成有效的文件名。");break;}
                auto p=output/fit;auto k=normalizedKey(p);
                if(trunc){dest=uniqueName(output,generated,g,n.path,&reserved);break;}
                if(!reserved.count(k)&&!filePresent(p)){reserved.insert(k);dest=p;if(initial!=generated)g.warn(n.path,L"文件名过长，已截断为 "+fit);break;}
            }
            if(dest.empty()&&!g.cancel)g.err(n.path,L"未能分配模板文件名。");
        }else dest=uniqueName(output,f.desired,g,n.path,&reserved,false,false,true);
        if(dest.empty()){g.finishFile(n.weight);continue;}
        if(transfer(n,dest,Mode::TakeOut,false,g)){++g.success;if(hashed){
            // Index the committed copy, not an unverified pre-copy snapshot.
            Handle h(openRead(dest));Hash actual{};if(h.ok()&&hashFile(h.h,actual,g))hashes[actual].push_back(dest);}}
        if(!g.cancel)g.finishFile(n.weight);
    }
}
// Best-effort selection of committed top-level items. Explorer owns the UI;
// do not turn a shell-selection failure into a failed filesystem operation.
static void selectShellResults(const std::vector<fs::path>& results){
    std::map<fs::path,std::vector<fs::path>> groups;
    for(auto& p:results)if(attr(p)!=INVALID_FILE_ATTRIBUTES&&safeParents(p))groups[p.parent_path()].push_back(p);
    for(auto& group:groups){
        PIDLIST_ABSOLUTE parent=nullptr;
        if(FAILED(SHParseDisplayName(group.first.c_str(),nullptr,&parent,0,nullptr))||!parent)continue;
        std::vector<PIDLIST_ABSOLUTE> full;std::vector<PCUITEMID_CHILD> children;
        for(auto& p:group.second){
            PIDLIST_ABSOLUTE item=nullptr;
            if(SUCCEEDED(SHParseDisplayName(p.c_str(),nullptr,&item,0,nullptr))&&item){full.push_back(item);children.push_back(ILFindLastID(item));}
        }
        if(!children.empty())SHOpenFolderAndSelectItems(parent,static_cast<UINT>(children.size()),children.data(),0);
        for(auto p:full)CoTaskMemFree(p);CoTaskMemFree(parent);
    }
}
static int runBatch(std::vector<fs::path> raw,Mode mode,Options o={}) {
    if(raw.empty())return 2;
    std::vector<fs::path> roots;
    for(auto& p:raw){auto q=normalize(p.wstring());if(q.empty())continue;bool duplicate=false;for(auto& r:roots)if(normalizedKey(q)==normalizedKey(r)){duplicate=true;break;}if(!duplicate)roots.push_back(q);}
    if(roots.empty())return 2;
    bool recursive=o.recursive<0?recursiveSetting():o.recursive!=0;
    if(mode==Mode::TakeOut&&!takeOptions(o,roots.size()))return 2;
    std::unique_ptr<HistoryStore> history;
    if(mode==Mode::AutoDel){try{history=std::make_unique<HistoryStore>();}catch(...){centeredMessageBox(nullptr,L"无法打开历史日志，AutoDel 未执行。",L"PackOut",MB_OK|MB_ICONERROR);return 1;}}
    Progress g(mode);if(!g.create())return 1;std::vector<Node> nodes;
    if(history){g.history=history.get();g.histOp=&history->begin(roots);}
    for(auto& p:roots){
        if(g.cancel)break;if(history)g.histRoot=&g.histOp->roots.at(normalizedKey(p));bool overlap=false;for(auto& r:roots)if(normalizedKey(p)!=normalizedKey(r)&&beneath(p,r)){overlap=true;break;}
        if(overlap){g.warn(p,L"已选择上级文件夹，跳过重复任务。");continue;}
        DWORD a=attr(p);if(!safeParents(p)||p==p.root_path()||a==INVALID_FILE_ATTRIBUTES||!(a&FILE_ATTRIBUTE_DIRECTORY)||(a&FILE_ATTRIBUTE_REPARSE_POINT)){g.err(p,L"无法读取文件夹。");if(g.histRoot){Node invalid;invalid.path=p;invalid.valid=false;std::wstring lines;g.histRoot->snapshot=true;g.histRoot->complete=false;historyRegister(invalid,*g.histRoot,*g.histOp,lines,g);history->append(lines);}continue;}
        auto n=scan(p,g);if(g.histRoot){std::wstring lines;g.histRoot->snapshot=true;g.histRoot->complete=validTree(n)&&!g.cancel;historyRegister(n,*g.histRoot,*g.histOp,lines,g);if(g.cancel)g.histRoot->complete=false;if(!lines.empty())history->append(lines);history->save(*g.histOp,*g.histRoot);}if(!n.valid)continue;g.total+=n.weight;nodes.push_back(std::move(n));
    }
    g.start();
    if(mode==Mode::TakeOut){
        if(o.merge){std::vector<const Node*> all;for(auto& n:nodes)all.push_back(recursive?&recursiveSource(n):&n);takeGroup(all,true,o,g,roots.front(),roots.size());}
        else for(auto& n:nodes)takeGroup({recursive?&recursiveSource(n):&n},false,o,g,n.path);
    }
    else for(auto& n:nodes){
        if(g.cancel)break;if(history)g.histRoot=&g.histOp->roots.at(normalizedKey(n.path));g.addDest(n.path.parent_path());
        const auto& effective=recursive?recursiveSource(n):n;
        bool deep=normalizedKey(effective.path)!=normalizedKey(n.path);
        U64 failedBefore=g.failed,skippedBefore=g.skipped;
        g.deferDirRemoval=deep&&mode==Mode::AutoDel;
        const Node* same=nullptr;
        for(auto& c:effective.children){
            if(g.cancel)break;auto target=n.path.parent_path()/c.path.filename();
            if(normalizedKey(target)==normalizedKey(n.path)){same=&c;continue;}
            packNode(c,target,mode,o,g,roots);
        }
        if(same&&!g.cancel&&same->valid){
            if(mode==Mode::AutoDel&&same->dir()&&!deep){
                g.sameNameRoot=n.path;packNode(*same,n.path,mode,o,g,roots);g.sameNameRoot.clear();
            }else{
                // Copy cannot put its output back into the source. A same-name
                // file also cannot replace its containing directory.
                int choice=same->dir()?dirChoice(*same,n.path,o,g,true):fileChoice(*same,n.path,o,g,true);
                if(choice>=0){
                    if(choice==(same->dir()?2:3)){skipTree(*same,g);g.finishFile(same->weight);}
                    else{
                        auto target=uniqueName(n.path.parent_path(),same->path.filename().wstring(),g,same->path,nullptr,true,same->dir());
                        if(!target.empty())packNode(*same,target,mode,o,g,roots);else g.finishFile(same->weight);
                    }
                }
            }
        }
        if(mode==Mode::AutoDel&&!g.cancel){
            if(deep){
                // Preserve the whole wrapper chain on any incomplete operation.
                if(g.failed==failedBefore&&g.skipped==skippedBefore&&validTree(n))removeOriginalDirs(n,g);
            }else if(!RemoveDirectoryW(longPath(n.path).c_str())&&GetLastError()!=ERROR_DIR_NOT_EMPTY)g.err(n.path,errorText(GetLastError()));
        }
        g.deferDirRemoval=false;
    }
    if(history){
        std::wstring lines;for(auto& kv:g.histOp->roots){auto& r=kv.second;for(auto& fv:r.files){auto& f=fv.second;if(f.state==L'N'){f.state=g.cancel?L'C':L'F';f.error=g.cancel?L"未处理：操作已取消。":L"未处理：上级目录操作失败或跳过。";lines+=HistoryStore::fileLine(*g.histOp,r,f);}}lines+=HistoryStore::rootLine(*g.histOp,r);}
        if(!lines.empty())history->append(lines);
    }
    int result=g.finish(o.report);
    if(o.shellSelect&&result==0&&!g.cancel)try{selectShellResults(g.results);}catch(...){}
    return result;
}
static int runFolder(const std::wstring& p,Mode m){return runBatch({fs::path(p)},m);}
