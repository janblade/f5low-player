#pragma once
// The driver's NGX core (_nvngx.dll), for Neural Rendering and DLSS Super Resolution. The calls are those of
// OptiScaler-F5's NVNGX_Proxy (release/0.1.44); the declarations are our own, so no NVIDIA header is needed here.
#include "media/Dll.h"
#include "media/Gpu.h"

#include <filesystem>

// NGX's parameter block, declared in the order of NVIDIA's public header so that MSVC lays out the same table (all of
// them: MSVC orders a name's overloads by the whole group).
struct NgxParameters
{
    virtual void Set(const char*, unsigned long long) = 0;
    virtual void Set(const char*, float) = 0;
    virtual void Set(const char*, double) = 0;
    virtual void Set(const char*, unsigned) = 0;
    virtual void Set(const char*, int) = 0;
    virtual void Set(const char*, struct ID3D11Resource*) = 0;
    virtual void Set(const char*, ID3D12Resource*) = 0;
    virtual void Set(const char*, void*) = 0;
    virtual int Get(const char*, unsigned long long*) const = 0;
    virtual int Get(const char*, float*) const = 0;
    virtual int Get(const char*, double*) const = 0;
    virtual int Get(const char*, unsigned*) const = 0;
    virtual int Get(const char*, int*) const = 0;
    virtual int Get(const char*, struct ID3D11Resource**) const = 0;
    virtual int Get(const char*, ID3D12Resource**) const = 0;
    virtual int Get(const char*, void**) const = 0;
};
constexpr int kNgxSuccess = 1;
constexpr unsigned long long kNgxAppId = 0x24480451; // the generic id OptiScaler uses
constexpr int kNgxVersion = 0x15;

inline HMODULE LoadFull(const std::filesystem::path& path, const std::string& missing)
{
    std::error_code ec;
    const std::filesystem::path full = std::filesystem::absolute(path, ec);
    if (ec || !std::filesystem::is_regular_file(full, ec))
        throw std::runtime_error(missing + " (looked for " + path.string() + ")");
    HMODULE module = LoadLibraryExW(full.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    if (module == nullptr)
        throw std::runtime_error(full.string() + " would not load (error " + std::to_string(GetLastError()) + ")");
    return module;
}

inline std::string Hex(int result)
{
    char text[16];
    snprintf(text, sizeof(text), "0x%08X", static_cast<unsigned>(result));
    return text;
}

struct NgxCore
{
    HMODULE module = nullptr;
    NgxParameters* params = nullptr;
    int(__cdecl* destroy)(NgxParameters*) = nullptr;

    NgxCore() = default;
    NgxCore(const NgxCore&) = delete;
    ~NgxCore()
    {
        if (params != nullptr)
            destroy(params);
    }

    // what: named in errors. featureFolder: where the feature's DLL is, besides the program's folder.
    void Open(ID3D12Device* device, const std::filesystem::path& dataPath, const std::string& what, const std::wstring& featureFolder = {})
    {
        wchar_t folder[MAX_PATH] {};
        DWORD bytes = sizeof(folder) - sizeof(wchar_t);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"System\\CurrentControlSet\\Services\\nvlddmkm\\NGXCore", L"NGXPath", RRF_RT_REG_SZ,
                         nullptr, folder, &bytes) != ERROR_SUCCESS)
            throw std::runtime_error(what + ": no NVIDIA driver with DLSS found (it needs an RTX card)");
        module = LoadFull(std::filesystem::path(folder) / L"_nvngx.dll", what + ": the NVIDIA driver's _nvngx.dll is missing");
        // NVSDK_NGX_FeatureCommonInfo: the folders searched for the feature's DLL; no logging callback
        struct
        {
            const wchar_t* const* paths;
            unsigned count;
            void* internal;
            void* logCallback;
            int logLevel;
            bool logOff;
        } info {};
        const wchar_t* paths[] = { featureFolder.c_str() };
        info.paths = paths;
        info.count = featureFolder.empty() ? 0 : 1;
        int(__cdecl * init)(unsigned long long, const wchar_t*, ID3D12Device*, int, const void*);
        int(__cdecl * capability)(NgxParameters**);
        Load(module, init, "NVSDK_NGX_D3D12_Init_Ext");
        Load(module, capability, "NVSDK_NGX_D3D12_GetCapabilityParameters");
        Load(module, destroy, "NVSDK_NGX_D3D12_DestroyParameters");
        int result = init(kNgxAppId, dataPath.c_str(), device, kNgxVersion, featureFolder.empty() ? nullptr : &info);
        if (result != kNgxSuccess)
            throw std::runtime_error(what + ": NVIDIA's DLSS would not start (" + Hex(result) + "); update the NVIDIA driver");
        result = capability(&params);
        if (result != kNgxSuccess || params == nullptr)
            throw std::runtime_error(what + ": NVIDIA's DLSS gave no parameter block (" + Hex(result) + ")");
    }
};
