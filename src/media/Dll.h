#pragma once
// Exports of a DLL loaded at run time.
#include <windows.h>

#include <stdexcept>
#include <string>

template <typename T> void Load(HMODULE module, T& function, const char* name)
{
    function = reinterpret_cast<T>(GetProcAddress(module, name));
    if (function == nullptr)
        throw std::runtime_error(std::string("this DLL is too old or the wrong one: it lacks ") + name);
}
