#include <jni.h>
#include <android/log.h>
#include <dlfcn.h>
#include <link.h>
#include <unistd.h>
#include <math.h>
#include <string.h>
#include "dobby.h"

#define LOG(...) __android_log_print(ANDROID_LOG_INFO, "FAMod", __VA_ARGS__)

struct Vector3 { float x, y, z; };
struct Quaternion { float x, y, z, w; };

static uintptr_t g_base = 0;

typedef void* (*il2cpp_domain_get_t)();
typedef void** (*il2cpp_domain_get_assemblies_t)(void*, size_t*);
typedef void* (*il2cpp_assembly_get_image_t)(void*);
typedef void* (*il2cpp_class_from_name_t)(void*, const char*, const char*);
typedef void* (*il2cpp_class_get_field_from_name_t)(void*, const char*);
typedef void (*il2cpp_field_static_get_value_t)(void*, void*);
typedef void* (*il2cpp_resolve_icall_t)(const char*);
typedef void* (*il2cpp_thread_attach_t)(void*);
typedef void (*get_pos_t)(void*, Vector3*);
typedef void (*SetLookRotation_t)(void*, Quaternion, bool);

static il2cpp_domain_get_t il2cpp_domain_get = nullptr;
static il2cpp_domain_get_assemblies_t il2cpp_domain_get_assemblies = nullptr;
static il2cpp_assembly_get_image_t il2cpp_assembly_get_image = nullptr;
static il2cpp_class_from_name_t il2cpp_class_from_name = nullptr;
static il2cpp_class_get_field_from_name_t il2cpp_class_get_field_from_name = nullptr;
static il2cpp_field_static_get_value_t il2cpp_field_static_get_value = nullptr;
static il2cpp_resolve_icall_t il2cpp_resolve_icall = nullptr;
static il2cpp_thread_attach_t il2cpp_thread_attach = nullptr;
static get_pos_t get_pos = nullptr;
static SetLookRotation_t g_setlookrotation = nullptr;

static void* g_field_instances = nullptr;
static void* g_field_lp_instance = nullptr;

static void* (*orig_LateUpdate)(void*) = nullptr;
static void* (*orig_FPL_Update)(void*) = nullptr;

static int phdr_cb(struct dl_phdr_info* info, size_t, void*) {
    if (strstr(info->dlpi_name, "libil2cpp.so")) {
        g_base = info->dlpi_addr;
        return 1;
    }
    return 0;
}

static void* wait_base() {
    for (int i = 0; i < 300; i++) {
        dl_iterate_phdr(phdr_cb, nullptr);
        if (g_base) return (void*)g_base;
        usleep(100000);
    }
    return nullptr;
}

static void* get_class(const char* name) {
    if (!il2cpp_domain_get) return nullptr;
    void* domain = il2cpp_domain_get();
    size_t count = 0;
    void** assemblies = il2cpp_domain_get_assemblies(domain, &count);
    for (size_t i = 0; i < count; i++) {
        void* image = il2cpp_assembly_get_image(assemblies[i]);
        void* klass = il2cpp_class_from_name(image, "", name);
        if (klass) return klass;
    }
    return nullptr;
}

static void* get_static_ptr(void* field) {
    void* value = nullptr;
    if (field) il2cpp_field_static_get_value(field, &value);
    return value;
}

static void* rptr(void* b, int o) { return *(void**)((char*)b + o); }
static int rint(void* b, int o) { return *(int*)((char*)b + o); }
static float rfloat(void* b, int o) { return *(float*)((char*)b + o); }
static bool rbool(void* b, int o) { return *(uint8_t*)((char*)b + o) != 0; }
static void wbool(void* b, int o, bool v) { *(uint8_t*)((char*)b + o) = v ? 1 : 0; }

static Vector3 tpos(void* trans) {
    Vector3 p{0, 0, 0};
    if (get_pos && trans) get_pos(trans, &p);
    return p;
}

static Quaternion LookRotation(Vector3 forward, Vector3 up) {
    float fl = sqrtf(forward.x*forward.x + forward.y*forward.y + forward.z*forward.z);
    if (fl < 1e-6f) return {0, 0, 0, 1};
    forward.x /= fl; forward.y /= fl; forward.z /= fl;

    Vector3 right = {
        up.y*forward.z - up.z*forward.y,
        up.z*forward.x - up.x*forward.z,
        up.x*forward.y - up.y*forward.x
    };
    float rl = sqrtf(right.x*right.x + right.y*right.y + right.z*right.z);
    if (rl < 1e-6f) { right = {1, 0, 0}; rl = 1; }
    right.x /= rl; right.y /= rl; right.z /= rl;

    Vector3 up2 = {
        forward.y*right.z - forward.z*right.y,
        forward.z*right.x - forward.x*right.z,
        forward.x*right.y - forward.y*right.x
    };

    float m00 = right.x, m01 = up2.x, m02 = forward.x;
    float m10 = right.y, m11 = up2.y, m12 = forward.y;
    float m20 = right.z, m21 = up2.z, m22 = forward.z;

    float trace = m00 + m11 + m22;
    Quaternion q;
    if (trace > 0) {
        float S = sqrtf(trace + 1.0f) * 2;
        q.w = 0.25f * S; q.x = (m21 - m12) / S; q.y = (m02 - m20) / S; q.z = (m10 - m01) / S;
    } else if (m00 > m11 && m00 > m22) {
        float S = sqrtf(1.0f + m00 - m11 - m22) * 2;
        q.w = (m21 - m12) / S; q.x = 0.25f * S; q.y = (m01 + m10) / S; q.z = (m02 + m20) / S;
    } else if (m11 > m22) {
        float S = sqrtf(1.0f + m11 - m00 - m22) * 2;
        q.w = (m02 - m20) / S; q.x = (m01 + m10) / S; q.y = 0.25f * S; q.z = (m12 + m21) / S;
    } else {
        float S = sqrtf(1.0f + m22 - m00 - m11) * 2;
        q.w = (m10 - m01) / S; q.x = (m02 + m20) / S; q.y = (m12 + m21) / S; q.z = 0.25f * S;
    }
    return q;
}

static Quaternion Slerp(Quaternion a, Quaternion b, float t) {
    float dot = a.x*b.x + a.y*b.y + a.z*b.z + a.w*b.w;
    if (dot < 0) { b.x=-b.x; b.y=-b.y; b.z=-b.z; b.w=-b.w; dot=-dot; }
    if (dot > 0.9995f) {
        Quaternion r = { a.x + t*(b.x-a.x), a.y + t*(b.y-a.y), a.z + t*(b.z-a.z), a.w + t*(b.w-a.w) };
        float len = sqrtf(r.x*r.x + r.y*r.y + r.z*r.z + r.w*r.w);
        r.x/=len; r.y/=len; r.z/=len; r.w/=len;
        return r;
    }
    float theta_0 = acosf(dot);
    float theta = theta_0 * t;
    float s = sinf(theta), s0 = sinf(theta_0);
    float c0 = cosf(theta) - dot * s / s0;
    float c1 = s / s0;
    return { c0*a.x + c1*b.x, c0*a.y + c1*b.y, c0*a.z + c1*b.z, c0*a.w + c1*b.w };
}

static void resolve_il2cpp() {
    il2cpp_domain_get = (il2cpp_domain_get_t)dlsym(RTLD_DEFAULT, "il2cpp_domain_get");
    il2cpp_domain_get_assemblies = (il2cpp_domain_get_assemblies_t)dlsym(RTLD_DEFAULT, "il2cpp_domain_get_assemblies");
    il2cpp_assembly_get_image = (il2cpp_assembly_get_image_t)dlsym(RTLD_DEFAULT, "il2cpp_assembly_get_image");
    il2cpp_class_from_name = (il2cpp_class_from_name_t)dlsym(RTLD_DEFAULT, "il2cpp_class_from_name");
    il2cpp_class_get_field_from_name = (il2cpp_class_get_field_from_name_t)dlsym(RTLD_DEFAULT, "il2cpp_class_get_field_from_name");
    il2cpp_field_static_get_value = (il2cpp_field_static_get_value_t)dlsym(RTLD_DEFAULT, "il2cpp_field_static_get_value");
    il2cpp_resolve_icall = (il2cpp_resolve_icall_t)dlsym(RTLD_DEFAULT, "il2cpp_resolve_icall");
    il2cpp_thread_attach = (il2cpp_thread_attach_t)dlsym(RTLD_DEFAULT, "il2cpp_thread_attach");

    if (il2cpp_resolve_icall) {
        get_pos = (get_pos_t)il2cpp_resolve_icall("UnityEngine.Transform::get_position");
        if (!get_pos)
            get_pos = (get_pos_t)il2cpp_resolve_icall("UnityEngine.Transform::get_position_Injected");
    }
}

static bool g_ready = false;

static void resolve_fields() {
    if (g_ready || !il2cpp_domain_get) return;
    if (il2cpp_thread_attach) il2cpp_thread_attach(il2cpp_domain_get());

    void* pcc = get_class("PlayerCollisionCapsule");
    if (pcc) g_field_instances = il2cpp_class_get_field_from_name(pcc, "instances");

    void* lp = get_class("LocalPlayer");
    if (lp) g_field_lp_instance = il2cpp_class_get_field_from_name(lp, "Instance");

    g_setlookrotation = (SetLookRotation_t)(g_base + 0x1267E64);
    g_ready = true;
    LOG("fields ready inst=%p lp=%p", g_field_instances, g_field_lp_instance);
}

static void* my_LateUpdate(void* thisPtr) {
    void* ret = orig_LateUpdate ? orig_LateUpdate(thisPtr) : nullptr;
    if (thisPtr) *(uint8_t*)((char*)thisPtr + 0x38) = 1;
    return ret;
}

static void* my_FPL_Update(void* thisPtr) {
    void* ret = orig_FPL_Update ? orig_FPL_Update(thisPtr) : nullptr;
    if (!g_ready) resolve_fields();
    if (!g_field_instances || !g_field_lp_instance) return ret;

    void* list = get_static_ptr(g_field_instances);
    void* lp = get_static_ptr(g_field_lp_instance);
    if (!list || !lp) return ret;

    void* items = rptr(list, 0x8);
    int size = rint(list, 0xC);
    if (!items || size <= 0 || size > 64) return ret;

    void* local_player = rptr(lp, 0x2C);
    void* cam_trans = rptr(thisPtr, 0x2C);
    if (!local_player || !cam_trans) return ret;

    Vector3 cam_pos = tpos(cam_trans);

    void* best_target = nullptr;
    Vector3 best_pos{0, 0, 0};
    float best_d2 = 1e9f;

    for (int i = 0; i < size; i++) {
        void* pcc = rptr(items, 0x10 + i * 4);
        if (!pcc) continue;

        void* player = rptr(pcc, 0x10);
        if (!player) continue;

        if (rbool(player, 0x180)) continue; // isMine
        if (rfloat(player, 0x2A4) <= 0.1f) continue; // _health

        void* nt = rptr(player, 0xAC); // nameTag
        if (nt) {
            wbool(nt, 0x38, true); // wallhack: visible = true
            void* target = rptr(nt, 0x10);
            if (target) {
                Vector3 tp = tpos(target);
                float dx = tp.x - cam_pos.x;
                float dy = tp.y - cam_pos.y;
                float dz = tp.z - cam_pos.z;
                float d2 = dx*dx + dy*dy + dz*dz;
                if (d2 < best_d2) {
                    best_d2 = d2;
                    best_target = target;
                    best_pos = tp;
                }
            }
        }
    }

    if (best_target && g_setlookrotation) {
        Vector3 dir = { best_pos.x - cam_pos.x, best_pos.y - cam_pos.y, best_pos.z - cam_pos.z };
        float len = sqrtf(dir.x*dir.x + dir.y*dir.y + dir.z*dir.z);
        if (len > 0.01f) {
            dir.x /= len; dir.y /= len; dir.z /= len;
            Quaternion tq = LookRotation(dir, {0, 1, 0});
            Quaternion cq = *(Quaternion*)((char*)thisPtr + 0x4C);
            Quaternion fq = Slerp(cq, tq, 0.2f);
            g_setlookrotation(thisPtr, fq, false);
        }
    }
    return ret;
}

__attribute__((constructor)) void mod_init() {
    LOG("mod_init");
    if (!wait_base()) { LOG("no libil2cpp"); return; }
    resolve_il2cpp();
    DobbyHook((void*)(g_base + 0x12B3600), (dobby_dummy_func_t)my_LateUpdate, (void**)&orig_LateUpdate);
DobbyHook((void*)(g_base + 0x126AEE4), (dobby_dummy_func_t)my_FPL_Update, (void**)&orig_FPL_Update);
    LOG("hooks installed");
}
