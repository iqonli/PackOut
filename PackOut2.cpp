// PackOut 2.0.2 - single-file Windows Shell utility, C++17.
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
enum class Mode { AutoDel, Copy };

struct Item {
    fs::path source;
    fs::path target;
    fs::path actual;
    bool queued = false;
    bool reported = false;
    HRESULT status = E_PENDING;
};
struct Job {
    fs::path source;
    fs::path parent;
    std::vector<Item> items;
    size_t success = 0, failed = 0;
    bool cancelled = false;
};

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
    std::wstring s = p.lexically_normal().wstring();
    for (wchar_t& c : s) {
        c = c == L'/' ? L'\\' : static_cast<wchar_t>(std::towlower(c));
    }
    return s;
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
        return MessageBoxW(nullptr, fallback.c_str(), title.c_str(),
                           MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) == IDYES ? 101 : 102;
    }
    MessageBoxW(nullptr, message.c_str(), title.c_str(), MB_ICONWARNING | MB_OK);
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
static DWORD createMenuEntry(HKEY shell, const wchar_t* name, const wchar_t* label,
                             const wchar_t* argument, const std::wstring& exe) {
    HKEY key = nullptr, command = nullptr;
    LONG rc = RegCreateKeyExW(shell, name, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr);
    if (rc != ERROR_SUCCESS) return static_cast<DWORD>(rc);
    DWORD error = writeReg(key, nullptr, label);
    if (error == ERROR_SUCCESS) error = writeReg(key, L"Icon", L"\"" + exe + L"\",0");
    if (error == ERROR_SUCCESS) {
        error = static_cast<DWORD>(RegCreateKeyExW(key, L"command", 0, nullptr, 0,
                                                  KEY_SET_VALUE, nullptr, &command, nullptr));
        if (error == ERROR_SUCCESS) {
            error = writeReg(command, nullptr, L"\"" + exe + L"\" " + argument + L" \"%1\"");
            RegCloseKey(command);
        }
    }
    RegCloseKey(key);
    return error;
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
    HKEY shell = nullptr;
    // Use the native registry view for Explorer, including from a 32-bit EXE.
    LONG rc = RegOpenKeyExW(HKEY_LOCAL_MACHINE, SHELL_KEY, 0,
                           KEY_READ | KEY_WRITE | DELETE | KEY_WOW64_64KEY, &shell);
    if (!install && (rc == ERROR_FILE_NOT_FOUND || rc == ERROR_PATH_NOT_FOUND)) return ERROR_SUCCESS;
    if (rc != ERROR_SUCCESS) return static_cast<DWORD>(rc);
    DWORD error = ERROR_SUCCESS;
    if (install) {
        const std::wstring exe = exePath();
        error = exe.empty() ? ERROR_FILE_NOT_FOUND :
            createMenuEntry(shell, AUTODEL_KEY, L"PackOut - AutoDel 自动删除原文件夹", L"--autodel", exe);
        if (error == ERROR_SUCCESS)
            error = createMenuEntry(shell, COPY_KEY, L"PackOut - Copy 仅复制", L"--copy", exe);
    } else {
        error = deleteMenuKey(shell, AUTODEL_KEY);
        DWORD other = deleteMenuKey(shell, COPY_KEY);
        if (error == ERROR_SUCCESS) error = other;
    }
    // Remove the original v1/v2 single menu or submenu after a successful change.
    if (error == ERROR_SUCCESS) error = deleteMenuKey(shell, L"PackOut");
    RegCloseKey(shell);
    return error;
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

class Sink final : public IFileOperationProgressSink {
public:
    explicit Sink(std::vector<Item>& items) : items_(items) {
        for (size_t i = 0; i < items.size(); ++i)
            indexes_.emplace(normalizedKey(items[i].source), i);
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == IID_IUnknown || iid == __uuidof(IFileOperationProgressSink)) {
            *out = static_cast<IFileOperationProgressSink*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&references_));
    }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG n = static_cast<ULONG>(InterlockedDecrement(&references_));
        if (n == 0) delete this;
        return n;
    }
    HRESULT STDMETHODCALLTYPE StartOperations() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE FinishOperations(HRESULT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreRenameItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostRenameItem(DWORD, IShellItem*, LPCWSTR, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreMoveItem(DWORD, IShellItem* p, IShellItem*, LPCWSTR) override {
        rememberSource(p); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PostMoveItem(DWORD, IShellItem* p, IShellItem*, LPCWSTR,
                                            HRESULT hr, IShellItem* out) override {
        complete(p, hr, out); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PreCopyItem(DWORD, IShellItem* p, IShellItem*, LPCWSTR) override {
        rememberSource(p); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PostCopyItem(DWORD, IShellItem* p, IShellItem*, LPCWSTR,
                                            HRESULT hr, IShellItem* out) override {
        complete(p, hr, out); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE PreDeleteItem(DWORD, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostDeleteItem(DWORD, IShellItem*, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PreNewItem(DWORD, IShellItem*, LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PostNewItem(DWORD, IShellItem*, LPCWSTR, LPCWSTR,
                                          DWORD, HRESULT, IShellItem*) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE UpdateProgress(UINT, UINT) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResetTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE PauseTimer() override { return S_OK; }
    HRESULT STDMETHODCALLTYPE ResumeTimer() override { return S_OK; }
private:
    ~Sink() = default;
    static fs::path shellPath(IShellItem* item) {
        if (!item) return {};
        PWSTR raw = nullptr;
        if (FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &raw))) return {};
        fs::path path(raw);
        CoTaskMemFree(raw);
        return path;
    }
    void rememberSource(IShellItem* p) {
        auto it = indexes_.find(normalizedKey(shellPath(p)));
        active_ = it == indexes_.end() ? static_cast<size_t>(-1) : it->second;
    }
    void complete(IShellItem* p, HRESULT hr, IShellItem* out) {
        auto it = indexes_.find(normalizedKey(shellPath(p)));
        size_t index = it == indexes_.end() ? active_ : it->second;
        active_ = static_cast<size_t>(-1);
        if (index >= items_.size()) return;
        Item& item = items_[index];
        item.reported = true;
        item.status = hr;
        if (out) item.actual = shellPath(out);
    }
    LONG references_ = 1;
    std::vector<Item>& items_;
    std::unordered_map<std::wstring, size_t> indexes_;
    size_t active_ = static_cast<size_t>(-1);
};

static bool enumerate(Job& job) {
    std::error_code ec;
    fs::directory_iterator it(job.source, ec), end;
    if (ec) {
        showError(L"无法读取文件夹", job.source.wstring() + L"\n" + errorText(ec.value()));
        return false;
    }
    for (; it != end; it.increment(ec)) {
        fs::path child = it->path();
        if (normalizedKey(job.parent / child.filename()) == normalizedKey(job.source)) {
            ++job.failed;
            continue;
        }
        job.items.push_back({child, job.parent / child.filename()});
    }
    if (ec) {
        showError(L"无法读取文件夹", job.source.wstring() + L"\n" + errorText(ec.value()));
        return false;
    }
    return true;
}
static void evaluate(Job& job, Mode mode) {
    for (const auto& item : job.items) {
        fs::path destination = item.actual.empty() ? item.target : item.actual;
        // For a move, the final filesystem state is authoritative. Shell may
        // report a non-S_OK success code or skip a per-item callback after a
        // same-volume rename; requiring status == S_OK gives false failures.
        bool ok = item.queued && pathExists(destination);
        if (mode == Mode::AutoDel) {
            ok = ok && !pathExists(item.source);
        } else {
            ok = ok && item.reported && SUCCEEDED(item.status) && pathExists(item.source);
        }
        if (ok) ++job.success;
        else ++job.failed;
    }
}
static bool perform(Job& job, Mode mode) {
    ComPtr<IFileOperation> shell;
    HRESULT hr = CoCreateInstance(CLSID_FileOperation, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(shell.GetAddressOf()));
    if (FAILED(hr)) {
        showError(L"无法启动文件操作", errorText(static_cast<DWORD>(hr)));
        return false;
    }
    // Use the native Vista+ operations progress dialog when available.
    // Shell retains control of whether it needs to display the window.
    ComPtr<IOperationsProgressDialog> progress;
    if (SUCCEEDED(CoCreateInstance(CLSID_ProgressDialog, nullptr, CLSCTX_INPROC_SERVER,
                                   IID_PPV_ARGS(progress.GetAddressOf())))) {
        shell->SetProgressDialog(progress.Get());
    }
    auto* sink = new Sink(job.items);
    DWORD cookie = 0;
    hr = shell->Advise(sink, &cookie);
    if (FAILED(hr)) {
        sink->Release();
        showError(L"无法监视文件操作", errorText(static_cast<DWORD>(hr)));
        return false;
    }
    ComPtr<IShellItem> target;
    hr = SHCreateItemFromParsingName(job.parent.c_str(), nullptr,
                                     IID_PPV_ARGS(target.GetAddressOf()));
    if (FAILED(hr)) {
        shell->Unadvise(cookie);
        sink->Release();
        showError(L"无法访问目标目录", job.parent.wstring());
        return false;
    }
    for (auto& item : job.items) {
        ComPtr<IShellItem> source;
        hr = SHCreateItemFromParsingName(item.source.c_str(), nullptr,
                                         IID_PPV_ARGS(source.GetAddressOf()));
        if (SUCCEEDED(hr)) {
            hr = mode == Mode::AutoDel
                ? shell->MoveItem(source.Get(), target.Get(), nullptr, nullptr)
                : shell->CopyItem(source.Get(), target.Get(), nullptr, nullptr);
        }
        item.queued = SUCCEEDED(hr);
    }
    BOOL aborted = FALSE;
    if (std::any_of(job.items.begin(), job.items.end(),
                    [](const Item& i) { return i.queued; })) {
        hr = shell->PerformOperations();
        shell->GetAnyOperationsAborted(&aborted);
        if (FAILED(hr) || aborted) job.cancelled = true;
    }
    shell->Unadvise(cookie);
    sink->Release();
    evaluate(job, mode);
    if (mode == Mode::AutoDel && !job.cancelled) {
        if (!RemoveDirectoryW(job.source.c_str()) && GetLastError() != ERROR_DIR_NOT_EMPTY)
            ++job.failed;
        if (pathExists(job.source) && job.failed == 0) ++job.failed;
    }
    return !job.cancelled && job.failed == 0;
}
static void summary(const Job& job, Mode mode) {
    std::wstring name = mode == Mode::AutoDel ? L"部分文件未移动" : L"部分文件未复制";
    std::wstring message = L"SUCCESS=" + std::to_wstring(job.success) +
                           L"\nFAILED=" + std::to_wstring(job.failed) + L"\n\n";
    bool preserved = true;
    for (const auto& i : job.items)
        if ((!i.reported || FAILED(i.status)) && !pathExists(i.source)) preserved = false;
    message += preserved ? L"失败的文件仍在原文件夹。" : L"请检查原文件夹及目标文件夹。";
    message += L"\n\n" + job.source.wstring();
    const TASKDIALOG_BUTTON buttons[] = {
        {101, L"打开文件夹"}, {102, L"关闭"}
    };
    if (dialog(name, message, buttons, 2, 102) == 101) {
        fs::path folder = pathExists(job.source) ? job.source : job.parent;
        ShellExecuteW(nullptr, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}
static int runFolder(const std::wstring& raw, Mode mode) {
    fs::path source = normalize(raw);
    if (!isFolder(source)) {
        showError(L"找不到文件夹", raw);
        return 1;
    }
    if (source == source.root_path() || source.parent_path().empty() || isLink(source)) {
        showError(L"无法处理文件夹", source.wstring());
        return 1;
    }
    Job job;
    job.source = source;
    job.parent = source.parent_path();
    if (!enumerate(job)) return 1;
    bool success = perform(job, mode);
    if (!success && (job.failed || job.cancelled)) summary(job, mode);
    return success ? 0 : 1;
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
static void prompt() { output(L">", 14); }
static void settings() {
    for (;;) {
        output(L"\nPackOut v2.0.2\n\n设置\n\n", 10);
        output(L"1=安装右键菜单（所有用户）\n2=卸载右键菜单（所有用户）\n0=返回\n\n");
        prompt();
        std::wstring c = input();
        if (c == L"0" || c.empty()) return;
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
    SetConsoleTitleW(L"PackOut 2.0.2");
    output(L"\nPackOut v2.0.2\nby IQ Online Studio, github.com/iqonli\n\n", 10);
    output(L"拆散指定文件夹，将内容移至上一级目录。\n\n");
    for (;;) {
        output(L"1=AutoDel   移动内容，删除空文件夹\n"
               L"2=Copy    复制内容，保留源文件夹\n"
               L"3=设置\n0=退出\n\n");
        prompt();
        std::wstring c = input();
        if (c == L"0" || c.empty()) return 0;
        if (c == L"3") { settings(); continue; }
        if (c != L"1" && c != L"2") continue;
        output(c == L"1" ? L"\nMODE=AutoDel\n" : L"\nMODE=Copy\n", 10);
        output(L"输入文件夹路径，也可以拖入文件夹：\n\n");
        prompt();
        std::wstring path = input();
        return path.empty() ? 0 : runFolder(path, c == L"1" ? Mode::AutoDel : Mode::Copy);
    }
}
int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    if (FAILED(init)) {
        showError(L"无法初始化 Windows Shell", errorText(static_cast<DWORD>(init)));
        return 1;
    }
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    int code = 0;
    if (!argv || argc <= 1) code = interactive();
    else if (argc == 2 && std::wstring(argv[1]) == L"--console")
        code = interactive(true);
    else if (argc == 3 && std::wstring(argv[1]) == L"--autodel")
        code = runFolder(argv[2], Mode::AutoDel);
    else if (argc == 3 && std::wstring(argv[1]) == L"--copy")
        code = runFolder(argv[2], Mode::Copy);
    else if (argc == 2 && (std::wstring(argv[1]) == L"--install" ||
                            std::wstring(argv[1]) == L"--uninstall")) {
        DWORD error = requestMenuChange(std::wstring(argv[1]) == L"--install");
        if (error != ERROR_SUCCESS) showError(L"无法修改右键菜单", errorText(error));
        code = error == ERROR_SUCCESS ? 0 : 1;
    } else if (argc == 2 && (std::wstring(argv[1]) == L"--install-elevated" ||
                            std::wstring(argv[1]) == L"--uninstall-elevated")) {
        code = static_cast<int>(isElevated()
            ? updateMachineMenu(std::wstring(argv[1]) == L"--install-elevated")
            : ERROR_ELEVATION_REQUIRED);
    } else {
        if (openConsole()) output(L"PackOut v2.0.2\n"
            L"  PackOut2.exe --autodel \"C:\\folder\"\n"
            L"  PackOut2.exe --copy \"C:\\folder\"\n"
            L"  PackOut2.exe --install\n  PackOut2.exe --uninstall\n");
        code = 2;
    }
    if (argv) LocalFree(argv);
    CoUninitialize();
    return code;
}
