#include "NativeFont.hpp"

#include "Framework/Log.hpp"
#include "Framework/stb_image.h"
#include "Render/ItemIcons.hpp"

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace mc::nativefont {

namespace {

struct SourceGlyph
{
    ImWchar codepoint = 0;
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;
    float advance = 0.0f;
    std::vector<uint8_t> mask;
    bool visible = false;
};

int g_cellWidth = 0;
int g_cellHeight = 0;
std::vector<SourceGlyph> g_source;

enum BitmapFlags : unsigned { Shadow = 1, Chat = 2, Bold = 4 };

int glyphIndex(ImFontAtlas*, ImFontConfig* src, ImWchar codepoint)
{
    if (!(src->FontLoaderFlags & Chat))
        return codepoint >= 32 && codepoint <= 255 ? codepoint : 0;
    if (codepoint >= 32 && codepoint <= 126)
        return codepoint;

    // default8.png uses Minecraft's extended character order, not Latin-1.
    // Offset the top two rows since glyph index zero means missing in ImGui.
    static constexpr char32_t accents[] = U"ÀÁÂÈÊËÌÓÔÒÛĞğŞşİıŒœȘșŴŵŽž§©";
    static constexpr char32_t extended[] =
        U"ÇüéâäàåçêëèïîìÄÅÉæÆôöòûùÿÖÜø£Ø×ƒáíóúñÑªº¿®¬½¼¡«»"
        U"░▒▓│┤╡╢╖╕╣║╗╝╜╛┐└┴┬├─┼╞╟╚╔╩╦╠═╬╧╨╤╥╙╘╒╓╫╪┘┌█▄▌▐▀"
        U"αβΓπΣσμτΦΘΩδ∞φε∩≡±≥≤⌠⌡÷≈°∙·√ⁿ²■";
    if (codepoint == U'Í' || codepoint == U'Ú')
        return codepoint == U'Í' ? 288 : 289;
    for (int i = 0; accents[i]; ++i)
        if (accents[i] == codepoint)
            return 256 + i;
    for (int i = 0; extended[i]; ++i)
        if (extended[i] == codepoint)
            return 128 + i;
    return 0;
}

bool bakedInit(ImFontAtlas*, ImFontConfig*, ImFontBaked* baked, void*)
{
    // The game's atlas is a pixel font. Scale its original glyph cells exactly
    // to the requested ImGui size and let the renderer filter it with point sampling.
    baked->Ascent = baked->Size;
    baked->Descent = 0.0f;
    return true;
}

bool loadGlyph(ImFontAtlas* atlas, ImFontConfig* src, ImFontBaked* baked, void*,
               int index, ImFontGlyph* out, float* advanceOnly)
{
    if (index <= 0 || index >= 290)
        return false;
    const SourceGlyph& glyph = g_source[static_cast<size_t>(index >= 288 ? index - 32 : index % 256)];
    const float scale = baked->Size / static_cast<float>(g_cellHeight);
    const bool bold = (src->FontLoaderFlags & Bold) && glyph.visible;
    const float advance = (glyph.advance + (bold ? 1.f : 0.f)) * scale;
    if (advanceOnly)
    {
        *advanceOnly = advance;
        return true;
    }
    out->AdvanceX = advance;
    if (!glyph.visible)
        return true;

    const bool shadow = (src->FontLoaderFlags & Shadow) != 0;
    // Keep every source texel even at small or fractional requested sizes.
    // The quad below carries the exact layout scale independently of packing.
    const int rasterScale = std::max(1, static_cast<int>(std::ceil(scale)));
    const int shadowPad = shadow ? rasterScale : 0;
    const int coreW = (glyph.width + (bold ? 1 : 0)) * rasterScale;
    const int coreH = glyph.height * rasterScale;
    const int w = coreW + shadowPad;
    const int h = coreH + shadowPad;
    const ImFontAtlasRectId packId = ImFontAtlasPackAddRect(atlas, w, h);
    if (packId == ImFontAtlasRectId_Invalid)
        return false;
    ImTextureRect* rect = ImFontAtlasPackGetRect(atlas, packId);
    ImVector<unsigned char>& pixels = atlas->Builder->TempBuffer;
    pixels.resize(w * h);
    memset(pixels.Data, 0, static_cast<size_t>(w * h));
    for (int y = 0; y < coreH; ++y)
    {
        for (int x = 0; x < coreW; ++x)
        {
            const int sx = x / rasterScale;
            const int sy = y / rasterScale;
            const size_t row = static_cast<size_t>(sy) * glyph.width;
            unsigned char a = sx < glyph.width ? glyph.mask[row + sx] : 0;
            if (bold && sx > 0)
                a = std::max(a, glyph.mask[row + sx - 1]);
            if (shadow && a)
                pixels[(y + shadowPad) * w + x + shadowPad] = static_cast<unsigned char>(a * 3 / 4);
            pixels[y * w + x] = a;
        }
    }
    // ImGui expects coordinates relative to the top of the text line.
    // Horizontal bounds are trimmed when calculating the glyph advance.
    out->X0 = 0.0f;
    out->Y0 = glyph.y * scale;
    out->X1 = (glyph.width + (bold ? 1 : 0) + (shadow ? 1 : 0)) * scale;
    out->Y1 = (glyph.y + glyph.height + (shadow ? 1 : 0)) * scale;
    out->Visible = true;
    out->PackId = packId;
    ImFontAtlasBakedSetFontGlyphBitmap(atlas, baked, src, out, rect, pixels.Data,
                                      ImTextureFormat_Alpha8, w);
    return true;
}

const ImFontLoader* nativeLoader()
{
    static ImFontLoader loader;
    if (!loader.Name)
    {
        loader.Name = "AzyreNativeBitmap";
        loader.FontSrcGetGlyphIndexFromCodepoint = glyphIndex;
        loader.FontBakedInit = bakedInit;
        loader.FontBakedLoadGlyph = loadGlyph;
    }
    return &loader;
}

ImFont* g_regular = nullptr;
ImFont* g_shadow = nullptr;

bool loadSource(std::vector<SourceGlyph>& out, int& cellWidth, int& cellHeight)
{
    std::filesystem::path path = itemicons::resourceFile(
        std::filesystem::path(L"font") / L"default8.png");
    if (path.empty())
    {
        // 0.15.10.0 ships the game's actual atlas beside the executable here.
        path = itemicons::resourceFile(
            std::filesystem::path(L"data") / L"images" / L"font" / L"default8.png");
    }
    if (path.empty())
    {
        MC_LOG_ERROR("[NativeFont] default8.png not found in active packs or data/images/font");
        return false;
    }

    std::ifstream file(path, std::ios::binary);
    if (!file)
        return false;
    std::vector<unsigned char> encoded(
        (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (encoded.empty() || encoded.size() > static_cast<size_t>(INT_MAX))
        return false;

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* rgba = stbi_load_from_memory(encoded.data(), static_cast<int>(encoded.size()),
                                          &width, &height, &channels, 4);
    (void)channels;
    if (!rgba || width < 16 || height < 16 || width % 16 != 0 || height % 16 != 0 ||
        width > 4096 || height > 4096)
    {
        stbi_image_free(rgba);
        MC_LOG_ERROR("[NativeFont] invalid font atlas dimensions (%d x %d)", width, height);
        return false;
    }

    cellWidth = width / 16;
    cellHeight = height / 16;
    out.reserve(258);

    for (unsigned cp = 0; cp <= 255; ++cp)
    {
        const int cellX = static_cast<int>(cp & 15u) * cellWidth;
        const int cellY = static_cast<int>(cp >> 4) * cellHeight;
        int minX = cellWidth;
        int minY = cellHeight;
        int maxX = -1;
        int maxY = -1;

        std::vector<uint8_t> cell(static_cast<size_t>(cellWidth) * cellHeight, 0);
        for (int y = 0; y < cellHeight; ++y)
        {
            for (int x = 0; x < cellWidth; ++x)
            {
                const size_t src = (static_cast<size_t>(cellY + y) * width + cellX + x) * 4;
                const unsigned char r = rgba[src + 0];
                const unsigned char g = rgba[src + 1];
                const unsigned char b = rgba[src + 2];
                const unsigned char a = rgba[src + 3];
                const uint8_t coverage = static_cast<uint8_t>(
                    (static_cast<unsigned>(std::max({r, g, b})) * a + 127u) / 255u);
                cell[static_cast<size_t>(y) * cellWidth + x] = coverage;
                if (coverage > 12)
                {
                    minX = std::min(minX, x);
                    minY = std::min(minY, y);
                    maxX = std::max(maxX, x);
                    maxY = std::max(maxY, y);
                }
            }
        }

        SourceGlyph glyph;
        glyph.codepoint = static_cast<ImWchar>(cp);
        glyph.visible = maxX >= minX && maxY >= minY;
        glyph.x = glyph.visible ? minX : 0;
        glyph.y = glyph.visible ? minY : 0;
        glyph.width = glyph.visible ? maxX - minX + 1 : 0;
        glyph.height = glyph.visible ? maxY - minY + 1 : 0;
        glyph.advance = glyph.visible ? static_cast<float>(std::min(cellWidth, glyph.width + 1))
                                      : static_cast<float>(std::max(2, cellWidth / 2));
        glyph.mask.resize(static_cast<size_t>(glyph.width) * glyph.height);
        for (int y = 0; y < glyph.height; ++y)
            for (int x = 0; x < glyph.width; ++x)
                glyph.mask[static_cast<size_t>(y) * glyph.width + x] =
                    cell[static_cast<size_t>(glyph.y + y) * cellWidth + glyph.x + x];
        out.push_back(std::move(glyph));
    }

    // Bedrock 0.15 has Ì and Ù but lacks Í and Ú. Mirror only the accent.
    for (int base : {6, 0x97})
    {
        SourceGlyph glyph = out[base];
        glyph.codepoint = base == 6 ? U'Í' : U'Ú';
        for (int y = 0; y < std::min(glyph.height, std::max(1, cellHeight / 8)); ++y)
        {
            auto row = glyph.mask.begin() + y * glyph.width;
            std::reverse(row, row + glyph.width);
        }
        out.push_back(std::move(glyph));
    }
    stbi_image_free(rgba);
    MC_LOG("[NativeFont] loaded %zu glyph cells from %ls (%dx%d)",
           out.size(), path.c_str(), width, height);
    return !out.empty();
}

ImFont* addBitmapFont(ImFontAtlas* atlas, int cellHeight, const char* name, unsigned flags = 0)
{
    ImFontConfig config{};
    config.SizePixels = static_cast<float>(cellHeight);
    config.PixelSnapH = true;
    config.OversampleH = 1;
    config.OversampleV = 1;
    config.GlyphExtraAdvanceX = 0.0f;
    std::snprintf(config.Name, sizeof(config.Name), "%s", name);
    config.FontLoader = nativeLoader();
    config.FontLoaderFlags = flags;
    config.GlyphRanges = nullptr;
    config.SizePixels = static_cast<float>(cellHeight);
    return atlas->AddFont(&config);
}

} // namespace

bool load(ImFontAtlas* atlas)
{
    if (!atlas)
        return false;
    if (g_regular && g_shadow)
        return true;

    std::vector<SourceGlyph> source;
    int cellWidth = 0;
    int cellHeight = 0;
    if (!loadSource(source, cellWidth, cellHeight))
        return false;

    g_cellWidth = cellWidth;
    g_cellHeight = cellHeight;
    g_source = std::move(source);
    g_regular = addBitmapFont(atlas, cellHeight, "Native");
    g_shadow = addBitmapFont(atlas, cellHeight, "Native Shadow", Shadow);
    if (!g_regular || !g_shadow)
    {
        g_regular = nullptr;
        g_shadow = nullptr;
        MC_LOG_ERROR("[NativeFont] ImGui font atlas build failed");
        return false;
    }

    MC_LOG("[NativeFont] ready: dynamic bitmap loader, grid=%dx%d", cellWidth, cellHeight);
    return true;
}

ImFont* addChatFont(ImFontAtlas* atlas, bool bold, ImFont* fallback)
{
    if (!g_regular)
        return nullptr;
    ImFont* font = addBitmapFont(atlas, g_cellHeight, bold ? "Chat Bold" : "Chat",
                                 bold ? Chat | Bold : Chat);
    if (font && fallback && !fallback->Sources.empty())
    {
        // Keep the bundled TTF for characters outside the 16x16 bitmap.
        const auto* source = fallback->Sources[0];
        ImFontConfig merge{};
        merge.MergeMode = true;
        merge.FontDataOwnedByAtlas = false;
        merge.PixelSnapH = true;
        merge.ExtraSizeScale = 1.5f;
        atlas->AddFontFromMemoryTTF(source->FontData, source->FontDataSize,
                                    static_cast<float>(g_cellHeight), &merge);
    }
    return font;
}

ImFont* regular() { return g_regular; }
ImFont* shadow() { return g_shadow; }

} // namespace mc::nativefont
