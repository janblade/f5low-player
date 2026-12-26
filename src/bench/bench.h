#pragma once
// What the bench commands share.
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <string>
#include <vector>

inline double Now()
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// drop: the first ones, which also set things up (only when there are more than 4)
inline double Median(std::vector<double> v, size_t drop = 0)
{
    if (v.size() > 4)
        v.erase(v.begin(), v.begin() + static_cast<ptrdiff_t>(drop));
    if (v.empty())
        return 0;
    std::nth_element(v.begin(), v.begin() + static_cast<ptrdiff_t>(v.size() / 2), v.end());
    return v[v.size() / 2];
}

inline std::wstring ExeFolder()
{
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring folder(exe);
    folder.resize(folder.find_last_of(L'\\'));
    return folder;
}

int RunNr(int argc, char** argv);      // nr.cpp
int RunUpscale(int argc, char** argv); // upscale.cpp
int RunGpu(int argc, char** argv);     // gpu.cpp
