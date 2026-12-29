#include "BlurHelper.hpp"

#include "BlurCapture.hpp"
#include "BlurDetail.hpp"
#include "BlurPasses.hpp"
#include "BlurRTWatch.hpp"
#include "BlurShaders.hpp"
#include "BlurTextures.hpp"
#include "BlurV4History.hpp"

#include <chrono>
#include <cmath>
#include <utility>

#include "GUI/Menu.hpp"
#include "Modules/ModuleManager.hpp"
#include "Modules/impl/Interface/Interface.hpp"
#include "Render/FramePacing.hpp"

namespace mc::blur {

namespace detail {

ID3D11Device* g_device = nullptr;
ID3D11DeviceContext* g_context = nullptr;
IDXGISwapChain* g_swapChain = nullptr;
float g_displayW = 0.0f;
float g_displayH = 0.0f;

} // namespace detail

namespace {

bool g_broken = false;       // SEH desactivo el pase para siempre
bool g_hasContent = false;   // gaussB tiene un blur valido del frame actual
bool g_fastRise = false;
bool g_suspended = false;
bool g_debugCompositeRaw = false; // F11: componer la captura RAW sin blur
MotionBlurMode g_mbMode = MotionBlurMode::Current;
unsigned int g_mbV4Frames = 6;
std::chrono::steady_clock::time_point g_mbLastFrame{};
bool g_mbEnabled = false;          // MotionBlur (arst-motion-blur) activo
float g_mbStrength = 0.75f;        // Factor de blur (0..0.99)
bool g_menuGlass = true;          // composite Glass del menu (off en modo Solstice)
bool g_fullRateRequested = false;

// Paneles acrilicos de los widgets registrados este frame (hilo de Present,
// mismo hilo que runPass: sin mutex). Se limpian en beginAcrylic().
struct AcrylicRect
{
    float x1, y1, x2, y2;
    float radius;
    float alpha;
};
std::vector<AcrylicRect> g_acrylic;

void passBody(ID3D11RenderTargetView* boundRtv, bool allowWrites, ID3D11RenderTargetView* display)
{
    if (!detail::g_context || !detail::g_swapChain)
        return;
    if (!textures::ensure())
        return;

    static ULONGLONG s_logNoSrc = 0;
    static bool s_logPassOk = false;

    // Reuse only the filtered HUD background from this refresh. The game,
    // widget geometry, text and glass composition still render every frame.
    static auto lastFilter = std::chrono::steady_clock::time_point{};
    static int lastMode = -1;
    const auto nowFilter = std::chrono::steady_clock::now();
    const int mode = mc::gui::blurMode();
    const bool menuOpen = mc::menu::visible() || mc::menu::animationAlpha() > 0.001f;
    const bool optimize = mc::pacing::optimizeHudBlur() && !menuOpen && !g_debugCompositeRaw;
    const bool fastRise = optimize && mode == 2;
    const bool reuse = mc::pacing::isExtraFrame() && g_hasContent && !menuOpen &&
                       (!g_mbEnabled || optimize) && fastRise == g_fastRise &&
                       !rtwatch::enabled() && !g_debugCompositeRaw && mode == lastMode &&
                       nowFilter - lastFilter < std::chrono::milliseconds(17);
    // Motion blur needs a new source even when no HUD filtering is needed.
    const bool captureFrame = !reuse || g_mbEnabled;
    if (!captureFrame && (g_acrylic.empty() || mode == 2 || !allowWrites))
        return;
    bool flip = false;
    ID3D11ShaderResourceView* src = captureFrame ? capture::find(boundRtv, &flip, allowWrites) : nullptr;
    if (captureFrame && !src)
    {
        detail::g_mbHasHistory = false;
        v4::reset();
        g_hasContent = false;
        BD_LOG_EVERY(s_logNoSrc, 2000,
                     "[Backdrop] No readable capture source (flip=%d) - dim fallback",
                     flip ? 1 : 0);
        return;
    }

    detail::g_context->OMSetRenderTargets(0, nullptr, nullptr);

    shaders::ensure();

    passes::StateBag bag;
    passes::save(bag);

    // ------------------------------------------------------------------
    // MotionBlur (arst-motion-blur): procesa el frame del juego a resolución
    // completa ANTES de que se dibuje cualquier widget o HUD de ImGui.
    // Solo afecta al juego: cuando el menú está abierto se pausa y resetea.
    // ------------------------------------------------------------------
    if (g_mbEnabled && allowWrites && !menuOpen && detail::g_mbPrev.rtv && detail::g_mbSwap.rtv)
    {
        UINT dispW = (UINT)detail::g_displayW;
        UINT dispH = (UINT)detail::g_displayH;
        float factor = std::clamp(g_mbStrength, 0.0f, 0.99f);
        const auto now = std::chrono::steady_clock::now();
        // An SRV directly referencing the backbuffer cannot be sampled while
        // it is also an output. Only the independent clone allows both writes.
        auto* mirror = optimize && src == capture::persistentSrv() ? display : nullptr;
        bool outputReady = false;
        if (g_mbMode == MotionBlurMode::V4)
        {
            if (g_mbLastFrame != std::chrono::steady_clock::time_point{} &&
                std::chrono::duration<float>(now - g_mbLastFrame).count() > 0.25f)
                v4::reset();
            if (v4::capture(src, g_mbV4Frames))
            {
                passes::motionBlur(src, detail::g_mbPrev.srv, mirror ? mirror : detail::g_mbSwap.rtv,
                    dispW, dispH, factor, static_cast<int>(g_mbMode),
                    v4::view(), v4::count(), v4::oldest());
                outputReady = true;
            }
        }
        else
        {
            if (detail::g_mbHasHistory && g_mbMode != MotionBlurMode::Current)
            {
                const float dt = std::chrono::duration<float>(now - g_mbLastFrame).count();
                if (dt <= 0.0f || dt > 0.25f)
                    detail::g_mbHasHistory = false;
                else
                    factor = std::pow(factor, dt * 60.0f);
            }
            if (!detail::g_mbHasHistory)
            {
                passes::copy(src, detail::g_mbPrev.rtv, dispW, dispH);
                detail::g_mbHasHistory = true;
            }
            else
            {
                passes::motionBlur(src, detail::g_mbPrev.srv, detail::g_mbSwap.rtv,
                                   dispW, dispH, factor, static_cast<int>(g_mbMode),
                                   nullptr, 0, 0, mirror);
                outputReady = true;
            }
        }
        g_mbLastFrame = now;
        if (outputReady)
        {
            // Keep the rendered texture as history without copying the whole
            // frame. V4 uses its own ring of original, unfiltered images.
            auto* output = detail::g_mbSwap.srv;
            if (g_mbMode != MotionBlurMode::V4)
                std::swap(detail::g_mbPrev, detail::g_mbSwap);
            if (!mirror && display)
                passes::copy(output, display, dispW, dispH);
            else if (!mirror)
            {
                ID3D11Texture2D* bb = nullptr;
                if (SUCCEEDED(detail::g_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb)))
                {
                    ID3D11RenderTargetView* bbRtv = nullptr;
                    if (SUCCEEDED(detail::g_device->CreateRenderTargetView(bb, nullptr, &bbRtv)) && bbRtv)
                    {
                        passes::copy(output, bbRtv, dispW, dispH);
                        bbRtv->Release();
                    }
                    bb->Release();
                }
            }
        }
    }
    else if (menuOpen || !allowWrites)
    {
        detail::g_mbHasHistory = false;
        v4::reset();
    }

    // Con el menu cerrado y sin modulos que quieran el backdrop, el ghost es
    // lo unico necesario: se salta la cadena (downscale + gauss + composite).
    float menuAnim = mc::menu::animationAlpha();
    bool needChain = menuAnim > 0.001f || g_fullRateRequested;
    if (!needChain)
    {
        auto modOn = [](const char* name) {
            mc::Module* m = mc::ModuleManager::get().find(name);
            return m && m->enabled();
        };
        needChain = modOn("HUD") || modOn("ArrayList") || modOn("Watermark") ||
                    modOn("PotionHUD") || modOn("NameTags");
    }
    // Widgets acrilicos registrados este frame (PlayerList, etc): necesitan la
    // cadena de blur aunque no haya modulos "de blur" ni el menu abierto.
    if (!needChain && !g_acrylic.empty())
        needChain = true;
    if (!needChain)
    {
        passes::restore(bag);
        detail::g_context->OMSetRenderTargets(0, nullptr, nullptr);
        capture::releaseSource(src);
        g_hasContent = false;
        return;
    }

    const bool riseMode = mode == 2;
    if (!reuse && fastRise && shaders::ok())
    {
        // Only the frosted backdrop is downsampled. The original kernel
        // reaches 12 * 3 screen pixels. Nine quarter-size texels match it.
        auto& half = detail::g_btHalf;
        auto& scratch = detail::g_btQuarter;
        auto& result = detail::g_btHudRise;
        passes::copy(src, half.rtv, half.w, half.h);
        passes::riseGauss(half.srv, scratch.rtv, scratch.w, scratch.h, 1.f, 0.f, 9.f, 1.f);
        passes::riseGauss(scratch.srv, result.rtv, result.w, result.h, 0.f, 1.f, 9.f, 1.f);
    }
    else if (!reuse && riseMode && shaders::ok())
    {
        // Rise filtra el frame a resolución completa con radius=12 y
        // compression=3. El kernel es separable y devuelve alpha opaco; la
        // transparencia se aplica después al componer cada superficie.
        const UINT dispW = (UINT)detail::g_displayW;
        const UINT dispH = (UINT)detail::g_displayH;
        passes::riseGauss(src, detail::g_btRiseA.rtv, dispW, dispH, 1.0f, 0.0f, 12.0f, 3.0f);
        passes::riseGauss(detail::g_btRiseA.srv, detail::g_btRiseB.rtv,
                          dispW, dispH, 0.0f, 1.0f, 12.0f, 3.0f);
    }
    else if (!reuse)
    {
        // Cadena progresiva de halving: la interpolación bilinear produce
        // un box 2x2 real por paso antes del gaussiano de bajo costo.
        passes::copy(src, detail::g_btHalf.rtv, detail::g_btHalf.w, detail::g_btHalf.h);
        passes::copy(detail::g_btHalf.srv, detail::g_btQuarter.rtv, detail::g_btQuarter.w,
                     detail::g_btQuarter.h);
        passes::copy(detail::g_btQuarter.srv, detail::g_btSmall.rtv, detail::g_btSmall.w,
                     detail::g_btSmall.h);

        if (shaders::ok())
        {
            passes::gauss(detail::g_btSmall.srv, detail::g_btGaussA.rtv, detail::g_btGaussA.w,
                          detail::g_btGaussA.h, 1.0f, 0.0f);
            passes::gauss(detail::g_btGaussA.srv, detail::g_btGaussB.rtv, detail::g_btGaussB.w,
                          detail::g_btGaussB.h, 0.0f, 1.0f);
            passes::gauss(detail::g_btGaussB.srv, detail::g_btGaussA.rtv, detail::g_btGaussA.w,
                          detail::g_btGaussA.h, 1.0f, 0.0f);
            passes::gauss(detail::g_btGaussA.srv, detail::g_btGaussB.rtv, detail::g_btGaussB.w,
                          detail::g_btGaussB.h, 0.0f, 1.0f);
        }
    }

    if (!reuse)
    {
        lastFilter = nowFilter;
        lastMode = mode;
        g_fastRise = fastRise;
    }
    if (shaders::ok())
    {
        // Composite Mica + Glass directo al backbuffer (puerto del legacy
        // ClickGUI::mainCompositePS): la escena escarchada REEMPLAZA la
        // pantalla — sin overlays ImGui, sin blending. RTV fresco del
        // backbuffer (el del juego puede ser null en Present).
        bool compMenu = (menuAnim > 0.001f) && g_menuGlass;
        bool compWidgets = !riseMode && !g_acrylic.empty();
        // Con una pantalla del juego abierta no se escribe NADA al
        // backbuffer: los composites Glass/Mica quedan suspendidos. Los
        // widgets acrilicos siguen mostrando blur en vivo porque dibujan
        // srv() en su propia draw list (la cadena sigue corriendo).
        if (allowWrites && (compMenu || compWidgets))
        {
            // F11: componer la RAW (contenido conocido-bueno) aisla el
            // composite de la cadena de blur.
            ID3D11ShaderResourceView* compSrc = g_debugCompositeRaw
                                                     ? capture::persistentSrv()
                                                     : (riseMode ? (g_fastRise ? detail::g_btHudRise.srv : detail::g_btRiseB.srv)
                                                                 : detail::g_btGaussB.srv);
            static bool s_logComp = false;
            if (!s_logComp)
            {
                s_logComp = true;
                MC_LOG("[Backdrop] Mica/Glass composite active (raw=%d, anim=%.2f, rects=%d)",
                       g_debugCompositeRaw ? 1 : 0, menuAnim, (int)g_acrylic.size());
            }
            if (compSrc)
            {
                ID3D11Texture2D* bb = nullptr;
                if (SUCCEEDED(detail::g_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D),
                                                              (void**)&bb)))
                {
                    ID3D11RenderTargetView* bbRtv = nullptr;
                    if (SUCCEEDED(detail::g_device->CreateRenderTargetView(bb, nullptr, &bbRtv)) &&
                        bbRtv)
                    {
                        if (compMenu)
                        {
                            //  1. BACKGROUND: blur CLARO a pantalla completa —
                            //     apenas un susurro de Mica, la escena nitida
                            //     manda.
                            passes::composite(compSrc, bbRtv,
                                              (UINT)detail::g_displayW, (UINT)detail::g_displayH,
                                              0.13f, 0.13f, 0.15f, 0.07f * menuAnim);

                            //  2. GUI: Glass Fluent redondeado — el vidrio del
                            //     menu con borde SDF, refraccion y luz de borde.
                            //     Emite alpha dentro del rounded-rect, asi las
                            //     esquinas quedan exactas (sin frost cuadrado).
                            ImVec2 wMin, wMax;
                            mc::menu::windowRect(wMin, wMax);
                            if (wMax.x > wMin.x && wMax.y > wMin.y)
                            {
                                passes::compositeGlass(compSrc, bbRtv,
                                                       (UINT)detail::g_displayW,
                                                       (UINT)detail::g_displayH,
                                                       wMin.x, wMin.y, wMax.x, wMax.y,
                                                       mc::menu::glassRadius(),
                                                       1.0f,     // softness (feather px)
                                                       9.0f,     // refraccion px en el borde
                                                       2.4f,     // aberracion cromatica px
                                                       0.09f, 0.11f, 0.15f, 0.42f,
                                                       0.93f * menuAnim);
                            }
                        }

                        //  3. Widgets acrilicos (HUD): mismo shader Glass, uno
                        //     por panel registrado. Tambien con el menu cerrado
                        //     durante el gameplay — asi un panel sobre un
                        //     objeto muestra frost real y no un glow.
                        for (const AcrylicRect& r : g_acrylic)
                        {
                            passes::compositeGlass(compSrc, bbRtv,
                                                   (UINT)detail::g_displayW,
                                                   (UINT)detail::g_displayH,
                                                   r.x1, r.y1, r.x2, r.y2,
                                                   r.radius,
                                                   1.0f,     // softness
                                                   9.0f,     // refraccion px
                                                   2.4f,     // croma px
                                                   0.10f, 0.12f, 0.16f, 0.42f,
                                                   r.alpha);
                        }

                        bbRtv->Release();
                    }
                    bb->Release();
                }
            }
        }
    }

    passes::restore(bag);

    detail::g_context->OMSetRenderTargets(0, nullptr, nullptr);

    capture::releaseSource(src);

    g_hasContent = true;

    if (!s_logPassOk)
    {
        s_logPassOk = true;
        MC_LOG("[Backdrop] pipeline ok (%s)", shaders::ok() ? "gaussian" : "box chain");
    }
}

} // namespace

void init(ID3D11Device* device, ID3D11DeviceContext* context, IDXGISwapChain* swapChain)
{
    detail::g_device = device;
    detail::g_context = context;
    detail::g_swapChain = swapChain;
}

void setDisplaySize(float w, float h)
{
    detail::g_displayW = w;
    detail::g_displayH = h;
}

void onResize()
{
    g_hasContent = false;
    v4::release();
    textures::release();
    capture::release();
    rtwatch::clearRing();
}

void shutdown()
{
    v4::release();
    textures::release();
    shaders::release();
    capture::release();
    rtwatch::release();
    g_hasContent = false;
}

void runPass(ID3D11RenderTargetView* boundRtv, bool allowBackbufferWrites, ID3D11RenderTargetView* display)
{
    if (g_broken)
        return;
    __try
    {
        passBody(boundRtv, allowBackbufferWrites, display);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        g_broken = true;
        // Sin remanentes: la SEH desactiva el pase — bajar el flag hace que
        // el menu muestre el dim y no el ultimo blur congelado.
        g_hasContent = false;
        detail::g_context->OMSetRenderTargets(0, nullptr, nullptr);
        MC_LOG_ERROR("[Backdrop] Excepcion durante el pase de blur - blur desactivado");
    }
}

void drawStartMenuBackground(ID3D11RenderTargetView* target, float timeSeconds)
{
    if (!target || !detail::g_context || detail::g_displayW <= 0.0f ||
        detail::g_displayH <= 0.0f || !shaders::ensure())
        return;

    passes::StateBag state;
    passes::save(state);
    passes::startMenuBackground(target,
        static_cast<UINT>(detail::g_displayW),
        static_cast<UINT>(detail::g_displayH), timeSeconds);
    passes::restore(state);
}

bool wanted()
{
    if (g_suspended)
        return false;
    if (mc::menu::visible())
        return true;

    // MotionBlur: acumulación EMA necesita el pase cada frame.
    if (g_mbEnabled)
        return true;

    // Widgets acrilicos registrados este frame (PlayerList, etc) o widgets que
    // solicitan el backdrop blur directamente (TargetHUD, Custom Chat, etc).
    if (!g_acrylic.empty() || g_fullRateRequested)
        return true;

    // Modulos con panel acrilico: blur en vivo durante el juego (throttled).
    auto modOn = [](const char* name) {
        mc::Module* m = mc::ModuleManager::get().find(name);
        return m && m->enabled();
    };
    if (modOn("HUD") || modOn("ArrayList") || modOn("Watermark") || modOn("PotionHUD"))
        return true;

    // NameTags (usa el blur para el fondo de los tags).
    return modOn("NameTags") || modOn("TargetHUD");
}

bool hasAcrylic()
{
    return !g_acrylic.empty();
}

void requestFullRate()
{
    g_fullRateRequested = true;
}

bool fullRateRequested()
{
    return g_fullRateRequested;
}

void setMenuGlass(bool on)
{
    g_menuGlass = on;
}

bool ready()
{
    return !g_suspended && textures::ensure();
}

void* srv()
{
    if (!g_hasContent)
        return nullptr;
    if (mc::gui::blurMode() == 2 && shaders::ok() && detail::g_btRiseB.srv)
        return g_fastRise ? detail::g_btHudRise.srv : detail::g_btRiseB.srv;
    if (shaders::ok() && detail::g_btGaussB.srv)
        return (void*)detail::g_btGaussB.srv;
    return (void*)detail::g_btSmall.srv;
}

void* captureSrv()
{
    if (!g_hasContent)
        return nullptr;
    return (void*)capture::persistentSrv();
}

void setMotionBlurFrames(unsigned int frames)
{
    g_mbV4Frames = std::clamp(frames, 1u, 30u);
}

void setMotionBlurMode(MotionBlurMode mode)
{
    if (g_mbMode != mode)
    {
        g_mbMode = mode;
        resetMotionBlur();
    }
}

void setMotionBlurEnabled(bool on)
{
    if (g_mbEnabled == on)
        return;
    g_mbEnabled = on;
    if (!on)
        resetMotionBlur();
    MC_LOG("[Backdrop] MotionBlur %s", on ? "ON" : "OFF");
}

bool motionBlurEnabled()
{
    return g_mbEnabled && !g_suspended;
}

void setMotionBlurStrength(float strength)
{
    g_mbStrength = strength;
}

float motionBlurStrength()
{
    return g_mbStrength;
}

void resetMotionBlur()
{
    detail::g_mbHasHistory = false;
    v4::release();
    g_mbLastFrame = {};
}

void identifyGameBbRTV(ID3D11RenderTargetView* rtv)
{
    rtwatch::identifyGameBbRTV(rtv);
}

void setRecording(bool on)
{
    rtwatch::setRecording(on);
}

void armProxy(bool on)
{
    rtwatch::armProxy(on);
}

void clearRing()
{
    rtwatch::clearRing();
}

void* takeProxyFrame()
{
    if (g_mbEnabled && !mc::menu::visible())
        return nullptr;
    return (void*)rtwatch::proxyFrameSrv();
}

void setDebugCompositeRaw(bool on)
{
    static bool s_last = false;
    g_debugCompositeRaw = on;
    if (on != s_last)
    {
        s_last = on;
        MC_LOG("[Backdrop] Debug composite raw %s", on ? "ON (F11)" : "off");
    }
}

void beginAcrylic()
{
    const bool suspend = pacing::skipGameplayBlur() && !rtwatch::enabled() && !g_debugCompositeRaw;
    if (suspend && !g_suspended)
    {
        // Discard history once. Do not blend a pre-menu frame on resume.
        g_hasContent = false;
        resetMotionBlur();
    }
    g_suspended = suspend;
    g_acrylic.clear();
    g_fullRateRequested = false;
}

void addAcrylicRect(float x1, float y1, float x2, float y2, float radius, float alpha)
{
    if (alpha <= 0.01f || x2 <= x1 || y2 <= y1)
        return;
    if (g_acrylic.size() >= 24)
        return;
    AcrylicRect r;
    r.x1 = x1;
    r.y1 = y1;
    r.x2 = x2;
    r.y2 = y2;
    r.radius = radius;
    r.alpha = alpha;
    g_acrylic.push_back(r);
}

} // namespace mc::blur
