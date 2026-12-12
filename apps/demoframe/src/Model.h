#pragma once
#include <windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <vector>

namespace df {
struct Source {
    HWND window{};
    HMONITOR monitor{};
    std::wstring name;
};
// In source space. Rectangles refer to the full frame before any cropping.
struct Mask { float x, y, w, h; bool blur; };
// Relative to session start, excluding pauses. -1 breaks a visible pointer path.
struct Pointer { int64_t us; float x, y; int buttons; };
struct Style {
    int theme = 0;
    bool portrait = false, fill = true, zoom = true, watermark = true;
    float zoomScale = 1.65f, cursorScale = 1.5f;
};
}
