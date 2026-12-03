#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define UNICODE
#define _UNICODE
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <shobjidl.h>
#include <shlobj.h>
#include <wrl/client.h>
#include <filesystem>
#include <vector>
#include <string>
#include <iostream>
#pragma comment(lib,"ole32.lib")
#pragma comment(lib,"shell32.lib")
#pragma comment(lib,"uuid.lib")
using Microsoft::WRL::ComPtr;
int wmain(int argc,wchar_t** argv){
    if(argc!=3)return 2;
    HRESULT hr=CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);if(FAILED(hr))return 3;
    std::vector<PCIDLIST_ABSOLUTE> ids;
    int count=_wtoi(argv[2]);
    for(int i=0;i<count;++i){
        auto path=std::filesystem::path(argv[1])/(L"D"+std::to_wstring(i));
        PIDLIST_ABSOLUTE id=nullptr;hr=SHParseDisplayName(path.c_str(),nullptr,&id,0,nullptr);
        if(FAILED(hr))break;ids.push_back(id);
    }
    {
        ComPtr<IShellItemArray> arr;
        if(SUCCEEDED(hr))hr=SHCreateShellItemArrayFromIDLists(static_cast<UINT>(ids.size()),ids.data(),arr.GetAddressOf());
        const CLSID copy={0xfce1b11a,0x5727,0x4b84,{0x91,0xdd,0x67,0x6e,0x5c,0xe0,0x21,0x02}};
        ComPtr<IExecuteCommand> cmd;ComPtr<IObjectWithSelection> sel;
        if(SUCCEEDED(hr))hr=CoCreateInstance(copy,nullptr,CLSCTX_LOCAL_SERVER,IID_PPV_ARGS(cmd.GetAddressOf()));
        if(SUCCEEDED(hr))hr=cmd.As(&sel);
        if(SUCCEEDED(hr))hr=sel->SetSelection(arr.Get());
        if(SUCCEEDED(hr))hr=cmd->SetNoShowUI(FALSE);
        if(SUCCEEDED(hr))hr=cmd->Execute();
    }
    for(auto id:ids)CoTaskMemFree(const_cast<PIDLIST_ABSOLUTE>(id));CoUninitialize();
    if(FAILED(hr)){std::cerr<<"COM selection HRESULT=0x"<<std::hex<<static_cast<unsigned long>(hr)<<"\n";return 1;}
    std::cout<<"Passed "<<count<<" selected folders to COM\n";return 0;
}
