/* FTP server bridge.  ftp_serve_for() blocks, so it runs in a detached
 * pthread; one heap job owns the copied root/user/pass and the stop flag.
 * A static mutex protects the single current job and its refcount.  The
 * server publishes its bound port right after bind, which lets ftpStart
 * report the real address (also for an ephemeral port). */
#include "ej_jni_util.h"
#include "ftp_server.h"

#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

typedef struct {
    ftp_config cfg;
    char root[4096];
    char user[128];
    char pass[128];
    volatile int stop;
    volatile int bound_port;
    volatile int live;          /* 1 while the worker may touch the job */
    unsigned long requests;
    int refs;                   /* g_ftp + worker */
} ftp_job;

static pthread_mutex_t g_ftp_lock = PTHREAD_MUTEX_INITIALIZER;
static ftp_job *g_ftp;          /* guarded by g_ftp_lock */

/* Copy a nullable JNI string into a stack buffer (NULL -> "").  Returns 0 on
 * success, -1 when the VM cannot give UTF chars or the value does not fit. */
static int jstr_copy(JNIEnv *env, jstring js, char *buf, size_t cap) {
    buf[0] = '\0';
    if (!js) return 0;
    const char *s = (*env)->GetStringUTFChars(env, js, NULL);
    if (!s) return -1;
    size_t n = strlen(s);
    if (n >= cap) {
        (*env)->ReleaseStringUTFChars(env, js, s);
        return -1;
    }
    memcpy(buf, s, n + 1);
    (*env)->ReleaseStringUTFChars(env, js, s);
    return 0;
}

static jstring start_error(JNIEnv *env, const char *msg) {
    char buf[256];
    snprintf(buf, sizeof(buf), "{\"status\":-1,\"error\":\"%s\"}", msg);
    return ej_jstr(env, buf);
}

/* Escape a path for a JSON string value; truncates instead of splitting an
 * escape.  Only used for the informational status report. */
static void json_escape(char *dst, size_t cap, const char *src) {
    size_t o = 0;
    if (!cap) return;
    for (size_t i = 0; src[i] && o + 7 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            dst[o++] = '\\'; dst[o++] = (char)c;
        } else if (c == '\n') { dst[o++] = '\\'; dst[o++] = 'n'; }
        else if (c == '\r') { dst[o++] = '\\'; dst[o++] = 'r'; }
        else if (c == '\t') { dst[o++] = '\\'; dst[o++] = 't'; }
        else if (c < 0x20) {
            int n = snprintf(dst + o, cap - o, "\\u%04x", (unsigned)c);
            if (n <= 0) break;
            o += (size_t)n;
        } else {
            dst[o++] = (char)c;
        }
    }
    dst[o] = '\0';
}

/* First up, non-loopback IPv4 address; falls back to 127.0.0.1.  Returns 1
 * when a LAN address was found, 0 for the loopback fallback. */
static int local_ipv4(char out[INET_ADDRSTRLEN]) {
    struct ifaddrs *ifa = NULL;
    int found = 0;
    if (getifaddrs(&ifa) == 0) {
        for (struct ifaddrs *p = ifa; p; p = p->ifa_next) {
            if (!p->ifa_addr || p->ifa_addr->sa_family != AF_INET) continue;
            if (!(p->ifa_flags & IFF_UP) || (p->ifa_flags & IFF_LOOPBACK)) continue;
            const struct sockaddr_in *sin = (const struct sockaddr_in *)(const void *)p->ifa_addr;
            if (inet_ntop(AF_INET, &sin->sin_addr, out, INET_ADDRSTRLEN)) {
                found = 1;
                break;
            }
        }
        freeifaddrs(ifa);
    }
    if (!found) snprintf(out, INET_ADDRSTRLEN, "127.0.0.1");
    return found;
}

static void nap_ms(long ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
}

static void ftp_unref_locked(ftp_job *j) {
    if (j && --j->refs == 0) free(j);
}

static void *ftp_worker(void *arg) {
    ftp_job *j = arg;
    (void)ftp_serve_for(&j->cfg, 0, &j->bound_port, &j->requests);
    j->live = 0;
    pthread_mutex_lock(&g_ftp_lock);
    ftp_unref_locked(j);
    pthread_mutex_unlock(&g_ftp_lock);
    return NULL;
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_ftpStart(JNIEnv *env, jobject thiz, jstring jroot,
                                         jint jport, jstring juser, jstring jpass,
                                         jboolean jread_only) {
    (void)thiz;
    char root[4096], user[128], pass[128];
    if (jstr_copy(env, jroot, root, sizeof(root)) != 0)
        return start_error(env, "root path too long");
    if (jstr_copy(env, juser, user, sizeof(user)) != 0)
        return start_error(env, "user name too long");
    if (jstr_copy(env, jpass, pass, sizeof(pass)) != 0)
        return start_error(env, "password too long");
    if (!root[0]) return start_error(env, "missing root directory");
    if (jport < 0 || jport > 65535) return start_error(env, "port must be 0..65535");

    ftp_job *j = (ftp_job *)calloc(1, sizeof(*j));
    if (!j) return start_error(env, "out of memory");
    memcpy(j->root, root, strlen(root) + 1);
    memcpy(j->user, user, strlen(user) + 1);
    memcpy(j->pass, pass, strlen(pass) + 1);
    j->cfg.root = j->root;
    j->cfg.port = (int)jport;
    j->cfg.user = j->user[0] ? j->user : NULL;
    j->cfg.pass = j->user[0] ? j->pass : NULL;
    j->cfg.read_only = jread_only ? 1 : 0;
    j->cfg.max_clients = 4;
    j->cfg.stop = &j->stop;
    j->live = 1;
    j->refs = 2;                 /* one for g_ftp, one for the worker */

    pthread_mutex_lock(&g_ftp_lock);
    if (g_ftp && g_ftp->live) {
        pthread_mutex_unlock(&g_ftp_lock);
        free(j);
        return start_error(env, "an FTP server is already running");
    }
    if (g_ftp) {                 /* a finished job whose thread is unwinding */
        ftp_unref_locked(g_ftp);
        g_ftp = NULL;
    }
    g_ftp = j;
    pthread_attr_t attr;
    pthread_t tid;
    pthread_attr_init(&attr);
    pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
    int trc = pthread_create(&tid, &attr, ftp_worker, j);
    pthread_attr_destroy(&attr);
    if (trc != 0) {
        g_ftp = NULL;
        j->refs = 0;
        free(j);
        pthread_mutex_unlock(&g_ftp_lock);
        return start_error(env, "cannot spawn the FTP server thread");
    }

    /* Wait (bounded) for the listener: the port is published right after bind,
     * so this is also how an ephemeral port is discovered. */
    int port = 0;
    for (int i = 0; i < 200 && g_ftp == j; i++) {
        if (j->bound_port > 0 || !j->live) break;
        pthread_mutex_unlock(&g_ftp_lock);
        nap_ms(5);
        pthread_mutex_lock(&g_ftp_lock);
    }
    if (g_ftp == j) {
        port = j->bound_port;
        if (port <= 0) {
            g_ftp = NULL;
            j->stop = 1;
            ftp_unref_locked(j);   /* the worker finishes and frees the job */
            j = NULL;
        }
    }
    pthread_mutex_unlock(&g_ftp_lock);
    if (port <= 0)
        return start_error(env, "cannot start FTP server (root, port or permissions)");

    char ip[INET_ADDRSTRLEN];
    int lan = local_ipv4(ip);
    char out[256];
    snprintf(out, sizeof(out), "{\"status\":0,\"port\":%d,\"url\":\"ftp://%s:%d/\"%s}",
             port, ip, port,
             lan ? "" : ",\"note\":\"no LAN IPv4; loopback only\"");
    return ej_jstr(env, out);
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_ftpStop(JNIEnv *env, jobject thiz) {
    (void)thiz;
    pthread_mutex_lock(&g_ftp_lock);
    ftp_job *j = g_ftp;
    g_ftp = NULL;
    if (j) j->stop = 1;
    pthread_mutex_unlock(&g_ftp_lock);
    if (!j) return ej_jresult(env, 0, "not running");

    /* The worker polls the stop flag every 200 ms; wait a bounded time, then
     * report "stopping" and let the detached thread free itself.  Our ref
     * keeps the job alive while it unwinds. */
    int live = 1;
    for (int i = 0; i < 100; i++) {
        live = j->live;
        if (!live) break;
        nap_ms(5);
    }
    pthread_mutex_lock(&g_ftp_lock);
    live = j->live;
    ftp_unref_locked(j);
    pthread_mutex_unlock(&g_ftp_lock);
    return ej_jresult(env, 0, live ? "stopping" : "stopped");
}

JNIEXPORT jstring JNICALL
Java_org_agentej_android_Native_ftpStatus(JNIEnv *env, jobject thiz) {
    (void)thiz;
    char root[4096];
    root[0] = '\0';
    int port = 0, read_only = 0;
    unsigned long requests = 0;

    pthread_mutex_lock(&g_ftp_lock);
    ftp_job *j = g_ftp;
    if (!j || !j->live) {
        if (j) {                 /* finished; drop the g_ftp reference */
            g_ftp = NULL;
            ftp_unref_locked(j);
        }
        pthread_mutex_unlock(&g_ftp_lock);
        return ej_jstr(env, "{\"status\":0,\"running\":false}");
    }
    port = j->bound_port;
    read_only = j->cfg.read_only;
    requests = j->requests;
    snprintf(root, sizeof(root), "%s", j->root);
    pthread_mutex_unlock(&g_ftp_lock);

    char eroot[8000];
    json_escape(eroot, sizeof(eroot), root);
    char out[8192];
    snprintf(out, sizeof(out),
             "{\"status\":0,\"running\":true,\"port\":%d,\"root\":\"%s\","
             "\"read_only\":%s,\"requests\":%lu}",
             port, eroot, read_only ? "true" : "false", requests);
    return ej_jstr(env, out);
}
