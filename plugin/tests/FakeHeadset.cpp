// A pretended headset for the tests: a small OpenXR runtime (a DLL the loader starts when XR_RUNTIME_JSON names its
// description), with a Quest 3's lopsided eyes. Rysum's whole way to a headset runs through it - session,
// swapchains, frames - and it keeps the pictures it is handed.
//
//   RYSUM_FAKE_XR_DIR    folder for the pictures: eye<0|1>_<n>.ppm (as handed over) and frames.txt, one line per kept
//                        eye: n, eye, rect (x y w h), swapchain (w h), the fov told and the eye's own (tangents l r d u),
//                        the pose told (position, quaternion)
//   RYSUM_FAKE_XR_EVERY  keep every n-th frame (60)
//   RYSUM_FAKE_XR_SWING  the head turning to and fro, this many degrees to either side, in two seconds
//   RYSUM_FAKE_XR_IPD    how far apart the eyes stand (mm; 64). 0: both must see exactly the same where both look
//   RYSUM_FAKE_XR_SIZE   the recommended picture (width; the height follows; 1000)

#include <windows.h>
#include <GL/gl.h>
#include <unknwn.h>
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_OPENGL
#include <openxr/openxr.h>
#include <openxr/openxr_loader_negotiation.h>
#include <openxr/openxr_platform.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <vector>

namespace
{
struct Chain { std::vector<GLuint> tex; int w = 0, h = 0, next = 0, held = -1, last = -1; int64_t format = 0; };
std::map<uint64_t, Chain> chains;
uint64_t ids = 100;
std::deque<XrSessionState> events;
long long frames = 0, kept = 0;
double nextAt = 0.0;
bool running = false;
std::map<uint64_t, int> spaces;          // 0 = the room, 1 = the head, 2 = a hand

std::string env (const char* n, const char* def) { const char* v = std::getenv (n); return v != nullptr ? v : def; }
template <typename H> H handle() { return (H) (uintptr_t) ++ids; }
uint64_t num (const void* h) { return (uint64_t) (uintptr_t) h; }

// a Quest 3's eyes, about: far out, less far in; further down than up (degrees)
constexpr float kOut = 54.0f, kIn = 40.0f, kUp = 44.0f, kDown = 50.0f, kDeg = 0.017453292f;
XrFovf fovOf (int e) { return { (e == 0 ? -kOut : -kIn) * kDeg, (e == 0 ? kIn : kOut) * kDeg, kUp * kDeg, -kDown * kDeg }; }
XrPosef headPose()
{
    const float swing = (float) std::atof (env ("RYSUM_FAKE_XR_SWING", "0").c_str());
    const float a = 0.5f * kDeg * swing * std::sin ((float) frames * 0.0436f);
    XrPosef p {};
    p.orientation = { 0.0f, std::sin (a), 0.0f, std::cos (a) };
    p.position = { 0.1f, 1.65f, -0.2f };
    return p;
}
XrPosef eyePose (int e)
{
    auto p = headPose();
    const float y = 2.0f * std::asin (p.orientation.y), off = (e == 0 ? -0.5f : 0.5f) * 0.001f * (float) std::atof (env ("RYSUM_FAKE_XR_IPD", "64").c_str());
    p.position.x += off * std::cos (y);
    p.position.z -= off * std::sin (y);
    return p;
}

double nowMs()
{
    LARGE_INTEGER f, c;
    QueryPerformanceFrequency (&f); QueryPerformanceCounter (&c);
    return 1000.0 * (double) c.QuadPart / (double) f.QuadPart;
}

#define FN(ret, name) XRAPI_ATTR ret XRAPI_CALL name

FN (XrResult, enumExt) (const char*, uint32_t cap, uint32_t* n, XrExtensionProperties* out)
{
    *n = 1;
    if (cap >= 1 && out != nullptr) { std::strcpy (out[0].extensionName, XR_KHR_OPENGL_ENABLE_EXTENSION_NAME); out[0].extensionVersion = 10; }
    return XR_SUCCESS;
}
FN (XrResult, createInstance) (const XrInstanceCreateInfo*, XrInstance* i) { *i = handle<XrInstance>(); return XR_SUCCESS; }
FN (XrResult, destroyInstance) (XrInstance) { return XR_SUCCESS; }
FN (XrResult, instanceProps) (XrInstance, XrInstanceProperties* p)
{
    p->runtimeVersion = XR_MAKE_VERSION (1, 0, 0);
    std::strcpy (p->runtimeName, "Rysum's pretended headset");
    return XR_SUCCESS;
}
FN (XrResult, resultToString) (XrInstance, XrResult r, char* b) { std::snprintf (b, XR_MAX_RESULT_STRING_SIZE, "XrResult %d", (int) r); return XR_SUCCESS; }
FN (XrResult, pollEvent) (XrInstance, XrEventDataBuffer* b)
{
    if (events.empty()) return XR_EVENT_UNAVAILABLE;
    auto* s = reinterpret_cast<XrEventDataSessionStateChanged*> (b);
    s->type = XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED; s->next = nullptr; s->state = events.front(); s->time = 1;
    events.pop_front();
    return XR_SUCCESS;
}
FN (XrResult, getSystem) (XrInstance, const XrSystemGetInfo*, XrSystemId* s) { *s = 1; return XR_SUCCESS; }
FN (XrResult, systemProps) (XrInstance, XrSystemId, XrSystemProperties* p)
{
    std::strcpy (p->systemName, "Pretended Quest 3");
    p->graphicsProperties = { 8192, 8192, 16 };
    return XR_SUCCESS;
}
FN (XrResult, viewConfigViews) (XrInstance, XrSystemId, XrViewConfigurationType, uint32_t cap, uint32_t* n, XrViewConfigurationView* v)
{
    *n = 2;
    const auto f = fovOf (0);
    const uint32_t w = (uint32_t) std::atoi (env ("RYSUM_FAKE_XR_SIZE", "1000").c_str());
    const uint32_t h = (uint32_t) std::lround ((float) w * (std::tan (f.angleUp) - std::tan (f.angleDown)) / (std::tan (f.angleRight) - std::tan (f.angleLeft)));
    for (uint32_t i = 0; i < 2 && i < cap; ++i)
    {
        v[i].recommendedImageRectWidth = w; v[i].recommendedImageRectHeight = h;
        v[i].maxImageRectWidth = v[i].maxImageRectHeight = 8192;
        v[i].recommendedSwapchainSampleCount = 1; v[i].maxSwapchainSampleCount = 4;
    }
    return XR_SUCCESS;
}
FN (XrResult, glReq) (XrInstance, XrSystemId, XrGraphicsRequirementsOpenGLKHR* r)
{
    r->minApiVersionSupported = XR_MAKE_VERSION (3, 2, 0); r->maxApiVersionSupported = XR_MAKE_VERSION (4, 6, 0);
    return XR_SUCCESS;
}
FN (XrResult, createSession) (XrInstance, const XrSessionCreateInfo*, XrSession* s)
{
    *s = handle<XrSession>();
    events = { XR_SESSION_STATE_IDLE, XR_SESSION_STATE_READY };
    frames = kept = 0;
    return XR_SUCCESS;
}
FN (XrResult, destroySession) (XrSession) { events.clear(); running = false; return XR_SUCCESS; }
FN (XrResult, beginSession) (XrSession, const XrSessionBeginInfo*)
{
    running = true;
    events.push_back (XR_SESSION_STATE_SYNCHRONIZED); events.push_back (XR_SESSION_STATE_VISIBLE); events.push_back (XR_SESSION_STATE_FOCUSED);
    return XR_SUCCESS;
}
FN (XrResult, endSession) (XrSession) { running = false; return XR_SUCCESS; }
FN (XrResult, refSpaces) (XrSession, uint32_t cap, uint32_t* n, XrReferenceSpaceType* t)
{
    *n = 3;
    if (cap >= 3) { t[0] = XR_REFERENCE_SPACE_TYPE_VIEW; t[1] = XR_REFERENCE_SPACE_TYPE_LOCAL; t[2] = XR_REFERENCE_SPACE_TYPE_STAGE; }
    return XR_SUCCESS;
}
FN (XrResult, createRefSpace) (XrSession, const XrReferenceSpaceCreateInfo* i, XrSpace* s)
{
    *s = handle<XrSpace>();
    spaces[num (*s)] = i->referenceSpaceType == XR_REFERENCE_SPACE_TYPE_VIEW ? 1 : 0;
    return XR_SUCCESS;
}
FN (XrResult, createActionSpace) (XrSession, const XrActionSpaceCreateInfo*, XrSpace* s) { *s = handle<XrSpace>(); spaces[num (*s)] = 2; return XR_SUCCESS; }
FN (XrResult, destroySpace) (XrSpace s) { spaces.erase (num (s)); return XR_SUCCESS; }
FN (XrResult, formats) (XrSession, uint32_t cap, uint32_t* n, int64_t* f)
{
    *n = 2;
    if (cap >= 2) { f[0] = 0x8C43; f[1] = 0x8058; }
    return XR_SUCCESS;
}
FN (XrResult, createSwapchain) (XrSession, const XrSwapchainCreateInfo* i, XrSwapchain* s)
{
    *s = handle<XrSwapchain>();
    Chain c;
    c.w = (int) i->width; c.h = (int) i->height; c.format = i->format;
    c.tex.resize (3);
    GLint was = 0;
    glGetIntegerv (GL_TEXTURE_BINDING_2D, &was);
    glGenTextures (3, c.tex.data());
    for (auto t : c.tex)
    {
        glBindTexture (GL_TEXTURE_2D, t);
        glTexImage2D (GL_TEXTURE_2D, 0, (GLint) i->format, c.w, c.h, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
        glTexParameteri (GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    }
    glBindTexture (GL_TEXTURE_2D, (GLuint) was);
    chains[num (*s)] = c;
    return XR_SUCCESS;
}
FN (XrResult, destroySwapchain) (XrSwapchain s)
{
    auto& c = chains[num (s)];
    glDeleteTextures ((GLsizei) c.tex.size(), c.tex.data());
    chains.erase (num (s));
    return XR_SUCCESS;
}
FN (XrResult, chainImages) (XrSwapchain s, uint32_t cap, uint32_t* n, XrSwapchainImageBaseHeader* out)
{
    auto& c = chains[num (s)];
    *n = (uint32_t) c.tex.size();
    auto* o = reinterpret_cast<XrSwapchainImageOpenGLKHR*> (out);
    for (uint32_t i = 0; i < cap && i < *n; ++i) o[i].image = c.tex[i];
    return XR_SUCCESS;
}
FN (XrResult, acquire) (XrSwapchain s, const XrSwapchainImageAcquireInfo*, uint32_t* i)
{
    auto& c = chains[num (s)];
    if (c.held >= 0) return XR_ERROR_CALL_ORDER_INVALID;
    c.held = c.next; c.next = (c.next + 1) % (int) c.tex.size();
    *i = (uint32_t) c.held;
    return XR_SUCCESS;
}
FN (XrResult, waitImage) (XrSwapchain, const XrSwapchainImageWaitInfo*) { return XR_SUCCESS; }
FN (XrResult, releaseImage) (XrSwapchain s, const XrSwapchainImageReleaseInfo*)
{
    auto& c = chains[num (s)];
    if (c.held < 0) return XR_ERROR_CALL_ORDER_INVALID;
    c.last = c.held; c.held = -1;
    return XR_SUCCESS;
}
FN (XrResult, waitFrame) (XrSession, const XrFrameWaitInfo*, XrFrameState* f)
{
    const double step = 1000.0 / 72.0, t = nowMs();
    if (nextAt > t) Sleep ((DWORD) (nextAt - t));
    nextAt = (nextAt > t ? nextAt : t) + step;
    f->predictedDisplayTime = (XrTime) (nowMs() * 1.0e6) + 20000000;
    f->predictedDisplayPeriod = (XrDuration) (step * 1.0e6);
    f->shouldRender = XR_TRUE;
    return XR_SUCCESS;
}
FN (XrResult, beginFrame) (XrSession, const XrFrameBeginInfo*) { return XR_SUCCESS; }
FN (XrResult, locateViews) (XrSession, const XrViewLocateInfo*, XrViewState* st, uint32_t cap, uint32_t* n, XrView* v)
{
    *n = 2;
    st->viewStateFlags = XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT | XR_VIEW_STATE_ORIENTATION_TRACKED_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT;
    for (uint32_t e = 0; e < 2 && e < cap; ++e) { v[e].pose = eyePose ((int) e); v[e].fov = fovOf ((int) e); }
    return XR_SUCCESS;
}
FN (XrResult, locateSpace) (XrSpace s, XrSpace, XrTime, XrSpaceLocation* l)
{
    l->locationFlags = 0;
    if (spaces[num (s)] == 1)
    {
        l->pose = headPose();
        l->locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT | XR_SPACE_LOCATION_POSITION_VALID_BIT;
    }
    return XR_SUCCESS;
}
FN (XrResult, endFrame) (XrSession, const XrFrameEndInfo* f)
{
    ++frames;
    const auto dir = env ("RYSUM_FAKE_XR_DIR", "");
    const int every = std::atoi (env ("RYSUM_FAKE_XR_EVERY", "60").c_str());
    if (dir.empty() || f->layerCount == 0 || frames % (every > 0 ? every : 60) != 0) return XR_SUCCESS;
    const auto* layer = reinterpret_cast<const XrCompositionLayerProjection*> (f->layers[0]);
    FILE* log = std::fopen ((dir + "/frames.txt").c_str(), "a");
    for (int e = 0; e < 2; ++e)
    {
        const auto& v = layer->views[e];
        auto& c = chains[num (v.subImage.swapchain)];
        if (c.last < 0) continue;
        std::vector<unsigned char> px ((size_t) (c.w * c.h * 4));
        GLint was = 0;
        glGetIntegerv (GL_TEXTURE_BINDING_2D, &was);
        glPixelStorei (GL_PACK_ALIGNMENT, 1);
        glBindTexture (GL_TEXTURE_2D, c.tex[(size_t) c.last]);
        glGetTexImage (GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE, px.data());
        glBindTexture (GL_TEXTURE_2D, (GLuint) was);
        if (FILE* o = std::fopen ((dir + "/eye" + std::to_string (e) + "_" + std::to_string (kept) + ".ppm").c_str(), "wb"))
        {
            // (OpenGL's rows run upwards, the file's down)
            std::fprintf (o, "P6\n%d %d\n255\n", c.w, c.h);
            std::vector<unsigned char> row ((size_t) c.w * 3);
            for (int y = c.h - 1; y >= 0; --y)
            {
                for (int x = 0; x < c.w; ++x)
                    for (int k = 0; k < 3; ++k) row[(size_t) (3 * x + k)] = px[(size_t) (4 * (y * c.w + x) + k)];
                std::fwrite (row.data(), 1, row.size(), o);
            }
            std::fclose (o);
        }
        const auto& r = v.subImage.imageRect;
        const auto own = fovOf (e);
        if (log != nullptr)
            std::fprintf (log, "%lld %d  %d %d %d %d  %d %d  %.5f %.5f %.5f %.5f  %.5f %.5f %.5f %.5f  %.5f %.5f %.5f  %.5f %.5f %.5f %.5f\n",
                          kept, e, r.offset.x, r.offset.y, r.extent.width, r.extent.height, c.w, c.h,
                          std::tan (v.fov.angleLeft), std::tan (v.fov.angleRight), std::tan (v.fov.angleDown), std::tan (v.fov.angleUp),
                          std::tan (own.angleLeft), std::tan (own.angleRight), std::tan (own.angleDown), std::tan (own.angleUp),
                          v.pose.position.x, v.pose.position.y, v.pose.position.z,
                          v.pose.orientation.x, v.pose.orientation.y, v.pose.orientation.z, v.pose.orientation.w);
    }
    if (log != nullptr) std::fclose (log);
    ++kept;
    return XR_SUCCESS;
}
// the controllers: there, but nobody touches them - except as RYSUM_FAKE_XR_PRESS says: "name:from:to;..." holds the
// button of the action with that name from one frame to another. Their trembling is counted (haptics.txt)
std::map<XrAction, std::string> actionNames;
std::map<XrPath, std::string> pathNames;
bool pressed (XrAction a)
{
    const std::string script = env ("RYSUM_FAKE_XR_PRESS", ""), name = actionNames[a] + ":";
    for (size_t at = script.find (name); at != std::string::npos; at = script.find (name, at + 1))
    {
        long long from = 0, to = 0;
        if ((at == 0 || script[at - 1] == ';') && std::sscanf (script.c_str() + at + name.size(), "%lld:%lld", &from, &to) == 2 && frames >= from && frames < to) return true;
    }
    return false;
}
/** a Touch controller has these inputs and no others: a wrong name costs every button (as with a real runtime) */
bool touchHas (const std::string& p)
{
    static const char* const both[] { "/input/squeeze/value", "/input/trigger/value", "/input/thumbstick", "/input/thumbstick/click", "/input/aim/pose", "/input/grip/pose", "/output/haptic" };
    for (const char* h : { "/user/hand/left", "/user/hand/right" })
        for (const char* b : both) if (p == std::string (h) + b) return true;
    return p == "/user/hand/left/input/x/click" || p == "/user/hand/left/input/y/click" || p == "/user/hand/left/input/menu/click"
           || p == "/user/hand/right/input/a/click" || p == "/user/hand/right/input/b/click";
}
FN (XrResult, stringToPath) (XrInstance, const char* s, XrPath* p) { *p = 1 + (XrPath) std::hash<std::string>() (s); pathNames[*p] = s; return XR_SUCCESS; }
FN (XrResult, createActionSet) (XrInstance, const XrActionSetCreateInfo*, XrActionSet* s) { *s = handle<XrActionSet>(); return XR_SUCCESS; }
FN (XrResult, destroyActionSet) (XrActionSet) { return XR_SUCCESS; }
FN (XrResult, createAction) (XrActionSet, const XrActionCreateInfo* i, XrAction* a) { *a = handle<XrAction>(); actionNames[*a] = i->actionName; return XR_SUCCESS; }
FN (XrResult, suggest) (XrInstance, const XrInteractionProfileSuggestedBinding* b)
{
    if (pathNames[b->interactionProfile].find ("touch_controller") != std::string::npos)
        for (uint32_t i = 0; i < b->countSuggestedBindings; ++i)
            if (! touchHas (pathNames[b->suggestedBindings[i].binding])) return XR_ERROR_PATH_UNSUPPORTED;
    return XR_SUCCESS;
}
FN (XrResult, haptic) (XrSession, const XrHapticActionInfo* i, const XrHapticBaseHeader* h)
{
    const auto dir = env ("RYSUM_FAKE_XR_DIR", "");
    if (FILE* o = dir.empty() ? nullptr : std::fopen ((dir + "/haptics.txt").c_str(), "a"))
    {
        std::fprintf (o, "%lld %s %.2f\n", (long long) frames, pathNames[i->subactionPath].c_str(), reinterpret_cast<const XrHapticVibration*> (h)->amplitude);
        std::fclose (o);
    }
    return XR_SUCCESS;
}
FN (XrResult, attach) (XrSession, const XrSessionActionSetsAttachInfo*) { return XR_SUCCESS; }
FN (XrResult, syncActions) (XrSession, const XrActionsSyncInfo*) { return XR_SUCCESS; }
FN (XrResult, stateF) (XrSession, const XrActionStateGetInfo*, XrActionStateFloat* s) { s->isActive = XR_FALSE; s->currentState = 0; return XR_SUCCESS; }
FN (XrResult, stateB) (XrSession, const XrActionStateGetInfo* i, XrActionStateBoolean* s) { s->isActive = XR_TRUE; s->currentState = pressed (i->action) ? XR_TRUE : XR_FALSE; return XR_SUCCESS; }
FN (XrResult, stateV) (XrSession, const XrActionStateGetInfo*, XrActionStateVector2f* s) { s->isActive = XR_FALSE; s->currentState = { 0, 0 }; return XR_SUCCESS; }

FN (XrResult, getProc) (XrInstance, const char* name, PFN_xrVoidFunction* f)
{
    static const std::map<std::string, PFN_xrVoidFunction> all {
#define E(n, fn) { n, (PFN_xrVoidFunction) fn }
        E ("xrGetInstanceProcAddr", getProc), E ("xrEnumerateInstanceExtensionProperties", enumExt), E ("xrCreateInstance", createInstance),
        E ("xrDestroyInstance", destroyInstance), E ("xrGetInstanceProperties", instanceProps), E ("xrResultToString", resultToString),
        E ("xrPollEvent", pollEvent), E ("xrGetSystem", getSystem), E ("xrGetSystemProperties", systemProps),
        E ("xrEnumerateViewConfigurationViews", viewConfigViews), E ("xrGetOpenGLGraphicsRequirementsKHR", glReq),
        E ("xrCreateSession", createSession), E ("xrDestroySession", destroySession), E ("xrBeginSession", beginSession), E ("xrEndSession", endSession),
        E ("xrEnumerateReferenceSpaces", refSpaces), E ("xrCreateReferenceSpace", createRefSpace), E ("xrCreateActionSpace", createActionSpace),
        E ("xrDestroySpace", destroySpace), E ("xrEnumerateSwapchainFormats", formats), E ("xrCreateSwapchain", createSwapchain),
        E ("xrDestroySwapchain", destroySwapchain), E ("xrEnumerateSwapchainImages", chainImages), E ("xrAcquireSwapchainImage", acquire),
        E ("xrWaitSwapchainImage", waitImage), E ("xrReleaseSwapchainImage", releaseImage), E ("xrWaitFrame", waitFrame), E ("xrBeginFrame", beginFrame),
        E ("xrEndFrame", endFrame), E ("xrLocateViews", locateViews), E ("xrLocateSpace", locateSpace), E ("xrStringToPath", stringToPath),
        E ("xrCreateActionSet", createActionSet), E ("xrDestroyActionSet", destroyActionSet), E ("xrCreateAction", createAction),
        E ("xrSuggestInteractionProfileBindings", suggest), E ("xrAttachSessionActionSets", attach), E ("xrSyncActions", syncActions),
        E ("xrApplyHapticFeedback", haptic), E ("xrGetActionStateFloat", stateF), E ("xrGetActionStateBoolean", stateB), E ("xrGetActionStateVector2f", stateV)
#undef E
    };
    const auto it = all.find (name);
    *f = it != all.end() ? it->second : nullptr;
    return it != all.end() ? XR_SUCCESS : XR_ERROR_FUNCTION_UNSUPPORTED;
}
} // namespace

extern "C" __declspec (dllexport) XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface (const XrNegotiateLoaderInfo*, XrNegotiateRuntimeRequest* r)
{
    r->runtimeInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
    r->runtimeApiVersion = XR_MAKE_VERSION (1, 0, 34);
    r->getInstanceProcAddr = getProc;
    return XR_SUCCESS;
}
