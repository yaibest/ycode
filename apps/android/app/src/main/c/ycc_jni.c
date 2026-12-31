/* The JNI bridge between the Android app and include/ycode_client.h (plan 17 step 6): one Kotlin object
 * (best.yai.ycode.client.Native) whose external functions land here, each a call into the library. Every string crosses
 * as a byte array of UTF-8 (JNI's own strings are "modified UTF-8": a character past U+FFFF, an emoji in a device's
 * name or a file's path, would not survive them). Nothing is decided here: the library does the work, the app draws.
 *
 * Calls back into Kotlin: wake (the views changed; from the library's thread) and the two secret callbacks (the
 * Keystore; from the library's thread and from ycc_open). The library's threads are attached to the VM once and
 * detached when they end (a pthread key's destructor); each callback runs in a local frame of its own, so references
 * do not pile up on a thread that never returns to Java. */
#include <jni.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <android/log.h>
#include "ycode_client.h"
#include "yremote_jni.h"

static JavaVM *vm;
static jclass native_cls;           /* a global reference to best.yai.ycode.client.Native */
static jmethodID m_wake, m_put, m_get;
static ycc *C;                      /* the one library of the process (ycc_open gives NULL a second time) */
static pthread_key_t attached;
static pthread_once_t attached_once = PTHREAD_ONCE_INIT;

#define TERM_READ_MAX (64 << 10)    /* a terminal read's most bytes per call (the app calls again while it is full) */

static void detach(void *env) { (void)env; if (vm) (*vm)->DetachCurrentThread(vm); }
static void make_key(void) { pthread_key_create(&attached, detach); }

/* the calling thread's env, attaching a thread of the library's the first time */
static JNIEnv *env_here(void) {
    JNIEnv *e = NULL;
    if ((*vm)->GetEnv(vm, (void **)&e, JNI_VERSION_1_6) == JNI_OK) return e;
    JavaVMAttachArgs a = { JNI_VERSION_1_6, "ycode-client", NULL };
    if ((*vm)->AttachCurrentThread(vm, &e, &a) != JNI_OK) return NULL;
    pthread_once(&attached_once, make_key);
    pthread_setspecific(attached, e);
    return e;
}

static void clear_exception(JNIEnv *e) {
    if ((*e)->ExceptionCheck(e)) { (*e)->ExceptionDescribe(e); (*e)->ExceptionClear(e); }
}

/* a byte array as a C string (malloc'd, NUL ended; NULL for a null array); free it */
static char *cstr(JNIEnv *e, jbyteArray a, size_t *len) {
    if (!a) { if (len) *len = 0; return NULL; }
    jsize n = (*e)->GetArrayLength(e, a);
    char *s = malloc((size_t)n + 1);
    if (!s) abort();   /* (a small allocation failing: fatal, as everywhere in ycode) */
    (*e)->GetByteArrayRegion(e, a, 0, n, (jbyte *)s);
    s[n] = 0;
    if (len) *len = (size_t)n;
    return s;
}

static jbyteArray bytes_of(JNIEnv *e, const void *p, size_t n) {
    jbyteArray a = (*e)->NewByteArray(e, (jsize)n);
    if (a && n) (*e)->SetByteArrayRegion(e, a, 0, (jsize)n, (const jbyte *)p);
    return a;
}

/* ---- the library's callbacks ---- */

static void on_wake(void *user) {
    (void)user;
    JNIEnv *e = env_here();
    if (!e) return;
    (*e)->CallStaticVoidMethod(e, native_cls, m_wake);
    clear_exception(e);
}

static bool on_put(void *user, const char *name, const char *value) {
    (void)user;
    JNIEnv *e = env_here();
    if (!e || (*e)->PushLocalFrame(e, 4) != 0) return false;
    jbyteArray n = bytes_of(e, name, strlen(name));
    jbyteArray v = value ? bytes_of(e, value, strlen(value)) : NULL;
    jboolean ok = (*e)->CallStaticBooleanMethod(e, native_cls, m_put, n, v);
    clear_exception(e);
    (*e)->PopLocalFrame(e, NULL);
    return ok;
}

static bool on_get(void *user, const char *name, char *out, size_t cap) {
    (void)user;
    JNIEnv *e = env_here();
    if (!e || !cap || (*e)->PushLocalFrame(e, 4) != 0) return false;
    jbyteArray n = bytes_of(e, name, strlen(name));
    jbyteArray v = (jbyteArray)(*e)->CallStaticObjectMethod(e, native_cls, m_get, n);
    clear_exception(e);
    bool ok = false;
    if (v) {
        jsize len = (*e)->GetArrayLength(e, v);
        if ((size_t)len < cap) {
            (*e)->GetByteArrayRegion(e, v, 0, len, (jbyte *)out);
            out[len] = 0;
            ok = true;
        }
    }
    (*e)->PopLocalFrame(e, NULL);
    return ok;
}

JNIEXPORT jint JNI_OnLoad(JavaVM *jvm, void *reserved) {
    (void)reserved;
    vm = jvm;
    JNIEnv *e;
    if ((*vm)->GetEnv(vm, (void **)&e, JNI_VERSION_1_6) != JNI_OK) return JNI_ERR;
    jclass c = (*e)->FindClass(e, "best/yai/ycode/client/Native");
    if (!c) return JNI_ERR;
    native_cls = (*e)->NewGlobalRef(e, c);
    m_wake = (*e)->GetStaticMethodID(e, c, "onWake", "()V");
    m_put = (*e)->GetStaticMethodID(e, c, "secretPut", "([B[B)Z");
    m_get = (*e)->GetStaticMethodID(e, c, "secretGet", "([B)[B");
    if (!m_wake || !m_put || !m_get) return JNI_ERR;
    return yremote_jni_load(jvm);   /* (yremote-kit's bridge, in this library too) */
}

/* ---- the functions (Native.kt) ---- */

#define FN(ret, name) JNIEXPORT ret JNICALL Java_best_yai_ycode_client_Native_##name

FN(jboolean, open)(JNIEnv *e, jclass k, jbyteArray dir, jbyteArray name, jbyteArray build) {
    (void)k;
    if (C) return JNI_TRUE;
    char *d = cstr(e, dir, NULL), *n = cstr(e, name, NULL), *b = cstr(e, build, NULL);
    ycc_options o = { d, n, b, on_wake, NULL, on_put, on_get };
    C = ycc_open(&o);
    free(d); free(n); free(b);
    if (!C) __android_log_print(ANDROID_LOG_ERROR, "ycode", "ycc_open failed");
    return C != NULL;
}

FN(void, close)(JNIEnv *e, jclass k) { (void)e; (void)k; if (C) { ycc_close(C); C = NULL; } }

FN(jboolean, cmd)(JNIEnv *e, jclass k, jbyteArray json) {
    (void)k;
    if (!C || !json) return JNI_FALSE;
    size_t n;
    char *s = cstr(e, json, &n);
    bool ok = ycc_cmd(C, s, n);
    free(s);
    return ok;
}

FN(jboolean, use)(JNIEnv *e, jclass k, jbyteArray key) {
    (void)k;
    if (!C || !key) return JNI_FALSE;
    char *s = cstr(e, key, NULL);
    bool ok = ycc_use(C, s);
    free(s);
    return ok;
}

FN(void, drop)(JNIEnv *e, jclass k, jbyteArray key) {
    (void)k;
    if (!C || !key) return;
    char *s = cstr(e, key, NULL);
    ycc_drop(C, s);
    free(s);
}

FN(jbyteArray, nextChange)(JNIEnv *e, jclass k) {
    (void)k;
    char key[YCC_KEY_MAX];
    if (!C || !ycc_next_change(C, key, sizeof key)) return NULL;
    return bytes_of(e, key, strlen(key));
}

/* a used key's document, its version into ver[0]; null when not written yet */
FN(jbyteArray, view)(JNIEnv *e, jclass k, jbyteArray key, jlongArray ver) {
    (void)k;
    if (!C || !key) return NULL;
    char *s = cstr(e, key, NULL);
    size_t len = 0;
    uint64_t v = 0;
    char *doc = ycc_view(C, s, &len, &v);
    free(s);
    if (!doc) return NULL;
    jbyteArray out = bytes_of(e, doc, len);
    ycc_free(doc);
    if (ver && (*e)->GetArrayLength(e, ver) > 0) { jlong jv = (jlong)v; (*e)->SetLongArrayRegion(e, ver, 0, 1, &jv); }
    return out;
}

/* the grant (a secret): its copy here wiped before it is given back */
FN(jbyteArray, deskTake)(JNIEnv *e, jclass k, jint seq) {
    (void)k;
    size_t len = 0;
    char *s = C ? ycc_desk_take(C, (int)seq, &len) : NULL;
    if (!s) return NULL;
    jbyteArray out = bytes_of(e, s, len);
    volatile char *w = s;
    for (size_t i = 0; i < len; i++) w[i] = 0;
    ycc_free(s);
    return out;
}

FN(jbyteArray, bytes)(JNIEnv *e, jclass k, jbyteArray key) {
    (void)k;
    if (!C || !key) return NULL;
    char *s = cstr(e, key, NULL);
    size_t len = 0;
    void *p = ycc_bytes(C, s, &len);
    free(s);
    if (!p) return NULL;
    jbyteArray out = bytes_of(e, p, len);
    ycc_free(p);
    return out;
}

FN(jbyteArray, stats)(JNIEnv *e, jclass k) {
    (void)k;
    if (!C) return NULL;
    char *s = ycc_stats(C);
    if (!s) return NULL;
    jbyteArray out = bytes_of(e, s, strlen(s));
    ycc_free(s);
    return out;
}

/* needs no library: any thread (the editor colors off the main one) */
FN(jbyteArray, highlight)(JNIEnv *e, jclass k, jbyteArray lang, jbyteArray code) {
    (void)k;
    if (!code) return NULL;
    size_t n, out_len = 0;
    char *l = cstr(e, lang, NULL), *c = cstr(e, code, &n);
    char *j = ycc_highlight(l, c, n, &out_len);
    free(l); free(c);
    if (!j) return NULL;
    jbyteArray out = bytes_of(e, j, out_len);
    ycc_free(j);
    return out;
}

FN(jboolean, attach)(JNIEnv *e, jclass k, jlong thread, jlong project, jint seq, jint kind, jbyteArray name, jbyteArray data) {
    (void)k;
    if (!C || !data) return JNI_FALSE;
    size_t n;
    char *nm = cstr(e, name, NULL), *d = cstr(e, data, &n);
    bool ok = ycc_attach(C, thread, project, seq, kind, nm, d, n);
    free(nm); free(d);
    return ok;
}

FN(jboolean, termOpen)(JNIEnv *e, jclass k, jlong root, jint idx, jlong at, jint cols, jint rows) {
    (void)e; (void)k;
    return C && ycc_term_open_at(C, root, idx, at, cols, rows);
}

FN(jboolean, termInput)(JNIEnv *e, jclass k, jlong root, jint idx, jbyteArray bytes) {
    (void)k;
    if (!C || !bytes) return JNI_FALSE;
    size_t n;
    char *b = cstr(e, bytes, &n);
    bool ok = n ? ycc_term_input(C, root, idx, b, n) : true;
    free(b);
    return ok;
}

FN(jboolean, termResize)(JNIEnv *e, jclass k, jlong root, jint idx, jint cols, jint rows) {
    (void)e; (void)k;
    return C && ycc_term_resize(C, root, idx, cols, rows);
}

FN(jboolean, termClose)(JNIEnv *e, jclass k, jlong root, jint idx) {
    (void)e; (void)k;
    return C && ycc_term_close(C, root, idx);
}

/* the bytes not taken yet (at most 64 KB); info[0] 1 when the shell ended, info[1] its status */
FN(jbyteArray, termRead)(JNIEnv *e, jclass k, jlong root, jint idx, jintArray info) {
    (void)k;
    if (!C) return NULL;
    static char buf[TERM_READ_MAX];   /* (the main thread's only: terminals are read there) */
    bool exited = false;
    int status = 0;
    size_t n = ycc_term_read(C, root, idx, buf, sizeof buf, &exited, &status);
    if (info && (*e)->GetArrayLength(e, info) >= 2) { jint v[2] = { exited, status }; (*e)->SetIntArrayRegion(e, info, 0, 2, v); }
    return bytes_of(e, buf, n);
}
