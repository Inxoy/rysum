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
    bool floor = false, frameOpen = false, localFloorExt = false;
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
        return fail ("No OpenXR runtime found (" + resultName (XR_NULL_HANDLE, r) + "). Start SteamVR or VIVE Hub and make it the OpenXR runtime.");
    std::vector<XrExtensionProperties> ext (n, { XR_TYPE_EXTENSION_PROPERTIES });
    xrEnumerateInstanceExtensionProperties (nullptr, n, &n, ext.data());
    bool gl = false, localFloor = false;
    std::string list;
    for (const auto& e : ext)
    {
        list += std::string (" ") + e.extensionName;
        if (std::string (e.extensionName) == XR_KHR_OPENGL_ENABLE_EXTENSION_NAME) gl = true;
        if (std::string (e.extensionName) == XR_EXT_LOCAL_FLOOR_EXTENSION_NAME) localFloor = true;
    }
    log ("extensions:" + list);
    if (! gl) return fail ("The OpenXR runtime cannot draw with OpenGL (no XR_KHR_opengl_enable).");
    std::vector<const char*> want { XR_KHR_OPENGL_ENABLE_EXTENSION_NAME };
    if (localFloor) want.push_back (XR_EXT_LOCAL_FLOOR_EXTENSION_NAME);
    m.localFloorExt = localFloor;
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
    swW = swH = 0;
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

        // the swapchains, once the views are known: big enough for the symmetric view around each eye's
        // own (the Saal is drawn so, with square pixels), at the pixel density the runtime recommends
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
            const int maxW = (int) m.cfg[0].maxImageRectWidth, maxH = (int) m.cfg[0].maxImageRectHeight;
            float s = 1.0f;
            const float wantW = 2.0f * th * pxPerTan, wantH = 2.0f * tv * pxPerTan;
            s = std::fmin (s, std::fmin ((float) std::min (maxW, 2400) / wantW, (float) std::min (maxH, 2400) / wantH));
            pxPerTan *= s;
            swW = std::max (64, (int) std::lround (wantW * s));
            swH = std::max (64, (int) std::lround (wantH * s));
            for (int e = 0; e < 2; ++e)
            {
                XrSwapchainCreateInfo ci { XR_TYPE_SWAPCHAIN_CREATE_INFO };
                ci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT | XR_SWAPCHAIN_USAGE_SAMPLED_BIT;
                ci.format = m.format;
                ci.sampleCount = 1;
                ci.width = (uint32_t) swW;
                ci.height = (uint32_t) swH;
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
            log ("pictures: " + std::to_string (swW) + " x " + std::to_string (swH) + " per eye (view tangents "
                 + std::to_string (th) + " x " + std::to_string (tv) + ")");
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
    w = swW; h = swH;
    return m.images[eye][idx].image;
}

void Session::release (int eye)
{
    auto& m = *impl;
    if (eye < 0 || eye > 1 || m.sc[eye] == XR_NULL_HANDLE) return;
    XrSwapchainImageReleaseInfo ri { XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO };
    xrReleaseSwapchainImage (m.sc[eye], &ri);
}

void Session::endFrame (const View* used, const int* rectW, const int* rectH)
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
            pv[e].subImage.imageRect = { { 0, 0 }, { rectW[e], rectH[e] } };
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
void Session::endFrame (const View*, const int*, const int*) {}
Located Session::latest() const { return {}; }

#endif
} // namespace rysum::vr
