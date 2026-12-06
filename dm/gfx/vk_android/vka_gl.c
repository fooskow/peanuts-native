// PEANUTS: EGL and OpenGL ES forwarding on Android, and the GL side of NVN's GL interop (hle_nvn.c "GL interop").
// Some NVN games draw part of the frame with OpenGL through EGL: NARUTO X BORUTO Ultimate Ninja STORM CONNECTIONS draws its whole UI with Scaleform's GL renderer (90 GL ES 3.0 functions,
// counted with dm/tools/loader_census.py) into one texture that NVN samples over the 3D frame, with fences both ways. NVIDIA's GL driver (its subsdk2) is never loaded; main's EGL
// imports and eglGetProcAddress bind to the functions here (the host's import table, hle.h swhle), which forward to the phone's own EGL and OpenGL ES. Nothing here runs, and the
// system's GL libraries are not opened, until a game calls eglGetDisplay.
//   EGL: the desktop GL API (eglBindAPI EGL_OPENGL_API) becomes OpenGL ES, and in the game's attribute lists only what ES cannot take changes (the renderable type's desktop bit
//     becomes the ES 3 bit, the context's desktop profile mask goes); a context the game makes current with no surface gets a 1x1 pbuffer (eglMakeCurrent below)
//   GL: one wrapper per function the game calls, run on the thread's big host stack (hle_bigstack.c: glTexImage2D has nine arguments) with the host's FPCR (the driver's shader
//     compiler runs inside these calls: vka_fpenv.h); every other name the system has goes to its function as it is, through a stub on the big host stack
//     with the host's FPCR too (one with more than ten integer arguments gets a null pointer instead: fwd_wide, unless it has a wrapper of its own: WIDE)   // PEANUTS: WIDE
//   the shared image (nvn_gl_tex_desc): the GL texture an NVN texture names is given an AHardwareBuffer: a GL texture over it (an EGLImage) takes the game's texture name in the
//     calls that take one (glBindTexture, glFramebufferTexture2D, glDeleteTextures), with the game's current content copied in once, and the replay imports the same buffer as
//     the NVN texture's image (vka_tex.c img_create_gl). No copy per frame
//   GL -> NVN (nvn_gl_sync_from_gl): an EGL fence at the game's glFenceSync; QueueWaitSync waits for it before NVN commands that read the image are recorded
//   NVN -> GL (nvn_gl_sync_to_gl): a GLsync of this layer's own; glWaitSync / glClientWaitSync on it wait for the NVN fence on the CPU (mtl_wait)
#include "vka.h"
#include "vka_glattr.h"
#include "vk_android.h"   // the guest window (vka_present.c): a GL game's window surface takes it
#include "../nvn/nvn_mtl.h"
#include "../../host/hle.h"
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl32.h>
#include <GLES2/gl2ext.h>
#include <android/hardware_buffer.h>
#include <dlfcn.h>
#include <string.h>

_Static_assert(VKG_RENDERABLE_TYPE == EGL_RENDERABLE_TYPE && VKG_CONFORMANT == EGL_CONFORMANT && VKG_OPENGL_BIT == EGL_OPENGL_BIT && VKG_OPENGL_ES3_BIT == EGL_OPENGL_ES3_BIT && VKG_OPENGL_API == EGL_OPENGL_API &&
               VKG_OPENGL_ES_API == EGL_OPENGL_ES_API && VKG_CONTEXT_FLAGS == EGL_CONTEXT_FLAGS_KHR && VKG_CONTEXT_PROFILE_MASK == EGL_CONTEXT_OPENGL_PROFILE_MASK &&
               VKG_FORWARD_COMPATIBLE_BIT == EGL_CONTEXT_OPENGL_FORWARD_COMPATIBLE_BIT_KHR && VKG_NONE == EGL_NONE, "vka_glattr.h names EGL's values");
#define GLOG(...) LOG("[gl] " __VA_ARGS__)
#define GRED(...) do { static _Atomic int once_; if (!atomic_exchange(&once_, 1)) LOG("[RED] [gl] " __VA_ARGS__); } while (0)

// ---------- The system's libraries ----------
static void *g_egl_lib, *g_gles_lib;
static pthread_once_t g_lib_once = PTHREAD_ONCE_INIT;
static void lib_open(void) {
    g_egl_lib = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
    g_gles_lib = dlopen("libGLESv2.so", RTLD_NOW | RTLD_LOCAL);   // (libGLESv3.so is the same library)
    if (!g_egl_lib || !g_gles_lib) LOG("[RED] [gl] the system's EGL / OpenGL ES libraries did not open (%s): the game's GL calls do nothing", dlerror());
}
static __eglMustCastToProperFunctionPointerType (*r_eglGetProcAddress)(const char *);
static void *sym(const char *name) {   // a system EGL / GL function: exported, else the driver's (extensions)
    pthread_once(&g_lib_once, lib_open);
    void *f = g_egl_lib ? dlsym(g_egl_lib, name) : NULL;
    if (!f && g_gles_lib) f = dlsym(g_gles_lib, name);
    if (!f && g_egl_lib) { if (!r_eglGetProcAddress) r_eglGetProcAddress = dlsym(g_egl_lib, "eglGetProcAddress"); if (r_eglGetProcAddress) f = (void *)r_eglGetProcAddress(name); }
    return f;
}
#define REAL(name) static __typeof__(&name) r_ = NULL; if (!r_) r_ = (__typeof__(&name))sym(#name)   // r_: the system's function of that name (NULL when it has none)

// ---------- Entry points ----------
// A hooked function runs on the big host stack (the system driver's calls can be deep) with the host's FPCR around the driver's code
#define GLSTUB(fn) extern const char fn##_bs[];                                                       \
    __asm__(".text\n.p2align 2\n.globl " PLAT_ASM_SYM(fn##_bs) "\n" PLAT_ASM_HIDDEN " " PLAT_ASM_SYM(fn##_bs) "\n" PLAT_ASM_SYM(fn##_bs) ":\n" \
            "    adrp x16, " PLAT_ASM_PAGE(fn) "\n    add x16, x16, " PLAT_ASM_PAGEOFF(fn) "\n    b " PLAT_ASM_SYM(dm_bigstack_enter) "\n")
#define HOOK(name, ret, ...)                                                                       \
    static ret h_##name(__VA_ARGS__) __attribute__((used));                                       \
    GLSTUB(h_##name);                                                                              \
    PLAT_TABLE(swhle) static const hle_ent e_##name = {#name, (void *)h_##name##_bs};            \
    static ret h_##name(__VA_ARGS__)
#define FP_IN uint64_t fp_ = vka_fp_enter(vka_fp_guest())
#define FP_OUT vka_fp_leave(fp_)
#define UNPAREN(...) __VA_ARGS__
// A plain forward: the system's function with the game's arguments. Arguments narrower than 32 bits (GLboolean) are taken as uint32_t (hle.h) and passed on as they are: the callee reads the low byte
#define FWD(ret, name, params, args) HOOK(name, ret, UNPAREN params) {                                     static ret (*fwd_) params; if (!fwd_ && !(fwd_ = (ret (*) params)sym(#name))) { GRED(#name ": not in the system's OpenGL ES"); return (ret)0; }         FP_IN; ret fwd_r_ = fwd_ args; FP_OUT; return fwd_r_; }
#define FWDV(name, params, args) HOOK(name, void, UNPAREN params) {                                        static void (*fwd_) params; if (!fwd_ && !(fwd_ = (void (*) params)sym(#name))) { GRED(#name ": not in the system's OpenGL ES"); return; }         FP_IN; fwd_ args; FP_OUT; }
// PEANUTS begin: a hooked function with more than two stack-passed arguments (vka_glattr.h vkg_wide_wrapped). dm_bigstack_enter carries x0-x7 and the caller's first two stack
// slots; this stub, on the caller's stack, puts the address of the caller's stack-passed arguments (the caller's sp at the call) in the first of those slots, so the C function takes
// x0-x7 and that address as a 9th argument and reads the rest from the caller's stack (AAPCS64: one 8-byte slot each, the value in the low bytes), which stays where it is while the
// function runs on the big host stack. Off the guest block the entry jumps straight to the function with the stub's sp, where the same address is. 32 bytes: the address, a zero,
// x29 / x30; x0 comes back untouched
#define WIDESTUB(fn) extern const char fn##_ws[];                                                     \
    __asm__(".text\n.p2align 2\n.globl " PLAT_ASM_SYM(fn##_ws) "\n" PLAT_ASM_HIDDEN " " PLAT_ASM_SYM(fn##_ws) "\n" PLAT_ASM_SYM(fn##_ws) ":\n" \
            "    sub sp, sp, #32\n    stp x29, x30, [sp, #16]\n    add x29, sp, #16\n"            \
            "    add x9, sp, #32\n    stp x9, xzr, [sp]\n"                                         \
            "    adrp x16, " PLAT_ASM_PAGE(fn) "\n    add x16, x16, " PLAT_ASM_PAGEOFF(fn) "\n    bl " PLAT_ASM_SYM(dm_bigstack_enter) "\n" \
            "    ldp x29, x30, [sp, #16]\n    add sp, sp, #32\n    ret\n")
#define WIDE(name, ...)                                                                            \
    static void h_##name(__VA_ARGS__, const uint64_t *sa) __attribute__((used));                  \
    WIDESTUB(h_##name);                                                                            \
    PLAT_TABLE(swhle) static const hle_ent e_##name = {#name, (void *)h_##name##_ws};            \
    static void h_##name(__VA_ARGS__, const uint64_t *sa)
// PEANUTS end

// ---------- EGL ----------
static EGLDisplay g_dpy = EGL_NO_DISPLAY;
static int g_surfaceless, g_fence_sync, g_native_buffer;   // (surfaceless: logged only, see eglMakeCurrent)
static int has_word(const char *list, const char *w) { size_t n = strlen(w); for (const char *p = list; p && (p = strstr(p, w)); p += n) if ((p == list || p[-1] == ' ') && (p[n] == ' ' || !p[n])) return 1; return 0; }

HOOK(eglGetDisplay, EGLDisplay, void *native) {
    (void)native;   // the game's EGL_DEFAULT_DISPLAY
    REAL(eglGetDisplay); if (!r_) return EGL_NO_DISPLAY;
    FP_IN; g_dpy = r_(EGL_DEFAULT_DISPLAY); FP_OUT;
    return g_dpy;
}
HOOK(eglInitialize, EGLBoolean, EGLDisplay d, EGLint *major, EGLint *minor) {
    REAL(eglInitialize); if (!r_) return EGL_FALSE;
    FP_IN; EGLint ma = 0, mi = 0; EGLBoolean ok = r_(d, &ma, &mi);
    if (ok) {
        REAL(eglQueryString); const char *x = r_ ? r_(d, EGL_EXTENSIONS) : NULL;
        g_surfaceless = has_word(x, "EGL_KHR_surfaceless_context");
        g_fence_sync = has_word(x, "EGL_KHR_fence_sync");
        g_native_buffer = has_word(x, "EGL_ANDROID_get_native_client_buffer") && has_word(x, "EGL_ANDROID_image_native_buffer") && has_word(x, "EGL_KHR_image_base");
        GLOG("EGL %d.%d of the system (%s): the game's OpenGL is forwarded to OpenGL ES; surfaceless contexts %d, fence syncs %d, AHardwareBuffer images %d",
             ma, mi, r_ ? r_(d, EGL_VENDOR) : "?", g_surfaceless, g_fence_sync, g_native_buffer);
    }
    FP_OUT;
    if (major) *major = ma;
    if (minor) *minor = mi;
    return ok;
}
static _Atomic unsigned g_egl_gen;   // eglTerminate's count: a thread's 1x1 pbuffer (eglMakeCurrent) made before the last one is gone with the display's other surfaces
HOOK(eglTerminate, EGLBoolean, EGLDisplay d) { REAL(eglTerminate); if (!r_) return EGL_FALSE; FP_IN; EGLBoolean ok = r_(d); FP_OUT; if (ok) atomic_fetch_add(&g_egl_gen, 1); return ok; }
HOOK(eglReleaseThread, EGLBoolean, void) { REAL(eglReleaseThread); if (!r_) return EGL_FALSE; FP_IN; EGLBoolean ok = r_(); FP_OUT; return ok; }
HOOK(eglGetError, EGLint, void) { REAL(eglGetError); return r_ ? r_() : EGL_NOT_INITIALIZED; }
// NVIDIA's driver takes the desktop GL API with ES shaders; the system's takes ES
HOOK(eglBindAPI, EGLBoolean, uint32_t api) {
    REAL(eglBindAPI); if (!r_) return EGL_FALSE;
    FP_IN; EGLBoolean ok = r_(vkg_api(api)); FP_OUT; return ok;
}
// The game's attributes with the renderable type's (and conformance's) desktop OpenGL bit replaced by the OpenGL ES 3 bit (vka_glattr.h)
HOOK(eglChooseConfig, EGLBoolean, EGLDisplay d, const EGLint *attr, EGLConfig *cfg, EGLint n, EGLint *num) {
    REAL(eglChooseConfig); if (!r_) return EGL_FALSE;
    EGLint a[64]; int k = vkg_config_attrs(attr, a, 64);
    FP_IN; EGLBoolean ok = r_(d, a, cfg, n, num); FP_OUT;
    if (!ok || (num && !*num)) GRED("eglChooseConfig: the system has no configuration for the game's attributes (%d of them)", k);
    return ok;
}
// The game's attributes without the desktop ones (the profile mask, the forward-compatible flag; vka_glattr.h); it asks for version 3
HOOK(eglCreateContext, EGLContext, EGLDisplay d, EGLConfig cfg, EGLContext share, const EGLint *attr) {
    REAL(eglCreateContext); if (!r_) return EGL_NO_CONTEXT;
    EGLint a[64]; vkg_context_attrs(attr, a, 64);
    FP_IN; EGLContext c = r_(d, cfg, share, a); FP_OUT;
    if (c == EGL_NO_CONTEXT) GRED("eglCreateContext failed (%#x)", h_eglGetError());
    return c;
}
static void fba_forget(EGLContext c);
HOOK(eglDestroyContext, EGLBoolean, EGLDisplay d, EGLContext c) {
    REAL(eglDestroyContext); if (!r_) return EGL_FALSE;
    FP_IN; EGLBoolean ok = r_(d, c); FP_OUT;
    if (ok) fba_forget(c);   // its framebuffers go with it: a later context of the same handle must not find them
    return ok;
}
// A context made current with no surface (the game's way: it draws only into framebuffer objects) gets a 1x1 pbuffer of its configuration on this thread. Qualcomm's OpenGL ES takes
// surfaceless contexts but faults reading the default framebuffer's state without one: Scaleform's glGetIntegerv(GL_RED_BITS) (main+0xd87ad4) read address 0x38 in
// libGLESv2_adreno.so (Adreno 740, V@0676.32). With the pbuffer the query answers the configuration's sizes, as the console's driver does for its surfaceless contexts
static EGLBoolean make_current(EGLDisplay d, EGLSurface dr, EGLSurface rd, EGLContext c) {
    REAL(eglMakeCurrent); if (!r_) return EGL_FALSE;
    FP_IN;
    if (c != EGL_NO_CONTEXT && dr == EGL_NO_SURFACE && rd == EGL_NO_SURFACE) {
        static _Thread_local EGLSurface pb = EGL_NO_SURFACE; static _Thread_local EGLint pb_id = -1; static _Thread_local unsigned pb_gen;
        if (pb != EGL_NO_SURFACE && pb_gen != atomic_load(&g_egl_gen)) { pb = EGL_NO_SURFACE; pb_id = -1; }   // (eglTerminate destroyed it)
        __typeof__(&eglQueryContext) qc = (__typeof__(&eglQueryContext))sym("eglQueryContext");
        __typeof__(&eglChooseConfig) choose = (__typeof__(&eglChooseConfig))sym("eglChooseConfig");
        __typeof__(&eglCreatePbufferSurface) mk = (__typeof__(&eglCreatePbufferSurface))sym("eglCreatePbufferSurface");
        EGLint id = -1, n = 0; EGLConfig cfg = NULL;
        if (qc && choose && mk && qc(d, c, EGL_CONFIG_ID, &id) && (pb == EGL_NO_SURFACE || id != pb_id)) {   // (one pbuffer a thread: the contexts of one configuration share it)
            const EGLint q[] = {EGL_CONFIG_ID, id, EGL_NONE}, one[] = {EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE};
            unsigned gen = atomic_load(&g_egl_gen);   // (read before the pbuffer is made: an eglTerminate in between leaves it stamped stale)
            EGLSurface s = choose(d, q, &cfg, 1, &n) && n ? mk(d, cfg, one) : EGL_NO_SURFACE;
            if (s != EGL_NO_SURFACE) {   // the previous configuration's pbuffer goes (EGL keeps it until it is no longer current on this thread)
                __typeof__(&eglDestroySurface) ds = (__typeof__(&eglDestroySurface))sym("eglDestroySurface");
                if (pb != EGL_NO_SURFACE && ds) ds(d, pb);
                pb = s; pb_id = id; pb_gen = gen;
            }
            else GRED("no 1x1 pbuffer for configuration %d (%#x): the context is made current without a surface", id, h_eglGetError());
        }
        if (pb != EGL_NO_SURFACE && id == pb_id) dr = rd = pb;
    }
    EGLBoolean ok = r_(d, dr, rd, c);
    if (ok && c != EGL_NO_CONTEXT) {
        static _Atomic int told;
        __typeof__(&glGetString) gs = (__typeof__(&glGetString))sym("glGetString");
        if (gs && !atomic_exchange(&told, 1)) GLOG("context current: %s, %s (a 1x1 pbuffer stands for the game's missing surface)", (const char *)gs(GL_VERSION), (const char *)gs(GL_RENDERER));
    }
    FP_OUT;
    return ok;
}

// ---------- The game's window: a game that draws its whole frame with OpenGL ----------
// GameMaker's runner (Windswept) makes one window surface on its vi layer's native window and presents with eglSwapBuffers. Such a game has no NVN device, so the present
// thread never starts and the launcher's window is free, as it is for a game's own Vulkan swapchain (vka_present.c, the guest window; vka_guest.c). The game gets a handle of this
// layer (GW); the system's window surface is made on the launcher's window of the moment (its epoch) at the size the game gave its vi layer, by ANativeWindow_setBuffersGeometry:
// the GPU draws the game's own size and the compositor scales it to the panel. It is made again on the next swap after the launcher's window changes; while there is none the context
// draws into its 1x1 pbuffer (make_current) and the swap is dropped. The window is held (vka_guest_begin_wsi) only around the system's swap, so surfaceDestroyed never waits on the game.
// A swap first waits for the host's frame limit (hle_fpslock.c, as nvnQueuePresentTexture and the guest's vkQueuePresentKHR: fps_limit, the in-game panel, thermal_cap) and asks
// the panel for that rate (ANativeWindow_setFrameRate), so the system may run it at the game's rate
typedef struct { EGLDisplay d; EGLConfig cfg; EGLSurface real; EGLContext ctx; uint64_t epoch; ANativeWindow *win; int w, h, made, fps; } gwin_t;
static gwin_t g_gw = {.real = EGL_NO_SURFACE};
static pthread_mutex_t g_gw_mu = PTHREAD_MUTEX_INITIALIZER;
#define GW_HANDLE ((EGLSurface)&g_gw)
void dm_vi_layer_size(int *w, int *h);   // hle_vi.c: the size of the last sized vi::CreateLayer
void dm_fps_lock_tick(void);              // hle_fpslock.c: the frame limit's wait
void dm_guest_frame_tick(void);
__attribute__((weak)) void peanuts_tick(void);
int nxhost_fps_limit_get(void);
static void gw_rate(void) {   // under g_gw_mu, with g_gw.win: the panel at the frame limit's rate (60 when the limit is off)
    int fps = nxhost_fps_limit_get(); if (fps <= 0) fps = 60;
    if (fps == g_gw.fps || !g_gw.win) return;
    static int (*set_rate)(ANativeWindow *, float, int8_t); static int looked;   // libnativewindow (API 30), not linked: -landroid does not carry it
    if (!looked) { looked = 1; void *h = dlopen("libnativewindow.so", RTLD_NOW); if (h) set_rate = (int (*)(ANativeWindow *, float, int8_t))dlsym(h, "ANativeWindow_setFrameRate"); }
    int r = set_rate ? set_rate(g_gw.win, (float)fps, ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE) : -1;
    GLOG("window frame rate %d fps%s", fps, r ? " (not taken)" : "");
    g_gw.fps = fps;
}
static void gw_drop(void) {   // under g_gw_mu: the system's surface goes (EGL keeps it while it is current on a thread) with its hold on the window
    __typeof__(&eglDestroySurface) ds = (__typeof__(&eglDestroySurface))sym("eglDestroySurface");
    if (g_gw.real != EGL_NO_SURFACE && ds) { FP_IN; ds(g_gw.d, g_gw.real); FP_OUT; }
    if (g_gw.win) ANativeWindow_release(g_gw.win);
    g_gw.real = EGL_NO_SURFACE; g_gw.win = NULL; g_gw.epoch = 0; g_gw.fps = 0;
}
static void gw_size(int *w, int *h) {   // the game's vi layer size, else the default display resolution of the operation mode (hle_oe.c: 1920x1080 docked, 1280x720 handheld)
    dm_vi_layer_size(w, h);
    if (*w <= 0 || *h <= 0) { int con = dm_opmode() == 1; *w = con ? 1920 : 1280; *h = con ? 1080 : 720; }
}
static EGLSurface gw_bind(void) {   // under g_gw_mu, with no surface of the window: one on the launcher's window of the moment (EGL_NO_SURFACE: none now)
    uint64_t e = 0; ANativeWindow *w = vka_guest_acquire_window(&e);
    if (!w) return EGL_NO_SURFACE;
    gw_size(&g_gw.w, &g_gw.h);   // (the operation mode may have changed since the last window)
    int geo = ANativeWindow_setBuffersGeometry(w, g_gw.w, g_gw.h, 0);   // (format 0: the window's own)
    __typeof__(&eglCreateWindowSurface) mk = (__typeof__(&eglCreateWindowSurface))sym("eglCreateWindowSurface");
    EGLSurface s = EGL_NO_SURFACE;
    if (mk) { FP_IN; s = mk(g_gw.d, g_gw.cfg, (EGLNativeWindowType)w, NULL); FP_OUT; }
    if (s != EGL_NO_SURFACE) {
        g_gw.real = s; g_gw.win = w; g_gw.epoch = e;   // the window reference goes with the surface (gw_drop)
        static int n; if (n++ < 8) GLOG("window surface %dx%d on the launcher's window (window %dx%d%s)", g_gw.w, g_gw.h, ANativeWindow_getWidth(w), ANativeWindow_getHeight(w), geo ? ", its buffer size not taken" : "");
        gw_rate();
    } else { GRED("eglCreateWindowSurface on the launcher's window failed (%#x): the game's frames are not shown", h_eglGetError()); ANativeWindow_release(w); }
    vka_guest_end_wsi();
    return g_gw.real;
}
// The window's surface of the moment: the one there is while the launcher's window is the same, else a new one (EGL_NO_SURFACE: no window now). The old one is
// released from this thread first (c: the context current here, given the 1x1 pbuffer): a window takes one EGL surface at a time, and EGL destroys a current surface only
// once nothing has it current. Under g_gw_mu
static EGLSurface gw_fresh(EGLDisplay d, EGLContext c) {
    uint64_t e = 0; ANativeWindow *w = vka_guest_acquire_window(&e);
    if (w) { ANativeWindow_release(w); vka_guest_end_wsi(); }
    if (g_gw.real != EGL_NO_SURFACE && w && e == g_gw.epoch) return g_gw.real;
    if (g_gw.real != EGL_NO_SURFACE) {
        GLOG("the launcher's window changed: the window surface is made again%s", w ? "" : " when there is one");
        if (c != EGL_NO_CONTEXT) make_current(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c);
        gw_drop();
    }
    return gw_bind();
}
// The game's handle for its window surface, the system's for any other (a pbuffer of its own)
HOOK(eglCreateWindowSurface, EGLSurface, EGLDisplay d, EGLConfig cfg, void *native, const EGLint *attr) {
    (void)native;   // the vi layer's native window (nn::vi::GetNativeWindow): the launcher's window stands for it
    int w = 0, h = 0; gw_size(&w, &h);
    int na = 0; while (attr && attr[na] != EGL_NONE && na < 32) na += 2;
    pthread_mutex_lock(&g_gw_mu);
    if (g_gw.made) GRED("a second window surface: the one launcher window serves both");
    g_gw.d = d; g_gw.cfg = cfg; g_gw.w = w; g_gw.h = h; g_gw.made = 1;
    EGLSurface s = gw_fresh(d, EGL_NO_CONTEXT);
    pthread_mutex_unlock(&g_gw_mu);
    GLOG("eglCreateWindowSurface: the game's window, %dx%d (its vi layer)%s%s", w, h, s == EGL_NO_SURFACE ? "; no launcher window yet" : "", na ? "; its attributes are not passed on" : "");
    return GW_HANDLE;
}
HOOK(eglDestroySurface, EGLBoolean, EGLDisplay d, EGLSurface s) {
    if (s == GW_HANDLE) { pthread_mutex_lock(&g_gw_mu); gw_drop(); g_gw.made = 0; pthread_mutex_unlock(&g_gw_mu); return EGL_TRUE; }
    REAL(eglDestroySurface); if (!r_) return EGL_FALSE;
    FP_IN; EGLBoolean ok = r_(d, s); FP_OUT; return ok;
}
HOOK(eglQuerySurface, EGLBoolean, EGLDisplay d, EGLSurface s, EGLint attr, EGLint *v) {
    if (s == GW_HANDLE) {
        if (attr == EGL_WIDTH || attr == EGL_HEIGHT) { if (v) *v = attr == EGL_WIDTH ? g_gw.w : g_gw.h; return EGL_TRUE; }
        pthread_mutex_lock(&g_gw_mu); s = g_gw.real; pthread_mutex_unlock(&g_gw_mu);
        if (s == EGL_NO_SURFACE) return EGL_FALSE;
    }
    REAL(eglQuerySurface); if (!r_) return EGL_FALSE;
    FP_IN; EGLBoolean ok = r_(d, s, attr, v); FP_OUT; return ok;
}
HOOK(eglGetCurrentSurface, EGLSurface, EGLint which) {
    REAL(eglGetCurrentSurface); if (!r_) return EGL_NO_SURFACE;
    FP_IN; EGLSurface s = r_(which); FP_OUT;
    pthread_mutex_lock(&g_gw_mu); if (g_gw.made && s != EGL_NO_SURFACE && s == g_gw.real) s = GW_HANDLE; pthread_mutex_unlock(&g_gw_mu);
    return s;
}
HOOK(eglMakeCurrent, EGLBoolean, EGLDisplay d, EGLSurface dr, EGLSurface rd, EGLContext c) {
    if (dr == GW_HANDLE || rd == GW_HANDLE) {   // the window's surface of the moment, else the pbuffer (both EGL_NO_SURFACE)
        pthread_mutex_lock(&g_gw_mu); EGLSurface s = gw_fresh(d, c); g_gw.ctx = c; pthread_mutex_unlock(&g_gw_mu);
        if (dr == GW_HANDLE) dr = s;
        if (rd == GW_HANDLE) rd = s;
        if (dr != rd) { GRED("eglMakeCurrent: the game's window as one of draw and read only: both are its window"); dr = rd = s; }
    }
    return make_current(d, dr, rd, c);
}
static void gw_times(uint64_t t) {   // frame times between swaps: every 30 s the window's p50 / p95 / max, as the guest Vulkan's
    enum { WIN = 4096 }; static uint64_t last, t0; static float win[WIN]; static unsigned n;
    if (last && t > last && n < WIN) win[n++] = (float)((t - last) / 1e6);
    last = t; if (!t0) t0 = t;
    if (t - t0 < 30000000000ull || !n) return;
    for (unsigned a = 1; a < n; a++) { float x = win[a]; unsigned b = a; while (b && win[b - 1] > x) { win[b] = win[b - 1]; b--; } win[b] = x; }
    GLOG("frame times: last %.0f s p50 %.2f / p95 %.2f / max %.2f ms (%u frames)", (t - t0) / 1e9, win[n / 2], win[n * 95 / 100], win[n - 1], n);
    t0 = t; n = 0;
}
HOOK(eglSwapBuffers, EGLBoolean, EGLDisplay d, EGLSurface s) {
    dm_fps_lock_tick();   // before the window is held: a wait must not hold off surfaceDestroyed
    REAL(eglSwapBuffers); if (!r_) return EGL_FALSE;
    if (s != GW_HANDLE) { FP_IN; EGLBoolean ok = r_(d, s); FP_OUT; return ok; }
    __typeof__(&eglGetCurrentContext) cur = (__typeof__(&eglGetCurrentContext))sym("eglGetCurrentContext");
    pthread_mutex_lock(&g_gw_mu);
    EGLContext c = cur ? cur() : EGL_NO_CONTEXT;
    EGLSurface was = g_gw.real, now = gw_fresh(d, c);
    EGLBoolean ok = EGL_TRUE; int shown = 0;
    if (now != was && c != EGL_NO_CONTEXT) make_current(d, now, now, c);   // a new window (or none: the pbuffer) for the context that draws here
    if (now != EGL_NO_SURFACE && vka_guest_begin_wsi(g_gw.epoch)) {
        FP_IN; ok = r_(d, now); FP_OUT;
        vka_guest_end_wsi();
        shown = ok;
        if (!ok) { static int n; EGLint e = h_eglGetError(); if (n++ < 8) GLOG("eglSwapBuffers: %#x (the window went: made again with the next one)", e); if (e == EGL_BAD_NATIVE_WINDOW || e == EGL_BAD_SURFACE) { if (c != EGL_NO_CONTEXT) make_current(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c); gw_drop(); } ok = EGL_TRUE; }
        gw_rate();
    }
    pthread_mutex_unlock(&g_gw_mu);
    static unsigned long frames; if (frames++ < 3) GLOG("eglSwapBuffers #%lu: %s", frames, shown ? "shown" : "dropped (no window)");
    if (shown) { vka_fps_note(1, 0); gw_times(now_ns()); }
    dm_guest_frame_tick();
    if (peanuts_tick) peanuts_tick();
    return ok;
}

// ---------- The shared image ----------
// A GL texture an NVN texture names (nvn_gl_tex_desc), and the textures of NVN that show it (nvn_gl_tex_bind)
typedef struct { GLuint game, ours; AHardwareBuffer *ahb; EGLImageKHR img; uint32_t w, h; } share_t;
typedef struct { uint64_t serial; AHardwareBuffer *ahb; } bind_t;
typedef struct { EGLContext ctx; GLuint fbo; GLenum att; GLuint tex; GLint level; } fbatt_t;   // the game's glFramebufferTexture2D calls: re-attached when their texture becomes shared
static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static share_t g_sh[8]; static int g_nsh;
static bind_t g_bind[32]; static int g_nbind;
static fbatt_t g_fba[64]; static int g_nfba;
static _Atomic int g_any_share;   // a share exists: the name-taking calls look names up
static _Atomic int g_any_bind;    // an NVN texture of a GL texture was made: nvn_gl_tex_release looks serials up (other games never take g_mu there)
static _Thread_local GLenum g_pend_err;   // an error this layer's own check took from the driver, given to the game's next glGetError

static void fba_forget(EGLContext c) {
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < g_nfba; i++) if (g_fba[i].ctx == c) g_fba[i--] = g_fba[--g_nfba];
    pthread_mutex_unlock(&g_mu);
}
static GLuint ours_of(GLuint game) {   // caller holds g_mu
    for (int i = 0; i < g_nsh; i++) if (g_sh[i].game == game) return g_sh[i].ours;
    return game;
}
static GLuint remap(GLuint name) {
    if (!name || !atomic_load_explicit(&g_any_share, memory_order_acquire)) return name;
    pthread_mutex_lock(&g_mu); GLuint r = ours_of(name); pthread_mutex_unlock(&g_mu); return r;
}

typedef struct {
    __typeof__(&glGetIntegerv) GetIntegerv; __typeof__(&glBindTexture) BindTexture; __typeof__(&glGetTexLevelParameteriv) GetTexLevelParameteriv;
    __typeof__(&glGetTexParameteriv) GetTexParameteriv; __typeof__(&glTexParameteri) TexParameteri; __typeof__(&glGenTextures) GenTextures; __typeof__(&glDeleteTextures) DeleteTextures;
    __typeof__(&glCopyImageSubData) CopyImageSubData; __typeof__(&glBindFramebuffer) BindFramebuffer; __typeof__(&glFramebufferTexture2D) FramebufferTexture2D;
    __typeof__(&glGetError) GetError; __typeof__(&glFlush) Flush; __typeof__(&glFinish) Finish;
    PFNGLEGLIMAGETARGETTEXSTORAGEEXTPROC ImageTexStorage; PFNGLEGLIMAGETARGETTEXTURE2DOESPROC ImageTexture2D;
    PFNEGLGETNATIVECLIENTBUFFERANDROIDPROC NativeClientBuffer; PFNEGLCREATEIMAGEKHRPROC CreateImage; PFNEGLDESTROYIMAGEKHRPROC DestroyImage;
    PFNEGLCREATESYNCKHRPROC CreateSync; PFNEGLCLIENTWAITSYNCKHRPROC ClientWaitSync; PFNEGLDESTROYSYNCKHRPROC DestroySync;
    __typeof__(&eglGetCurrentContext) CurrentContext;
} glfn_t;
static glfn_t G;
static pthread_once_t g_fn_once = PTHREAD_ONCE_INIT;
static void fn_load(void) {
#define L(f, n) G.f = (__typeof__(G.f))sym(n)
    L(GetIntegerv, "glGetIntegerv"); L(BindTexture, "glBindTexture"); L(GetTexLevelParameteriv, "glGetTexLevelParameteriv"); L(GetTexParameteriv, "glGetTexParameteriv");
    L(TexParameteri, "glTexParameteri"); L(GenTextures, "glGenTextures"); L(DeleteTextures, "glDeleteTextures"); L(CopyImageSubData, "glCopyImageSubData");
    L(BindFramebuffer, "glBindFramebuffer"); L(FramebufferTexture2D, "glFramebufferTexture2D"); L(GetError, "glGetError"); L(Flush, "glFlush"); L(Finish, "glFinish");
    L(ImageTexStorage, "glEGLImageTargetTexStorageEXT"); L(ImageTexture2D, "glEGLImageTargetTexture2DOES");
    L(NativeClientBuffer, "eglGetNativeClientBufferANDROID"); L(CreateImage, "eglCreateImageKHR"); L(DestroyImage, "eglDestroyImageKHR");
    L(CreateSync, "eglCreateSyncKHR"); L(ClientWaitSync, "eglClientWaitSyncKHR"); L(DestroySync, "eglDestroySyncKHR"); L(CurrentContext, "eglGetCurrentContext");
#undef L
}

static void share_free(share_t *s) {   // caller holds g_mu, with a context current (GL objects); the NVN textures' imports keep their own references to the buffer
    if (s->ours && G.DeleteTextures) G.DeleteTextures(1, &s->ours);
    if (s->img != EGL_NO_IMAGE_KHR && G.DestroyImage) G.DestroyImage(g_dpy, s->img);
    if (s->ahb) AHardwareBuffer_release(s->ahb);
    *s = g_sh[--g_nsh];
}
// The game's texture name -> a GL texture over a new AHardwareBuffer of its size, with its content; the game's FBOs that attach it attach ours. Caller holds g_mu
static share_t *share_make(GLuint game, uint32_t w, uint32_t h) {
    if (g_nsh == (int)(sizeof g_sh / sizeof *g_sh)) { GRED("more than %d GL textures shared with NVN at once: not shared", g_nsh); return NULL; }
    if (!g_native_buffer || !G.NativeClientBuffer || !G.CreateImage || !(G.ImageTexStorage || G.ImageTexture2D)) {
        GRED("the system's EGL cannot make an image of an AHardwareBuffer: GL texture %u is not shared with NVN (its NVN texture stays empty)", game); return NULL; }
    // CPU_READ_RARELY: a linear buffer (Qualcomm's allocator compresses GPU-only RGBA8 buffers), the one layout both GL and Vulkan drivers read the same way without metadata
    AHardwareBuffer_Desc ad = {.width = w, .height = h, .layers = 1, .format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
                               .usage = AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE | AHARDWAREBUFFER_USAGE_GPU_COLOR_OUTPUT | AHARDWAREBUFFER_USAGE_CPU_READ_RARELY};
    share_t s = {.game = game, .img = EGL_NO_IMAGE_KHR, .w = w, .h = h};
    int e = AHardwareBuffer_allocate(&ad, &s.ahb);
    if (e || !s.ahb) { GRED("AHardwareBuffer_allocate %ux%u RGBA8: %d: GL texture %u is not shared with NVN", w, h, e, game); return NULL; }
    const EGLint ia[] = {EGL_IMAGE_PRESERVED_KHR, EGL_TRUE, EGL_NONE};
    s.img = G.CreateImage(g_dpy, EGL_NO_CONTEXT, EGL_NATIVE_BUFFER_ANDROID, G.NativeClientBuffer(s.ahb), ia);
    if (s.img == EGL_NO_IMAGE_KHR) { GRED("eglCreateImageKHR of an AHardwareBuffer failed (%#x): GL texture %u is not shared with NVN", h_eglGetError(), game); AHardwareBuffer_release(s.ahb); return NULL; }
    GLint was = 0, minf = GL_LINEAR, magf = GL_LINEAR, ws = GL_CLAMP_TO_EDGE, wt = GL_CLAMP_TO_EDGE;
    G.GetIntegerv(GL_TEXTURE_BINDING_2D, &was);
    G.BindTexture(GL_TEXTURE_2D, game);
    G.GetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, &minf); G.GetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, &magf);
    G.GetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, &ws); G.GetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, &wt);
    G.GenTextures(1, &s.ours);
    G.BindTexture(GL_TEXTURE_2D, s.ours);
    if (G.ImageTexStorage) G.ImageTexStorage(GL_TEXTURE_2D, s.img, NULL); else G.ImageTexture2D(GL_TEXTURE_2D, s.img);   // immutable like the game's own (glTexStorage2D), where the driver can
    G.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minf); G.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, magf);
    G.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, ws); G.TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wt);
    G.BindTexture(GL_TEXTURE_2D, (GLuint)was);
    GLenum err = G.GetError();
    if (err) { GRED("the GL texture over the AHardwareBuffer: GL error %#x: GL texture %u is not shared with NVN", err, game); g_sh[g_nsh++] = s; share_free(&g_sh[g_nsh - 1]); return NULL; }
    if (G.CopyImageSubData) G.CopyImageSubData(game, GL_TEXTURE_2D, 0, 0, 0, 0, s.ours, GL_TEXTURE_2D, 0, 0, 0, 0, (GLsizei)w, (GLsizei)h, 1);   // what the game drew into it so far (its clear)
    // The game's framebuffers of this context that attach its texture attach ours (both bindings restored)
    EGLContext ctx = G.CurrentContext(); GLint dfb = 0, rfb = 0; int moved = 0;
    G.GetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &dfb); G.GetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &rfb);
    for (int i = 0; i < g_nfba; i++) if (g_fba[i].tex == game) {
        if (g_fba[i].ctx != ctx) { GRED("GL texture %u is attached to a framebuffer of another context: that framebuffer keeps drawing into the unshared texture", game); continue; }
        G.BindFramebuffer(GL_FRAMEBUFFER, g_fba[i].fbo); G.FramebufferTexture2D(GL_FRAMEBUFFER, g_fba[i].att, GL_TEXTURE_2D, s.ours, g_fba[i].level); moved++;
    }
    G.BindFramebuffer(GL_DRAW_FRAMEBUFFER, (GLuint)dfb); G.BindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)rfb);
    if ((err = G.GetError())) GRED("sharing GL texture %u: GL error %#x after the copy and %d framebuffer attachments", game, err, moved);
    g_sh[g_nsh++] = s; atomic_store_explicit(&g_any_share, 1, memory_order_release);
    GLOG("GL texture %u (%ux%u RGBA8) shared with NVN through an AHardwareBuffer: GL draws into texture %u over it (%d framebuffer attachments moved)", game, w, h, s.ours, moved);
    return &g_sh[g_nsh - 1];
}

// hle_nvn.c calls these on the game thread's own stack; the parts that call into the system's drivers (gralloc, EGL, GL) run on its big host stack, as the hooked functions do
#define BIG(fn, ret, ...) static ret fn(__VA_ARGS__) __attribute__((used)); GLSTUB(fn)
BIG(tex_desc, int, uint32_t name, nvn_texdesc *d);
BIG(sync_from_gl, uint64_t, const void *glsync);
BIG(sync_wait, int, uint64_t h, uint64_t timeout_ns);
BIG(sync_free, void, uint64_t h);
int nvn_gl_tex_desc(uint32_t name, nvn_texdesc *d) { return ((int (*)(uint32_t, nvn_texdesc *))(const void *)tex_desc_bs)(name, d); }
uint64_t nvn_gl_sync_from_gl(const void *glsync) { return ((uint64_t (*)(const void *))(const void *)sync_from_gl_bs)(glsync); }
int nvn_gl_sync_wait(uint64_t h, uint64_t timeout_ns) { return ((int (*)(uint64_t, uint64_t))(const void *)sync_wait_bs)(h, timeout_ns); }
void nvn_gl_sync_free(uint64_t h) { ((void (*)(uint64_t))(const void *)sync_free_bs)(h); }

// hle_nvn.c: the NVN description of the GL texture `name` (TextureBuilderSetGLTextureName), and the shared image made for it
static int tex_desc(uint32_t name, nvn_texdesc *d) {
    pthread_once(&g_fn_once, fn_load);
    if (!G.CurrentContext || G.CurrentContext() == EGL_NO_CONTEXT || !G.GetTexLevelParameteriv) { GRED("TextureBuilderSetGLTextureName(%u) with no GL context current on the thread: not shared", name); return 0; }
    FP_IN;
    pthread_mutex_lock(&g_mu);
    share_t *s = NULL; for (int i = 0; i < g_nsh; i++) if (g_sh[i].game == name) s = &g_sh[i];
    GLint w = 0, h = 0, fmt = 0, lv = 1, was = 0;
    if (!s) {
        // errors the game has pending stay the game's (its next glGetError gets the first), and this layer's checks below see only their own
        for (int k = 0; k < 8 && G.GetError; k++) { GLenum pre = G.GetError(); if (!pre) break; if (!g_pend_err) g_pend_err = pre; }
        G.GetIntegerv(GL_TEXTURE_BINDING_2D, &was); G.BindTexture(GL_TEXTURE_2D, name);
        G.GetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_WIDTH, &w); G.GetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_HEIGHT, &h);
        G.GetTexLevelParameteriv(GL_TEXTURE_2D, 0, GL_TEXTURE_INTERNAL_FORMAT, &fmt); G.GetTexParameteriv(GL_TEXTURE_2D, GL_TEXTURE_IMMUTABLE_LEVELS, &lv);
        G.BindTexture(GL_TEXTURE_2D, (GLuint)was);
        GLenum err = G.GetError();
        if (err || w <= 0 || h <= 0) GRED("TextureBuilderSetGLTextureName(%u): not a 2D texture with storage (GL error %#x, %dx%d): not shared", name, err, w, h);
        else if (fmt != GL_RGBA8) GRED("TextureBuilderSetGLTextureName(%u): internal format %#x: only GL_RGBA8 is shared", name, fmt);
        else { if (lv > 1) GRED("GL texture %u has %d levels: only level 0 is shared with NVN", name, lv); s = share_make(name, (uint32_t)w, (uint32_t)h); }
    }
    if (s) { d->target = NVN_TEXTURE_TARGET_2D; d->format = NVN_FORMAT_RGBA8; d->width = s->w; d->height = s->h; d->depth = 1; d->levels = 1; d->samples = 0; d->stride = 0; }
    pthread_mutex_unlock(&g_mu);
    FP_OUT;
    return s != NULL;
}
void nvn_gl_tex_bind(uint64_t serial, uint32_t name) {
    pthread_mutex_lock(&g_mu);
    share_t *s = NULL; for (int i = 0; i < g_nsh; i++) if (g_sh[i].game == name) s = &g_sh[i];
    if (s && g_nbind < (int)(sizeof g_bind / sizeof *g_bind)) { AHardwareBuffer_acquire(s->ahb); g_bind[g_nbind++] = (bind_t){serial, s->ahb}; atomic_store(&g_any_bind, 1); }
    else if (s) GRED("more than %d NVN textures of GL textures: serial %llu stays empty", g_nbind, (unsigned long long)serial);
    pthread_mutex_unlock(&g_mu);
    if (s && !V.gl_ahb) GRED("the Vulkan driver cannot import AHardwareBuffers (VK_ANDROID_external_memory_android_hardware_buffer): NVN shows nothing of GL texture %u", name);
}
void nvn_gl_tex_release(uint64_t serial) {
    if (!atomic_load_explicit(&g_any_bind, memory_order_acquire)) return;   // (every TextureFinalize of every game comes here)
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < g_nbind; i++) if (g_bind[i].serial == serial) { AHardwareBuffer_release(g_bind[i].ahb); g_bind[i--] = g_bind[--g_nbind]; }
    pthread_mutex_unlock(&g_mu);
}
// vka_tex.c: the buffer of an NVN texture made from a GL texture, acquired (the caller releases it); NULL for any other texture
AHardwareBuffer *vka_gl_ahb(uint64_t serial) {
    AHardwareBuffer *b = NULL;
    pthread_mutex_lock(&g_mu);
    for (int i = 0; i < g_nbind && !b; i++) if (g_bind[i].serial == serial) { b = g_bind[i].ahb; AHardwareBuffer_acquire(b); }
    pthread_mutex_unlock(&g_mu);
    return b;
}

// ---------- Syncs ----------
// GL -> NVN: an EGL fence right after the game's glFenceSync and glFlush (the same point in the GL stream). Without fence syncs: glFinish here, and a handle that is already signalled
#define SYNC_DONE 1u
static uint64_t sync_from_gl(const void *glsync) {
    (void)glsync;
    pthread_once(&g_fn_once, fn_load);
    FP_IN; uint64_t h = 0;
    EGLSyncKHR s = g_fence_sync && G.CreateSync ? G.CreateSync(g_dpy, EGL_SYNC_FENCE_KHR, NULL) : EGL_NO_SYNC_KHR;
    if (s != EGL_NO_SYNC_KHR) { if (G.Flush) G.Flush(); h = (uint64_t)(uintptr_t)s; }
    else { GRED("no EGL fence sync (%#x): GL finishes on the CPU at every SyncInitializeFromFencedGLSync", h_eglGetError()); if (G.Finish) G.Finish(); h = SYNC_DONE; }
    FP_OUT;
    return h;
}
static int sync_wait(uint64_t h, uint64_t timeout_ns) {
    if (h == SYNC_DONE) return 1;
    if (!h || !G.ClientWaitSync) return 0;
    FP_IN; EGLint r = G.ClientWaitSync(g_dpy, (EGLSyncKHR)(uintptr_t)h, 0, timeout_ns == UINT64_MAX ? EGL_FOREVER_KHR : (EGLTimeKHR)timeout_ns); FP_OUT;
    if (r == EGL_FALSE) GRED("eglClientWaitSyncKHR failed (%#x)", h_eglGetError());
    return r == EGL_CONDITION_SATISFIED_KHR;
}
static void sync_free(uint64_t h) { if (h && h != SYNC_DONE && G.DestroySync) { FP_IN; G.DestroySync(g_dpy, (EGLSyncKHR)(uintptr_t)h); FP_OUT; } }

// NVN -> GL: GLsync handles of this layer, which glWaitSync / glClientWaitSync / glDeleteSync / glIsSync recognize by address; any other GLsync is the system's
typedef struct { uint64_t fence; uint32_t fenced, used; } nsync_t;
static nsync_t g_ns[64];
static nsync_t *ns_of(const void *p) { return (const char *)p >= (const char *)g_ns && (const char *)p < (const char *)(g_ns + 64) ? (nsync_t *)p : NULL; }
uint64_t nvn_gl_sync_to_gl(uint64_t fence, uint32_t fenced) {
    pthread_mutex_lock(&g_mu);
    nsync_t *s = NULL; for (int i = 0; i < 64 && !s; i++) if (!g_ns[i].used) s = &g_ns[i];
    if (s) *s = (nsync_t){fence, fenced, 1};
    pthread_mutex_unlock(&g_mu);
    if (!s) GRED("SyncCreateGLSync: 64 of its GL syncs are alive (the game deletes none?): no more");
    return (uint64_t)(uintptr_t)s;
}
static int ns_wait(const nsync_t *s, uint64_t timeout_ns) { return s->fenced == 2 ? mtl_wait_acq(s->fence, timeout_ns) : mtl_wait(s->fence, timeout_ns); }

// ---------- GL ----------
HOOK(glGetError, GLenum, void) {
    if (g_pend_err) { GLenum e = g_pend_err; g_pend_err = 0; return e; }
    REAL(glGetError); if (!r_) return GL_NO_ERROR;
    FP_IN; GLenum e = r_(); FP_OUT; return e;
}
HOOK(glBindTexture, void, GLenum target, GLuint name) { REAL(glBindTexture); if (!r_) return; FP_IN; r_(target, remap(name)); FP_OUT; }
HOOK(glFramebufferTexture2D, void, GLenum target, GLenum att, GLenum textarget, GLuint tex, GLint level) {
    REAL(glFramebufferTexture2D); if (!r_) return;
    pthread_once(&g_fn_once, fn_load);
    FP_IN;
    GLint fbo = 0; G.GetIntegerv(target == GL_READ_FRAMEBUFFER ? GL_READ_FRAMEBUFFER_BINDING : GL_DRAW_FRAMEBUFFER_BINDING, &fbo);
    EGLContext ctx = G.CurrentContext ? G.CurrentContext() : EGL_NO_CONTEXT;
    pthread_mutex_lock(&g_mu);
    int i = 0; while (i < g_nfba && !(g_fba[i].ctx == ctx && g_fba[i].fbo == (GLuint)fbo && g_fba[i].att == att)) i++;
    if (tex && i == g_nfba && g_nfba < 64) g_nfba++;
    if (tex && i < g_nfba) g_fba[i] = (fbatt_t){ctx, (GLuint)fbo, att, tex, level};
    else if (!tex && i < g_nfba) g_fba[i] = g_fba[--g_nfba];
    GLuint t = ours_of(tex);
    pthread_mutex_unlock(&g_mu);
    r_(target, att, textarget, t, level);
    FP_OUT;
}
HOOK(glDeleteFramebuffers, void, GLsizei n, const GLuint *fbs) {
    REAL(glDeleteFramebuffers); if (!r_) return;
    pthread_once(&g_fn_once, fn_load);
    EGLContext ctx = G.CurrentContext ? G.CurrentContext() : EGL_NO_CONTEXT;
    pthread_mutex_lock(&g_mu);
    for (GLsizei k = 0; k < n && fbs; k++) for (int i = 0; i < g_nfba; i++) if (g_fba[i].ctx == ctx && g_fba[i].fbo == fbs[k]) g_fba[i--] = g_fba[--g_nfba];
    pthread_mutex_unlock(&g_mu);
    FP_IN; r_(n, fbs); FP_OUT;
}
// The game's texture goes, and with it a shared one over it (the NVN texture's image keeps its own reference to the buffer until the game finalizes it)
HOOK(glDeleteTextures, void, GLsizei n, const GLuint *names) {
    REAL(glDeleteTextures); if (!r_) return;
    FP_IN;
    if (atomic_load_explicit(&g_any_share, memory_order_acquire)) {
        pthread_once(&g_fn_once, fn_load);
        pthread_mutex_lock(&g_mu);
        for (GLsizei k = 0; k < n && names; k++) {
            for (int i = 0; i < g_nsh; i++) if (g_sh[i].game == names[k]) { GLOG("GL texture %u deleted: its shared image goes", names[k]); share_free(&g_sh[i]); break; }
            for (int i = 0; i < g_nfba; i++) if (g_fba[i].tex == names[k]) g_fba[i--] = g_fba[--g_nfba];
        }
        pthread_mutex_unlock(&g_mu);
    }
    r_(n, names);
    FP_OUT;
}
// The game's syncs are the system's; this layer's own (SyncCreateGLSync) wait for an NVN fence on the CPU
HOOK(glWaitSync, void, GLsync s, GLbitfield flags, GLuint64 timeout) {
    nsync_t *o = ns_of(s);
    if (o) { if (!ns_wait(o, 5000000000ull)) GRED("glWaitSync on an NVN fence: not reached in 5 s, GL goes on"); return; }
    REAL(glWaitSync); if (!r_) return; FP_IN; r_(s, flags, timeout); FP_OUT;
}
HOOK(glClientWaitSync, GLenum, GLsync s, GLbitfield flags, GLuint64 timeout) {
    nsync_t *o = ns_of(s);
    if (o) return ns_wait(o, 0) ? GL_ALREADY_SIGNALED : ns_wait(o, timeout) ? GL_CONDITION_SATISFIED : GL_TIMEOUT_EXPIRED;
    REAL(glClientWaitSync); if (!r_) return GL_WAIT_FAILED; FP_IN; GLenum r = r_(s, flags, timeout); FP_OUT; return r;
}
HOOK(glDeleteSync, void, GLsync s) {
    nsync_t *o = ns_of(s);
    if (o) { pthread_mutex_lock(&g_mu); o->used = 0; pthread_mutex_unlock(&g_mu); return; }
    REAL(glDeleteSync); if (!r_) return; FP_IN; r_(s); FP_OUT;
}
HOOK(glIsSync, GLboolean, GLsync s) { if (ns_of(s)) return ns_of(s)->used ? GL_TRUE : GL_FALSE; REAL(glIsSync); if (!r_) return GL_FALSE; FP_IN; GLboolean r = r_(s); FP_OUT; return r; }
// GLSL ES takes only constant expressions in a global variable's initializer; the console's GL compiler (desktop GLSL rules) took any. GameMaker's runner passes a project's shaders on
// as they were written: Windswept's wave shader has "vec2 Wave = vec2(uniform_waveX, uniform_waveY);" at file scope, which the system's compiler refuses ("Only consts can be used in
// a global initializer") and the effect drew nothing. Each plain global with an initializer ("[lowp|mediump|highp] type name = expr;", no qualifier, one declarator, no array)
// keeps its declaration, and its assignment goes to the start of main in source order: desktop GLSL runs the initializers before main, and code outside main runs only from it.
// A source with no such global, or no main, goes on as it is
static int gs_id(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_'; }
static char *glsl_globals(const char *src) {   // the new source (malloc), NULL: unchanged
    size_t n = strlen(src);
    char *c = malloc(n + 1); if (!c) return NULL;   // c: the source with its comments and preprocessor lines blanked, offsets kept
    memcpy(c, src, n + 1);
    for (size_t i = 0, bol = 1; i < n; i++) {
        if (c[i] == '/' && c[i + 1] == '/') { while (i < n && c[i] != '\n') c[i++] = ' '; bol = 1; continue; }
        if (c[i] == '/' && c[i + 1] == '*') { c[i] = c[i + 1] = ' '; i += 2; while (i < n && !(c[i] == '*' && c[i + 1] == '/')) { if (c[i] != '\n') c[i] = ' '; i++; } if (i < n) c[i] = c[i + 1] = ' ', i++; continue; }
        if (bol && c[i] == '#') { while (i < n && !(c[i] == '\n' && src[i - 1] != '\\')) { if (c[i] != '\n') c[i] = ' '; i++; } bol = 1; continue; }
        if (c[i] == '\n') bol = 1; else if (c[i] != ' ' && c[i] != '\t' && c[i] != '\r') bol = 0;
    }
    enum { MAXG = 64 };
    struct { size_t s, eq, e, ns, nl; } g[MAXG]; int ng = 0;   // statement start, its '=', its ';'; the name
    size_t main_open = 0; int depth = 0;
    for (size_t i = 0, st = 0; i < n; i++) {
        char ch = c[i];
        if (ch == '{') { if (!depth++) {   // a function's body at file scope: main's?
                size_t k = i; while (k > st && c[k - 1] != ')') k--;
                size_t p = st; while (p < k) { while (p < k && !gs_id(c[p])) p++; size_t w = p; while (p < k && gs_id(c[p])) p++;
                    if (p - w == 4 && !strncmp(c + w, "main", 4)) { size_t q = p; while (q < k && (c[q] == ' ' || c[q] == '\t' || c[q] == '\n' || c[q] == '\r')) q++; if (q < k && c[q] == '(' && !main_open) main_open = i + 1; } }
            } continue; }
        if (ch == '}') { if (depth && !--depth) st = i + 1; continue; }
        if (depth || ch != ';') continue;
        size_t s = st; st = i + 1;
        size_t eq = s, pd = 0; while (eq < i && !(c[eq] == '=' && !pd)) { if (c[eq] == '(') pd++; else if (c[eq] == ')' && pd) pd--; eq++; }
        if (eq >= i || ng == MAXG) continue;
        size_t w[4], wl[4]; int nw = 0, bad = 0;   // the words before '='
        for (size_t p = s; p < eq && !bad;) { if (gs_id(c[p])) { size_t b = p; while (p < eq && gs_id(c[p])) p++; if (nw == 4) bad = 1; else w[nw] = b, wl[nw++] = p - b; } else if (c[p] == ' ' || c[p] == '\t' || c[p] == '\n' || c[p] == '\r') p++; else bad = 1; }
        if (bad || nw < 2) continue;
        int q0 = (wl[0] == 4 && !strncmp(c + w[0], "lowp", 4)) || (wl[0] == 7 && !strncmp(c + w[0], "mediump", 7)) || (wl[0] == 5 && !strncmp(c + w[0], "highp", 5));
        if (nw != 2 + q0 || (c[w[q0]] >= '0' && c[w[q0]] <= '9')) continue;
        static const char *const qual[] = {"const", "uniform", "varying", "attribute", "in", "out", "inout", "layout", "invariant", "precision", "flat", "smooth", "centroid", "buffer", "shared", "struct", "return"};
        for (unsigned k = 0; k < sizeof qual / sizeof *qual; k++) if (strlen(qual[k]) == wl[q0] && !strncmp(c + w[q0], qual[k], wl[q0])) bad = 1;
        pd = 0; for (size_t p = eq + 1; p < i && !bad; p++) { if (c[p] == '(' || c[p] == '[') pd++; else if ((c[p] == ')' || c[p] == ']') && pd) pd--; else if (c[p] == ',' && !pd) bad = 1; else if (c[p] == '=' && c[p + 1] != '=' && c[p - 1] != '=' && c[p - 1] != '!' && c[p - 1] != '<' && c[p - 1] != '>') bad = 1; }
        if (bad) continue;
        g[ng].s = s; g[ng].eq = eq; g[ng].e = i; g[ng].ns = w[nw - 1]; g[ng].nl = wl[nw - 1]; ng++;
    }
    if (!ng || !main_open || main_open < g[ng - 1].e) { free(c); return NULL; }
    size_t add = 0; for (int k = 0; k < ng; k++) add += g[k].nl + 4 + (g[k].e - g[k].eq);
    char *o = malloc(n + add + 2), *op = o; if (!o) { free(c); return NULL; }
    size_t at = 0;
    for (int k = 0; k < ng; k++) { memcpy(op, src + at, g[k].eq - at); op += g[k].eq - at; *op++ = ';'; at = g[k].e + 1; }   // the declaration without its initializer
    memcpy(op, src + at, main_open - at); op += main_open - at; at = main_open;
    for (int k = 0; k < ng; k++) { *op++ = ' '; memcpy(op, src + g[k].ns, g[k].nl); op += g[k].nl; memcpy(op, src + g[k].eq, g[k].e - g[k].eq + 1); op += g[k].e - g[k].eq + 1; }   // " name = expr;"
    memcpy(op, src + at, n - at + 1);
    free(c);
    return o;
}
HOOK(glShaderSource, void, GLuint sh, GLsizei n, const GLchar *const *src, const GLint *len) {
    REAL(glShaderSource); if (!r_) return;
    size_t tot = 0; for (GLsizei i = 0; src && i < n; i++) tot += src[i] ? (len && len[i] >= 0 ? (size_t)len[i] : strlen(src[i])) : 0;
    char *all = src && n > 0 ? malloc(tot + 1) : NULL, *fixed = NULL;
    if (all) { size_t at = 0; for (GLsizei i = 0; i < n; i++) if (src[i]) { size_t l = len && len[i] >= 0 ? (size_t)len[i] : strlen(src[i]); memcpy(all + at, src[i], l); at += l; } all[at] = 0; fixed = glsl_globals(all); }
    if (fixed) {
        static _Atomic int nfix; int k = atomic_fetch_add(&nfix, 1) + 1;
        if (k <= 4 || !(k & (k - 1))) GLOG("glShaderSource: %d shader(s) set global variables in their declarations, which GLSL ES takes only from constants: those assignments run at the start of main", k);
        const GLchar *one = fixed; FP_IN; r_(sh, 1, &one, NULL); FP_OUT;
    } else { FP_IN; r_(sh, n, src, len); FP_OUT; }
    free(fixed); free(all);
}
// A compressed format the system's driver lacks (the console's driver had BC): said once per format, the error kept for the game's glGetError
HOOK(glCompressedTexImage2D, void, GLenum target, GLint level, GLenum fmt, GLsizei w, GLsizei h, GLint border, GLsizei size, const void *data) {
    REAL(glCompressedTexImage2D); if (!r_) return;
    pthread_once(&g_fn_once, fn_load);
    FP_IN; r_(target, level, fmt, w, h, border, size, data); GLenum e = G.GetError ? G.GetError() : 0; FP_OUT;
    if (e) {
        static uint32_t seen[16]; static int nseen; int k = 0;
        pthread_mutex_lock(&g_mu); while (k < nseen && seen[k] != fmt) k++; int fresh = k == nseen && nseen < 16; if (fresh) seen[nseen++] = fmt; pthread_mutex_unlock(&g_mu);
        if (fresh) LOG("[RED] [gl] glCompressedTexImage2D format %#x %dx%d: GL error %#x (the system's OpenGL ES may not have the format)", fmt, w, h, e);
        if (!g_pend_err) g_pend_err = e;
    }
}

// PEANUTS begin: the functions with more than two stack-passed arguments (vkg_wide_wrapped), each under its own name: an extension name the system lacks gets a null pointer
// (eglGetProcAddress). glTexSubImage3D writes the bound texture as glTexSubImage2D does (glBindTexture already gave the driver the shared texture's name); glCopyImageSubData
// names its textures itself, so a texture shared with NVN is copied from / to the texture over the shared image, as glBindTexture does (a renderbuffer's name stays)
#define WIDE_TEXSUB3D(name, fty, last_ty) WIDE(name, GLenum t, GLint l, GLint x, GLint y, GLint z, GLsizei w, GLsizei h, GLsizei d) {                              \
        static fty f_; if (!f_ && !(f_ = (fty)sym(#name))) { GRED(#name ": not in the system's OpenGL ES"); return; }                                            \
        FP_IN; f_(t, l, x, y, z, w, h, d, (GLenum)sa[0], (last_ty)sa[1], (const void *)(uintptr_t)sa[2]); FP_OUT; }
WIDE_TEXSUB3D(glTexSubImage3D, PFNGLTEXSUBIMAGE3DOESPROC, GLenum)
WIDE_TEXSUB3D(glTexSubImage3DOES, PFNGLTEXSUBIMAGE3DOESPROC, GLenum)
WIDE_TEXSUB3D(glCompressedTexSubImage3D, PFNGLCOMPRESSEDTEXSUBIMAGE3DOESPROC, GLsizei)
WIDE_TEXSUB3D(glCompressedTexSubImage3DOES, PFNGLCOMPRESSEDTEXSUBIMAGE3DOESPROC, GLsizei)
#define WIDE_COPYIMAGE(name) WIDE(name, GLuint sn, GLenum st, GLint sl, GLint sx, GLint sy, GLint sz, GLuint dn, GLenum dt) {                                       \
        static PFNGLCOPYIMAGESUBDATAEXTPROC f_; if (!f_ && !(f_ = (PFNGLCOPYIMAGESUBDATAEXTPROC)sym(#name))) { GRED(#name ": not in the system's OpenGL ES"); return; } \
        GLuint s_ = st == GL_RENDERBUFFER ? sn : remap(sn), d_ = dt == GL_RENDERBUFFER ? dn : remap(dn);                                                       \
        FP_IN; f_(s_, st, sl, sx, sy, sz, d_, dt, (GLint)sa[0], (GLint)sa[1], (GLint)sa[2], (GLint)sa[3], (GLsizei)sa[4], (GLsizei)sa[5], (GLsizei)sa[6]); FP_OUT; }
WIDE_COPYIMAGE(glCopyImageSubData)
WIDE_COPYIMAGE(glCopyImageSubDataEXT)
WIDE_COPYIMAGE(glCopyImageSubDataOES)
// PEANUTS end

// The rest of the functions the game calls, forwarded as they are
FWDV(glActiveTexture, (GLenum t), (t))
FWDV(glAttachShader, (GLuint p, GLuint s), (p, s))
FWDV(glBindAttribLocation, (GLuint p, GLuint i, const GLchar *n), (p, i, n))
FWDV(glBindBuffer, (GLenum t, GLuint b), (t, b))
FWDV(glBindFramebuffer, (GLenum t, GLuint f), (t, f))
FWDV(glBindRenderbuffer, (GLenum t, GLuint r), (t, r))
FWDV(glBlendEquation, (GLenum m), (m))
FWDV(glBlendEquationSeparate, (GLenum a, GLenum b), (a, b))
FWDV(glBlendFunc, (GLenum s, GLenum d), (s, d))
FWDV(glBlendFuncSeparate, (GLenum a, GLenum b, GLenum c, GLenum d), (a, b, c, d))
FWDV(glBufferData, (GLenum t, GLsizeiptr n, const void *p, GLenum u), (t, n, p, u))
FWDV(glBufferSubData, (GLenum t, GLintptr o, GLsizeiptr n, const void *p), (t, o, n, p))
FWD(GLenum, glCheckFramebufferStatus, (GLenum t), (t))
FWDV(glClear, (GLbitfield m), (m))
FWDV(glClearColor, (GLfloat r, GLfloat g, GLfloat b, GLfloat a), (r, g, b, a))
FWDV(glColorMask, (uint32_t r, uint32_t g, uint32_t b, uint32_t a), (r, g, b, a))
FWDV(glCompileShader, (GLuint s), (s))
FWD(GLuint, glCreateProgram, (void), ())
FWD(GLuint, glCreateShader, (GLenum t), (t))
FWDV(glDeleteBuffers, (GLsizei n, const GLuint *b), (n, b))
FWDV(glDeleteProgram, (GLuint p), (p))
FWDV(glDeleteRenderbuffers, (GLsizei n, const GLuint *r), (n, r))
FWDV(glDeleteShader, (GLuint s), (s))
FWDV(glDepthFunc, (GLenum f), (f))
FWDV(glDepthMask, (uint32_t f), (f))
FWDV(glDisable, (GLenum c), (c))
FWDV(glDisableVertexAttribArray, (GLuint i), (i))
FWDV(glDrawArrays, (GLenum m, GLint f, GLsizei n), (m, f, n))
FWDV(glDrawElements, (GLenum m, GLsizei n, GLenum t, const void *i), (m, n, t, i))
FWDV(glEnable, (GLenum c), (c))
FWDV(glEnableVertexAttribArray, (GLuint i), (i))
FWD(GLsync, glFenceSync, (GLenum c, GLbitfield f), (c, f))
FWDV(glFinish, (void), ())
FWDV(glFlush, (void), ())
FWDV(glFramebufferRenderbuffer, (GLenum t, GLenum a, GLenum rt, GLuint r), (t, a, rt, r))
FWDV(glGenBuffers, (GLsizei n, GLuint *b), (n, b))
FWDV(glGenFramebuffers, (GLsizei n, GLuint *f), (n, f))
FWDV(glGenRenderbuffers, (GLsizei n, GLuint *r), (n, r))
FWDV(glGenTextures, (GLsizei n, GLuint *t), (n, t))
FWDV(glGenerateMipmap, (GLenum t), (t))
FWDV(glGetActiveUniform, (GLuint p, GLuint i, GLsizei n, GLsizei *len, GLint *sz, GLenum *ty, GLchar *name), (p, i, n, len, sz, ty, name))
FWDV(glGetFloatv, (GLenum p, GLfloat *v), (p, v))
FWDV(glGetFramebufferAttachmentParameteriv, (GLenum t, GLenum a, GLenum p, GLint *v), (t, a, p, v))
FWDV(glGetIntegerv, (GLenum p, GLint *v), (p, v))
FWDV(glGetProgramInfoLog, (GLuint p, GLsizei n, GLsizei *len, GLchar *log), (p, n, len, log))
FWDV(glGetProgramiv, (GLuint p, GLenum q, GLint *v), (p, q, v))
FWDV(glGetRenderbufferParameteriv, (GLenum t, GLenum p, GLint *v), (t, p, v))
FWDV(glGetShaderInfoLog, (GLuint s, GLsizei n, GLsizei *len, GLchar *log), (s, n, len, log))
FWDV(glGetShaderiv, (GLuint s, GLenum q, GLint *v), (s, q, v))
FWD(const GLubyte *, glGetString, (GLenum n), (n))
FWDV(glGetTexParameteriv, (GLenum t, GLenum p, GLint *v), (t, p, v))
FWD(GLint, glGetUniformLocation, (GLuint p, const GLchar *n), (p, n))
FWD(GLboolean, glIsFramebuffer, (GLuint f), (f))
FWD(GLboolean, glIsProgram, (GLuint p), (p))
FWD(GLboolean, glIsRenderbuffer, (GLuint r), (r))
FWDV(glLinkProgram, (GLuint p), (p))
FWDV(glPixelStorei, (GLenum p, GLint v), (p, v))
FWDV(glReadPixels, (GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum t, void *p), (x, y, w, h, f, t, p))
FWDV(glReleaseShaderCompiler, (void), ())
FWDV(glRenderbufferStorage, (GLenum t, GLenum f, GLsizei w, GLsizei h), (t, f, w, h))
FWDV(glScissor, (GLint x, GLint y, GLsizei w, GLsizei h), (x, y, w, h))
FWDV(glStencilFunc, (GLenum f, GLint r, GLuint m), (f, r, m))
FWDV(glStencilMask, (GLuint m), (m))
FWDV(glStencilOp, (GLenum a, GLenum b, GLenum c), (a, b, c))
FWDV(glTexImage2D, (GLenum t, GLint l, GLint ifmt, GLsizei w, GLsizei h, GLint b, GLenum f, GLenum ty, const void *p), (t, l, ifmt, w, h, b, f, ty, p))
FWDV(glTexParameteri, (GLenum t, GLenum p, GLint v), (t, p, v))
FWDV(glTexStorage2D, (GLenum t, GLsizei l, GLenum f, GLsizei w, GLsizei h), (t, l, f, w, h))
FWDV(glTexSubImage2D, (GLenum t, GLint l, GLint x, GLint y, GLsizei w, GLsizei h, GLenum f, GLenum ty, const void *p), (t, l, x, y, w, h, f, ty, p))
FWDV(glUniform1f, (GLint l, GLfloat a), (l, a))
FWDV(glUniform1fv, (GLint l, GLsizei n, const GLfloat *v), (l, n, v))
FWDV(glUniform1i, (GLint l, GLint a), (l, a))
FWDV(glUniform1iv, (GLint l, GLsizei n, const GLint *v), (l, n, v))
FWDV(glUniform2f, (GLint l, GLfloat a, GLfloat b), (l, a, b))
FWDV(glUniform2fv, (GLint l, GLsizei n, const GLfloat *v), (l, n, v))
FWDV(glUniform3fv, (GLint l, GLsizei n, const GLfloat *v), (l, n, v))
FWDV(glUniform4fv, (GLint l, GLsizei n, const GLfloat *v), (l, n, v))
FWDV(glUniformMatrix4fv, (GLint l, GLsizei n, uint32_t tr, const GLfloat *v), (l, n, tr, v))
FWDV(glUseProgram, (GLuint p), (p))
FWDV(glVertexAttribPointer, (GLuint i, GLint sz, GLenum t, uint32_t norm, GLsizei st, const void *p), (i, sz, t, norm, st, p))
FWDV(glViewport, (GLint x, GLint y, GLsizei w, GLsizei h), (x, y, w, h))

// Every other GL name the game asks for that the system's OpenGL ES has: a stub of its own that runs the system's function as it is, on the big host stack (the registers and two
// stack slots carried over). The functions the code reaches through its GOT (loader_census.py) are wrapped above; Scaleform also keeps pointers in objects of its own and calls
// them from there (glGetStringi at main+0xdb497c, through a table at +0x258), which no census of GOT loads sees, so a name left null crashed the first frame (strlen of NULL).
// They run with the host's FPCR, as the wrapped ones do: the driver may compile shader variants inside draws and dispatches that come this way (glDrawElementsInstanced,
// glDrawRangeElements, glDispatchCompute) and inside glProgramBinary. The entry keeps the caller's two stack slots at its own sp for dm_bigstack_enter (a 9th and 10th integer
// argument), sets FPCR 0 unless DM_VK_GUEST_FPCR=1 (vka_gl_fwd_fp), calls the function through the big host stack and puts the caller's FPCR back; x0 / d0-d3 come back untouched.
// A function with more than two stack-passed arguments cannot come this way (fwd_wide below)
#define NFWD 4096   // a glad loader asks for every name it knows (GameMaker's runner: 459 GL names in main, Digimon's loader 2,956); each the system has takes a stub
void *vka_gl_fwd[NFWD] __attribute__((visibility("hidden")));
int vka_gl_fwd_fp __attribute__((visibility("hidden")));   // 1: the stubs set the host's FPCR around the call (set before the first stub is handed out)
extern const char vka_gl_fwd_stubs[];   // 8 bytes a stub: mov x9, #k; b vka_gl_fwd_entry
__asm__(".text\n.p2align 2\n" PLAT_ASM_SYM(vka_gl_fwd_entry) ":\n"
        "    adrp x16, " PLAT_ASM_PAGE(vka_gl_fwd) "\n    add x16, x16, " PLAT_ASM_PAGEOFF(vka_gl_fwd) "\n    ldr x16, [x16, x9, lsl #3]\n"
        "    sub sp, sp, #48\n    stp x29, x30, [sp, #32]\n    add x29, sp, #32\n    str x19, [sp, #16]\n"
        "    ldp x9, x10, [sp, #48]\n    stp x9, x10, [sp, #0]\n"   // the caller's two stack slots, at the sp dm_bigstack_enter sees
        "    mrs x19, fpcr\n"
        "    adrp x9, " PLAT_ASM_PAGE(vka_gl_fwd_fp) "\n    add x9, x9, " PLAT_ASM_PAGEOFF(vka_gl_fwd_fp) "\n    ldr w9, [x9]\n"
        "    cbz w9, 1f\n    cbz x19, 1f\n    msr fpcr, xzr\n"
        "1:  bl " PLAT_ASM_SYM(dm_bigstack_enter) "\n"
        "    mrs x9, fpcr\n    cmp x9, x19\n    b.eq 2f\n    msr fpcr, x19\n"
        "2:  ldr x19, [sp, #16]\n    ldp x29, x30, [sp, #32]\n    add sp, sp, #48\n    ret\n"
        ".p2align 3\n.globl " PLAT_ASM_SYM(vka_gl_fwd_stubs) "\n" PLAT_ASM_HIDDEN " " PLAT_ASM_SYM(vka_gl_fwd_stubs) "\n" PLAT_ASM_SYM(vka_gl_fwd_stubs) ":\n"
        ".set vka_gl_fwd_k, 0\n.rept 4096\n    mov x9, #vka_gl_fwd_k\n    b " PLAT_ASM_SYM(vka_gl_fwd_entry) "\n.set vka_gl_fwd_k, vka_gl_fwd_k + 1\n.endr\n");
// The OpenGL ES 3.2 functions and extensions with more than two stack-passed arguments, which the stub cannot carry (vka_glattr.h): the wrapped ones are served above, and reach
// this only when the system lacks them; the others get a null pointer   // PEANUTS: the table moved to vka_glattr.h, its wrapped names served by WIDE
static int fwd_wide(const char *name) { return vkg_wide_is_refused(name); }
static char g_fwd_name[NFWD][64]; static int g_nfwd;   // copies: a game may build the names it asks for in a buffer it reuses
static void *fwd_of(const char *name) {   // caller holds g_mu
    if (strlen(name) >= sizeof *g_fwd_name) { LOG("[RED] [gl] eglGetProcAddress(%.60s...): name too long to forward: a null pointer", name); return NULL; }
    for (int i = 0; i < g_nfwd; i++) if (!strcmp(g_fwd_name[i], name)) return (void *)(vka_gl_fwd_stubs + 8 * i);
    vka_gl_fwd_fp = !vka_fp_guest();   // (before any stub is handed out)
    if (vkg_wide_is_wrapped(name)) return NULL;   // PEANUTS: a wrapped wide name the system lacks (eglGetProcAddress)
    if (fwd_wide(name)) { LOG("[RED] [gl] eglGetProcAddress(%s): more than ten integer arguments, which the plain forward cannot carry: a null pointer", name); return NULL; }
    void *f = sym(name);
    if (!f) return NULL;
    if (g_nfwd == NFWD) { GRED("more than %d GL names forwarded as they are: %s gets a null pointer", NFWD, name); return NULL; }
    strcpy(g_fwd_name[g_nfwd], name); vka_gl_fwd[g_nfwd] = f;
    return (void *)(vka_gl_fwd_stubs + 8 * g_nfwd++);
}

// eglGetProcAddress: the GL names above from the host's import table, then the system's functions as they are; a name the system lacks gets a null pointer
HOOK(eglGetProcAddress, void *, const char *name) {
    static const hle_ent *sec; static unsigned long sz; static int asked, wrapped, plain, missing;
    if (!sec) sec = (const hle_ent *)plat_table("swhle", &sz);
    void *fn = NULL; int gl = name && ((name[0] == 'g' && name[1] == 'l') || !strncmp(name, "egl", 3));   // EGL names too: eglSwapInterval, and this layer's own (the window's)
    if (gl) for (unsigned long i = 0; sec && i < sz / sizeof *sec && !fn; i++) if (!strcmp(sec[i].name, name)) fn = sec[i].fn;
    pthread_mutex_lock(&g_mu);
    asked++;
    if (fn && vkg_wide_is_wrapped(name)) { FP_IN; if (!sym(name)) fn = NULL; FP_OUT; }   // PEANUTS: a wide wrapper serves only a name the system has (an extension's null pointer says it is absent)
    if (fn) wrapped++;
    else if (gl) { FP_IN; fn = fwd_of(name); FP_OUT; if (fn) plain++; else missing++; }
    if (asked % 128 == 0) GLOG("eglGetProcAddress: %d names asked: %d wrapped, %d forwarded as they are, %d the system's OpenGL ES lacks (null)", asked, wrapped, plain, missing);
    pthread_mutex_unlock(&g_mu);
    return fn;
}
