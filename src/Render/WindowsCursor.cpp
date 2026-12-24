#include "Render/WindowsCursor.hpp"

#include <windows.h>
#include <d3d11.h>
#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace mc::windows_cursor {
namespace {
struct CursorTexture
{
    ID3D11ShaderResourceView* view = nullptr;
    int width = 0, height = 0;
    DWORD hotX = 0, hotY = 0;
};
std::array<CursorTexture, ImGuiMouseCursor_COUNT> g_cursors{};

LPCWSTR cursorResource(ImGuiMouseCursor shape)
{
    switch (shape)
    {
    case ImGuiMouseCursor_TextInput: return IDC_IBEAM;
    case ImGuiMouseCursor_ResizeAll: return IDC_SIZEALL;
    case ImGuiMouseCursor_ResizeNS: return IDC_SIZENS;
    case ImGuiMouseCursor_ResizeEW: return IDC_SIZEWE;
    case ImGuiMouseCursor_ResizeNESW: return IDC_SIZENESW;
    case ImGuiMouseCursor_ResizeNWSE: return IDC_SIZENWSE;
    case ImGuiMouseCursor_Hand: return IDC_HAND;
    case ImGuiMouseCursor_NotAllowed: return IDC_NO;
    default: return IDC_ARROW;
    }
}

bool load(CursorTexture& out, ID3D11Device* device, LPCWSTR resource)
{
    if (out.view)
        return true;
    if (!device)
        return false;
    HCURSOR cursor = LoadCursorW(nullptr, resource);
    ICONINFO icon{};
    if (!cursor || !GetIconInfo(cursor, &icon))
        return false;
    out.hotX = icon.xHotspot;
    out.hotY = icon.yHotspot;
    if (icon.hbmColor) DeleteObject(icon.hbmColor);
    if (icon.hbmMask) DeleteObject(icon.hbmMask);

    const int w = GetSystemMetrics(SM_CXCURSOR);
    const int h = GetSystemMetrics(SM_CYCURSOR);
    if (w <= 0 || h <= 0 || w > 256 || h > 256)
        return false;
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC dc = CreateCompatibleDC(nullptr);
    void* bits = nullptr;
    HBITMAP bitmap = dc ? CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
    if (!bitmap || !bits)
    {
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
        return false;
    }
    HGDIOBJ old = SelectObject(dc, bitmap);
    const size_t count = static_cast<size_t>(w) * h;
    auto* pixels = static_cast<std::uint32_t*>(bits);
    std::fill_n(pixels, count, 0u);
    BOOL blackOk = DrawIconEx(dc, 0, 0, cursor, w, h, 0, nullptr, DI_NORMAL);
    GdiFlush();
    std::vector<std::uint32_t> black(pixels, pixels + count);
    std::fill_n(pixels, count, 0x00FFFFFFu);
    BOOL whiteOk = DrawIconEx(dc, 0, 0, cursor, w, h, 0, nullptr, DI_NORMAL);
    GdiFlush();
    std::vector<std::uint32_t> rgba(count);
    for (size_t i = 0; i < count; ++i)
    {
        // Recover alpha from the system cursor drawn on black and white.
        const int b = black[i] & 255;
        const int g = (black[i] >> 8) & 255;
        const int r = (black[i] >> 16) & 255;
        const int alpha = std::clamp(255 - (int)(pixels[i] & 255) + b, 0, 255);
        auto channel = [alpha](int c) -> unsigned
        {
            return alpha ? static_cast<unsigned>(std::clamp((c * 255 + alpha / 2) / alpha, 0, 255)) : 0u;
        };
        rgba[i] = channel(r) | (channel(g) << 8) | (channel(b) << 16) |
                  (static_cast<unsigned>(alpha) << 24);
    }
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    if (!blackOk || !whiteOk)
        return false;

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA data{};
    data.pSysMem = rgba.data();
    data.SysMemPitch = w * 4;
    ID3D11Texture2D* texture = nullptr;
    if (FAILED(device->CreateTexture2D(&desc, &data, &texture)))
        return false;
    HRESULT result = device->CreateShaderResourceView(texture, nullptr, &out.view);
    texture->Release();
    if (FAILED(result))
        return false;
    out.width = w;
    out.height = h;
    return true;
}
}

void draw(ID3D11Device* device)
{
    CURSORINFO info{};
    info.cbSize = sizeof(info);
    if (GetCursorInfo(&info) && (info.flags & CURSOR_SHOWING))
        return;

    ImVec2 pos = ImGui::GetIO().MousePos;
    if (!ImGui::IsMousePosValid(&pos))
        return;
    ImGuiMouseCursor shape = ImGui::GetMouseCursor();
    if (shape < 0 || shape >= ImGuiMouseCursor_COUNT)
        shape = ImGuiMouseCursor_Arrow;
    CursorTexture& cursor = g_cursors[shape];
    if (!load(cursor, device, cursorResource(shape)))
        return;
    ImVec2 min(pos.x - cursor.hotX, pos.y - cursor.hotY);
    ImVec2 max(min.x + cursor.width, min.y + cursor.height);
    ImGui::GetForegroundDrawList()->AddImage(ImTextureRef((void*)cursor.view), min, max);
}

void shutdown()
{
    for (auto& cursor : g_cursors)
    {
        if (cursor.view)
            cursor.view->Release();
        cursor = {};
    }
}
}
