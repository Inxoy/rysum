#include "VrXr.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <vector>

#if defined(_WIN32) && defined(RYSUM_HAS_OPENXR)
 #ifndef NOMINMAX
  #define NOMINMAX
 #endif
 #ifndef WIN32_LEAN_AND_MEAN
  #define WIN32_LEAN_AND_MEAN
 #endif
 #include <windows.h>
 #include <unknwn.h>
 #define XR_USE_PLATFORM_WIN32
 #define XR_USE_GRAPHICS_API_OPENGL
 #include <openxr/openxr.h>
 #include <openxr/openxr_platform.h>
 #define RYSUM_XR 1
#else
 #define RYSUM_XR 0
#endif

namespace rysum::vr
{
#if RYSUM_XR

bool available() { return true; }

namespace
{
constexpr int64_t kSrgb8Alpha8 = 0x8C43, kRgba8 = 0x8058, kSrgb8 = 0x8C41;

std::string resultName (XrInstance inst, XrResult r)
{
    char buf[XR_MAX_RESULT_STRING_SIZE] {};
    if (inst != XR_NULL_HANDLE && xrResultToString (inst, r, buf) == XR_SUCCESS) return buf;
    return "XrResult " + std::to_string ((int) r);
}

Pose toPose (const XrPosef& p)
{
    return { p.position.x, p.position.y, p.position.z, p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w };
}

/** the runtime Windows would start: its description file (empty = none set) */
std::string activeRuntimeFile()
{
    char buf[1024] {};
    if (const auto n = GetEnvironmentVariableA ("XR_RUNTIME_JSON", buf, (DWORD) sizeof (buf)); n > 0 && n < sizeof (buf)) return buf;
    DWORD size = (DWORD) sizeof (buf);
    if (RegGetValueA (HKEY_LOCAL_MACHINE, "SOFTWARE\\Khronos\\OpenXR\\1", "ActiveRuntime", RRF_RT_REG_SZ, nullptr, buf, &size) == ERROR_SUCCESS) return buf;
    return {};
}

XrPosef fromPose (const Pose& p)
{
    XrPosef o {};
    o.position = { p.px, p.py, p.pz };
    o.orientation = { p.qx, p.qy, p.qz, p.qw };
    return o;
}
} // namespace

struct Session::Impl
{
    XrInstance instance = XR_NULL_HANDLE;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    XrSession session = XR_NULL_HANDLE;
    XrSpace space = XR_NULL_HANDLE, viewSpace = XR_NULL_HANDLE;
    XrSwapchain sc[2] { XR_NULL_HANDLE, XR_NULL_HANDLE };
    std::vector<XrSwapchainImageOpenGLKHR> images[2];
    XrViewConfigurationView cfg[2] { { XR_TYPE_VIEW_CONFIGURATION_VIEW }, { XR_TYPE_VIEW_CONFIGURATION_VIEW } };
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    XrFrameState frame { XR_TYPE_FRAME_STATE };
    int64_t format = 0;
    bool floor = false, frameOpen = false, localFloorExt = false, focus3Ext = false;
    bool touchProExt = false, touchPlusExt = false, refreshExt = false;     // (Meta Quest: Touch Pro, Touch Plus, its refresh rate)
    // the controllers
    XrActionSet actions = XR_NULL_HANDLE;
    XrAction aMove = XR_NULL_HANDLE, aTurn = XR_NULL_HANDLE, aTrigger = XR_NULL_HANDLE, aSqueeze = XR_NULL_HANDLE, aAim = XR_NULL_HANDLE;
    XrAction aRun = XR_NULL_HANDLE, aCalm = XR_NULL_HANDLE, aHaptic = XR_NULL_HANDLE;
    XrAction aButton[Pad::numButtons] {};
    XrPath hands[2] { XR_NULL_PATH, XR_NULL_PATH };
    XrSpace aimSpace[2] { XR_NULL_HANDLE, XR_NULL_HANDLE };
    Pad pad;
    bool calmWas = false;
    FILE* file = nullptr;
    uint64_t serial = 0;
};

Session::Session() : impl (std::make_unique<Impl>()) {}
Session::~Session() { end(); }

void Session::log (const std::string& s)
{
    if (impl->file == nullptr) return;
    const auto t = std::time (nullptr);
    char stamp[32] {};
    std::strftime (stamp, sizeof (stamp), "%H:%M:%S", std::localtime (&t));
    std::fprintf (impl->file, "%s  %s\n", stamp, s.c_str());
    std::fflush (impl->file);
}

std::string Session::state() const
{
    switch (impl->state)
    {
        case XR_SESSION_STATE_IDLE: return "idle";
        case XR_SESSION_STATE_READY: return "ready";
        case XR_SESSION_STATE_SYNCHRONIZED: return "synchronized";
        case XR_SESSION_STATE_VISIBLE: return "visible";
        case XR_SESSION_STATE_FOCUSED: return "focused";
        case XR_SESSION_STATE_STOPPING: return "stopping";
        case XR_SESSION_STATE_LOSS_PENDING: return "lost";
        case XR_SESSION_STATE_EXITING: return "exiting";
        default: return "unknown";
    }
}

bool Session::prepare (std::string& why, const std::string& logPath)
{
    end();
    auto& m = *impl;
    if (! logPath.empty()) m.file = std::fopen (logPath.c_str(), "w");
    log ("Rysum VR: OpenXR " + std::to_string (XR_VERSION_MAJOR (XR_CURRENT_API_VERSION)) + "."
         + std::to_string (XR_VERSION_MINOR (XR_CURRENT_API_VERSION)) + "." + std::to_string (XR_VERSION_PATCH (XR_CURRENT_API_VERSION)) + " loader");
    auto fail = [&] (const std::string& w)
    {
        why = w;
        log ("FAILED: " + w);
        end();
        return false;
    };

    // ---- the instance: OpenGL must be there
    uint32_t n = 0;
    XrResult r = xrEnumerateInstanceExtensionProperties (nullptr, 0, &n, nullptr);
    if (XR_FAILED (r))
        return fail ("No OpenXR runtime found (" + resultName (XR_NULL_HANDLE, r) + "). Start Meta Quest Link, SteamVR or VIVE Hub and make it the OpenXR runtime.");
    std::vector<XrExtensionProperties> ext (n, { XR_TYPE_EXTENSION_PROPERTIES });
    xrEnumerateInstanceExtensionProperties (nullptr, n, &n, ext.data());
    bool gl = false, localFloor = false, focus3 = false, touchPro = false, touchPlus = false, refresh = false;
    std::string list;
    for (const auto& e : ext)
    {
        list += std::string (" ") + e.extensionName;
        if (std::string (e.extensionName) == XR_KHR_OPENGL_ENABLE_EXTENSION_NAME) gl = true;
        if (std::string (e.extensionName) == XR_EXT_LOCAL_FLOOR_EXTENSION_NAME) localFloor = true;
        if (std::string (e.extensionName) == "XR_HTC_vive_focus3_controller_interaction") focus3 = true;
        if (std::string (e.extensionName) == "XR_FB_touch_controller_pro") touchPro = true;
        if (std::string (e.extensionName) == "XR_META_touch_controller_plus") touchPlus = true;
        if (std::string (e.extensionName) == "XR_FB_display_refresh_rate") refresh = true;
    }
    log ("extensions:" + list);
    const auto runtimeFile = activeRuntimeFile();
    log ("active runtime: " + (runtimeFile.empty() ? std::string ("(not set)") : runtimeFile));
    if (! gl)
    {
        // (Meta's simulator makes itself the runtime of the whole computer and draws no OpenGL)
        if (runtimeFile.find ("Simulator") != std::string::npos || runtimeFile.find ("simulator") != std::string::npos)
            return fail ("Meta XR Simulator is set as the OpenXR runtime, not a headset. Make your headset's program the OpenXR runtime.");
        return fail ("The OpenXR runtime cannot draw with OpenGL (no XR_KHR_opengl_enable).");
    }
    std::vector<const char*> want { XR_KHR_OPENGL_ENABLE_EXTENSION_NAME };
    if (localFloor) want.push_back (XR_EXT_LOCAL_FLOOR_EXTENSION_NAME);
    if (focus3) want.push_back ("XR_HTC_vive_focus3_controller_interaction");
    if (touchPro) want.push_back ("XR_FB_touch_controller_pro");
    if (touchPlus) want.push_back ("XR_META_touch_controller_plus");
    if (refresh) want.push_back ("XR_FB_display_refresh_rate");
    m.touchProExt = touchPro; m.touchPlusExt = touchPlus; m.refreshExt = refresh;
    m.localFloorExt = localFloor;
    m.focus3Ext = focus3;
    XrInstanceCreateInfo ici { XR_TYPE_INSTANCE_CREATE_INFO };
    std::snprintf (ici.applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, "%s", "Rysum");
    ici.applicationInfo.applicationVersion = 1;
    std::snprintf (ici.applicationInfo.engineName, XR_MAX_ENGINE_NAME_SIZE, "%s", "Rysum 3D Saal");
    ici.applicationInfo.apiVersion = XR_API_VERSION_1_0;
    ici.enabledExtensionCount = (uint32_t) want.size();
    ici.enabledExtensionNames = want.data();
    r = xrCreateInstance (&ici, &m.instance);
    if (XR_FAILED (r)) return fail ("OpenXR would not start (" + resultName (XR_NULL_HANDLE, r) + ").");
    XrInstanceProperties ip { XR_TYPE_INSTANCE_PROPERTIES };
    if (XR_SUCCEEDED (xrGetInstanceProperties (m.instance, &ip)))
    {
        runtimeName = std::string (ip.runtimeName) + " " + std::to_string (XR_VERSION_MAJOR (ip.runtimeVersion)) + "."
                      + std::to_string (XR_VERSION_MINOR (ip.runtimeVersion)) + "." + std::to_string (XR_VERSION_PATCH (ip.runtimeVersion));
        log ("runtime: " + runtimeName);
    }

    // ---- the headset
    XrSystemGetInfo sgi { XR_TYPE_SYSTEM_GET_INFO };
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    r = xrGetSystem (m.instance, &sgi, &m.system);
    if (XR_FAILED (r)) return fail ("No headset found (" + resultName (m.instance, r) + "). Is it connected and streaming?");
    XrSystemProperties sp { XR_TYPE_SYSTEM_PROPERTIES };
    if (XR_SUCCEEDED (xrGetSystemProperties (m.instance, m.system, &sp)))
        log (std::string ("headset: ") + sp.systemName + ", up to " + std::to_string (sp.graphicsProperties.maxSwapchainImageWidth) + " x "
             + std::to_string (sp.graphicsProperties.maxSwapchainImageHeight));
    n = 2;
    r = xrEnumerateViewConfigurationViews (m.instance, m.system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, m.cfg);
    if (XR_FAILED (r) || n != 2) return fail ("The headset has no stereo view (" + resultName (m.instance, r) + ").");
    log ("recommended per eye: " + std::to_string (m.cfg[0].recommendedImageRectWidth) + " x " + std::to_string (m.cfg[0].recommendedImageRectHeight)
         + ", at most " + std::to_string (m.cfg[0].maxImageRectWidth) + " x " + std::to_string (m.cfg[0].maxImageRectHeight));

    instanceMade = true;
    return true;
}

bool Session::open (std::string& why)
{
    auto& m = *impl;
    auto fail = [&] (const std::string& w)
    {
        why = w;
        log ("FAILED: " + w);
        end();
        return false;
    };
    if (m.instance == XR_NULL_HANDLE) return fail ("OpenXR was not prepared.");
    XrResult r = XR_SUCCESS;
    uint32_t n = 0;
    // ---- the session, on this thread's OpenGL context
    PFN_xrGetOpenGLGraphicsRequirementsKHR req = nullptr;
    xrGetInstanceProcAddr (m.instance, "xrGetOpenGLGraphicsRequirementsKHR", (PFN_xrVoidFunction*) &req);
    if (req == nullptr) return fail ("The runtime does not give its OpenGL requirements.");
    XrGraphicsRequirementsOpenGLKHR gr { XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_KHR };
    req (m.instance, m.system, &gr);
    log ("OpenGL wanted: " + std::to_string (XR_VERSION_MAJOR (gr.minApiVersionSupported)) + "." + std::to_string (XR_VERSION_MINOR (gr.minApiVersionSupported))
         + " .. " + std::to_string (XR_VERSION_MAJOR (gr.maxApiVersionSupported)) + "." + std::to_string (XR_VERSION_MINOR (gr.maxApiVersionSupported)));
    XrGraphicsBindingOpenGLWin32KHR bind { XR_TYPE_GRAPHICS_BINDING_OPENGL_WIN32_KHR };
    bind.hDC = wglGetCurrentDC();
    bind.hGLRC = wglGetCurrentContext();
    if (bind.hDC == nullptr || bind.hGLRC == nullptr) return fail ("No OpenGL context on this thread.");
    XrSessionCreateInfo sci { XR_TYPE_SESSION_CREATE_INFO };
    sci.next = &bind;
    sci.systemId = m.system;
    r = xrCreateSession (m.instance, &sci, &m.session);
    if (XR_FAILED (r)) return fail ("The VR session would not start (" + resultName (m.instance, r) + ").");
    session = 1;

    // ---- the space: the floor if there is one
    n = 0;
    xrEnumerateReferenceSpaces (m.session, 0, &n, nullptr);
    std::vector<XrReferenceSpaceType> spaces (n);
    xrEnumerateReferenceSpaces (m.session, n, &n, spaces.data());
    auto has = [&] (XrReferenceSpaceType t) { for (auto s : spaces) if (s == t) return true; return false; };
    XrReferenceSpaceCreateInfo rci { XR_TYPE_REFERENCE_SPACE_CREATE_INFO };
    rci.poseInReferenceSpace.orientation.w = 1.0f;
    std::string spaceName;
    if (m.localFloorExt && has (XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR_EXT)) { rci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL_FLOOR_EXT; m.floor = true; spaceName = "local floor"; }
    else if (has (XR_REFERENCE_SPACE_TYPE_STAGE)) { rci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE; m.floor = true; spaceName = "stage"; }
    else { rci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL; m.floor = false; spaceName = "local"; }
    r = xrCreateReferenceSpace (m.session, &rci, &m.space);
    if (XR_FAILED (r)) return fail ("No space to stand in (" + resultName (m.instance, r) + ").");
    log ("space: " + spaceName);
    rci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW;
    xrCreateReferenceSpace (m.session, &rci, &m.viewSpace);

    // ---- the picture's format: sRGB, so the picture's own tones arrive as they are on the screen
    n = 0;
    xrEnumerateSwapchainFormats (m.session, 0, &n, nullptr);
    std::vector<int64_t> formats (n);
    xrEnumerateSwapchainFormats (m.session, n, &n, formats.data());
    std::string fl;
    for (auto f : formats) { char b[16]; std::snprintf (b, sizeof (b), " 0x%llx", (unsigned long long) f); fl += b; }
    log ("formats:" + fl);
    for (int64_t pref : { kSrgb8Alpha8, kSrgb8, kRgba8 })
    {
        for (auto f : formats) if (f == pref) { m.format = f; break; }
        if (m.format != 0) break;
    }
    if (m.format == 0 && ! formats.empty()) m.format = formats[0];
    if (m.format == 0) return fail ("The runtime offers no picture format.");
    isSrgb = m.format == kSrgb8Alpha8 || m.format == kSrgb8;
    log (std::string ("format: ") + (isSrgb ? "sRGB" : "linear (the picture may look pale)"));
    makeActions();
    readRefreshRate();
    return true;
}

void Session::end()
{
    auto& m = *impl;
    if (m.frameOpen && m.session != XR_NULL_HANDLE)
    {
        XrFrameEndInfo fe { XR_TYPE_FRAME_END_INFO };
        fe.displayTime = m.frame.predictedDisplayTime;
        fe.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        xrEndFrame (m.session, &fe);
    }
    m.frameOpen = false;
    for (auto& s : m.sc) { if (s != XR_NULL_HANDLE) xrDestroySwapchain (s); s = XR_NULL_HANDLE; }
    for (auto& s : m.aimSpace) { if (s != XR_NULL_HANDLE) xrDestroySpace (s); s = XR_NULL_HANDLE; }
    if (m.actions != XR_NULL_HANDLE) xrDestroyActionSet (m.actions);       // (its actions go with it)
    m.actions = XR_NULL_HANDLE;
    m.aMove = m.aTurn = m.aTrigger = m.aSqueeze = m.aAim = m.aRun = m.aCalm = m.aHaptic = XR_NULL_HANDLE;
    for (auto& b : m.aButton) b = XR_NULL_HANDLE;
    m.pad = {};
    m.calmWas = false;
    for (auto& im : m.images) im.clear();
    if (m.viewSpace != XR_NULL_HANDLE) xrDestroySpace (m.viewSpace);
    if (m.space != XR_NULL_HANDLE) xrDestroySpace (m.space);
    m.viewSpace = m.space = XR_NULL_HANDLE;
    if (m.session != XR_NULL_HANDLE)
    {
        if (began) xrEndSession (m.session);
        xrDestroySession (m.session);
        log ("session ended");
    }
    m.session = XR_NULL_HANDLE;
    if (m.instance != XR_NULL_HANDLE) xrDestroyInstance (m.instance);
    m.instance = XR_NULL_HANDLE;
    instanceMade = false;
    m.system = XR_NULL_SYSTEM_ID;
    m.state = XR_SESSION_STATE_UNKNOWN;
    m.format = 0;
    if (m.file != nullptr) std::fclose (m.file);
    m.file = nullptr;
    session = 0;
    began = false;
    swW[0] = swW[1] = swH[0] = swH[1] = 0;
    const std::lock_guard<std::mutex> l (lock);
    last = {};
}

bool Session::poll()
{
    auto& m = *impl;
    if (m.session == XR_NULL_HANDLE) return false;
    XrEventDataBuffer ev { XR_TYPE_EVENT_DATA_BUFFER };
    while (xrPollEvent (m.instance, &ev) == XR_SUCCESS)
    {
        if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) { log ("the runtime is going away"); return false; }
        if (ev.type == XR_TYPE_EVENT_DATA_DISPLAY_REFRESH_RATE_CHANGED_FB) readRefreshRate();
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
        {
            const auto& sc = *reinterpret_cast<const XrEventDataSessionStateChanged*> (&ev);
            m.state = sc.state;
            log ("state: " + state());
            if (sc.state == XR_SESSION_STATE_READY)
            {
                XrSessionBeginInfo bi { XR_TYPE_SESSION_BEGIN_INFO };
                bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                const auto r = xrBeginSession (m.session, &bi);
                began = XR_SUCCEEDED (r);
                if (! began) log ("xrBeginSession: " + resultName (m.instance, r));
            }
            else if (sc.state == XR_SESSION_STATE_STOPPING)
            {
                xrEndSession (m.session);
                began = false;
            }
            else if (sc.state == XR_SESSION_STATE_EXITING || sc.state == XR_SESSION_STATE_LOSS_PENDING)
                return false;
        }
        ev = { XR_TYPE_EVENT_DATA_BUFFER };
    }
    return true;
}

bool Session::wait (Frame& f)
{
    auto& m = *impl;
    f = {};
    if (! began) return false;
    XrFrameWaitInfo wi { XR_TYPE_FRAME_WAIT_INFO };
    m.frame = { XR_TYPE_FRAME_STATE };
    XrResult r = xrWaitFrame (m.session, &wi, &m.frame);
    if (XR_FAILED (r)) { log ("xrWaitFrame: " + resultName (m.instance, r)); return false; }
    XrFrameBeginInfo bi { XR_TYPE_FRAME_BEGIN_INFO };
    r = xrBeginFrame (m.session, &bi);
    if (XR_FAILED (r)) { log ("xrBeginFrame: " + resultName (m.instance, r)); return false; }
    m.frameOpen = true;

    XrViewLocateInfo li { XR_TYPE_VIEW_LOCATE_INFO };
    li.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    li.displayTime = m.frame.predictedDisplayTime;
    li.space = m.space;
    XrViewState vs { XR_TYPE_VIEW_STATE };
    XrView views[2] { { XR_TYPE_VIEW }, { XR_TYPE_VIEW } };
    uint32_t n = 0;
    r = xrLocateViews (m.session, &li, &vs, 2, &n, views);
    Located loc;
    loc.floor = m.floor;
    if (XR_SUCCEEDED (r) && n == 2 && (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) != 0)
    {
        loc.valid = true;
        for (int e = 0; e < 2; ++e)
        {
            loc.eye[e].pose = toPose (views[e].pose);
            loc.eye[e].fov = { std::tan (views[e].fov.angleLeft), std::tan (views[e].fov.angleRight),
                               std::tan (views[e].fov.angleDown), std::tan (views[e].fov.angleUp) };
        }
        XrSpaceLocation sl { XR_TYPE_SPACE_LOCATION };
        if (XR_SUCCEEDED (xrLocateSpace (m.viewSpace, m.space, m.frame.predictedDisplayTime, &sl))
            && (sl.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0)
            loc.head = toPose (sl.pose);
        else
        {
            loc.head = loc.eye[0].pose;
            loc.head.px = 0.5f * (loc.eye[0].pose.px + loc.eye[1].pose.px);
            loc.head.py = 0.5f * (loc.eye[0].pose.py + loc.eye[1].pose.py);
            loc.head.pz = 0.5f * (loc.eye[0].pose.pz + loc.eye[1].pose.pz);
        }
        loc.serial = ++m.serial;
        readActions (loc);

        // the swapchains, once the views are known: each exactly its eye's own view, at the pixel density the runtime
        // recommends. (Handing over a wider, even view and saying so is allowed, but not every runtime goes by what it
        // is told: with a Quest's lopsided eyes the two pictures then lie some eight degrees apart.) The Saal is drawn
        // in the even view around it, so that one is what must not get too large
        if (m.sc[0] == XR_NULL_HANDLE)
        {
            const auto& fv = loc.eye[0].fov;
            pxPerTan = (float) m.cfg[0].recommendedImageRectWidth / std::fmax (0.1f, fv.r - fv.l);
            float th = 0.0f, tv = 0.0f;
            for (const auto& e : loc.eye)
            {
                th = std::fmax (th, std::fmax (-e.fov.l, e.fov.r));
                tv = std::fmax (tv, std::fmax (-e.fov.d, e.fov.u));
            }
            const float maxW = (float) std::min ((int) m.cfg[0].maxImageRectWidth, 2600), maxH = (float) std::min ((int) m.cfg[0].maxImageRectHeight, 2600);
            pxPerTan = std::fmin (pxPerTan, std::fmin (maxW / (2.0f * th), maxH / (2.0f * tv)));
            for (int e = 0; e < 2; ++e)
            {
                const auto& own = loc.eye[e].fov;
                swW[e] = std::max (64, (int) std::lround ((own.r - own.l) * pxPerTan));
                swH[e] = std::max (64, (int) std::lround ((own.u - own.d) * pxPerTan));
            }
            for (int e = 0; e < 2; ++e)
            {
                XrSwapchainCreateInfo ci { XR_TYPE_SWAPCHAIN_CREATE_INFO };
                ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
                ci.format = m.format;
                ci.sampleCount = 1;
                ci.width = (uint32_t) swW[e];
                ci.height = (uint32_t) swH[e];
                ci.faceCount = 1;
                ci.arraySize = 1;
                ci.mipCount = 1;
                r = xrCreateSwapchain (m.session, &ci, &m.sc[e]);
                if (XR_FAILED (r)) { log ("xrCreateSwapchain: " + resultName (m.instance, r)); m.sc[e] = XR_NULL_HANDLE; break; }
                uint32_t k = 0;
                xrEnumerateSwapchainImages (m.sc[e], 0, &k, nullptr);
                m.images[e].assign (k, { XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_KHR });
                xrEnumerateSwapchainImages (m.sc[e], k, &k, (XrSwapchainImageBaseHeader*) m.images[e].data());
            }
            for (int e = 0; e < 2; ++e)
            {
                const auto& own = loc.eye[e].fov;
                log ((e == 0 ? "left eye: " : "right eye: ") + std::to_string (swW[e]) + " x " + std::to_string (swH[e]) + ", sees (tangents) "
                     + std::to_string (own.l) + " .. " + std::to_string (own.r) + ", " + std::to_string (own.d) + " .. " + std::to_string (own.u)
                     + ", stands at " + std::to_string (loc.eye[e].pose.px) + " " + std::to_string (loc.eye[e].pose.py) + " " + std::to_string (loc.eye[e].pose.pz));
            }
        }
    }
    {
        const std::lock_guard<std::mutex> l (lock);
        if (loc.valid) last = loc;
        f.views = last;
    }
    f.render = m.frame.shouldRender == XR_TRUE && loc.valid && m.sc[0] != XR_NULL_HANDLE && m.sc[1] != XR_NULL_HANDLE;
    return true;
}

unsigned Session::acquire (int eye, int& w, int& h)
{
    auto& m = *impl;
    w = h = 0;
    if (eye < 0 || eye > 1 || m.sc[eye] == XR_NULL_HANDLE) return 0;
    uint32_t idx = 0;
    XrSwapchainImageAcquireInfo ai { XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO };
    if (XR_FAILED (xrAcquireSwapchainImage (m.sc[eye], &ai, &idx))) return 0;
    XrSwapchainImageWaitInfo wi { XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO };
    wi.timeout = XR_INFINITE_DURATION;
    if (XR_FAILED (xrWaitSwapchainImage (m.sc[eye], &wi))) return 0;
    w = swW[eye]; h = swH[eye];
    return m.images[eye][idx].image;
}

void Session::release (int eye)
{
    auto& m = *impl;
    if (eye < 0 || eye > 1 || m.sc[eye] == XR_NULL_HANDLE) return;
    XrSwapchainImageReleaseInfo ri { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
    xrReleaseSwapchainImage (m.sc[eye], &ri);
}

void Session::endFrame (const View* used)
{
    auto& m = *impl;
    if (! m.frameOpen) return;
    XrCompositionLayerProjectionView pv[2] { { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW }, { XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW } };
    XrCompositionLayerProjection layer { XR_TYPE_COMPOSITION_LAYER_PROJECTION };
    const XrCompositionLayerBaseHeader* layers[1] { reinterpret_cast<const XrCompositionLayerBaseHeader*> (&layer) };
    XrFrameEndInfo fe { XR_TYPE_FRAME_END_INFO };
    fe.displayTime = m.frame.predictedDisplayTime;
    fe.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    if (used != nullptr)
    {
        for (int e = 0; e < 2; ++e)
        {
            pv[e].pose = fromPose (used[e].pose);
            pv[e].fov.angleLeft = std::atan (used[e].fov.l);
            pv[e].fov.angleRight = std::atan (used[e].fov.r);
            pv[e].fov.angleUp = std::atan (used[e].fov.u);
            pv[e].fov.angleDown = std::atan (used[e].fov.d);
            pv[e].subImage.swapchain = m.sc[e];
            pv[e].subImage.imageRect = { { 0, 0 }, { swW[e], swH[e] } };
            pv[e].subImage.imageArrayIndex = 0;
        }
        layer.space = m.space;
        layer.viewCount = 2;
        layer.views = pv;
        fe.layerCount = 1;
        fe.layers = layers;
    }
    const auto r = xrEndFrame (m.session, &fe);
    if (XR_FAILED (r)) log ("xrEndFrame: " + resultName (m.instance, r));
    m.frameOpen = false;
}

// ---------------------------------------------------------------------------
// the controllers: one set of actions, suggested for the controllers OpenXR names (the runtime maps others)
// ---------------------------------------------------------------------------
void Session::makeActions()
{
    auto& m = *impl;
    auto path = [&] (const char* s) { XrPath p = XR_NULL_PATH; xrStringToPath (m.instance, s, &p); return p; };
    XrActionSetCreateInfo si { XR_TYPE_ACTION_SET_CREATE_INFO };
    std::snprintf (si.actionSetName, XR_MAX_ACTION_SET_NAME_SIZE, "%s", "saal");
    std::snprintf (si.localizedActionSetName, XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE, "%s", "3D Saal");
    if (XR_FAILED (xrCreateActionSet (m.instance, &si, &m.actions))) { log ("no controllers: the action set was refused"); return; }
    m.hands[0] = path ("/user/hand/left");
    m.hands[1] = path ("/user/hand/right");
    auto make = [&] (XrAction& a, const char* name, const char* shown, XrActionType type, bool perHand)
    {
        XrActionCreateInfo ci { XR_TYPE_ACTION_CREATE_INFO };
        std::snprintf (ci.actionName, XR_MAX_ACTION_NAME_SIZE, "%s", name);
        std::snprintf (ci.localizedActionName, XR_MAX_LOCALIZED_ACTION_NAME_SIZE, "%s", shown);
        ci.actionType = type;
        ci.countSubactionPaths = perHand ? 2u : 0u;
        ci.subactionPaths = perHand ? m.hands : nullptr;
        const auto r = xrCreateAction (m.actions, &ci, &a);
        if (XR_FAILED (r)) log (std::string ("action ") + name + ": " + resultName (m.instance, r));
    };
    make (m.aMove, "walk", "Walk", XR_ACTION_TYPE_VECTOR2F_INPUT, false);
    make (m.aTurn, "turn", "Turn", XR_ACTION_TYPE_VECTOR2F_INPUT, false);
    make (m.aTrigger, "knock", "Knock", XR_ACTION_TYPE_FLOAT_INPUT, true);
    make (m.aSqueeze, "grab", "Grab", XR_ACTION_TYPE_FLOAT_INPUT, true);
    make (m.aAim, "point", "Point", XR_ACTION_TYPE_POSE_INPUT, true);
    make (m.aRun, "run", "Run", XR_ACTION_TYPE_BOOLEAN_INPUT, false);
    make (m.aButton[Pad::a], "shock", "Shockwave (hold: stronger)", XR_ACTION_TYPE_BOOLEAN_INPUT, false);
    make (m.aButton[Pad::b], "figure", "Choreography (hold: choose)", XR_ACTION_TYPE_BOOLEAN_INPUT, false);
    make (m.aButton[Pad::x], "whirl", "Whirlwind (hold: formations)", XR_ACTION_TYPE_BOOLEAN_INPUT, false);
    make (m.aButton[Pad::y], "undo", "Undo (hold: view)", XR_ACTION_TYPE_BOOLEAN_INPUT, false);
    make (m.aHaptic, "feel", "Vibration", XR_ACTION_TYPE_VIBRATION_OUTPUT, true);
    make (m.aCalm, "calm", "All effects off", XR_ACTION_TYPE_BOOLEAN_INPUT, false);

    // the bindings, per kind of controller (one that is refused does not stop the others)
    struct B { XrAction a; const char* p; };
    auto suggest = [&] (const char* profile, std::initializer_list<B> list)
    {
        std::vector<XrActionSuggestedBinding> b;
        for (const auto& x : list)
            if (x.a != XR_NULL_HANDLE) b.push_back ({ x.a, path (x.p) });
        const auto inputs = b.size();
        if (m.aHaptic != XR_NULL_HANDLE)
            for (const char* p : { "/user/hand/left/output/haptic", "/user/hand/right/output/haptic" }) b.push_back ({ m.aHaptic, path (p) });
        XrInteractionProfileSuggestedBinding sb { XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING };
        sb.interactionProfile = path (profile);
        sb.countSuggestedBindings = (uint32_t) b.size();
        sb.suggestedBindings = b.data();
        auto r = xrSuggestInteractionProfileBindings (m.instance, &sb);
        if (XR_FAILED (r))
        {
            // (a runtime that refuses the trembling must not cost the buttons)
            sb.countSuggestedBindings = (uint32_t) inputs;
            r = xrSuggestInteractionProfileBindings (m.instance, &sb);
        }
        log (std::string ("controllers ") + profile + ": " + (XR_SUCCEEDED (r) ? "ok" : resultName (m.instance, r)));
    };
    // (VIVE Focus 3 / Focus Vision, Meta Touch and their kind: sticks, A B X Y)
    auto sticks = [&] (const char* profile, const char* squeeze)
    {
        const std::string sl = std::string ("/user/hand/left/input/squeeze/") + squeeze, sr = std::string ("/user/hand/right/input/squeeze/") + squeeze;
        suggest (profile, { { m.aMove, "/user/hand/left/input/thumbstick" }, { m.aTurn, "/user/hand/right/input/thumbstick" },
                            { m.aTrigger, "/user/hand/left/input/trigger/value" }, { m.aTrigger, "/user/hand/right/input/trigger/value" },
                            { m.aSqueeze, sl.c_str() }, { m.aSqueeze, sr.c_str() },
                            { m.aAim, "/user/hand/left/input/aim/pose" }, { m.aAim, "/user/hand/right/input/aim/pose" },
                            { m.aRun, "/user/hand/left/input/thumbstick/click" },
                            { m.aButton[Pad::a], "/user/hand/right/input/a/click" }, { m.aButton[Pad::b], "/user/hand/right/input/b/click" },
                            { m.aButton[Pad::x], "/user/hand/left/input/x/click" }, { m.aButton[Pad::y], "/user/hand/left/input/y/click" },
                            { m.aCalm, "/user/hand/right/input/thumbstick/click" } });
    };
    if (m.focus3Ext) sticks ("/interaction_profiles/htc/vive_focus3_controller", "click");
    // (Meta Quest Pro's and Quest 3's controllers: the same sticks and buttons as Touch)
    if (m.touchProExt) sticks ("/interaction_profiles/facebook/touch_controller_pro", "value");
    if (m.touchPlusExt) sticks ("/interaction_profiles/meta/touch_controller_plus", "value");
    sticks ("/interaction_profiles/oculus/touch_controller", "value");
    suggest ("/interaction_profiles/valve/index_controller",
             { { m.aMove, "/user/hand/left/input/thumbstick" }, { m.aTurn, "/user/hand/right/input/thumbstick" },
               { m.aTrigger, "/user/hand/left/input/trigger/value" }, { m.aTrigger, "/user/hand/right/input/trigger/value" },
               { m.aSqueeze, "/user/hand/left/input/squeeze/value" }, { m.aSqueeze, "/user/hand/right/input/squeeze/value" },
               { m.aAim, "/user/hand/left/input/aim/pose" }, { m.aAim, "/user/hand/right/input/aim/pose" },
               { m.aRun, "/user/hand/left/input/thumbstick/click" },
               { m.aButton[Pad::a], "/user/hand/right/input/a/click" }, { m.aButton[Pad::b], "/user/hand/right/input/b/click" },
               { m.aButton[Pad::x], "/user/hand/left/input/a/click" }, { m.aButton[Pad::y], "/user/hand/left/input/b/click" },
               { m.aCalm, "/user/hand/right/input/thumbstick/click" } });
    suggest ("/interaction_profiles/htc/vive_controller",
             { { m.aMove, "/user/hand/left/input/trackpad" }, { m.aTurn, "/user/hand/right/input/trackpad" },
               { m.aTrigger, "/user/hand/left/input/trigger/value" }, { m.aTrigger, "/user/hand/right/input/trigger/value" },
               { m.aSqueeze, "/user/hand/left/input/squeeze/click" }, { m.aSqueeze, "/user/hand/right/input/squeeze/click" },
               { m.aAim, "/user/hand/left/input/aim/pose" }, { m.aAim, "/user/hand/right/input/aim/pose" },
               { m.aRun, "/user/hand/left/input/trackpad/click" }, { m.aButton[Pad::x], "/user/hand/left/input/menu/click" },
               { m.aButton[Pad::b], "/user/hand/right/input/menu/click" }, { m.aCalm, "/user/hand/right/input/trackpad/click" } });
    suggest ("/interaction_profiles/khr/simple_controller",
             { { m.aTrigger, "/user/hand/left/input/select/click" }, { m.aTrigger, "/user/hand/right/input/select/click" },
               { m.aAim, "/user/hand/left/input/aim/pose" }, { m.aAim, "/user/hand/right/input/aim/pose" },
               { m.aButton[Pad::x], "/user/hand/left/input/menu/click" }, { m.aButton[Pad::b], "/user/hand/right/input/menu/click" } });

    XrSessionActionSetsAttachInfo ai { XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO };
    ai.countActionSets = 1;
    ai.actionSets = &m.actions;
    if (XR_FAILED (xrAttachSessionActionSets (m.session, &ai))) { log ("no controllers: the actions could not be attached"); return; }
    for (int h = 0; h < 2; ++h)
    {
        XrActionSpaceCreateInfo ci { XR_TYPE_ACTION_SPACE_CREATE_INFO };
        ci.action = m.aAim;
        ci.subactionPath = m.hands[h];
        ci.poseInActionSpace.orientation.w = 1.0f;
        xrCreateActionSpace (m.session, &ci, &m.aimSpace[h]);
    }
}

void Session::readRefreshRate()
{
    auto& m = *impl;
    if (! m.refreshExt || m.session == XR_NULL_HANDLE) return;
    PFN_xrGetDisplayRefreshRateFB get = nullptr;
    xrGetInstanceProcAddr (m.instance, "xrGetDisplayRefreshRateFB", (PFN_xrVoidFunction*) &get);
    float r = 0.0f;
    if (get != nullptr && XR_SUCCEEDED (get (m.session, &r)) && r > 0.0f)
    {
        hz = r;
        log ("refresh rate: " + std::to_string ((int) std::lround (r)) + " Hz");
    }
}

void Session::pulse (int hand, float strength, float seconds)
{
    if (hand < 0 || hand > 1) return;
    const std::lock_guard<std::mutex> l (lock);
    if (strength < pulseAmp[hand]) return;
    pulseAmp[hand] = strength > 1.0f ? 1.0f : strength;
    pulseSec[hand] = seconds;
}

void Session::readActions (Located& loc)
{
    auto& m = *impl;
    loc.pad = m.pad;
    if (m.actions == XR_NULL_HANDLE || m.state != XR_SESSION_STATE_FOCUSED) return;
    XrActiveActionSet active { m.actions, XR_NULL_PATH };
    XrActionsSyncInfo sync { XR_TYPE_ACTIONS_SYNC_INFO };
    sync.countActiveActionSets = 1;
    sync.activeActionSets = &active;
    if (XR_FAILED (xrSyncActions (m.session, &sync))) return;
    auto info = [] (XrAction a, XrPath sub) { XrActionStateGetInfo g { XR_TYPE_ACTION_STATE_GET_INFO }; g.action = a; g.subactionPath = sub; return g; };
    auto vec = [&] (XrAction a, float& x, float& y)
    {
        x = y = 0.0f;
        if (a == XR_NULL_HANDLE) return;
        XrActionStateVector2f st { XR_TYPE_ACTION_STATE_VECTOR2F };
        const auto g = info (a, XR_NULL_PATH);
        if (XR_SUCCEEDED (xrGetActionStateVector2f (m.session, &g, &st)) && st.isActive) { x = st.currentState.x; y = st.currentState.y; }
    };
    auto value = [&] (XrAction a, XrPath sub)
    {
        if (a == XR_NULL_HANDLE) return 0.0f;
        XrActionStateFloat st { XR_TYPE_ACTION_STATE_FLOAT };
        const auto g = info (a, sub);
        return XR_SUCCEEDED (xrGetActionStateFloat (m.session, &g, &st)) && st.isActive ? st.currentState : 0.0f;
    };
    auto held = [&] (XrAction a)
    {
        if (a == XR_NULL_HANDLE) return false;
        XrActionStateBoolean st { XR_TYPE_ACTION_STATE_BOOLEAN };
        const auto g = info (a, XR_NULL_PATH);
        return XR_SUCCEEDED (xrGetActionStateBoolean (m.session, &g, &st)) && st.isActive && st.currentState == XR_TRUE;
    };
    auto& pd = m.pad;
    vec (m.aMove, pd.moveX, pd.moveY);
    vec (m.aTurn, pd.turnX, pd.turnY);
    pd.run = held (m.aRun);
    for (int i = 0; i < Pad::numButtons; ++i)
    {
        const bool now = held (m.aButton[i]);
        if (now && ! pd.isDown (i)) ++pd.downs[i];
        else if (! now && pd.isDown (i)) ++pd.ups[i];
    }
    const bool calm = held (m.aCalm);
    if (calm && ! m.calmWas) ++pd.calmPresses;
    m.calmWas = calm;
    loc.pad = pd;
    for (int h = 0; h < 2; ++h)
    {
        float amp, sec;
        {
            const std::lock_guard<std::mutex> l (lock);
            amp = pulseAmp[h]; sec = pulseSec[h];
            pulseAmp[h] = 0.0f;
        }
        if (amp <= 0.0f || m.aHaptic == XR_NULL_HANDLE) continue;
        XrHapticVibration vib { XR_TYPE_HAPTIC_VIBRATION };
        vib.amplitude = amp;
        vib.duration = (XrDuration) (sec * 1.0e9f);
        vib.frequency = XR_FREQUENCY_UNSPECIFIED;
        XrHapticActionInfo hi { XR_TYPE_HAPTIC_ACTION_INFO };
        hi.action = m.aHaptic;
        hi.subactionPath = m.hands[h];
        xrApplyHapticFeedback (m.session, &hi, (const XrHapticBaseHeader*) &vib);
    }
    for (int h = 0; h < 2; ++h)
    {
        auto& hd = loc.hand[h];
        hd.trigger = value (m.aTrigger, m.hands[h]);
        hd.squeeze = value (m.aSqueeze, m.hands[h]);
        if (m.aimSpace[h] == XR_NULL_HANDLE) continue;
        XrSpaceLocation sl { XR_TYPE_SPACE_LOCATION };
        if (XR_SUCCEEDED (xrLocateSpace (m.aimSpace[h], m.space, m.frame.predictedDisplayTime, &sl))
            && (sl.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) != 0 && (sl.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0)
        {
            hd.active = true;
            hd.aim = toPose (sl.pose);
        }
    }
}

Located Session::latest() const
{
    const std::lock_guard<std::mutex> l (lock);
    return last;
}

#else // ---- without OpenXR

bool available() { return false; }
struct Session::Impl {};
Session::Session() : impl (std::make_unique<Impl>()) {}
Session::~Session() = default;
void Session::log (const std::string&) {}
std::string Session::state() const { return "none"; }
bool Session::prepare (std::string& why, const std::string&) { why = "This build has no VR (OpenXR)."; return false; }
bool Session::open (std::string& why) { why = "This build has no VR (OpenXR)."; return false; }
void Session::end() {}
bool Session::poll() { return false; }
bool Session::wait (Frame& f) { f = {}; return false; }
unsigned Session::acquire (int, int& w, int& h) { w = h = 0; return 0; }
void Session::release (int) {}
void Session::endFrame (const View*) {}
Located Session::latest() const { return {}; }
void Session::makeActions() {}
void Session::readRefreshRate() {}
void Session::readActions (Located&) {}
void Session::pulse (int, float, float) {}

#endif
} // namespace rysum::vr
