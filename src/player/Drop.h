#pragma once
// Dragged onto the window: a file from Explorer, or a link's text from a browser (which WM_DROPFILES never sees).
#include <windows.h>
#include <ole2.h>
#include <wrl/client.h>

#include <functional>
#include <string>

// The window registers it with RegisterDragDrop (after OleInitialize).
Microsoft::WRL::ComPtr<IDropTarget> MakeDropTarget(std::function<void(const std::wstring& file)> file,
                                                   std::function<void(const std::wstring& text)> text);
