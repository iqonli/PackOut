// PackOut 2.2.1 - native Windows file utility, C++17.
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0601

#include <windows.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <commctrl.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <filesystem>
#include <string>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <cwctype>
#include <utility>
#include <system_error>

#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "uuid.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;

static constexpr wchar_t SHELL_KEY[] = L"Software\\Classes\\Directory\\shell";
static constexpr wchar_t AUTODEL_KEY[] = L"PackOut.AutoDel";
static constexpr wchar_t COPY_KEY[] = L"PackOut.Copy";
static constexpr wchar_t TAKEOUT_KEY[] = L"PackOut.TakeOut";
static const CLSID clsids[] = {
    {0xfce1b11a,0x5727,0x4b84,{0x91,0xdd,0x67,0x6e,0x5c,0xe0,0x21,0x01}},
    {0xfce1b11a,0x5727,0x4b84,{0x91,0xdd,0x67,0x6e,0x5c,0xe0,0x21,0x02}},
    {0xfce1b11a,0x5727,0x4b84,{0x91,0xdd,0x67,0x6e,0x5c,0xe0,0x21,0x03}}
};
static std::wstring clsidText(int index){wchar_t s[40]{};StringFromGUID2(clsids[index],s,40);return s;}
enum class Mode { AutoDel, Copy, TakeOut, PackIn };

static std::wstring errorText(DWORD code) {
    LPWSTR raw = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER |
        FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, reinterpret_cast<LPWSTR>(&raw), 0, nullptr);
    std::wstring result = n && raw ? std::wstring(raw, n)
                                   : L"错误代码 " + std::to_wstring(code);
    if (raw) LocalFree(raw);
    while (!result.empty() && (result.back() == L'\r' || result.back() == L'\n'))
        result.pop_back();
    return result;
}
static bool pathExists(const fs::path& p) {
    return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES;
}
static bool isFolder(const fs::path& p) {
    DWORD flags = GetFileAttributesW(p.c_str());
    return flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_DIRECTORY);
}
static bool isLink(const fs::path& p) {
    DWORD flags = GetFileAttributesW(p.c_str());
    return flags != INVALID_FILE_ATTRIBUTES && (flags & FILE_ATTRIBUTE_REPARSE_POINT);
}
static std::wstring normalizedKey(const fs::path& p) {
    std::wstring s=p.lexically_normal().wstring();for(auto& c:s)if(c==L'/')c=L'\\';
    if(s.empty())return s;
    int n=LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_UPPERCASE,s.data(),static_cast<int>(s.size()),nullptr,0,nullptr,nullptr,0);
    if(n>0){std::wstring result(static_cast<size_t>(n),L'\0');if(LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_UPPERCASE,s.data(),static_cast<int>(s.size()),result.data(),n,nullptr,nullptr,0))return result;}
    for(auto& c:s)c=static_cast<wchar_t>(towupper(c));return s;
}
static fs::path normalize(const std::wstring& raw) {
    if (raw.empty()) return {};
    std::error_code ec;
    fs::path p = fs::absolute(fs::path(raw), ec);
    if (ec) return {};
    p = p.lexically_normal();
    if (p != p.root_path() && !p.has_filename()) p = p.parent_path();
    return p;
}

// Center on the physical screen containing the owner; ownerless windows
// use the screen containing the cursor at the time of creation.
static HMONITOR popupMonitor(HWND owner=nullptr){
    if(owner&&IsWindow(owner))return MonitorFromWindow(owner,MONITOR_DEFAULTTONEAREST);
    POINT p{};if(GetCursorPos(&p))return MonitorFromPoint(p,MONITOR_DEFAULTTONEAREST);
    return MonitorFromPoint(p,MONITOR_DEFAULTTOPRIMARY);
}
static void centerPopup(HWND w,HMONITOR monitor=nullptr){
    RECT r{};MONITORINFO mi{};mi.cbSize=sizeof(mi);
    if(!monitor)monitor=popupMonitor(GetWindow(w,GW_OWNER));
    if(!GetWindowRect(w,&r)||!GetMonitorInfoW(monitor,&mi))return;
    int width=r.right-r.left,height=r.bottom-r.top;
    auto& b=mi.rcMonitor;
    SetWindowPos(w,nullptr,b.left+(b.right-b.left-width)/2,b.top+(b.bottom-b.top-height)/2,0,0,SWP_NOSIZE|SWP_NOZORDER|SWP_NOACTIVATE);
}
static HRESULT CALLBACK centerTaskDialog(HWND w,UINT notification,WPARAM,LPARAM,LONG_PTR data){
    if(notification==TDN_CREATED)centerPopup(w,reinterpret_cast<HMONITOR>(data));
    return S_OK;
}
struct PopupMessageHook{
    HHOOK hook=nullptr;HMONITOR monitor=nullptr;PopupMessageHook* previous=nullptr;bool centered=false;
    static PopupMessageHook*& current(){static thread_local PopupMessageHook* p=nullptr;return p;}
    static LRESULT CALLBACK callback(int code,WPARAM wp,LPARAM lp){
        auto* self=current();
        if(self&&code==HCBT_ACTIVATE&&!self->centered){
            HWND w=reinterpret_cast<HWND>(wp);wchar_t cls[32]{};
            if(GetClassNameW(w,cls,32)&&wcscmp(cls,L"#32770")==0){self->centered=true;centerPopup(w,self->monitor);}
        }
        return CallNextHookEx(self?self->hook:nullptr,code,wp,lp);
    }
    explicit PopupMessageHook(HWND owner):monitor(popupMonitor(owner)){
        previous=current();current()=this;hook=SetWindowsHookExW(WH_CBT,callback,nullptr,GetCurrentThreadId());
    }
    ~PopupMessageHook(){if(hook)UnhookWindowsHookEx(hook);current()=previous;}
};
static int centeredMessageBox(HWND owner,LPCWSTR text,LPCWSTR title,UINT flags){
    PopupMessageHook h(owner);return MessageBoxW(owner,text,title,flags);
}

static int dialog(const std::wstring& title, const std::wstring& message,
                  const TASKDIALOG_BUTTON* buttons, UINT count, int selected,
                  TASKDIALOG_COMMON_BUTTON_FLAGS common = static_cast<TASKDIALOG_COMMON_BUTTON_FLAGS>(0)) {
    TASKDIALOGCONFIG cfg{};
    cfg.cbSize = sizeof(cfg);
    cfg.pszWindowTitle = L"PackOut";
    cfg.pszMainInstruction = title.c_str();
    cfg.pszContent = message.c_str();
    cfg.pszMainIcon = TD_WARNING_ICON;
    cfg.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    cfg.dwCommonButtons = common;
    cfg.pButtons = buttons;
    cfg.cButtons = count;
    cfg.nDefaultButton = selected;
    cfg.pfCallback=centerTaskDialog;
    cfg.lpCallbackData=reinterpret_cast<LONG_PTR>(popupMonitor());
    int choice = IDCANCEL;
    // Resolve the v6-only entry point at runtime. An absent activation context
    // or older Common Controls must never prevent the EXE from starting.
    using TaskDialogFn = HRESULT (WINAPI*)(const TASKDIALOGCONFIG*, int*, int*, BOOL*);
    HMODULE controls = LoadLibraryExW(L"comctl32.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (controls) {
        auto proc = reinterpret_cast<TaskDialogFn>(GetProcAddress(controls, "TaskDialogIndirect"));
        if (!proc) {
            // Ordinal-only exports are safe to query only on v6.10+.
            using VersionFn = HRESULT (CALLBACK*)(DLLVERSIONINFO*);
            auto version = reinterpret_cast<VersionFn>(GetProcAddress(controls, "DllGetVersion"));
            DLLVERSIONINFO info{};
            info.cbSize = sizeof(info);
            if (version && SUCCEEDED(version(&info)) &&
                (info.dwMajorVersion > 6 || (info.dwMajorVersion == 6 && info.dwMinorVersion >= 10)))
                proc = reinterpret_cast<TaskDialogFn>(GetProcAddress(controls, MAKEINTRESOURCEA(345)));
        }
        HRESULT result = proc ? proc(&cfg, &choice, nullptr, nullptr) : E_NOTIMPL;
        FreeLibrary(controls);
        if (SUCCEEDED(result)) return choice;
    }
    // Preserve the only custom choice (open the folder) even without v6.
    if (buttons && count == 2 && buttons[0].nButtonID == 101 && buttons[1].nButtonID == 102) {
        std::wstring fallback = message + L"\n\n是否打开文件夹？";
        return centeredMessageBox(nullptr, fallback.c_str(), title.c_str(),
                           MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) == IDYES ? 101 : 102;
    }
    centeredMessageBox(nullptr, message.c_str(), title.c_str(), MB_ICONWARNING | MB_OK);
    return IDCANCEL;
}
static void showError(const std::wstring& title, const std::wstring& message) {
    dialog(title, message, nullptr, 0, 0, TDCBF_CLOSE_BUTTON);
}
static std::wstring exePath() {
    std::vector<wchar_t> buffer(32768);
    DWORD n = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    return n && n < buffer.size() ? std::wstring(buffer.data(), n) : L"";
}
static DWORD writeReg(HKEY key, const wchar_t* field, const std::wstring& value) {
    return static_cast<DWORD>(RegSetValueExW(key, field, 0, REG_SZ,
        reinterpret_cast<const BYTE*>(value.c_str()),
        static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t))));
}
static DWORD deleteMenuKey(HKEY shell, const wchar_t* name) {
    LONG rc = RegDeleteTreeW(shell, name);
    return rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND
        ? ERROR_SUCCESS : static_cast<DWORD>(rc);
}
static DWORD createMenuEntry(HKEY shell,const wchar_t* name,const wchar_t* label,int index,const std::wstring& exe) {
    DWORD error=deleteMenuKey(shell,name);if(error!=ERROR_SUCCESS)return error;
    HKEY key=nullptr,command=nullptr;
    LONG rc=RegCreateKeyExW(shell,name,0,nullptr,0,KEY_WRITE,nullptr,&key,nullptr);if(rc!=ERROR_SUCCESS)return static_cast<DWORD>(rc);
    error=writeReg(key,nullptr,label);
    if(!error)error=writeReg(key,L"Icon",L"\""+exe+L"\",0");
    if(!error)error=writeReg(key,L"MultiSelectModel",L"Player");
    if(!error){
        error=static_cast<DWORD>(RegCreateKeyExW(key,L"command",0,nullptr,0,KEY_SET_VALUE,nullptr,&command,nullptr));
        if(!error){error=writeReg(command,L"DelegateExecute",clsidText(index));RegCloseKey(command);}
    }RegCloseKey(key);return error;
}
static DWORD registerServer(bool install,const std::wstring& exe,REGSAM view) {
    HKEY root=nullptr;LONG rc=RegOpenKeyExW(HKEY_LOCAL_MACHINE,L"Software\\Classes\\CLSID",0,KEY_READ|KEY_WRITE|DELETE|view,&root);
    if(rc!=ERROR_SUCCESS)return static_cast<DWORD>(rc);
    DWORD result=ERROR_SUCCESS;
    for(int i=0;i<3;++i){
        auto id=clsidText(i);
        if(!install){DWORD e=deleteMenuKey(root,id.c_str());if(!result)result=e;continue;}
        HKEY key=nullptr,server=nullptr;DWORD e=static_cast<DWORD>(RegCreateKeyExW(root,id.c_str(),0,nullptr,0,KEY_WRITE,nullptr,&key,nullptr));
        if(!e){e=writeReg(key,nullptr,L"PackOut");if(!e)e=static_cast<DWORD>(RegCreateKeyExW(key,L"LocalServer32",0,nullptr,0,KEY_SET_VALUE,nullptr,&server,nullptr));
            if(!e){e=writeReg(server,nullptr,L"\""+exe+L"\" --com");if(!e)e=writeReg(server,L"ServerExecutable",exe);RegCloseKey(server);}RegCloseKey(key);}
        if(!result)result=e;
    }RegCloseKey(root);return result;
}
static DWORD removeLegacyUserMenu() {
    HKEY shell = nullptr;
    LONG rc = RegOpenKeyExW(HKEY_CURRENT_USER, SHELL_KEY, 0, KEY_READ | KEY_WRITE | DELETE, &shell);
    if (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND) return ERROR_SUCCESS;
    if (rc != ERROR_SUCCESS) return static_cast<DWORD>(rc);
    DWORD error = deleteMenuKey(shell, L"PackOut");
    RegCloseKey(shell);
    return error;
}
static DWORD updateMachineMenu(bool install) {
    HKEY shell=nullptr;LONG rc=RegOpenKeyExW(HKEY_LOCAL_MACHINE,SHELL_KEY,0,KEY_READ|KEY_WRITE|DELETE|KEY_WOW64_64KEY,&shell);
    if(rc!=ERROR_SUCCESS)return static_cast<DWORD>(rc);
    DWORD error=ERROR_SUCCESS;
    const wchar_t* names[]={AUTODEL_KEY,COPY_KEY,TAKEOUT_KEY};
    const wchar_t* labels[]={L"PackOut AutoDel 自动删除原文件夹",L"PackOut Copy 仅复制",L"PackOut (TakeOut) 递归提取所有文件到新文件夹"};
    if(install){
        auto exe=exePath();error=exe.empty()?ERROR_FILE_NOT_FOUND:registerServer(true,exe,KEY_WOW64_64KEY);
        if(!error)error=registerServer(true,exe,KEY_WOW64_32KEY);
        if(!error)for(int i=0;i<3&&!error;++i)error=createMenuEntry(shell,names[i],labels[i],i,exe);
    }else{
        for(auto name:names){DWORD e=deleteMenuKey(shell,name);if(!error)error=e;}
        for(REGSAM v:{static_cast<REGSAM>(KEY_WOW64_64KEY),static_cast<REGSAM>(KEY_WOW64_32KEY)}){DWORD e=registerServer(false,L"",v);if(!error)error=e;}
    }
    if(!error)error=deleteMenuKey(shell,L"PackOut");
    RegCloseKey(shell);return error;
}
static bool isElevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION elevation{};
    DWORD size = 0;
    BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
    CloseHandle(token);
    return ok && elevation.TokenIsElevated;
}
static DWORD requestMenuChange(bool install) {
    DWORD error = ERROR_SUCCESS;
    if (isElevated()) {
        error = updateMachineMenu(install);
    } else {
        const std::wstring exe = exePath();
        if (exe.empty()) return ERROR_FILE_NOT_FOUND;
        SHELLEXECUTEINFOW info{};
        info.cbSize = sizeof(info);
        info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_FLAG_NO_UI;
        info.lpVerb = L"runas";
        info.lpFile = exe.c_str();
        // The elevated helper performs only the registry change and never file moves.
        info.lpParameters = install ? L"--install-elevated" : L"--uninstall-elevated";
        info.nShow = SW_HIDE;
        if (!ShellExecuteExW(&info)) return GetLastError();
        if (!info.hProcess) return ERROR_INVALID_HANDLE;
        if (WaitForSingleObject(info.hProcess, INFINITE) != WAIT_OBJECT_0)
            error = GetLastError();
        else if (!GetExitCodeProcess(info.hProcess, &error))
            error = GetLastError();
        CloseHandle(info.hProcess);
    }
    // Clean the initiating user's old HKCU menu even if UAC used another account.
    if (error == ERROR_SUCCESS) error = removeLegacyUserMenu();
    if (error == ERROR_SUCCESS) SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    return error;
}


#include "PackOutEngine.h"
#include "PackOutHistoryUI.h"

// Explorer passes the entire selection to a local EXE COM server.
struct ShellJob{Mode mode;std::vector<fs::path> paths;};
static std::deque<ShellJob> shellJobs;
static LONG shellObjects=0,serverLocks=0;
class Verb final:public IExecuteCommand,public IObjectWithSelection {
    LONG refs=1;Mode mode;ComPtr<IShellItemArray> items;bool noUI=false;
public:
    explicit Verb(Mode m):mode(m){InterlockedIncrement(&shellObjects);}
    ~Verb(){InterlockedDecrement(&shellObjects);}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID i,void** p) override{
        if(!p)return E_POINTER;*p=nullptr;
        if(i==IID_IUnknown||i==__uuidof(IExecuteCommand))*p=static_cast<IExecuteCommand*>(this);
        else if(i==__uuidof(IObjectWithSelection))*p=static_cast<IObjectWithSelection*>(this);
        else return E_NOINTERFACE;AddRef();return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override{return static_cast<ULONG>(InterlockedIncrement(&refs));}
    ULONG STDMETHODCALLTYPE Release() override{LONG n=InterlockedDecrement(&refs);if(!n)delete this;return static_cast<ULONG>(n);}
    HRESULT STDMETHODCALLTYPE SetKeyState(DWORD) override{return S_OK;}
    HRESULT STDMETHODCALLTYPE SetParameters(LPCWSTR) override{return S_OK;}
    HRESULT STDMETHODCALLTYPE SetPosition(POINT) override{return S_OK;}
    HRESULT STDMETHODCALLTYPE SetShowWindow(int) override{return S_OK;}
    HRESULT STDMETHODCALLTYPE SetNoShowUI(BOOL b) override{noUI=b!=FALSE;return S_OK;}
    HRESULT STDMETHODCALLTYPE SetDirectory(LPCWSTR) override{return S_OK;}
    HRESULT STDMETHODCALLTYPE SetSelection(IShellItemArray* p) override{items=p;return S_OK;}
    HRESULT STDMETHODCALLTYPE GetSelection(REFIID i,void** p) override{if(!p)return E_POINTER;*p=nullptr;return items?items->QueryInterface(i,p):E_FAIL;}
    HRESULT STDMETHODCALLTYPE Execute() override{
        if(!items)return E_FAIL;if(noUI)return HRESULT_FROM_WIN32(ERROR_CANCELLED);
        try{DWORD n=0;HRESULT hr=items->GetCount(&n);if(FAILED(hr))return hr;
            ShellJob j{mode,{}};
            for(DWORD k=0;k<n;++k){ComPtr<IShellItem> item;PWSTR s=nullptr;
                if(SUCCEEDED(items->GetItemAt(k,&item))&&SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH,&s))){
                    j.paths.emplace_back(s);CoTaskMemFree(s);
                }}
            if(j.paths.empty())return E_INVALIDARG;
            shellJobs.push_back(std::move(j));return S_OK;
        }catch(...){return E_OUTOFMEMORY;}
    }
};
class Factory final:public IClassFactory {
    LONG refs=1;Mode mode;
public:
    explicit Factory(Mode m):mode(m){}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID i,void** p) override{
        if(!p)return E_POINTER;*p=nullptr;if(i!=IID_IUnknown&&i!=IID_IClassFactory)return E_NOINTERFACE;*p=static_cast<IClassFactory*>(this);AddRef();return S_OK;}
    ULONG STDMETHODCALLTYPE AddRef() override{return static_cast<ULONG>(InterlockedIncrement(&refs));}
    ULONG STDMETHODCALLTYPE Release() override{LONG n=InterlockedDecrement(&refs);if(!n)delete this;return static_cast<ULONG>(n);}
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer,REFIID i,void** p) override{
        if(!p)return E_POINTER;*p=nullptr;if(outer)return CLASS_E_NOAGGREGATION;
        auto* v=new(std::nothrow) Verb(mode);if(!v)return E_OUTOFMEMORY;HRESULT hr=v->QueryInterface(i,p);v->Release();return hr;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL b) override{if(b)InterlockedIncrement(&serverLocks);else InterlockedDecrement(&serverLocks);return S_OK;}
};
static int comServer(){
    DWORD cookies[3]{};HRESULT hr=S_OK;int registered=0;
    for(int i=0;i<3;++i){auto* f=new(std::nothrow) Factory(static_cast<Mode>(i));if(!f){hr=E_OUTOFMEMORY;break;}
        hr=CoRegisterClassObject(clsids[i],f,CLSCTX_LOCAL_SERVER,REGCLS_MULTIPLEUSE|REGCLS_SUSPENDED,&cookies[i]);f->Release();if(FAILED(hr))break;++registered;}
    if(SUCCEEDED(hr))hr=CoResumeClassObjects();
    if(SUCCEEDED(hr)){
        ULONGLONG idle=GetTickCount64();
        for(;;){
            pump();
            if(!shellJobs.empty()){
                auto job=std::move(shellJobs.front());shellJobs.pop_front();
                try{Options o;o.shellSelect=true;runBatch(std::move(job.paths),job.mode,o);}catch(const std::exception&){showError(L"无法完成文件操作",L"文件操作已停止。");}
                idle=GetTickCount64();continue;
            }
            if(shellObjects>0||serverLocks>0)idle=GetTickCount64();
            if(GetTickCount64()-idle>5000){CoSuspendClassObjects();pump();if(shellObjects==0&&serverLocks<=0&&shellJobs.empty())break;CoResumeClassObjects();idle=GetTickCount64();}
            MsgWaitForMultipleObjects(0,nullptr,FALSE,200,QS_ALLINPUT);
        }
    }
    for(int i=0;i<registered;++i)CoRevokeClassObject(cookies[i]);return FAILED(hr)?1:0;
}
static bool readList(const fs::path& path,std::vector<fs::path>& paths){
    std::ifstream f(path,std::ios::binary);if(!f)return false;std::string line;bool first=true;
    while(std::getline(f,line)){if(first&&line.rfind("\xef\xbb\xbf",0)==0)line.erase(0,3);first=false;
        if(!line.empty()&&line.back()=='\r')line.pop_back();if(line.empty())continue;
        if(line.find('\0')!=std::string::npos||line.size()>131072)return false;
        int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,line.data(),static_cast<int>(line.size()),nullptr,0);if(!n)return false;
        std::wstring w(static_cast<size_t>(n),L'\0');MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,line.data(),static_cast<int>(line.size()),w.data(),n);
        if(w.size()>=2&&w.front()==L'"'&&w.back()==L'"')w=w.substr(1,w.size()-2);paths.emplace_back(w);
    }return f.eof();
}
static int cli(int argc,LPWSTR* argv){
    std::wstring command=argv[1];Mode m;
    if(command==L"--autodel"||command==L"--batch-autodel")m=Mode::AutoDel;
    else if(command==L"--copy"||command==L"--batch-copy")m=Mode::Copy;
    else if(command==L"--takeout"||command==L"--batch-takeout")m=Mode::TakeOut;else return 2;
    Options o;std::vector<fs::path> paths;
    for(int i=2;i<argc;++i){std::wstring arg=argv[i];
        if(arg.rfind(L"--list=",0)==0){if(!readList(arg.substr(7),paths))return 2;}
        else if(arg.rfind(L"--report=",0)==0)o.report=arg.substr(9);
        else if(arg==L"--dedup"){o.dedup=true;o.configured=true;}
        else if(arg==L"--merge"){o.merge=true;o.configured=true;}
        else if(arg==L"--recursive-target")o.recursive=1;
        else if(arg==L"--no-recursive-target")o.recursive=0;
        else if(arg.rfind(L"--name=",0)==0){auto v=arg.substr(7);if(v==L"original")o.naming=0;else if(v==L"shallow")o.naming=1;else if(v==L"path")o.naming=2;else return 2;o.configured=true;}
        else if(arg.rfind(L"--pattern=",0)==0){o.pattern=arg.substr(10);o.configured=true;}
        else if(arg.rfind(L"--separator=",0)==0){o.sep=arg.substr(12);o.configured=true;}
        else if(arg.rfind(L"--conflict=",0)==0){auto v=arg.substr(11);if(v==L"replace")o.fileRule=0;else if(v==L"rename")o.fileRule=1;else if(v==L"dedup")o.fileRule=2;else if(v==L"skip")o.fileRule=3;else return 2;}
        else if(arg.rfind(L"--folder-conflict=",0)==0){auto v=arg.substr(18);if(v==L"merge")o.dirRule=0;else if(v==L"rename")o.dirRule=1;else if(v==L"skip")o.dirRule=2;else return 2;}
        else if(arg.rfind(L"--",0)==0)return 2;else paths.emplace_back(arg);
    }
    if(!templateValid(o.pattern)||!separatorValid(o.sep))return 2;return runBatch(std::move(paths),m,o);
}

static bool openConsole() {
    if (GetConsoleWindow()) return true;
    return AttachConsole(ATTACH_PARENT_PROCESS) || AllocConsole();
}
static void output(const std::wstring& text, WORD shade = 7) {
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    if (!h || h == INVALID_HANDLE_VALUE) return;
    SetConsoleTextAttribute(h, shade);
    DWORD written = 0;
    WriteConsoleW(h, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
    SetConsoleTextAttribute(h, 7);
}
static std::wstring input() {
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    if (!h || h == INVALID_HANDLE_VALUE) return {};
    std::wstring text;
    wchar_t buffer[2048];
    DWORD n = 0;
    do {
        if (!ReadConsoleW(h, buffer, 2047, &n, nullptr) || n == 0) return {};
        text.append(buffer, n);
    } while ((text.empty() || text.back() != L'\n') && text.size() <= 32768);
    while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n')) text.pop_back();
    if (text.size() >= 2 && text.front() == L'"' && text.back() == L'"')
        text = text.substr(1, text.size() - 2);
    return text;
}
static void clearConsole(){
    HANDLE h=GetStdHandle(STD_OUTPUT_HANDLE);CONSOLE_SCREEN_BUFFER_INFO info{};
    if(!h||h==INVALID_HANDLE_VALUE||!GetConsoleScreenBufferInfo(h,&info))return;
    DWORD cells=static_cast<DWORD>(info.dwSize.X)*info.dwSize.Y,filled=0;COORD top{};
    FillConsoleOutputCharacterW(h,L' ',cells,top,&filled);
    FillConsoleOutputAttribute(h,info.wAttributes,cells,top,&filled);
    SetConsoleCursorPosition(h,top);
}
static void prompt() { output(L">", 14); }
static void settings() {
    for (;;) {
        output(L"PackOut v2.2.1\n\n设置\n\n", 10);
        output(L"0=返回\n1=安装右键菜单（所有用户）\n2=卸载右键菜单（所有用户）\n");
        output(std::wstring(L"3=当前为")+(recursiveSetting()?L"开":L"关")+L"：设置PackOut的操作目标为递归中第一个包含多个项目的文件夹\n\n");
        prompt();
        std::wstring c = input();
        if (c == L"0" || c.empty()){if(c==L"0")clearConsole();return;}
        if(c==L"1"||c==L"2"||c==L"3")clearConsole();
        if (c == L"3") {DWORD err=setRecursiveSetting(!recursiveSetting());if(err)showError(L"无法修改设置",errorText(err));continue;}
        if (c == L"1" || c == L"2") {
            DWORD error = requestMenuChange(c == L"1");
            bool ok = error == ERROR_SUCCESS;
            output(ok ? L"\nSUCCESS\n" : L"\nFAILED\n", ok ? 10 : 12);
            if (!ok) showError(L"无法修改右键菜单", errorText(error));
        }
    }
}
static int interactive(bool forceNewConsole = false) {
    if (forceNewConsole) AllocConsole(); // dedicated window for automation/CLI
    if (!openConsole()) return 1;
    SetConsoleTitleW(L"PackOut 2.2.1");
    output(L"PackOut v2.2.1\n", 10);
    output(L"by IQ Online Studio, github.com/iqonli/PackOut\n\n");
    output(L"拆散指定文件夹，将内容移至上一级目录。\n\n");
    for (;;) {
        output(L"0=退出\n1=AutoDel 移动内容，删除空文件夹\n"
               L"2=Copy 复制内容，保留源文件夹\n"
               L"3=TakeOut 递归提取所有文件\n4=撤销操作\n5=设置\n\n");
        prompt();
        std::wstring c = input();
        if (c == L"0" || c.empty()){if(c==L"0")clearConsole();return 0;}
        if(c==L"1"||c==L"2"||c==L"3"||c==L"4"||c==L"5")clearConsole();
        if (c == L"4") {
            auto path=exePath();
            if(path.empty()||reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr,L"open",path.c_str(),L"--undo",nullptr,SW_SHOWNORMAL))<=32)showError(L"无法打开撤销操作",L"无法启动 PackIn。");
            continue;
        }
        if (c == L"5") { settings(); continue; }
        if (c != L"1" && c != L"2" && c != L"3") continue;
        Mode m=c==L"1"?Mode::AutoDel:c==L"2"?Mode::Copy:Mode::TakeOut;
        output(std::wstring(L"\nMODE=")+modeName(m)+L"\n");
        output(L"输入文件夹路径，也可以拖入文件夹：\n\n");
        prompt();
        std::wstring path = input();
        if(!path.empty())clearConsole();
        return path.empty() ? 0 : runFolder(path,m);
    }
}

int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int){
    SetProcessDPIAware();HRESULT init=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED|COINIT_DISABLE_OLE1DDE);
    if(FAILED(init)){showError(L"无法初始化 Windows Shell",errorText(static_cast<DWORD>(init)));return 1;}
    initControls();int argc=0;LPWSTR* argv=CommandLineToArgvW(GetCommandLineW(),&argc);int code=0;
    try{
        if(!argv||argc<=1)code=interactive();
        else{std::wstring c=argv[1];
            if(c==L"--com"||_wcsicmp(c.c_str(),L"-Embedding")==0||_wcsicmp(c.c_str(),L"/Embedding")==0)code=comServer();
            else if(c==L"--console")code=interactive(true);
            else if(c==L"--undo"||c==L"--packin")code=packInWindow();
            else if(c==L"--install"||c==L"--uninstall"){
                bool install=c==L"--install";DWORD e=requestMenuChange(install);
                if(e)centeredMessageBox(nullptr,((install?std::wstring(L"无法安装右键菜单"):std::wstring(L"无法卸载右键菜单"))+L"\r\n\r\n错误 "+std::to_wstring(e)+L"\r\n"+errorText(e)).c_str(),L"PackOut",MB_OK|MB_ICONERROR);
                code=e?1:0;
            }else if(c==L"--install-elevated"||c==L"--uninstall-elevated")code=static_cast<int>(isElevated()?updateMachineMenu(c==L"--install-elevated"):ERROR_ELEVATION_REQUIRED);
            else code=cli(argc,argv);
        }
    }catch(const std::exception&){showError(L"无法完成文件操作",L"文件操作已停止。");code=1;}
    if(argv)LocalFree(argv);CoUninitialize();return code;
}
