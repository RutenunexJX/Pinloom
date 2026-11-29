#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <wrl/client.h>
#include <memory>
#include <new>
#include <string>
#include <vector>

namespace {
constexpr CLSID commandId = {0x8f336df3, 0x4753, 0x4887, {0xaf, 0x63, 0x82, 0xe9, 0x45, 0x50, 0x2d, 0xb3}};
HMODULE module;
LONG objects = 0;

struct CloseHandleDeleter {
    void operator()(HANDLE h) const { CloseHandle(h); }
};
using Handle = std::unique_ptr<void, CloseHandleDeleter>;

HRESULT winError() { return HRESULT_FROM_WIN32(GetLastError()); }

std::wstring modulePath()
{
    wchar_t path[32768];
    const DWORD length = GetModuleFileNameW(module, path, ARRAYSIZE(path));
    return length && length < ARRAYSIZE(path) ? std::wstring(path, length) : std::wstring();
}

// Transfer one Explorer selection as a Unicode stream. Only this read handle is
// inherited, even when the selection exceeds the Windows command-line limit.
HRESULT openEditor(IShellItemArray *items)
{
    DWORD count = 0;
    if (!items) return E_INVALIDARG;
    HRESULT hr = items->GetCount(&count);
    if (FAILED(hr) || !count) return FAILED(hr) ? hr : E_INVALIDARG;
    std::wstring paths;
    for (DWORD i = 0; i < count; ++i) {
        Microsoft::WRL::ComPtr<IShellItem> item;
        hr = items->GetItemAt(i, item.GetAddressOf());
        if (FAILED(hr)) return hr;
        PWSTR path = nullptr;
        hr = item->GetDisplayName(SIGDN_FILESYSPATH, &path);
        if (FAILED(hr)) return hr;
        std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)> owned(path, &CoTaskMemFree);
        paths.append(path);
        paths.push_back(L'\0');
    }
    wchar_t temp[32768], token[40];
    GUID id;
    const DWORD length = GetTempPathW(ARRAYSIZE(temp), temp);
    if (!length || length >= ARRAYSIZE(temp)) return HRESULT_FROM_WIN32(ERROR_BAD_PATHNAME);
    hr = CoCreateGuid(&id);
    if (FAILED(hr)) return hr;
    StringFromGUID2(id, token, ARRAYSIZE(token));
    const auto name = std::wstring(temp) + L"PinloomSelection-" + token;
    HANDLE file = CreateFileW(name.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE,
                              nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
    if (file == INVALID_HANDLE_VALUE) return winError();
    Handle spool(file);
    if (paths.size() > MAXDWORD / sizeof(wchar_t)) return HRESULT_FROM_WIN32(ERROR_FILE_TOO_LARGE);
    const DWORD bytes = static_cast<DWORD>(paths.size() * sizeof(wchar_t));
    DWORD written = 0;
    if (!WriteFile(file, paths.data(), bytes, &written, nullptr)) return winError();
    if (written != bytes) return STG_E_WRITEFAULT;
    if (!SetFilePointerEx(file, {}, nullptr, FILE_BEGIN)) return winError();
    HANDLE reader = nullptr;
    if (!DuplicateHandle(GetCurrentProcess(), file, GetCurrentProcess(), &reader, GENERIC_READ, TRUE, 0)) return winError();
    Handle input(reader);
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    std::vector<BYTE> storage(size);
    auto list = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(list, 1, 0, &size)) return winError();
    std::unique_ptr<_PROC_THREAD_ATTRIBUTE_LIST, decltype(&DeleteProcThreadAttributeList)> attrs(list, DeleteProcThreadAttributeList);
    if (!UpdateProcThreadAttribute(list, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &reader, sizeof(reader), nullptr, nullptr)) return winError();
    const auto dll = modulePath();
    if (dll.empty()) return E_FAIL;
    const auto exe = dll.substr(0, dll.find_last_of(L'\\') + 1) + L"PinloomMarks.exe";
    auto command = L"\"" + exe + L"\" --selection-handle " + std::to_wstring(reinterpret_cast<ULONG_PTR>(reader));
    STARTUPINFOEXW start{};
    start.StartupInfo.cb = sizeof(start);
    start.lpAttributeList = list;
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(exe.c_str(), command.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT,
                        nullptr, nullptr, &start.StartupInfo, &process)) return winError();
    AllowSetForegroundWindow(process.dwProcessId);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return S_OK;
}

template<class Interface> class ComObject : public Interface {
    LONG references = 1;
public:
    ComObject() { InterlockedIncrement(&objects); }
    virtual ~ComObject() { InterlockedDecrement(&objects); }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid != IID_IUnknown && iid != __uuidof(Interface)) return E_NOINTERFACE;
        *out = static_cast<Interface *>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&references); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = InterlockedDecrement(&references);
        if (!left) delete this;
        return left;
    }
};

class MarksCommand final : public ComObject<IExplorerCommand> {
    HRESULT STDMETHODCALLTYPE GetTitle(IShellItemArray *, PWSTR *out) override {
        return out ? SHStrDupW(L"Pinloom 标记…", out) : E_POINTER;
    }
    HRESULT STDMETHODCALLTYPE GetIcon(IShellItemArray *, PWSTR *out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        try {
            const auto path = modulePath();
            return path.empty() ? E_FAIL : SHStrDupW((L"\"" + path + L"\",0").c_str(), out);
        } catch (const std::bad_alloc &) { return E_OUTOFMEMORY; }
    }
    HRESULT STDMETHODCALLTYPE GetToolTip(IShellItemArray *, PWSTR *out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return E_NOTIMPL;
    }
    HRESULT STDMETHODCALLTYPE GetCanonicalName(GUID *out) override {
        if (!out) return E_POINTER;
        *out = commandId;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetState(IShellItemArray *items, BOOL, EXPCMDSTATE *out) override {
        if (!out) return E_POINTER;
        SFGAOF attrs = 0;
        DWORD bytes = 0;
        const bool configured = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Pinloom\\ExplorerMenu", L"CliPath",
                                             RRF_RT_REG_SZ, nullptr, nullptr, &bytes) == ERROR_SUCCESS && bytes > sizeof(wchar_t);
        *out = configured && items && SUCCEEDED(items->GetAttributes(SIATTRIBFLAGS_AND, SFGAO_FILESYSTEM, &attrs))
                && (attrs & SFGAO_FILESYSTEM) ? ECS_ENABLED : ECS_HIDDEN;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Invoke(IShellItemArray *items, IBindCtx *) override {
        try { return openEditor(items); } catch (const std::bad_alloc &) { return E_OUTOFMEMORY; }
    }
    HRESULT STDMETHODCALLTYPE GetFlags(EXPCMDFLAGS *out) override {
        if (!out) return E_POINTER;
        *out = ECF_DEFAULT;
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE EnumSubCommands(IEnumExplorerCommand **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        return E_NOTIMPL;
    }
};

class Factory final : public ComObject<IClassFactory> {
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown *outer, REFIID iid, void **out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (outer) return CLASS_E_NOAGGREGATION;
        auto cmd = new(std::nothrow) MarksCommand;
        if (!cmd) return E_OUTOFMEMORY;
        const auto hr = cmd->QueryInterface(iid, out);
        cmd->Release();
        return hr;
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL lock) override {
        if (lock) InterlockedIncrement(&objects); else InterlockedDecrement(&objects);
        return S_OK;
    }
};
}

extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) module = instance;
    return TRUE;
}
extern "C" __declspec(dllexport) HRESULT WINAPI DllCanUnloadNow()
{
    return InterlockedCompareExchange(&objects, 0, 0) == 0 ? S_OK : S_FALSE;
}
extern "C" __declspec(dllexport) HRESULT WINAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void **out)
{
    if (!out) return E_POINTER;
    *out = nullptr;
    if (clsid != commandId) return CLASS_E_CLASSNOTAVAILABLE;
    auto factory = new(std::nothrow) Factory;
    if (!factory) return E_OUTOFMEMORY;
    const auto hr = factory->QueryInterface(iid, out);
    factory->Release();
    return hr;
}
