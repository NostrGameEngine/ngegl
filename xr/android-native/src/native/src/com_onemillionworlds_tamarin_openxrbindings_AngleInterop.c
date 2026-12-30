/* JNI bridge for AngleInterop.queryNativeHandles.
 *
 * Loads eglQueryNativeHandlesJME at runtime via eglGetProcAddress so the
 * binding stays loadable when the optional ANGLE entry point is absent.
 * Never links libEGL at build time.
 */
#include <jni.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#ifdef __ANDROID__
#include <android/log.h>
#define TAG "AngleInterop"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)
#else
#define LOGI(...) ((void)0)
#define LOGE(...) ((void)0)
#endif

/* Mirrors the EGL_JME_angle_native_handles ABI.
 * EGLint is int32_t on every platform ANGLE supports. */
typedef struct EGLJmeNativeHandles {
    int32_t  version;
    int32_t  backend;
    void    *d3d11Device;
    void    *d3d11DeviceContext;
    void    *d3d12Device;
    void    *d3d12CommandQueue;
    void    *vkInstance;
    void    *vkPhysicalDevice;
    void    *vkDevice;
    void    *vkQueue;
    int32_t  vkQueueFamilyIndex;
    int32_t  vkQueueIndex;
} EGLJmeNativeHandles;

#define EGL_JME_NATIVE_HANDLES_VERSION_1 1

typedef void *(*eglGetProcAddress_fn)(const char *);

static eglGetProcAddress_fn load_eglGetProcAddress(void) {
#ifdef _WIN32
    /* Query the same EGL instance that created the renderer's context. */
    HMODULE egl = GetModuleHandleW(L"libEGL.dll");
    return egl ? (eglGetProcAddress_fn)GetProcAddress(egl, "eglGetProcAddress") : NULL;
#elif defined(__ANDROID__)
    /* On Android libEGL is always present; direct link is fine, but keep the
     * dynamic path for symmetry and testability. */
    void *lib = dlopen("libEGL.so", RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        return NULL;
    }
    return (eglGetProcAddress_fn)dlsym(lib, "eglGetProcAddress");
#else
    static const char *names[] = {"libEGL.so.1", "libEGL.so", NULL};
    for (int i = 0; names[i] != NULL; i++) {
        void *lib = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
        if (lib) {
            eglGetProcAddress_fn p =
                (eglGetProcAddress_fn)dlsym(lib, "eglGetProcAddress");
            if (p) {
                return p;
            }
            dlclose(lib);
        }
    }
    /* Last resort: the process may already have EGL symbols loaded. */
    {
        void *self = dlopen(NULL, RTLD_NOW | RTLD_LOCAL);
        if (self) {
            eglGetProcAddress_fn p =
                (eglGetProcAddress_fn)dlsym(self, "eglGetProcAddress");
            if (p) {
                return p;
            }
        }
    }
    return NULL;
#endif
}

JNIEXPORT jboolean JNICALL
Java_com_onemillionworlds_tamarin_openxrbindings_AngleInterop_isMultiviewEntryPointAvailable(
        JNIEnv *env, jclass cls) {
    eglGetProcAddress_fn getProc = load_eglGetProcAddress();
    return getProc && getProc("glFramebufferTextureMultiviewOVR") ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_onemillionworlds_tamarin_openxrbindings_AngleInterop_framebufferTextureMultiview(
        JNIEnv *env, jclass cls, jint target, jint attachment, jint texture, jint level,
        jint baseViewIndex, jint views) {
    typedef void (*attach_fn)(unsigned int, unsigned int, unsigned int, int, int, int);
    eglGetProcAddress_fn getProc = load_eglGetProcAddress();
    attach_fn attach = getProc ? (attach_fn)getProc("glFramebufferTextureMultiviewOVR") : NULL;
    if (!attach) {
        jclass error = (*env)->FindClass(env, "java/lang/UnsupportedOperationException");
        if (error) (*env)->ThrowNew(env, error, "glFramebufferTextureMultiviewOVR is unavailable");
        return;
    }
    attach((unsigned int)target, (unsigned int)attachment, (unsigned int)texture,
            level, baseViewIndex, views);
}

JNIEXPORT jboolean JNICALL
Java_com_onemillionworlds_tamarin_openxrbindings_AngleInterop_isMultiviewMultisampleEntryPointAvailable(
        JNIEnv *env, jclass cls) {
    eglGetProcAddress_fn getProc = load_eglGetProcAddress();
    return getProc && getProc("glFramebufferTextureMultisampleMultiviewOVR") ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_onemillionworlds_tamarin_openxrbindings_AngleInterop_framebufferTextureMultisampleMultiview(
        JNIEnv *env, jclass cls, jint target, jint attachment, jint texture, jint level,
        jint samples, jint baseViewIndex, jint views) {
    typedef void (*attach_fn)(unsigned int, unsigned int, unsigned int, int, int, int, int);
    eglGetProcAddress_fn getProc = load_eglGetProcAddress();
    attach_fn attach = getProc ? (attach_fn)getProc("glFramebufferTextureMultisampleMultiviewOVR") : NULL;
    if (!attach) {
        jclass error = (*env)->FindClass(env, "java/lang/UnsupportedOperationException");
        if (error) (*env)->ThrowNew(env, error, "glFramebufferTextureMultisampleMultiviewOVR is unavailable");
        return;
    }
    attach((unsigned int)target, (unsigned int)attachment, (unsigned int)texture,
            level, samples, baseViewIndex, views);
}

/*
 * Class:     com_onemillionworlds_tamarin_openxrbindings_AngleInterop
 * Method:    nqueryNativeHandles
 * Signature: (J)Lcom/onemillionworlds/tamarin/openxrbindings/AngleInterop$AngleNativeHandles;
 */
JNIEXPORT jobject JNICALL
Java_com_onemillionworlds_tamarin_openxrbindings_AngleInterop_nqueryNativeHandles(
    JNIEnv *env, jclass cls, jlong display) {

    if (display == 0) {
        return NULL;
    }

    eglGetProcAddress_fn eglGetProcAddress = load_eglGetProcAddress();
    if (!eglGetProcAddress) {
        LOGI("eglGetProcAddress not found, EGL_JME extension unavailable");
        return NULL;
    }

    typedef unsigned int (*query_fn)(void *, EGLJmeNativeHandles *);
    query_fn query = (query_fn)eglGetProcAddress("eglQueryNativeHandlesJME");
    if (!query) {
        LOGI("eglQueryNativeHandlesJME not present");
        return NULL;
    }

    EGLJmeNativeHandles h;
    memset(&h, 0, sizeof(h));
    h.version = EGL_JME_NATIVE_HANDLES_VERSION_1;

    if (!query((void *)(intptr_t)display, &h)) {
        LOGE("eglQueryNativeHandlesJME failed");
        return NULL;
    }

    jclass handlesCls = (*env)->FindClass(
        env, "com/onemillionworlds/tamarin/openxrbindings/AngleInterop$AngleNativeHandles");
    if (!handlesCls) {
        return NULL;
    }
    jmethodID ctor = (*env)->GetMethodID(env, handlesCls, "<init>", "(IJJJJJJJJII)V");
    if (!ctor) {
        return NULL;
    }

    return (*env)->NewObject(env, handlesCls, ctor,
        (jint)h.backend,
        (jlong)(intptr_t)h.d3d11Device,
        (jlong)(intptr_t)h.d3d11DeviceContext,
        (jlong)(intptr_t)h.d3d12Device,
        (jlong)(intptr_t)h.d3d12CommandQueue,
        (jlong)(intptr_t)h.vkInstance,
        (jlong)(intptr_t)h.vkPhysicalDevice,
        (jlong)(intptr_t)h.vkDevice,
        (jlong)(intptr_t)h.vkQueue,
        (jint)h.vkQueueFamilyIndex,
        (jint)h.vkQueueIndex);
}
