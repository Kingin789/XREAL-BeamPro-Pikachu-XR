// ============================================================================
// Pikachu Spatial Partner XR v1.0 — Native OpenGL ES 3.0 + XREAL NRSDK Engine
// Package: com.xreal.pikachuxr (100% isolated & coexists with StarHand / SolarOrb)
// Features:
//   - 48-Bone GPU Skinned Pikachu (Male, Female Heart-Tail, Shiny) + UV Facial Atlases
//   - Zero-Bone Non-Humanoid Auto-Rigged Creature Support (.pkmr universal format)
//   - 24 Distinct Full-Body Interactive Skeletal Animations + Pose Cross-Fading
//   - Real-Time Ear & Tail 3D Spring-Damper Physics + 6DoF Eye/Hand Gaze IK
//   - True Z-Buffer Hand-Through-Character Depth + 6 Anatomical Touch Zones
//   - 3D Thunderbolt Lightning, PokéBall Summon, Oran Berry Feeding & Electro Ball
// ============================================================================

#include <jni.h>
#include <android/log.h>
#include <android/bitmap.h>
#include <GLES3/gl3.h>
#include <dirent.h>
#include <dlfcn.h>
#include <elf.h>
#include <fcntl.h>
#include <limits.h>
#include <link.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <pthread.h>
#include <string>
#include <vector>

#define LOG_TAG "PikachuXR"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

// ============================================================================
// 1. Math, Quaternion & Matrix Utilities (OpenGL RH Column-Major: +X Right, +Y Up)
// ============================================================================
struct Vec3 {
    float x, y, z;
};

struct Quat {
    float x, y, z, w;
};

struct NRMat4f {
    float m[16];
};

struct NRFov4f {
    float left_tan;
    float right_tan;
    float top_tan;
    float bottom_tan;
};

static const float PI_F = 3.1415926535f;

static inline float clampf(float v, float lo, float hi) {
    if (!isfinite(v)) return (lo <= 0.0f && hi >= 0.0f) ? 0.0f : 0.5f * (lo + hi);
    return (v < lo) ? lo : ((v > hi) ? hi : v);
}

static inline float smoothstepf(float e0, float e1, float x) {
    float t = clampf((x - e0) / fmaxf(1e-5f, e1 - e0), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

static inline Vec3 v3(float x, float y, float z) { return {x, y, z}; }
static inline Vec3 v3_add(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
static inline Vec3 v3_sub(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
static inline Vec3 v3_scale(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
static inline float v3_dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
static inline Vec3 v3_cross(Vec3 a, Vec3 b) {
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}
static inline bool v3_finite(Vec3 a) { return isfinite(a.x) && isfinite(a.y) && isfinite(a.z); }
static inline float v3_len(Vec3 a) {
    if (!v3_finite(a)) return 0.0f;
    return sqrtf(fmaxf(0.0f, v3_dot(a, a)));
}
static inline float v3_dist(Vec3 a, Vec3 b) { return v3_len(v3_sub(a, b)); }
static inline Vec3 v3_norm(Vec3 a) {
    if (!v3_finite(a)) return v3(0.0f, 0.0f, 0.0f);
    float l = v3_len(a);
    return (l > 1e-6f) ? v3_scale(a, 1.0f / l) : v3(0.0f, 0.0f, 0.0f);
}

// 100% Pitch-Gimbal-Free Horizontal Forward from 4x4 Head Pose Matrix:
// Even when pitching 90~105 deg straight down (chin to chest), head_right (col 0) stays horizontal,
// so Up(0,1,0) x horiz_right NEVER flips 180 deg backward or collapses to zero!
static inline Vec3 extract_stable_horiz_fwd(const float* head_m, Vec3 fallback_fwd) {
    Vec3 r_xz = {head_m[0], 0.0f, head_m[2]};
    float rl = v3_len(r_xz);
    if (rl > 0.25f) {
        r_xz = v3_scale(r_xz, 1.0f / rl);
        return {r_xz.z, 0.0f, -r_xz.x};
    }
    Vec3 g_xz = {-head_m[8], 0.0f, -head_m[10]};
    float gl = v3_len(g_xz);
    if (gl > 0.20f) return v3_scale(g_xz, 1.0f / gl);
    Vec3 fb = {fallback_fwd.x, 0.0f, fallback_fwd.z};
    return (v3_len(fb) > 0.10f) ? v3_norm(fb) : Vec3{0.0f, 0.0f, -1.0f};
}
static inline Vec3 v3_lerp(Vec3 a, Vec3 b, float t) {
    return {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
}

static void mat4_identity(float* m) {
    memset(m, 0, 16 * sizeof(float));
    m[0] = m[5] = m[10] = m[15] = 1.0f;
}

static void mat4_mul(float* out, const float* a, const float* b) {
    float r[16];
    for (int c = 0; c < 4; ++c) {
        for (int row = 0; row < 4; ++row) {
            r[c * 4 + row] =
                a[0 * 4 + row] * b[c * 4 + 0] +
                a[1 * 4 + row] * b[c * 4 + 1] +
                a[2 * 4 + row] * b[c * 4 + 2] +
                a[3 * 4 + row] * b[c * 4 + 3];
        }
    }
    memcpy(out, r, 16 * sizeof(float));
}

static void mat4_translate(float* m, float tx, float ty, float tz) {
    mat4_identity(m);
    m[12] = tx; m[13] = ty; m[14] = tz;
}

static void mat4_scale(float* m, float sx, float sy, float sz) {
    mat4_identity(m);
    m[0] = sx; m[5] = sy; m[10] = sz;
}

static void mat4_rotate_y(float* m, float rad) {
    mat4_identity(m);
    float c = cosf(rad), s = sinf(rad);
    m[0] = c;  m[8] = s;
    m[2] = -s; m[10] = c;
}

static void mat4_rotate_x(float* m, float rad) {
    mat4_identity(m);
    float c = cosf(rad), s = sinf(rad);
    m[5] = c;  m[9] = -s;
    m[6] = s;  m[10] = c;
}

static void mat4_rotate_z(float* m, float rad) {
    mat4_identity(m);
    float c = cosf(rad), s = sinf(rad);
    m[0] = c; m[4] = -s;
    m[1] = s; m[5] = c;
}

static void mat4_invert_rigid(float* out, const float* m) {
    float r[16];
    r[0] = m[0]; r[1] = m[4]; r[2]  = m[8];  r[3]  = 0.0f;
    r[4] = m[1]; r[5] = m[5]; r[6]  = m[9];  r[7]  = 0.0f;
    r[8] = m[2]; r[9] = m[6]; r[10] = m[10]; r[11] = 0.0f;
    float tx = m[12], ty = m[13], tz = m[14];
    r[12] = -(r[0] * tx + r[4] * ty + r[8]  * tz);
    r[13] = -(r[1] * tx + r[5] * ty + r[9]  * tz);
    r[14] = -(r[2] * tx + r[6] * ty + r[10] * tz);
    r[15] = 1.0f;
    memcpy(out, r, 16 * sizeof(float));
}

static void mat4_frustum_fov(float* m, float left_tan, float right_tan, float top_tan, float bottom_tan, float znear, float zfar) {
    float l = -fabsf(left_tan) * znear;
    float r =  fabsf(right_tan) * znear;
    float t =  fabsf(top_tan) * znear;
    float b = -fabsf(bottom_tan) * znear;
    if (r - l < 1e-5f || t - b < 1e-5f) {
        float th = tanf(23.5f * PI_F / 180.0f);
        float tv = th * (1080.0f / 1920.0f);
        l = -th * znear; r = th * znear;
        t =  tv * znear; b = -tv * znear;
    }
    memset(m, 0, 16 * sizeof(float));
    m[0]  = (2.0f * znear) / (r - l);
    m[5]  = (2.0f * znear) / (t - b);
    m[8]  = (r + l) / (r - l);
    m[9]  = (t + b) / (t - b);
    m[10] = -(zfar + znear) / (zfar - znear);
    m[11] = -1.0f;
    m[14] = -(2.0f * zfar * znear) / (zfar - znear);
}

static Vec3 mat4_transform_point(const float* m, Vec3 p) {
    return {
        m[0] * p.x + m[4] * p.y + m[8]  * p.z + m[12],
        m[1] * p.x + m[5] * p.y + m[9]  * p.z + m[13],
        m[2] * p.x + m[6] * p.y + m[10] * p.z + m[14]
    };
}

static inline Vec3 mat4_transform_dir(const float* m, Vec3 d) {
    return {
        m[0] * d.x + m[4] * d.y + m[8]  * d.z,
        m[1] * d.x + m[5] * d.y + m[9]  * d.z,
        m[2] * d.x + m[6] * d.y + m[10] * d.z
    };
}

static float intersect_ray_sphere(Vec3 ro, Vec3 rd, Vec3 center, float radius) {
    Vec3 oc = v3_sub(ro, center);
    float b = v3_dot(oc, rd);
    float c = v3_dot(oc, oc) - radius * radius;
    float disc = b * b - c;
    if (disc < 0.0f) return -1.0f;
    float s = sqrtf(disc);
    float t0 = -b - s;
    if (t0 > 0.02f) return t0;
    float t1 = -b + s;
    return (t1 > 0.02f) ? t1 : -1.0f;
}

// Column-major 3x3 helpers for universal Character-Space -> Bone-Local similarity transform
static void mat3_mul(float* out, const float* a, const float* b) {
    float r[9];
    for (int c = 0; c < 3; ++c) {
        for (int row = 0; row < 3; ++row) {
            r[c * 3 + row] =
                a[0 * 3 + row] * b[c * 3 + 0] +
                a[1 * 3 + row] * b[c * 3 + 1] +
                a[2 * 3 + row] * b[c * 3 + 2];
        }
    }
    memcpy(out, r, 9 * sizeof(float));
}

static void mat3_transpose(float* out, const float* m) {
    float r[9] = {
        m[0], m[3], m[6],
        m[1], m[4], m[7],
        m[2], m[5], m[8]
    };
    memcpy(out, r, 9 * sizeof(float));
}

static Vec3 mat3_mul_vec(const float* m, Vec3 v) {
    return {
        m[0] * v.x + m[3] * v.y + m[6] * v.z,
        m[1] * v.x + m[4] * v.y + m[7] * v.z,
        m[2] * v.x + m[5] * v.y + m[8] * v.z
    };
}

static void quat_to_mat3_col(float* out, Quat q) {
    float x = q.x, y = q.y, z = q.z, w = q.w;
    float n = sqrtf(x*x + y*y + z*z + w*w);
    if (n > 1e-6f) { x /= n; y /= n; z /= n; w /= n; }
    // Column 0
    out[0] = 1.0f - 2.0f * (y*y + z*z);
    out[1] = 2.0f * (x*y + z*w);
    out[2] = 2.0f * (x*z - y*w);
    // Column 1
    out[3] = 2.0f * (x*y - z*w);
    out[4] = 1.0f - 2.0f * (x*x + z*z);
    out[5] = 2.0f * (y*z + x*w);
    // Column 2
    out[6] = 2.0f * (x*z + y*w);
    out[7] = 2.0f * (y*z - x*w);
    out[8] = 1.0f - 2.0f * (x*x + y*y);
}

static void quat_to_mat4(float* m, Quat q) {
    float r3[9];
    quat_to_mat3_col(r3, q);
    mat4_identity(m);
    m[0] = r3[0]; m[1] = r3[1]; m[2]  = r3[2];
    m[4] = r3[3]; m[5] = r3[4]; m[6]  = r3[5];
    m[8] = r3[6]; m[9] = r3[7]; m[10] = r3[8];
}

// Builds Character-Space Euler rotation R = Ry(ry) * Rx(rx) * Rz(rz) in column-major 3x3
static void euler_yxz_to_mat3_col(float* out, Vec3 e) {
    float cx = cosf(e.x), sx = sinf(e.x);
    float cy = cosf(e.y), sy = sinf(e.y);
    float cz = cosf(e.z), sz = sinf(e.z);

    float rx_m[9] = { 1, 0, 0,   0, cx, sx,   0, -sx, cx };
    float ry_m[9] = { cy, 0, -sy, 0, 1, 0,    sy, 0, cy  };
    float rz_m[9] = { cz, sz, 0, -sz, cz, 0,  0, 0, 1    };
    float tmp[9];
    mat3_mul(tmp, ry_m, rx_m);
    mat3_mul(out, tmp, rz_m);
}

// ============================================================================
// 2. Dynamic NRSDK C API Function Pointers & App-Private Bionic dlopen Bridge
// ============================================================================
typedef int (*PFN_NRAPICreate)(jobject, uint64_t*);
typedef int (*PFN_NRAPIInitSetChannelIdentifier)(uint64_t, const char*);
typedef int (*PFN_NRAPIInitSetNetworkType)(uint64_t, int);
typedef int (*PFN_NRAPIStart)(uint64_t);
typedef int (*PFN_NRAPIStop)(uint64_t);
typedef int (*PFN_NRAPIDestroy)(uint64_t);

typedef int (*PFN_NRHMDCreate)(uint64_t*);
typedef int (*PFN_NRHMDStart)(uint64_t);
typedef int (*PFN_NRHMDGetComponentFov)(uint64_t, int, NRFov4f*);
typedef int (*PFN_NRHMDGetComponentPoseFromHead)(uint64_t, int, NRMat4f*);
typedef int (*PFN_NRHMDStop)(uint64_t);
typedef int (*PFN_NRHMDDestroy)(uint64_t);

typedef int (*PFN_NRGlassesControlCreate)(uint64_t*);
typedef int (*PFN_NRGlassesControlStart)(uint64_t);
typedef int (*PFN_NRGlassesControlStop)(uint64_t);
typedef int (*PFN_NRGlassesControlDestroy)(uint64_t);
typedef int (*PFN_NRGlassesControlGetElectrochromicLevel)(uint64_t, int*);
typedef int (*PFN_NRGlassesControlGetElectrochromicTotalLevel)(uint64_t, int*);
typedef int (*PFN_NRGlassesControlSetElectrochromicLevel)(uint64_t, int);

typedef int (*PFN_NRPerceptionGroupCreate)(uint64_t*);
typedef int (*PFN_NRPerceptionGroupGetCount)(uint64_t, int*);
typedef bool (*PFN_NRPerceptionGroupCheckPerceptionType)(uint64_t, int, int);
typedef int (*PFN_NRPerceptionGroupGetDescription)(uint64_t, int, const char**, uint32_t*);
typedef int (*PFN_NRPerceptionGroupGetSupportedFeatures)(uint64_t, int, uint64_t*);
typedef int (*PFN_NRPerceptionGroupGetPerceptionId)(uint64_t, int, int*);
typedef int (*PFN_NRPerceptionGroupDestroy)(uint64_t);

typedef int (*PFN_NRPerceptionCreate)(int, uint64_t*);
typedef int (*PFN_NRConfigCreate)(uint64_t, uint64_t*);
typedef int (*PFN_NRConfigSetHandTrackingEnabled)(uint64_t, uint64_t, bool);
typedef int (*PFN_NRConfigDestroy)(uint64_t, uint64_t);
typedef int (*PFN_NRPerceptionStart)(uint64_t);
typedef int (*PFN_NRPerceptionGetHMDTimeNanos)(uint64_t, uint64_t*);
typedef int (*PFN_NRPerceptionStop)(uint64_t);
typedef int (*PFN_NRPerceptionDestroy)(uint64_t);

typedef int (*PFN_NRHeadTrackingCreate)(uint64_t, uint64_t*);
typedef int (*PFN_NRHeadTrackingAcquireHeadPose)(uint64_t, uint64_t, uint64_t, uint64_t*);
typedef int (*PFN_NRHeadPoseGetPose)(uint64_t, uint64_t, NRMat4f*);
typedef int (*PFN_NRHeadPoseDestroy)(uint64_t, uint64_t);
typedef int (*PFN_NRHeadTrackingDestroy)(uint64_t, uint64_t);

typedef int (*PFN_NRHandTrackingDataAcquire)(uint64_t, uint64_t, uint64_t*);
typedef int (*PFN_NRHandTrackingDataGetHandsCount)(uint64_t, uint32_t*);
typedef int (*PFN_NRHandStateCreate)(uint64_t, uint32_t, uint64_t*);
typedef int (*PFN_NRHandStateIsTracked)(uint64_t, bool*);
typedef int (*PFN_NRHandStateGetHandType)(uint64_t, int*);
typedef int (*PFN_NRHandStateGetGestureType)(uint64_t, int*);
typedef int (*PFN_NRHandStateGetHandJointCount)(uint64_t, uint32_t*);
typedef int (*PFN_NRHandJointCreate)(uint64_t, uint32_t, uint64_t*);
typedef int (*PFN_NRHandJointGetType)(uint64_t, int*);
typedef int (*PFN_NRHandJointGetPose)(uint64_t, NRMat4f*);
typedef int (*PFN_NRHandJointDestroy)(uint64_t);
typedef int (*PFN_NRHandStateDestroy)(uint64_t);
typedef int (*PFN_NRHandTrackingDataDestroy)(uint64_t);

typedef int (*PFN_NRHandTrackingStop)(uint64_t);
typedef int (*PFN_NRGlassDisconnect)(uint64_t);
typedef int (*PFN_NRGetProcAddr)(const char* proc_name, void** out_proc_addr);
typedef void* (*PFN_android_dlopen_ext)(const char* filename, int flags, const void* extinfo);

// NRSDK Horizontal Plane & Environment Trackable C API
typedef int (*PFN_NRConfigSetTrackablePlaneFindingMode)(uint64_t, uint64_t, int);
typedef int (*PFN_NRPerceptionObjectListCreate)(uint64_t, uint64_t*);
typedef int (*PFN_NRPerceptionObjectListDestroy)(uint64_t, uint64_t);
typedef int (*PFN_NRPerceptionUpdateTrackables)(uint64_t, int, uint64_t);
typedef int (*PFN_NRPerceptionObjectListGetSize)(uint64_t, uint64_t, int*);
typedef int (*PFN_NRPerceptionObjectListAcquireItem)(uint64_t, uint64_t, int, uint64_t*);

// Dual-ABI function pointer types (2-arg legacy vs 3-arg perc_h NRSDK 2.x, verified at runtime)
typedef int (*PFN_TrackableInt_2)(uint64_t, int*);
typedef int (*PFN_TrackableInt_3)(uint64_t, uint64_t, int*);
typedef int (*PFN_TrackableId_2)(uint64_t, uint64_t*);
typedef int (*PFN_TrackableId_3)(uint64_t, uint64_t, uint64_t*);
typedef int (*PFN_PlanePose_2)(uint64_t, NRMat4f*);
typedef int (*PFN_PlanePose_3)(uint64_t, uint64_t, NRMat4f*);
typedef int (*PFN_PlaneFloat_2)(uint64_t, float*);
typedef int (*PFN_PlaneFloat_3)(uint64_t, uint64_t, float*);

struct NRSDKApi {
    void* handle = nullptr;
    bool loaded = false;
    bool session_active = false;
    bool perception_active = false;
    bool hand_tracking_enabled = false;
    bool plane_finding_enabled = false;
    bool hmd_calibrated = false;
    int plane_api_arity = 0; // 0=unverified, 2=(item, out), 3=(perc_h, item, out)

    uint64_t api_h = 0;
    uint64_t hmd_h = 0;
    uint64_t glasses_ctrl_h = 0;
    int saved_ec_level = -1;
    bool ec_overridden = false;
    uint64_t perc_group_h = 0;
    uint64_t perc_h = 0;
    uint64_t cfg_h = 0;
    uint64_t head_h = 0;

    PFN_NRAPICreate NRAPICreate = nullptr;
    PFN_NRAPIInitSetChannelIdentifier NRAPIInitSetChannelIdentifier = nullptr;
    PFN_NRAPIInitSetNetworkType NRAPIInitSetNetworkType = nullptr;
    PFN_NRAPIStart NRAPIStart = nullptr;
    PFN_NRAPIStop NRAPIStop = nullptr;
    PFN_NRAPIDestroy NRAPIDestroy = nullptr;

    PFN_NRHMDCreate NRHMDCreate = nullptr;
    PFN_NRHMDStart NRHMDStart = nullptr;
    PFN_NRHMDGetComponentFov NRHMDGetComponentFov = nullptr;
    PFN_NRHMDGetComponentPoseFromHead NRHMDGetComponentPoseFromHead = nullptr;
    PFN_NRHMDStop NRHMDStop = nullptr;
    PFN_NRHMDDestroy NRHMDDestroy = nullptr;

    PFN_NRGlassesControlCreate NRGlassesControlCreate = nullptr;
    PFN_NRGlassesControlStart NRGlassesControlStart = nullptr;
    PFN_NRGlassesControlStop NRGlassesControlStop = nullptr;
    PFN_NRGlassesControlDestroy NRGlassesControlDestroy = nullptr;
    PFN_NRGlassesControlGetElectrochromicLevel NRGlassesControlGetElectrochromicLevel = nullptr;
    PFN_NRGlassesControlGetElectrochromicTotalLevel NRGlassesControlGetElectrochromicTotalLevel = nullptr;
    PFN_NRGlassesControlSetElectrochromicLevel NRGlassesControlSetElectrochromicLevel = nullptr;

    PFN_NRPerceptionGroupCreate NRPerceptionGroupCreate = nullptr;
    PFN_NRPerceptionGroupGetCount NRPerceptionGroupGetCount = nullptr;
    PFN_NRPerceptionGroupCheckPerceptionType NRPerceptionGroupCheckPerceptionType = nullptr;
    PFN_NRPerceptionGroupGetDescription NRPerceptionGroupGetDescription = nullptr;
    PFN_NRPerceptionGroupGetSupportedFeatures NRPerceptionGroupGetSupportedFeatures = nullptr;
    PFN_NRPerceptionGroupGetPerceptionId NRPerceptionGroupGetPerceptionId = nullptr;
    PFN_NRPerceptionGroupDestroy NRPerceptionGroupDestroy = nullptr;

    PFN_NRPerceptionCreate NRPerceptionCreate = nullptr;
    PFN_NRConfigCreate NRConfigCreate = nullptr;
    PFN_NRConfigSetHandTrackingEnabled NRConfigSetHandTrackingEnabled = nullptr;
    PFN_NRConfigSetTrackablePlaneFindingMode NRConfigSetTrackablePlaneFindingMode = nullptr;
    PFN_NRConfigDestroy NRConfigDestroy = nullptr;
    PFN_NRPerceptionStart NRPerceptionStart = nullptr;
    PFN_NRPerceptionGetHMDTimeNanos NRPerceptionGetHMDTimeNanos = nullptr;
    PFN_NRPerceptionStop NRPerceptionStop = nullptr;
    PFN_NRPerceptionDestroy NRPerceptionDestroy = nullptr;

    PFN_NRPerceptionObjectListCreate NRPerceptionObjectListCreate = nullptr;
    PFN_NRPerceptionObjectListDestroy NRPerceptionObjectListDestroy = nullptr;
    PFN_NRPerceptionUpdateTrackables NRPerceptionUpdateTrackables = nullptr;
    PFN_NRPerceptionObjectListGetSize NRPerceptionObjectListGetSize = nullptr;
    PFN_NRPerceptionObjectListAcquireItem NRPerceptionObjectListAcquireItem = nullptr;

    void* fn_NRTrackableGetIdentifier = nullptr;
    void* fn_NRTrackableGetTrackingState = nullptr;
    void* fn_NRTrackablePlaneGetType = nullptr;
    void* fn_NRTrackablePlaneGetCenterPose = nullptr;
    void* fn_NRTrackablePlaneGetExtentX = nullptr;
    void* fn_NRTrackablePlaneGetExtentZ = nullptr;

    PFN_NRHeadTrackingCreate NRHeadTrackingCreate = nullptr;
    PFN_NRHeadTrackingAcquireHeadPose NRHeadTrackingAcquireHeadPose = nullptr;
    PFN_NRHeadPoseGetPose NRHeadPoseGetPose = nullptr;
    PFN_NRHeadPoseDestroy NRHeadPoseDestroy = nullptr;
    PFN_NRHeadTrackingDestroy NRHeadTrackingDestroy = nullptr;

    PFN_NRHandTrackingDataAcquire NRHandTrackingDataAcquire = nullptr;
    PFN_NRHandTrackingDataGetHandsCount NRHandTrackingDataGetHandsCount = nullptr;
    PFN_NRHandStateCreate NRHandStateCreate = nullptr;
    PFN_NRHandStateIsTracked NRHandStateIsTracked = nullptr;
    PFN_NRHandStateGetHandType NRHandStateGetHandType = nullptr;
    PFN_NRHandStateGetGestureType NRHandStateGetGestureType = nullptr;
    PFN_NRHandStateGetHandJointCount NRHandStateGetHandJointCount = nullptr;
    PFN_NRHandJointCreate NRHandJointCreate = nullptr;
    PFN_NRHandJointGetType NRHandJointGetType = nullptr;
    PFN_NRHandJointGetPose NRHandJointGetPose = nullptr;
    PFN_NRHandJointDestroy NRHandJointDestroy = nullptr;
    PFN_NRHandStateDestroy NRHandStateDestroy = nullptr;
    PFN_NRHandTrackingDataDestroy NRHandTrackingDataDestroy = nullptr;

    PFN_NRHandTrackingStop NRHandTrackingStop = nullptr;
    PFN_NRGlassDisconnect NRGlassDisconnect = nullptr;
};

static NRSDKApi g_nr;
static char g_nebula_lib_dir[512] = {0};
static char g_nebula_stage_dir[512] = {0};
static pthread_mutex_t g_stage_lock = PTHREAD_MUTEX_INITIALIZER;
static PFN_android_dlopen_ext g_real_android_dlopen_ext = nullptr;
static thread_local int t_dlopen_hook_depth = 0;

#define RESOLVE_NR(sym) do { \
    g_nr.sym = reinterpret_cast<PFN_##sym>(dlsym(g_nr.handle, #sym)); \
    if (!g_nr.sym && get_proc) { \
        void* fn_ptr = nullptr; \
        if (get_proc(#sym, &fn_ptr) == 0 && fn_ptr) { \
            g_nr.sym = reinterpret_cast<PFN_##sym>(fn_ptr); \
        } \
    } \
    if (!g_nr.sym) { LOGW("NRSDK missing symbol: %s", #sym); } \
} while (0)

static inline void clear_jni_exc(JNIEnv* env) {
    if (env && env->ExceptionCheck()) {
        env->ExceptionClear();
    }
}

static void install_nebula_dlopen_hooks();
static void* stage_and_dlopen_one(const char* src_path, const char* src_dir, int flags, const void* extinfo, int depth);

static const char* path_basename_ptr(const char* p) {
    if (!p) return "";
    const char* slash = strrchr(p, '/');
    return slash ? (slash + 1) : p;
}

static void populate_nebula_stage_symlinks(const char* src_dir) {
    if (!src_dir || src_dir[0] != '/' || g_nebula_stage_dir[0] == '\0') return;
    if (strncmp(src_dir, "/data/app/", 10) == 0) return;

    DIR* d = opendir(src_dir);
    if (!d) return;

    pthread_mutex_lock(&g_stage_lock);
    struct dirent* ent = nullptr;
    while ((ent = readdir(d)) != nullptr) {
        const char* name = ent->d_name;
        if (!name || name[0] == '.' || strstr(name, ".so") == nullptr) continue;

        char src_file[700];
        char dst_file[700];
        snprintf(src_file, sizeof(src_file), "%s/%s", src_dir, name);
        snprintf(dst_file, sizeof(dst_file), "%s/%s", g_nebula_stage_dir, name);

        struct stat st_dst;
        if (lstat(dst_file, &st_dst) != 0) {
            symlink(src_file, dst_file);
        }
    }
    pthread_mutex_unlock(&g_stage_lock);
    closedir(d);
}

static bool atomic_stage_so_locked(const char* src_path, const char* dst_path) {
    if (!src_path || !dst_path) return false;
    if (strcmp(src_path, dst_path) == 0) {
        chmod(dst_path, 0555);
        return true;
    }
    struct stat st_src;
    if (stat(src_path, &st_src) != 0 || st_src.st_size <= 0) return false;

    struct stat st_dst;
    if (lstat(dst_path, &st_dst) == 0 && S_ISREG(st_dst.st_mode) && st_dst.st_size == st_src.st_size) {
        chmod(dst_path, 0555);
        return true;
    }

    char tmp_path[700];
    snprintf(tmp_path, sizeof(tmp_path), "%s.tmp.%d", dst_path, (int)getpid());
    unlink(tmp_path);

    int in_fd = open(src_path, O_RDONLY | O_CLOEXEC);
    if (in_fd < 0) return false;

    int out_fd = open(tmp_path, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (out_fd < 0) {
        close(in_fd);
        return false;
    }

    std::vector<uint8_t> buf(262144);
    bool ok = true;
    ssize_t n = 0;
    while ((n = read(in_fd, buf.data(), buf.size())) > 0) {
        ssize_t written = 0;
        while (written < n) {
            ssize_t w = write(out_fd, buf.data() + written, (size_t)(n - written));
            if (w <= 0) { ok = false; break; }
            written += w;
        }
        if (!ok) break;
    }
    if (n < 0) ok = false;
    if (ok) fsync(out_fd);
    close(out_fd);
    close(in_fd);

    if (!ok) {
        unlink(tmp_path);
        return false;
    }

    chmod(tmp_path, 0555);
    unlink(dst_path);
    if (rename(tmp_path, dst_path) != 0) {
        unlink(tmp_path);
        return false;
    }
    chmod(dst_path, 0555);
    return true;
}

static void stage_elf_needed_siblings(const char* src_path, const char* src_dir, int depth) {
    if (!src_path || !src_dir || src_dir[0] == '\0' || depth > 4) return;
    int fd = open(src_path, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return;

    Elf64_Ehdr ehdr;
    if (pread(fd, &ehdr, sizeof(ehdr), 0) != (ssize_t)sizeof(ehdr) ||
        memcmp(ehdr.e_ident, ELFMAG, SELFMAG) != 0 ||
        ehdr.e_ident[EI_CLASS] != ELFCLASS64 ||
        ehdr.e_phnum == 0 || ehdr.e_phnum > 64 ||
        ehdr.e_phentsize != sizeof(Elf64_Phdr)) {
        close(fd);
        return;
    }

    std::vector<Elf64_Phdr> phdrs(ehdr.e_phnum);
    ssize_t ph_bytes = (ssize_t)(ehdr.e_phnum * sizeof(Elf64_Phdr));
    if (pread(fd, phdrs.data(), (size_t)ph_bytes, (off_t)ehdr.e_phoff) != ph_bytes) {
        close(fd);
        return;
    }

    uint64_t dyn_off = 0, dyn_sz = 0;
    for (const auto& ph : phdrs) {
        if (ph.p_type == PT_DYNAMIC) {
            dyn_off = ph.p_offset;
            dyn_sz = ph.p_filesz;
            break;
        }
    }
    if (dyn_off == 0 || dyn_sz < sizeof(Elf64_Dyn) || dyn_sz > 65536) {
        close(fd);
        return;
    }

    std::vector<Elf64_Dyn> dyns(dyn_sz / sizeof(Elf64_Dyn));
    if (pread(fd, dyns.data(), (size_t)(dyns.size() * sizeof(Elf64_Dyn)), (off_t)dyn_off)
            != (ssize_t)(dyns.size() * sizeof(Elf64_Dyn))) {
        close(fd);
        return;
    }

    uint64_t str_vaddr = 0, str_sz = 0;
    for (const auto& d : dyns) {
        if (d.d_tag == DT_NULL) break;
        if (d.d_tag == DT_STRTAB) str_vaddr = d.d_un.d_ptr;
        else if (d.d_tag == DT_STRSZ) str_sz = d.d_un.d_val;
    }
    if (str_vaddr == 0) {
        close(fd);
        return;
    }

    uint64_t str_file_off = 0;
    bool mapped = false;
    for (const auto& ph : phdrs) {
        if (ph.p_type == PT_LOAD && str_vaddr >= ph.p_vaddr && str_vaddr < (ph.p_vaddr + ph.p_filesz)) {
            str_file_off = ph.p_offset + (str_vaddr - ph.p_vaddr);
            mapped = true;
            break;
        }
    }
    if (!mapped) {
        close(fd);
        return;
    }

    std::vector<std::string> needed_list;
    for (const auto& d : dyns) {
        if (d.d_tag == DT_NULL) break;
        if (d.d_tag == DT_NEEDED) {
            if (str_sz > 0 && d.d_un.d_val >= str_sz) continue;
            char sname[256] = {0};
            if (pread(fd, sname, sizeof(sname) - 1, (off_t)(str_file_off + d.d_un.d_val)) > 0) {
                sname[sizeof(sname) - 1] = '\0';
                if (sname[0] != '\0' && strchr(sname, '/') == nullptr) {
                    needed_list.emplace_back(sname);
                }
            }
        }
    }
    close(fd);

    for (const std::string& soname : needed_list) {
        if (::dlopen(soname.c_str(), RTLD_NOLOAD) != nullptr) {
            (void)::dlerror();
            continue;
        }
        (void)::dlerror();
        if (::dlopen(soname.c_str(), RTLD_NOW | RTLD_GLOBAL) != nullptr) {
            (void)::dlerror();
            continue;
        }
        (void)::dlerror();

        char sib_path[700];
        snprintf(sib_path, sizeof(sib_path), "%s/%s", src_dir, soname.c_str());
        if (access(sib_path, R_OK) == 0) {
            stage_and_dlopen_one(sib_path, src_dir, RTLD_NOW | RTLD_GLOBAL, nullptr, depth + 1);
        }
    }
    (void)::dlerror();
}

static void* stage_and_dlopen_one(const char* src_path, const char* src_dir, int flags, const void* extinfo, int depth) {
    if (!src_path || g_nebula_stage_dir[0] == '\0' || depth > 4) return nullptr;
    const char* base = path_basename_ptr(src_path);
    if (!base || base[0] == '\0') return nullptr;

    if (depth == 0 && src_dir && src_dir[0] == '/') {
        populate_nebula_stage_symlinks(src_dir);
    }

    stage_elf_needed_siblings(src_path, src_dir, depth);

    char staged_path[700];
    snprintf(staged_path, sizeof(staged_path), "%s/%s", g_nebula_stage_dir, base);

    pthread_mutex_lock(&g_stage_lock);
    bool staged_ok = atomic_stage_so_locked(src_path, staged_path);
    pthread_mutex_unlock(&g_stage_lock);
    if (!staged_ok) return nullptr;

    void* h = nullptr;
    if (extinfo && g_real_android_dlopen_ext) {
        h = g_real_android_dlopen_ext(staged_path, flags | RTLD_GLOBAL, extinfo);
    }
    if (!h) {
        (void)::dlerror();
        h = ::dlopen(staged_path, flags | RTLD_GLOBAL);
    }
    if (h) {
        install_nebula_dlopen_hooks();
        (void)::dlerror();
    }
    return h;
}

static void* resolve_and_stage_nebula_lib(const char* filename, int flags, const void* extinfo) {
    if (!filename || filename[0] == '\0' || g_nebula_stage_dir[0] == '\0') return nullptr;

    char resolved_src[700] = {0};
    char resolved_dir[512] = {0};

    if (filename[0] == '/') {
        char real_buf[PATH_MAX] = {0};
        const char* probe_path = filename;
        if (realpath(filename, real_buf) != nullptr && real_buf[0] == '/') {
            probe_path = real_buf;
        }
        size_t stage_len = strlen(g_nebula_stage_dir);
        bool in_stage_dir = (stage_len > 0 && strncmp(probe_path, g_nebula_stage_dir, stage_len) == 0
                             && (probe_path[stage_len] == '/' || probe_path[stage_len] == '\0'));
        if (!in_stage_dir && access(probe_path, R_OK) == 0) {
            snprintf(resolved_src, sizeof(resolved_src), "%s", probe_path);
            const char* slash = strrchr(probe_path, '/');
            if (slash && slash > probe_path) {
                size_t dlen = (size_t)(slash - probe_path);
                if (dlen >= sizeof(resolved_dir)) dlen = sizeof(resolved_dir) - 1;
                memcpy(resolved_dir, probe_path, dlen);
                resolved_dir[dlen] = '\0';
                if (g_nebula_lib_dir[0] == '\0') {
                    snprintf(g_nebula_lib_dir, sizeof(g_nebula_lib_dir), "%s", resolved_dir);
                }
            }
        }
    }

    if (resolved_src[0] == '\0') {
        const char* base = path_basename_ptr(filename);
        if (base && base[0] != '\0') {
            const char* candidate_dirs[9] = {
                g_nebula_lib_dir,
                "/system/app/com.xreal.evapro.nebula/lib/arm64",
                "/system/priv-app/com.xreal.evapro.nebula/lib/arm64",
                "/system/priv-app/Nebula/lib/arm64",
                "/product/app/com.xreal.evapro.nebula/lib/arm64",
                "/product/priv-app/com.xreal.evapro.nebula/lib/arm64",
                "/product/priv-app/Nebula/lib/arm64",
                "/system_ext/priv-app/Nebula/lib/arm64",
                "/vendor/priv-app/Nebula/lib/arm64"
            };
            for (int i = 0; i < 9; ++i) {
                if (!candidate_dirs[i] || candidate_dirs[i][0] == '\0') continue;
                char probe[700];
                snprintf(probe, sizeof(probe), "%s/%s", candidate_dirs[i], base);
                if (access(probe, R_OK) == 0) {
                    snprintf(resolved_src, sizeof(resolved_src), "%s", probe);
                    snprintf(resolved_dir, sizeof(resolved_dir), "%s", candidate_dirs[i]);
                    break;
                }
            }
        }
    }

    if (resolved_src[0] == '\0') return nullptr;
    void* h = stage_and_dlopen_one(resolved_src, resolved_dir, flags, extinfo, 0);
    if (h) {
        LOGI("Staged & loaded NRSDK module: %s (from %s)", path_basename_ptr(resolved_src), resolved_dir);
    }
    return h;
}

static void* hooked_dlopen(const char* filename, int flags) {
    if (t_dlopen_hook_depth > 0) {
        return ::dlopen(filename, flags);
    }
    t_dlopen_hook_depth++;
    void* h = ::dlopen(filename, flags);
    if (h) {
        if (filename && (strstr(filename, "nebula") || strstr(filename, "Nebula") || strstr(filename, "libnr_"))) {
            install_nebula_dlopen_hooks();
        }
        (void)::dlerror();
        t_dlopen_hook_depth--;
        return h;
    }
    (void)::dlerror();
    h = resolve_and_stage_nebula_lib(filename, flags, nullptr);
    if (h) (void)::dlerror();
    t_dlopen_hook_depth--;
    return h;
}

static void* hooked_android_dlopen_ext(const char* filename, int flags, const void* extinfo) {
    if (!g_real_android_dlopen_ext) {
        g_real_android_dlopen_ext = reinterpret_cast<PFN_android_dlopen_ext>(
                dlsym(RTLD_DEFAULT, "android_dlopen_ext"));
    }
    if (t_dlopen_hook_depth > 0) {
        return g_real_android_dlopen_ext ? g_real_android_dlopen_ext(filename, flags, extinfo)
                                         : ::dlopen(filename, flags);
    }
    t_dlopen_hook_depth++;
    void* h = g_real_android_dlopen_ext ? g_real_android_dlopen_ext(filename, flags, extinfo)
                                        : ::dlopen(filename, flags);
    if (h) {
        if (filename && (strstr(filename, "nebula") || strstr(filename, "Nebula") || strstr(filename, "libnr_"))) {
            install_nebula_dlopen_hooks();
        }
        (void)::dlerror();
        t_dlopen_hook_depth--;
        return h;
    }
    (void)::dlerror();
    h = resolve_and_stage_nebula_lib(filename, flags, extinfo);
    if (h) (void)::dlerror();
    t_dlopen_hook_depth--;
    return h;
}

static void patch_got_relocs(uintptr_t base_addr, const Elf64_Rela* rels, size_t rel_bytes,
                             const Elf64_Sym* symtab, const char* strtab) {
    if (!rels || !symtab || !strtab || rel_bytes < sizeof(Elf64_Rela)) return;
    size_t page_sz = (size_t)sysconf(_SC_PAGESIZE);
    if (page_sz < 4096) page_sz = 4096;

    size_t count = rel_bytes / sizeof(Elf64_Rela);
    for (size_t i = 0; i < count; ++i) {
        uint32_t rtype = ELF64_R_TYPE(rels[i].r_info);
        if (rtype != R_AARCH64_JUMP_SLOT && rtype != R_AARCH64_GLOB_DAT) continue;
        uint32_t sym_idx = ELF64_R_SYM(rels[i].r_info);
        if (sym_idx == 0) continue;

        const char* sym_name = strtab + symtab[sym_idx].st_name;
        void* replacement = nullptr;
        if (strcmp(sym_name, "dlopen") == 0) {
            replacement = reinterpret_cast<void*>(&hooked_dlopen);
        } else if (strcmp(sym_name, "android_dlopen_ext") == 0) {
            replacement = reinterpret_cast<void*>(&hooked_android_dlopen_ext);
        }
        if (!replacement) continue;

        void** slot = reinterpret_cast<void**>(base_addr + rels[i].r_offset);
        if (*slot == replacement) continue;

        uintptr_t page_start = reinterpret_cast<uintptr_t>(slot) & ~(page_sz - 1);
        if (mprotect(reinterpret_cast<void*>(page_start), page_sz, PROT_READ | PROT_WRITE) == 0) {
            *slot = replacement;
            mprotect(reinterpret_cast<void*>(page_start), page_sz, PROT_READ);
        }
    }
}

static int phdr_hook_callback(struct dl_phdr_info* info, size_t /*size*/, void* /*data*/) {
    if (!info || !info->dlpi_name || info->dlpi_name[0] == '\0') return 0;
    const char* name = info->dlpi_name;
    // Iron Law 3: NEVER hook our own libpikachu_mr.so, libstarhand_mr.so, or system libc/libdl!
    if (strstr(name, "libpikachu") != nullptr ||
        strstr(name, "libtokyosky") != nullptr ||
        strstr(name, "libstarhand") != nullptr ||
        strstr(name, "libsolarorb") != nullptr) return 0;

    bool should_hook = (strstr(name, "libnr_") != nullptr) ||
                       (strstr(name, "nr_api") != nullptr) ||
                       (strstr(name, "nebula_arm64") != nullptr) ||
                       (strstr(name, "evapro.nebula") != nullptr) ||
                       (strstr(name, "nebula.universal") != nullptr) ||
                       (strstr(name, "nebula.mainland") != nullptr) ||
                       (strstr(name, "nreal.glasses") != nullptr) ||
                       (strstr(name, "xreal.companion") != nullptr) ||
                       (strstr(name, "/Nebula/") != nullptr) ||
                       (strstr(name, "libSNPE") != nullptr) ||
                       (strstr(name, "libQnn") != nullptr);
    if (!should_hook) return 0;

    const Elf64_Dyn* dyn = nullptr;
    for (int i = 0; i < info->dlpi_phnum; ++i) {
        if (info->dlpi_phdr[i].p_type == PT_DYNAMIC) {
            dyn = reinterpret_cast<const Elf64_Dyn*>(info->dlpi_addr + info->dlpi_phdr[i].p_vaddr);
            break;
        }
    }
    if (!dyn) return 0;

    auto to_ptr = [&](Elf64_Addr p) -> uintptr_t {
        return (p < info->dlpi_addr) ? (info->dlpi_addr + p) : p;
    };

    const Elf64_Sym* symtab = nullptr;
    const char* strtab = nullptr;
    const Elf64_Rela* jmprel = nullptr;
    size_t pltrelsz = 0;
    const Elf64_Rela* rela = nullptr;
    size_t relasz = 0;

    for (const Elf64_Dyn* d = dyn; d->d_tag != DT_NULL; ++d) {
        switch (d->d_tag) {
            case DT_SYMTAB:   symtab   = reinterpret_cast<const Elf64_Sym*>(to_ptr(d->d_un.d_ptr)); break;
            case DT_STRTAB:   strtab   = reinterpret_cast<const char*>(to_ptr(d->d_un.d_ptr)); break;
            case DT_JMPREL:   jmprel   = reinterpret_cast<const Elf64_Rela*>(to_ptr(d->d_un.d_ptr)); break;
            case DT_PLTRELSZ: pltrelsz = (size_t)d->d_un.d_val; break;
            case DT_RELA:     rela     = reinterpret_cast<const Elf64_Rela*>(to_ptr(d->d_un.d_ptr)); break;
            case DT_RELASZ:   relasz   = (size_t)d->d_un.d_val; break;
            default: break;
        }
    }

    if (symtab && strtab) {
        if (jmprel && pltrelsz > 0) patch_got_relocs(info->dlpi_addr, jmprel, pltrelsz, symtab, strtab);
        if (rela && relasz > 0)     patch_got_relocs(info->dlpi_addr, rela, relasz, symtab, strtab);
    }
    return 0;
}

static void install_nebula_dlopen_hooks() {
    if (!g_real_android_dlopen_ext) {
        g_real_android_dlopen_ext = reinterpret_cast<PFN_android_dlopen_ext>(
                dlsym(RTLD_DEFAULT, "android_dlopen_ext"));
    }
    dl_iterate_phdr(phdr_hook_callback, nullptr);
}

static bool load_nrsdk_loader() {
    if (g_nr.loaded && g_nr.handle) return true;
    ::dlopen("libc++_shared.so", RTLD_NOW | RTLD_GLOBAL);
    ::dlopen("libnr_libusb.so", RTLD_NOW | RTLD_GLOBAL);

    g_nr.handle = ::dlopen("libnr_loader.so", RTLD_NOW | RTLD_GLOBAL);
    if (!g_nr.handle) {
        g_nr.handle = hooked_dlopen("libnr_api.so", RTLD_NOW | RTLD_GLOBAL);
    }
    if (!g_nr.handle) {
        g_nr.handle = ::dlopen("libnr_api.xreal.so", RTLD_NOW | RTLD_GLOBAL);
    }
    if (!g_nr.handle) {
        LOGE("dlopen(libnr_loader.so) failed: %s", ::dlerror());
        return false;
    }

    install_nebula_dlopen_hooks();

    PFN_NRGetProcAddr get_proc = reinterpret_cast<PFN_NRGetProcAddr>(dlsym(g_nr.handle, "NRGetProcAddr"));

    RESOLVE_NR(NRAPICreate);
    RESOLVE_NR(NRAPIInitSetChannelIdentifier);
    RESOLVE_NR(NRAPIInitSetNetworkType);
    RESOLVE_NR(NRAPIStart);
    RESOLVE_NR(NRAPIStop);
    RESOLVE_NR(NRAPIDestroy);

    RESOLVE_NR(NRHMDCreate);
    RESOLVE_NR(NRHMDStart);
    RESOLVE_NR(NRHMDGetComponentFov);
    RESOLVE_NR(NRHMDGetComponentPoseFromHead);
    RESOLVE_NR(NRHMDStop);
    RESOLVE_NR(NRHMDDestroy);

    RESOLVE_NR(NRGlassesControlCreate);
    RESOLVE_NR(NRGlassesControlStart);
    RESOLVE_NR(NRGlassesControlStop);
    RESOLVE_NR(NRGlassesControlDestroy);
    RESOLVE_NR(NRGlassesControlGetElectrochromicLevel);
    RESOLVE_NR(NRGlassesControlGetElectrochromicTotalLevel);
    RESOLVE_NR(NRGlassesControlSetElectrochromicLevel);

    RESOLVE_NR(NRPerceptionGroupCreate);
    RESOLVE_NR(NRPerceptionGroupGetCount);
    RESOLVE_NR(NRPerceptionGroupCheckPerceptionType);
    RESOLVE_NR(NRPerceptionGroupGetDescription);
    RESOLVE_NR(NRPerceptionGroupGetSupportedFeatures);
    RESOLVE_NR(NRPerceptionGroupGetPerceptionId);
    RESOLVE_NR(NRPerceptionGroupDestroy);

    RESOLVE_NR(NRPerceptionCreate);
    RESOLVE_NR(NRConfigCreate);
    RESOLVE_NR(NRConfigSetHandTrackingEnabled);
    RESOLVE_NR(NRConfigSetTrackablePlaneFindingMode);
    RESOLVE_NR(NRConfigDestroy);
    RESOLVE_NR(NRPerceptionStart);
    RESOLVE_NR(NRPerceptionGetHMDTimeNanos);
    RESOLVE_NR(NRPerceptionStop);
    RESOLVE_NR(NRPerceptionDestroy);

    RESOLVE_NR(NRPerceptionObjectListCreate);
    RESOLVE_NR(NRPerceptionObjectListDestroy);
    RESOLVE_NR(NRPerceptionUpdateTrackables);
    RESOLVE_NR(NRPerceptionObjectListGetSize);
    RESOLVE_NR(NRPerceptionObjectListAcquireItem);

    auto resolve_void_nr = [&](const char* sym) -> void* {
        void* p = dlsym(g_nr.handle, sym);
        if (!p && get_proc) {
            void* fp = nullptr;
            if (get_proc(sym, &fp) == 0 && fp) p = fp;
        }
        return p;
    };
    g_nr.fn_NRTrackableGetIdentifier     = resolve_void_nr("NRTrackableGetIdentifier");
    g_nr.fn_NRTrackableGetTrackingState  = resolve_void_nr("NRTrackableGetTrackingState");
    g_nr.fn_NRTrackablePlaneGetType      = resolve_void_nr("NRTrackablePlaneGetType");
    g_nr.fn_NRTrackablePlaneGetCenterPose= resolve_void_nr("NRTrackablePlaneGetCenterPose");
    g_nr.fn_NRTrackablePlaneGetExtentX   = resolve_void_nr("NRTrackablePlaneGetExtentX");
    g_nr.fn_NRTrackablePlaneGetExtentZ   = resolve_void_nr("NRTrackablePlaneGetExtentZ");

    RESOLVE_NR(NRHeadTrackingCreate);
    RESOLVE_NR(NRHeadTrackingAcquireHeadPose);
    RESOLVE_NR(NRHeadPoseGetPose);
    RESOLVE_NR(NRHeadPoseDestroy);
    RESOLVE_NR(NRHeadTrackingDestroy);

    RESOLVE_NR(NRHandTrackingDataAcquire);
    RESOLVE_NR(NRHandTrackingDataGetHandsCount);
    RESOLVE_NR(NRHandStateCreate);
    RESOLVE_NR(NRHandStateIsTracked);
    RESOLVE_NR(NRHandStateGetHandType);
    RESOLVE_NR(NRHandStateGetGestureType);
    RESOLVE_NR(NRHandStateGetHandJointCount);
    RESOLVE_NR(NRHandJointCreate);
    RESOLVE_NR(NRHandJointGetType);
    RESOLVE_NR(NRHandJointGetPose);
    RESOLVE_NR(NRHandJointDestroy);
    RESOLVE_NR(NRHandStateDestroy);
    RESOLVE_NR(NRHandTrackingDataDestroy);

    RESOLVE_NR(NRHandTrackingStop);
    RESOLVE_NR(NRGlassDisconnect);

    (void)::dlerror();
    g_nr.loaded = (g_nr.NRAPICreate && g_nr.NRAPIStart && g_nr.NRPerceptionCreate && g_nr.NRHeadTrackingAcquireHeadPose);
    LOGI("libnr_loader.so loaded=%d planeCfg=%d", g_nr.loaded ? 1 : 0, g_nr.NRConfigSetTrackablePlaneFindingMode ? 1 : 0);
    return g_nr.loaded;
}

struct NrApiModuleSearch {
    char path[700];
    uintptr_t exec_lo;
    uintptr_t exec_hi;
    bool found;
};

static int find_nr_api_phdr_cb(struct dl_phdr_info* info, size_t /*size*/, void* data) {
    if (!info || !info->dlpi_name || !data) return 0;
    const char* name = info->dlpi_name;
    if (strstr(name, "libnr_api") != nullptr && strstr(name, "libnr_loader") == nullptr) {
        NrApiModuleSearch* out = reinterpret_cast<NrApiModuleSearch*>(data);
        snprintf(out->path, sizeof(out->path), "%s", name);
        out->exec_lo = UINTPTR_MAX;
        out->exec_hi = 0;
        for (int i = 0; i < info->dlpi_phnum; ++i) {
            if (info->dlpi_phdr[i].p_type == PT_LOAD && (info->dlpi_phdr[i].p_flags & PF_X)) {
                uintptr_t lo = info->dlpi_addr + info->dlpi_phdr[i].p_vaddr;
                uintptr_t hi = lo + info->dlpi_phdr[i].p_memsz;
                if (lo < out->exec_lo) out->exec_lo = lo;
                if (hi > out->exec_hi) out->exec_hi = hi;
            }
        }
        out->found = (out->exec_hi > out->exec_lo);
        return 1;
    }
    return 0;
}

// Safely inspects AArch64 prologue of NRTrackablePlaneGetCenterPose inside libnr_api.so
// to distinguish 3-arg (perc_h, plane_h, out_pose) vs 2-arg (plane_h, out_pose) with zero crash risk.
static void verify_nr_plane_api_abi() {
    if (g_nr.plane_api_arity != 0) return;
    NrApiModuleSearch mod = {};
    dl_iterate_phdr(find_nr_api_phdr_cb, &mod);
    if (!mod.found || mod.path[0] == '\0') return;

    void* api_lib = ::dlopen(mod.path, RTLD_NOLOAD);
    if (!api_lib) { (void)::dlerror(); return; }

    auto refresh_sym = [&](const char* s, void*& dst) {
        void* p = dlsym(api_lib, s);
        if (p) dst = p;
    };
    refresh_sym("NRTrackableGetIdentifier",      g_nr.fn_NRTrackableGetIdentifier);
    refresh_sym("NRTrackableGetTrackingState",   g_nr.fn_NRTrackableGetTrackingState);
    refresh_sym("NRTrackablePlaneGetType",       g_nr.fn_NRTrackablePlaneGetType);
    refresh_sym("NRTrackablePlaneGetCenterPose", g_nr.fn_NRTrackablePlaneGetCenterPose);
    refresh_sym("NRTrackablePlaneGetExtentX",    g_nr.fn_NRTrackablePlaneGetExtentX);
    refresh_sym("NRTrackablePlaneGetExtentZ",    g_nr.fn_NRTrackablePlaneGetExtentZ);
    (void)::dlerror();

    uintptr_t pc = reinterpret_cast<uintptr_t>(g_nr.fn_NRTrackablePlaneGetCenterPose);
    if (pc < mod.exec_lo || pc + 64 > mod.exec_hi || (pc & 3u) != 0) return;

    const uint32_t* insns = reinterpret_cast<const uint32_t*>(pc);
    // Follow at most 1 direct B imm26 wrapper jump inside libnr_api.so
    for (int pre = 0; pre < 3; ++pre) {
        uint32_t w = insns[pre];
        if (w == 0xD503233Fu || w == 0xD503245Fu || w == 0xD503201Fu) continue; // PACIASP / BTI / NOP
        if ((w & 0xFC000000u) == 0x14000000u) {
            int32_t imm26 = ((int32_t)(w << 6)) >> 4;
            uintptr_t target = pc + (uintptr_t)pre * 4 + (intptr_t)imm26;
            if (target >= mod.exec_lo && target + 64 <= mod.exec_hi) {
                insns = reinterpret_cast<const uint32_t*>(target);
            }
        }
        break;
    }

    bool x2_read = false;
    bool x2_clobbered = false;
    bool x1_ptr_used = false;
    for (int i = 0; i < 14; ++i) {
        uint32_t w = insns[i];
        if (w == 0xD65F03C0u || (w & 0xFC000000u) == 0x94000000u || (w & 0xFC000000u) == 0x14000000u) {
            break; // Stop at RET, BL, or B
        }
        // CBZ / CBNZ Wt/Xt
        if ((w & 0x7E000000u) == 0x34000000u) {
            uint32_t rt = w & 0x1Fu;
            if (rt == 2 && !x2_clobbered) x2_read = true;
            if (rt == 1) x1_ptr_used = true;
            continue;
        }
        // ORR Xd, XZR, Xm (MOV register)
        if ((w & 0x7FE0FFE0u) == 0x2A0003E0u) {
            uint32_t rd = w & 0x1Fu;
            uint32_t rm = (w >> 16) & 0x1Fu;
            if (rm == 2 && !x2_clobbered) x2_read = true;
            if (rm == 1) x1_ptr_used = true;
            if (rd == 2) x2_clobbered = true;
            continue;
        }
        // Load/Store unsigned immediate or STP/LDP using base Rn
        if ((w & 0x3B000000u) == 0x39000000u || (w & 0x3A000000u) == 0x28000000u) {
            uint32_t rn = (w >> 5) & 0x1Fu;
            if (rn == 2 && !x2_clobbered) x2_read = true;
            if (rn == 1) x1_ptr_used = true;
        }
    }

    if (x2_read) {
        g_nr.plane_api_arity = 3;
    } else if (x1_ptr_used) {
        g_nr.plane_api_arity = 2;
    }
    LOGI("Verified NRSDK TrackablePlane ABI inside libnr_api.so: arity=%d (x2_read=%d x1_used=%d)",
         g_nr.plane_api_arity, x2_read ? 1 : 0, x1_ptr_used ? 1 : 0);
}

// ============================================================================
// 3. Skeletal Character Data, 24-Animation Definitions, Props & Hand State
// ============================================================================
static const int NUM_ANIMS       = 24;
static const int NUM_BUTTONS     = 13;
static const int NUM_BANNERS     = 68;
static const int NUM_WRIST_BTNS  = 4;
static const int NUM_CHAR_TEX    = 24;
static const int NUM_BATTLE_TEX  = 64;
static const int NUM_MODELS      = 8;
static const int MAX_BONES       = 64;
static const int MAX_SUBMESHES   = 6;
static const int MAX_JOINTS      = 32;
static const int TRAIL_LEN       = 20;
static const int MAX_PARTICLES   = 36;
static const int MAX_BATTLE_VFX  = 192;
static const int MAX_LIGHTNING   = 10;
static const int BOLT_PTS        = 9;
static const int MAX_PLATFORMS   = 16;
static const int NUM_PKMA_CLIPS  = 7;
static const int MAX_LEAF_INST   = 140;
static const int MAX_METEORS     = 8;
static const int MAX_DECALS      = 10;
static const int DYN_BOLT_SEGS   = 32; // 2^5 = 32 segments (33 3D Midpoint-Displacement vertices!)

// Canonical 18 Pokémon Elemental Types (0..17) + NONE (-1)
enum PokeTypeId {
    PTYPE_NONE     = -1,
    PTYPE_NORMAL   = 0,
    PTYPE_FIRE     = 1,
    PTYPE_WATER    = 2,
    PTYPE_ELECTRIC = 3,
    PTYPE_GRASS    = 4,
    PTYPE_ICE      = 5,
    PTYPE_FIGHTING = 6,
    PTYPE_POISON   = 7,
    PTYPE_GROUND   = 8,
    PTYPE_FLYING   = 9,
    PTYPE_PSYCHIC  = 10,
    PTYPE_BUG      = 11,
    PTYPE_ROCK     = 12,
    PTYPE_GHOST    = 13,
    PTYPE_DRAGON   = 14,
    PTYPE_DARK     = 15,
    PTYPE_STEEL    = 16,
    PTYPE_FAIRY    = 17
};

// Playable 5-Pokémon Battle Roster (Both Player & Opponent can freely switch!)
enum BattleSpeciesId {
    BSPEC_PIKACHU   = 0, // ⚡ 皮卡丘 (48-bone native rig + 24 clips)
    BSPEC_CHARIZARD = 1, // 🔥 喷火龙 (Official 3DS 63-bone rig + 7 GFMotion clips)
    BSPEC_BLASTOISE = 2, // 🌊 水箭龟 (Official 3DS 44-bone rig + 7 GFMotion clips)
    BSPEC_VENUSAUR  = 3, // 🍃 妙蛙花 (Official 3DS 58-bone rig + 7 GFMotion clips)
    BSPEC_MEWTWO    = 4, // 🔮 超梦   (Official 3DS 55-bone rig + 7 GFMotion clips)
    NUM_BATTLE_SPECIES = 5
};

// 4 Physical 3D Status Ailments
enum BattleStatusId {
    BSTATUS_NONE = 0,
    BSTATUS_BRN  = 1, // 🔥 灼伤: 3D swirling flames + 1/16 HP burn tick + 0.5x physical atk
    BSTATUS_FRZ  = 2, // ❄️ 冰冻: 3D translucent polyhedral ice crystal shell + pose freeze
    BSTATUS_PAR  = 3, // ⚡ 麻痹: 3D jumping surface electric arcs + 0.5x speed + 25% stun
    BSTATUS_PSN  = 4  // ☠️ 中毒: 3D rising purple toxic miasma bubbles + 1/8 HP poison tick
};

// Unified Battle Move Table (6 Flagship 3-Stage Ultimates + 7 Classic Moves = 13 Moves)
enum UnifiedMoveId {
    UMOVE_THUNDERBOLT  = 0,  // ⚡ 十万伏特 (Electric Flagship 3-Stage)
    UMOVE_FIRE_BLAST   = 1,  // 🔥 大字爆炎 (Fire Flagship 3-Stage)
    UMOVE_HYDRO_PUMP   = 2,  // 🌊 高压水炮 (Water Flagship 3-Stage)
    UMOVE_LEAF_STORM   = 3,  // 🍃 飞叶风暴 (Grass Flagship 3-Stage, 140x GPU Instanced)
    UMOVE_DRACO_METEOR = 4,  // ☄️ 流星群   (Dragon Flagship 3-Stage, Space Rift + 8 Meteors)
    UMOVE_PSYCHIC      = 5,  // 🔮 精神强念 (Psychic Flagship 3-Stage, Levitate + 3 Holo Rings)
    UMOVE_QUICK_ATTACK = 6,  // 💨 电光一闪 (Normal, +1 Speed Priority Z-Dash)
    UMOVE_IRON_TAIL    = 7,  // 🗡️ 铁尾     (Steel, Somersault Chrome Tail Slam)
    UMOVE_FLAMETHROWER = 8,  // 🔥 喷射火焰 (Fire, Roaring Flame Stream, BRN chance)
    UMOVE_DRAGON_CLAW  = 9,  // 🐉 龙之爪   (Dragon, Emerald Dual-Claw Aerial Slash)
    UMOVE_ICE_BEAM     = 10, // ❄️ 冰冻光束 (Ice, Crystalline Beam, 30% FRZ)
    UMOVE_SLUDGE_BOMB  = 11, // 🧪 污泥炸弹 (Poison, Toxic Mire Barrage, 35% PSN)
    UMOVE_VOLT_TACKLE  = 12, // 💥 伏特攻击 (Electric Voice Ultimate)
    NUM_UNIFIED_MOVES  = 13
};

// Turn-Based Pokémon AR Battle State Machine (Speed-Ordered Symmetric Engine!)
enum BattlePhase {
    BPHASE_NONE          = 0,
    BPHASE_INTRO         = 1, // 双方宝可梦战吼登场!
    BPHASE_PLAYER_TURN   = 2, // 玩家回合：裸手点击4张技能卡 / 换宠 / 语音喊招!
    BPHASE_FIRST_ATTACK  = 3, // 先手方施放招式三阶段演出
    BPHASE_SECOND_ATTACK = 4, // 后手方施放招式三阶段演出
    BPHASE_TURN_END      = 5, // 回合末异常状态结算 (灼伤/中毒扣血与特效)
    BPHASE_VICTORY       = 6, // 击败对手胜利欢呼 (含0.3x慢动作KO特写)
    BPHASE_DEFEAT        = 7  // 我方体力耗尽 (含0.3x慢动作KO特写，支持一键/语音再战)
};

// 3DS Official PKMA Clip Slots (0..6)
enum PkmaClipSlot {
    PKMA_IDLE        = 0,
    PKMA_APPEAR      = 1,
    PKMA_ATK_PHYS    = 2,
    PKMA_ATK_SPEC    = 3,
    PKMA_HIT_FLINCH  = 4,
    PKMA_FAINT_KO    = 5,
    PKMA_HAPPY_WIN   = 6
};

struct BattleVfxOrb {
    bool  active   = false;
    int   kind     = 0; // 0=FireEmber, 1=WaterDrop, 2=GoldSpark, 3=LavaChunk, 4=IceShard, 5=SludgeDrop, 6=DashGhost, 7=DragonSlash, 8=LeafFlutter
    Vec3  pos      = {0, 0, 0};
    Vec3  vel      = {0, 0, 0};
    Vec3  color    = {1, 1, 1};
    float size     = 0.03f;
    float gravity  = 0.0f;
    float bounce   = 0.0f;
    float spin     = 0.0f;
    float life     = 0.0f;
    float max_life = 1.0f;
};

struct BattleGroundDecal {
    bool  active   = false;
    int   kind     = 0; // 10=DaiScorch, 11=WaterPuddle, 12=ThunderCracks, 13=LeafHalo, 14=MagmaCrater
    Vec3  pos      = {0, 0, 0};
    float radius   = 0.35f;
    float yaw      = 0.0f;
    float life     = 0.0f;
    float max_life = 3.0f;
};

struct DracoMeteorUnit {
    bool  spawned  = false;
    bool  impacted = false;
    Vec3  start_p  = {0, 0, 0};
    Vec3  target_p = {0, 0, 0};
    Vec3  cur_p    = {0, 0, 0};
    float prog     = 0.0f;
};

struct MidpointArc3D {
    bool  active = false;
    float width  = 0.018f;
    int   count  = DYN_BOLT_SEGS + 1;
    Vec3  pts[DYN_BOLT_SEGS + 1];
};

enum HandAffinityKind {
    AFF_NONE              = 0,
    AFF_CHEEK_PALM_NUZZLE = 1, // 小脸贴在你的手心里蹭蹭 (3种随机撒娇变体)
    AFF_FINGER_SNIFF_BOOP = 2, // 凑近嗅闻你的指尖 + 鼻尖轻碰指尖
    AFF_FINGER_PAW_HUG    = 3, // 双爪合拢抱住你的手指
    AFF_FINGER_PAW_TAP    = 4, // 单爪肉垫轻拍/追逐挑逗你的手指
    AFF_HIGH_FIVE         = 5, // 立掌击掌 High-Five!
    AFF_CHIN_SCRATCH      = 6, // 托下巴挠痒痒仰头享受
    AFF_FINGER_SUMO_PUSH  = 7, // 明确单指抵胸慢推比力气！
    AFF_DOG_SHAKE_PAW     = 8  // 🐾 训犬握手 / 换手 (乖巧坐好把左/右前爪搭进你掌心!)
};

// Mutually-exclusive Committed Touch Session Lock (100% eliminates twitching between push/tickle/pet!)
enum TouchSessionKind {
    TSESS_NONE        = 0,
    TSESS_PET_HEAD    = 1, // 抚摸头顶/耳畔顺毛 (最高优先级)
    TSESS_PALM_CHEEK  = 2, // 手心贴脸颊依偎
    TSESS_FINGER_PLAY = 3, // 手指挑逗互动 (猫爪拍指 / 嗅闻碰鼻 / 双爪抱指)
    TSESS_CHIN_TICKLE = 4, // 托下巴挠痒痒
    TSESS_BELLY_LAUGH = 5, // 低位手指轻挠小肚皮大笑
    TSESS_HIGH_FIVE   = 6, // 立掌击掌
    TSESS_SUMO_PUSH   = 7, // 明确单指抵住前胸发力比力气
    TSESS_SHAKE_PAW   = 8  // 🐾 低位伸手心 -> 乖巧握手 / 换手!
};

// Trained-Dog Obedience & Trick State Machine ("与训练好的狗类似的互动手势 + 伸指2s绕圈后空翻")
enum DogTrickKind {
    DTRICK_NONE           = 0,
    DTRICK_ATTENTIVE_LOCK = 1, // ☝️ 竖耳专注紧盯你伸出的指挥手指 (2s蓄力锁定预备!)
    DTRICK_BACKFLIP       = 2, // 🤸 指尖绕一圈指挥 -> 单次干净利落360°后空翻 + 得意摇尾亮相!
    DTRICK_SIT_STAY       = 3, // ✊ 握拳稳停口令 -> 端正收腿坐好，竖耳摇尾等指令!
    DTRICK_LIE_DOWN       = 4, // 🖐⬇️ 掌心下压口令 -> 顺从四肢贴地趴卧摇尾巴!
    DTRICK_ROLL_OVER      = 5  // 🔄 二段压手口令 -> 开心原地360°翻身打滚!
};

// 3D Throw-and-Fetch Toy Ball Game State ("丢球让他捡回来!")
enum FetchState {
    FETCH_NONE         = 0,
    FETCH_IN_USER_HAND = 1, // 球握在玩家手里，皮卡丘兴奋压低身子摇尾盯着球准备追!
    FETCH_BALL_FLYING  = 2, // 球沿3D抛物线飞出并在地面弹跳滚动，皮卡丘四足小跑狂奔追球!
    FETCH_PIKA_SCOOP   = 3, // 皮卡丘追上球，俯身用两只小黄爪把球抱起来!
    FETCH_PIKA_RETURN  = 4, // 皮卡丘双爪抱着球一路小跑回到你面前/你的手边!
    FETCH_PIKA_OFFER   = 5  // 皮卡丘站在你面前高举双爪把球献宝递给你(伸手碰球即可接回再丢!)
};

enum IdleHabitKind {
    HABIT_GENTLE_GAZE_YOU     = 0,  // 松鼠式四足趴伏仰视 / 温柔对视微笑
    HABIT_PALM_STROLL_PEEK    = 1,  // 四足爬到掌心指尖边缘 + 趴着低头往下张望!
    HABIT_DROWSY_YAWN_NAP     = 2,  // 伸懒腰打哈欠 -> 点头瞌睡 -> 蜷在手心小憩冒Zzz
    HABIT_MICRO_EXPRESSIONS   = 3,  // 做小表情秀(挤眼甜笑 / 鼓腮赌气哼 / 捂嘴害羞 / 惊喜瞪眼)
    HABIT_LOOK_AROUND_SCAN    = 4,  // 警觉看周围环境 + 双耳像雷达一样独立转动
    HABIT_GUIDE_LOOK_AHEAD    = 5,  // 指引你看前方！转身伸爪前指 + 回头喊你往前看
    HABIT_CURIOUS_SNIFF       = 6,  // 好奇低头嗅闻手心纹路轻拍试探 / 歪头杀疑惑打量
    HABIT_GROOM_FACE_EARS     = 7,  // 整理身体1: 小爪洗脸揉脸颊 + 把长耳朵拉下来顺毛弹回
    HABIT_GROOM_BELLY_TAIL    = 8,  // 整理身体2: 把闪电尾抱到身前顺毛 + 拍肚皮全身抖毛
    HABIT_SIT_DANGLE_HUM      = 9,  // 乖巧盘坐在掌心前后晃动两只小短腿 + 歪头哼歌摇尾
    HABIT_SQUIRREL_QUAD_PERCH = 10, // 松鼠式四肢趴伏翘尾 + 警觉半立双爪抱胸张望!
    HABIT_QUAD_SCAMPER_SNIFF  = 11  // 松鼠式四肢着地小碎步走走停停爬行嗅探!
};
static const int NUM_IDLE_HABITS = 12;

enum PlatformKind {
    PLAT_FLOOR = 0, // 地面 (Floor)
    PLAT_LOW   = 1, // 椅子 / 床铺 / 沙发 (+0.26m ~ +0.58m)
    PLAT_HIGH  = 2  // 书桌 / 餐桌 / 茶几 (+0.58m ~ +1.15m)
};

enum PetLocoState {
    PET_POKEBALL_DROP = 0, // 开场3D精灵球抛物线落地弹跳登场
    PET_SURFACE_IDLE  = 1, // 在地面/椅子/床/桌面上驻足仰望互动
    PET_SURFACE_WALK  = 2, // 在当前台面上四足小跑/双足散步巡游
    PET_JUMP_PREP     = 3, // 跨台或跳上手掌前的屈膝蓄力
    PET_JUMP_ARC      = 4, // 3D抛物线腾空飞跃(含平滑缩放过渡)
    PET_JUMP_LAND     = 5, // 落地弹性缓冲
    PET_ON_HAND       = 6  // 稳稳站在玩家手掌心，随手移动兜风!
};

struct EnvPlatform {
    bool active = false;
    uint64_t trackable_id = 0;
    int source = 0;   // 0=Floor, 1=NRSDK SLAM Plane, 2=Hand-Patted Real Furniture, 3=Room Preset
    int kind = PLAT_FLOOR;
    Vec3 center = {0.0f, -1.32f, -1.0f};
    float half_x = 1.15f;
    float half_z = 1.15f;
    float yaw = 0.0f;
    float reveal_glow = 0.0f;
    float last_seen = 0.0f;
};

enum BoneRole {
    ROLE_ROOT      = 0,
    ROLE_WAIST     = 1,
    ROLE_HIPS      = 2,
    ROLE_SPINE1    = 3,
    ROLE_SPINE2    = 4,
    ROLE_HEAD      = 5,
    ROLE_EAR       = 6,
    ROLE_SHOULDER  = 7,
    ROLE_UPPER_ARM = 8,
    ROLE_FORE_ARM  = 9,
    ROLE_HAND      = 10,
    ROLE_THIGH     = 11,
    ROLE_SHIN      = 12,
    ROLE_FOOT      = 13,
    ROLE_TOE       = 14,
    ROLE_TAIL      = 15,
    ROLE_BELLY     = 16,
    ROLE_END       = 17
};

enum EyeTile {
    EYE_NORMAL   = 0, // (0, 0)
    EYE_HALF_LID = 1, // (0, 1)
    EYE_CLOSED   = 2, // (0, 2)
    EYE_WINCE    = 3, // (0, 3) >_<
    EYE_ANGRY    = 4, // (1, 0) angry brows
    EYE_HAPPY    = 5, // (1, 1) ^_^
    EYE_SAD      = 6  // (1, 2) sad droopy brows
};

enum MouthTile {
    MOUTH_CAT_SMILE  = 0, // (0, 0) :3
    MOUTH_OPEN_SMILE = 1, // (0, 1) :D
    MOUTH_BIG_LAUGH  = 2, // (0, 2) :DDD
    MOUTH_GRIMACE    = 3, // (0, 3) ^
    MOUTH_SURPRISE_O = 4, // (1, 0) O
    MOUTH_SAD_FROWN  = 5  // (1, 1) (
};

enum CheekTile {
    CHEEK_RED_NORMAL = 0,
    CHEEK_YELLOW_ZAP = 1,
    CHEEK_WHITE_BOLT = 2,
    CHEEK_WARM_BLUSH = 3
};

enum GesturePose {
    GEST_NONE         = 0,
    GEST_PINCH        = 1,
    GEST_MIDDLE_PINCH = 2,
    GEST_FIST         = 3,
    GEST_OPEN_PALM    = 4,
    GEST_VICTORY_V    = 5,
    GEST_POINTING     = 6,
    GEST_THUMBS_UP    = 7
};

struct BoneInfo {
    int32_t parent;
    int32_t role;
    int32_t side;      // +1 = Left (+X), -1 = Right (-X), 0 = Center
    int32_t chain_idx; // 0, 1, 2...
    Vec3 local_pos;
    Quat local_quat;
    Vec3 world_pos;
    float world_rot[9];    // Column-major 3x3 rest world rotation R_w0
    float inv_bind_mat[16];// Column-major 4x4 IBM
};

struct SubmeshGL {
    uint32_t mat_slot = 0;
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ibo = 0;
    GLsizei index_count = 0;
};

struct PkmaClip {
    bool   valid       = false;
    int    num_samples = 0;
    float  fps         = 15.0f;
    bool   loop        = false;
    // Flat buffer: num_samples * num_bones * 10 floats (tx,ty,tz, qx,qy,qz,qw, sx,sy,sz)
    float* trs_data    = nullptr;
};

struct SkinnedModel {
    bool ready = false;
    int num_bones = 0;
    int num_submeshes = 0;
    BoneInfo bones[MAX_BONES];
    SubmeshGL submeshes[MAX_SUBMESHES];

    // Cached key tip bone indices for exact 3D touch zones & prop attachment!
    int idx_head = -1;
    int idx_end_head = -1;
    int idx_spine1 = -1;
    int idx_lear_tip = -1;
    int idx_rear_tip = -1;
    int idx_tail_tip = -1;
    int idx_lhand_tip = -1;
    int idx_rhand_tip = -1;

    // Optional Official 3DS PKMA Battle Clips & Calibrated Metric Anchors
    bool     has_pkma         = false;
    int      pkma_mouth_bone  = -1;
    int      pkma_hit_bone    = -1;
    int      pkma_flame_bone  = -1;
    Vec3     pkma_mouth_local = {0, 0.5f, 0.3f};
    Vec3     pkma_hit_local   = {0, 0.5f, 0.0f};
    float    pkma_height_m    = 1.6f;
    float    pkma_eye_step_v  = 0.0625f;
    PkmaClip pkma_clips[NUM_PKMA_CLIPS];
};

// High-level Character-Space Pose across all semantic chains
struct CharPose {
    Vec3 waist_offset = {0, 0, 0};
    Vec3 waist_rot    = {0, 0, 0};
    Vec3 hips_rot     = {0, 0, 0};
    Vec3 belly_rot    = {0, 0, 0};
    Vec3 spine1_rot   = {0, 0, 0};
    Vec3 spine2_rot   = {0, 0, 0};
    Vec3 head_rot     = {0, 0, 0};
    Vec3 lear_rot[3]  = {{0,0,0}, {0,0,0}, {0,0,0}};
    Vec3 rear_rot[3]  = {{0,0,0}, {0,0,0}, {0,0,0}};
    Vec3 lsho_rot     = {0, 0, 0};
    Vec3 larm_rot     = {0, 0, 0};
    Vec3 lfore_rot    = {0, 0, 0};
    Vec3 lhand_rot    = {0, 0, 0};
    Vec3 rsho_rot     = {0, 0, 0};
    Vec3 rarm_rot     = {0, 0, 0};
    Vec3 rfore_rot    = {0, 0, 0};
    Vec3 rhand_rot    = {0, 0, 0};
    Vec3 lthigh_rot   = {0, 0, 0};
    Vec3 lshin_rot    = {0, 0, 0};
    Vec3 lfoot_rot    = {0, 0, 0};
    Vec3 rthigh_rot   = {0, 0, 0};
    Vec3 rshin_rot    = {0, 0, 0};
    Vec3 rfoot_rot    = {0, 0, 0};
    Vec3 tail_rot[3]  = {{0,0,0}, {0,0,0}, {0,0,0}};

    int eye_tile   = EYE_NORMAL;
    int mouth_tile = MOUTH_CAT_SMILE;
    int cheek_tile = CHEEK_RED_NORMAL;

    float cheek_glow     = 0.0f;
    float iron_tail_glow = 0.0f;
    float summon_scale   = 1.0f;
    float summon_flash   = 0.0f;
};

struct SpringChain2D {
    float x = 0.0f, z = 0.0f;
    float vx = 0.0f, vz = 0.0f;
};

struct FloatingParticle {
    bool active = false;
    int kind = 0; // 0=GoldenSpark, 1=PinkHeart, 2=SleepZzz, 3=StarBurst
    Vec3 pos = {0, 0, 0};
    Vec3 vel = {0, 0, 0};
    float life = 0.0f;
    float max_life = 1.0f;
    float size = 0.01f;
};

struct LightningBolt {
    bool active = false;
    float life = 0.0f;
    float max_life = 0.25f;
    Vec3 pts[BOLT_PTS];
};

struct HandData {
    bool tracked = false;
    bool prev_tracked = false;
    int hand_type = 0;
    int sdk_gesture = 0;
    uint32_t joint_count = 0;
    int detected_layout = 0;

    Vec3 raw_joints[MAX_JOINTS];
    Vec3 joints[MAX_JOINTS];
    Vec3 cjoints[21];
    Vec3 metacarpals[4];
    float hand_span = 0.085f;

    Vec3 wrist = {0, 0, 0};
    Vec3 thumb_tip = {0, 0, 0};
    Vec3 index_tip = {0, 0, 0};
    Vec3 middle_tip = {0, 0, 0};
    Vec3 ring_tip = {0, 0, 0};
    Vec3 pinky_tip = {0, 0, 0};
    Vec3 palm_center = {0, 0, 0};
    Vec3 palm_normal = {0, 0, 1};
    Vec3 pinch_pos = {0, 0, 0};

    Vec3 prev_palm_center = {0, 0, 0};
    Vec3 prev_index_tip = {0, 0, 0};
    Vec3 palm_vel = {0, 0, 0};
    Vec3 index_vel = {0, 0, 0};

    float pinch_dist = 1.0f;
    bool pinching = false;
    bool just_pinched = false;
    bool just_released = false;
    float pinch_hold_sec = 0.0f;
    Vec3 pinch_down_pos = {0, 0, 0};
    bool pinch_dragged = false;

    bool mid_pinching = false;
    bool just_mid_pinched = false;

    GesturePose pose = GEST_NONE;
    float fist_hold = 0.0f;
    float open_palm_hold = 0.0f;
    float victory_hold = 0.0f;
    float thumbs_up_hold = 0.0f;
    bool fist_rearm_needed = false;
    float fist_recent_timer = 0.0f;

    bool ray_valid = false;
    Vec3 ray_origin = {0, 0, 0};
    Vec3 ray_dir = {0, 0, -1};
    Vec3 ray_end = {0, 0, -1};
    int ray_hover_btn = -1;
    bool ray_hover_toggle = false;
    bool ray_hover_char = false;

    bool in_rest_zone = false;
    float rest_fade = 0.0f;
    float lost_grace_tmr = 0.0f;
    bool ui_poke_armed = true;

    // Dog-Trainer Finger Hold (2s) + 3D Circle Backflip Command Tracking
    bool is_cmd_pointing = false;
    float point_cmd_hold = 0.0f;
    bool point_cmd_armed = false;
    float point_cmd_arm_rem = 0.0f;
    Vec3 circle_pts[36];
    float circle_pt_times[36];
    int circle_pt_count = 0;

    Vec3 trail_pts[TRAIL_LEN];
    int trail_count = 0;
};

struct AppState {
    pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    bool defaults_ready = false;
    char service_params[512] = {0};
    char status_line[256] = "正在初始化皮卡丘 48 骨骼空间引擎...";

    NRMat4f head_pose;
    NRMat4f eye_from_head[2];
    NRFov4f eye_fov[2];
    bool has_6dof_pose = false;
    bool anchored_6dof = false;
    bool needs_reanchor = true;
    bool has_valid_head_pos = false;
    Vec3 last_valid_head_pos = {0, 0, 0};
    int z_sign = 1;
    uint32_t head_pose_frames = 0;
    uint32_t hand_frames = 0;

    // Scoped per-app electrochromic preference (default true: 0% tint full transparency in PikachuXR, auto-restored on exit!)
    bool  prefer_no_electrochromic = true;
    bool  ec_sync_requested        = false;
    bool  glass_in_foreground      = true;
    float ec_guard_timer           = 0.0f;
    int   ec_guard_stage           = 0;

    // Multi-device / Multi-glasses & Gamepad Decoupled State
    bool  ext_glasses_connected    = false;
    int   display_render_mode      = 0;     // 0=3840 Full 3D SBS, 1=1920 Half 3D SBS, 2=1920 Single 2D Spatial
    bool  mirror_glass_bg_black    = false; // True on mirror-only DP phones (e.g. Flip6) for optical see-through black
    Vec3  gamepad_walk_input       = {0.0f, 0.0f, 0.0f};
    float gamepad_yaw_rate         = 0.0f;
    float gamepad_pitch_rate       = 0.0f;

    Quat sensor_quat = {0, 0, 0, 1};
    bool has_sensor_quat = false;

    Vec3 anchor_right = {1, 0, 0};
    Vec3 anchor_up    = {0, 1, 0};
    Vec3 anchor_fwd   = {0, 0, -1};
    Vec3 hud_right    = {1, 0, 0};
    Vec3 hud_up       = {0, 1, 0};
    Vec3 hud_fwd      = {0, 0, -1};
    Vec3 hud_center   = {0, 0, -0.52f};

    // Character Placement in 3D AR Space
    Vec3 char_pos     = {0.0f, -0.145f, -0.60f};
    float char_scale  = 0.54f; // 0.513m * 0.54 = ~27.7cm tall in AR golden zone!
    float char_yaw    = 0.0f;
    float char_pitch  = 0.0f;
    float vel_yaw     = 0.0f;

    // Active Form & Animation State
    int current_form      = 0;  // 0=Male, 1=Female Heart-Tail, 2=Shiny, 3=Non-Humanoid Auto-Rigged Beast
    int current_anim      = 0;  // 0..23
    int prev_anim         = 0;
    float anim_time       = 0.0f;
    float prev_anim_time  = 0.0f;
    float anim_blend      = 1.0f;
    bool has_base_pose    = false;
    bool use_pose_snapshot= false;
    CharPose base_action_pose;
    CharPose blend_from_pose;
    bool auto_cycle       = false;
    float auto_cycle_timer= 0.0f;
    int expr_override     = -1; // -1=Auto, 0..4=Manual facial preset

    // Natural Auto-Blink & Gaze IK State
    float blink_timer     = 3.4f;
    float blink_dur       = 0.0f;
    Vec3 gaze_rot_smooth  = {0, 0, 0};

    // Secondary Spring Physics (Left Ear, Right Ear, Tail)
    SpringChain2D spring_lear;
    SpringChain2D spring_rear;
    SpringChain2D spring_tail;
    Vec3 prev_head_world  = {0, 0, 0};
    Vec3 prev_hips_world  = {0, 0, 0};
    bool spring_init      = false;

    // Live Anatomical World Anchors (Updated every frame from animated skeleton!)
    Vec3 zone_head_crown  = {0, 0.08f, -0.60f};
    Vec3 zone_lcheek      = {0.03f, 0.03f, -0.55f};
    Vec3 zone_rcheek      = {-0.03f, 0.03f, -0.55f};
    Vec3 zone_lear        = {0.08f, 0.12f, -0.60f};
    Vec3 zone_rear        = {-0.08f, 0.12f, -0.60f};
    Vec3 zone_belly       = {0.0f, -0.04f, -0.56f};
    Vec3 zone_tail        = {0.0f, 0.02f, -0.70f};
    Vec3 paws_midpoint    = {0.0f, 0.01f, -0.52f};

    // Interactive Touch, Hand-Affection IK & Prop States
    float pet_head_amount    = 0.0f;
    int   head_pet_variant   = 0;
    float head_variant_tmr   = 0.0f;
    float pet_afterglow_tmr  = 0.0f;
    Vec3  pet_hand_offset    = {0, 0, 0};

    int   aff_mode           = AFF_NONE;
    int   aff_active_mode    = AFF_NONE;
    int   aff_prev_mode      = AFF_NONE;
    float aff_switch_blend   = 1.0f;
    int   aff_variant        = 0;
    float aff_blend          = 0.0f;
    float aff_variant_tmr    = 0.0f;
    Vec3  aff_target_world   = {0, 0, 0};
    float walk_to_hand_cd    = 0.0f;

    // Anti-Twitch Committed Touch Session State (Locks chosen interaction + live IK + hysteresis!)
    int   touch_lock_kind       = TSESS_NONE;
    int   touch_lock_hand       = -1;
    float touch_lock_timer      = 0.0f;
    float touch_contact_grace   = 0.0f;
    float touch_rearm_cd        = 0.0f;
    float sumo_intent_hold[2]   = {0.0f, 0.0f};
    float belly_laugh_blend     = 0.0f;

    // Autonomous Living Idle & Palm-Perch Micro-Behavior Director State
    int   idle_habit         = HABIT_SQUIRREL_QUAD_PERCH;
    int   prev_idle_habit    = HABIT_SQUIRREL_QUAD_PERCH;
    int   recent_habits[3]   = {-1, -1, -1};
    int   last_pet_variant   = -1;
    int   last_cuddle_variant= -1;
    int   habit_subvariant   = 1;
    float habit_time         = 0.0f;
    float prev_habit_time    = 0.0f;
    float habit_duration     = 6.2f;
    float habit_crossfade    = 1.0f;
    float habit_layer_weight = 0.0f;
    bool  has_habit_pose     = false;
    bool  use_habit_snapshot = false;
    CharPose base_habit_pose;
    CharPose blend_from_habit_pose;
    float palm_landing_greet = 0.0f;
    float perch_switch_cd    = 0.0f;
    Vec3  palm_local_pos     = {0, 0, 0}; // (right_x, 0, fwd_toward_fingers_z) on user's palm
    Vec3  palm_walk_goal     = {0, 0, 0};
    bool  palm_walking_now   = false;
    bool  habit_ear_boinged  = false;
    bool  habit_sleep_voiced = false;
    float habit_fx_timer     = 0.0f;

    // Two-Hand Side-Palm Cuddle State (1st hand holds Pikachu, 2nd hand palm-up steady beside -> probabilistic nuzzle!)
    bool  side_cuddle_active      = false;
    int   side_cuddle_hand        = -1;
    int   side_cuddle_variant     = 0;
    float side_cuddle_timer       = 0.0f;
    float side_cuddle_max_dur     = 6.2f;
    float side_cuddle_blend       = 0.0f;
    float side_palm_steady_hold   = 0.0f;
    bool  side_palm_rolled_once   = false;
    float side_cuddle_cooldown    = 0.0f;
    Vec3  side_cuddle_target      = {0, 0, 0};

    // Subtle 6DoF Companion Micro-Interactions (Head-Tilt Mirroring & Calm Mutual Gaze Warmth)
    float mirror_tilt_hold        = 0.0f;
    float mirror_tilt_blend       = 0.0f;
    float mirror_tilt_angle       = 0.0f;
    float mirror_tilt_voice_cd    = 0.0f;
    bool  mirror_tilt_announced   = false;
    float mutual_gaze_hold        = 0.0f;
    float mutual_gaze_active_tmr  = 0.0f;
    float mutual_gaze_blend       = 0.0f;
    float mutual_gaze_cd          = 12.0f;

    // Trained-Dog Obedience & Trick State
    int      dog_trick_kind       = DTRICK_NONE;
    float    dog_trick_timer      = 0.0f;
    float    dog_trick_dur        = 0.0f;
    float    dog_trick_blend      = 0.0f;
    float    dog_trick_crossfade  = 1.0f;
    bool     dog_trick_land_fx    = false;
    bool     dog_come_sit_pending = false;
    bool     has_dog_pose         = false;
    bool     use_dog_snapshot     = false;
    CharPose base_dog_pose;
    CharPose blend_from_dog_pose;

    // Finger Sumo / Strength-Pushing Contest State ("推你的手来比力气")
    float sumo_strain        = 0.0f;
    float sumo_burst_tmr     = 0.0f;
    float sumo_next_burst    = 1.8f;
    float sumo_victory_tmr   = 0.0f;
    float sumo_prev_lz       = 0.16f;
    float sumo_engage_time   = 0.0f;

    float cheek_zap_timer    = 0.0f;
    float belly_laugh_tmr    = 0.0f;
    Vec3  touch_glow_pos     = {0, 0, 0};
    float touch_glow_str     = 0.0f;

    // 3D Hand-Held & Tossable Berry/Food Prop (0=OranBerry, 1=PechaBerry, 2=SweetApple!)
    bool  berry_active       = false;
    bool  berry_held         = false;
    int   berry_in_hand_idx  = -1;   // >= 0 when held right at user's fingertips ready to hand-feed!
    int   berry_food_kind    = 0;    // 0=蓝橘果, 1=粉桃桃果, 2=红苹果
    Vec3  berry_pos          = {0, 0, 0};
    Vec3  berry_vel          = {0, 0, 0};
    float berry_scale        = 1.0f;
    float berry_timer        = 0.0f;

    // 3D Throw-and-Fetch Play Ball State ("丢球让他捡回来!")
    int   fetch_state        = FETCH_NONE;
    int   fetch_hand_idx     = -1;
    int   fetch_return_hand  = -1;
    Vec3  fetch_ball_pos     = {0, 0, 0};
    Vec3  fetch_ball_vel     = {0, 0, 0};
    Vec3  fetch_throw_vel    = {0, 0, 0};
    Vec3  fetch_home_pos     = {0, -0.145f, -0.62f};
    float fetch_ground_y     = -1.32f;
    float fetch_ball_spin    = 0.0f;
    float fetch_timer        = 0.0f;
    float fetch_handoff_cd   = 0.0f;

    // 3D Electro Ball Prop & Shockwave Ring
    bool  eball_active    = false;
    Vec3  eball_pos       = {0, 0, 0};
    Vec3  eball_vel       = {0, 0, 0};
    float eball_radius    = 0.02f;
    float eball_life      = 0.0f;
    float shockwave_prog  = -1.0f;

    // 3D PokéBall Prop (Action 24)
    bool  pokeball_active = false;
    Vec3  pokeball_pos    = {0, 0, 0};
    float pokeball_open   = 0.0f;
    float pokeball_wobble = 0.0f;

    FloatingParticle particles[MAX_PARTICLES];
    LightningBolt    bolts[MAX_LIGHTNING];
    uint32_t rng_seed = 0x9E3779B9u;

    // Spatial UI & Bare-Hand Manipulation State
    bool bare_hand_cv_enabled = false; // Default SLEEP like TokyoSkyWarXR: tap Gesture Switch on phone to wake cleanly!
    bool hand_cv_rearm_requested = false;
    float hand_cv_retry_timer = 0.0f;
    int  hand_cv_retry_count  = 0;
    bool spatial_ui_expanded = false;
    float ui_open_blend      = 0.0f;
    int hand_vis_mode        = 0;
    bool wrist_menu_open     = false;
    Vec3 wrist_btn_pos[NUM_WRIST_BTNS];

    bool grab_one_hand       = false;
    int  grab_hand_idx       = -1;
    Vec3 grab_offset         = {0, 0, 0};
    bool grab_two_hands      = false;
    float two_hand_start_dist= 0.2f;
    float two_hand_start_scale = 0.54f;
    float two_hand_start_ang = 0.0f;
    float two_hand_start_yaw = 0.0f;
    bool ray_dragging        = false;
    int  ray_drag_hand       = -1;
    Vec3 ray_drag_last       = {0, 0, 0};

    bool touch_active        = false;
    float touch_norm_x       = 0.0f;
    float touch_norm_y       = 0.0f;

    float real_time          = 0.0f;
    float button_cooldown    = 0.0f;
    float gesture_cooldown   = 0.0f;
    float touch_sfx_cooldown = 0.0f;
    float button_flash_timer = 0.0f;
    int   active_button_flash= -1;
    float toggle_flash_timer = 0.0f;
    int   active_banner_idx  = 0;
    float banner_hold_timer  = 0.0f;

    int pending_event_type   = 0;
    int pending_event_arg    = 0;

    // v2.0 Room-Scale Spatial Pet, Furniture Recognition & Palm-Perch State
    bool  spatial_pet_mode         = false;
    bool  spatial_auto_started     = false;
    int   pet_loco_state           = PET_POKEBALL_DROP;
    float loco_timer               = 0.0f;
    float loco_duration            = 1.45f;
    float surface_base_scale       = 0.66f; // ~34cm life-size Pikachu on floor/furniture!
    float floor_y                  = -1.32f;
    bool  floor_from_slam          = false;

    EnvPlatform platforms[MAX_PLATFORMS];
    int   cur_platform             = 0;
    int   dst_platform             = 0;
    Vec3  walk_target              = {0.0f, -1.32f, -1.0f};
    float walk_speed               = 0.30f;

    Vec3  jump_start_pos           = {0.0f, 0.0f, 0.0f};
    Vec3  jump_end_pos             = {0.0f, 0.0f, 0.0f};
    float jump_arc_height          = 0.30f;
    float jump_start_scale         = 0.66f;
    float jump_target_scale        = 0.66f;
    bool  jump_to_hand             = false;

    int   perch_hand_idx           = -1;
    Vec3  perch_up_smooth          = {0.0f, 1.0f, 0.0f};
    float perch_lost_timer         = 0.0f;
    float perch_flip_timer         = 0.0f;
    float palm_up_invite_hold[2]   = {0.0f, 0.0f};
    float palm_down_scan_hold[2]   = {0.0f, 0.0f};
    bool  palm_summon_armed        = false;
    float palm_summon_arm_timer    = 0.0f;

    float jump_cooldown            = 10.0f;
    float manual_action_hold_timer = 0.0f;
    float plane_poll_timer         = 0.0f;
    float ambient_pika_timer       = 24.0f;
    float hand_greet_cooldown      = 0.0f;

    Vec3  ball_drop_start          = {0.0f, 0.0f, -0.5f};
    Vec3  ball_drop_target         = {0.0f, -1.32f, -1.0f};
    bool  drop_b1_sfx              = false;
    bool  drop_b2_sfx              = false;
    bool  drop_open_sfx            = false;

    HandData hands[2];

    // Evaluated GPU Skinning Palette for Current Frame
    float gpu_bone_mats[MAX_BONES * 16];
    CharPose eval_pose;

    // ========================================================================
    // Next-Gen Pokémon Turn-Based AR Battle & Voice Command Engine (Symmetric 5-Roster!)
    // ========================================================================
    struct BattleCombatant {
        int      species        = BSPEC_PIKACHU;
        bool     is_shiny       = false;
        float    hp             = 220.0f;
        float    max_hp         = 220.0f;
        float    hp_vis         = 220.0f;
        int      status         = BSTATUS_NONE; // 0=None, 1=BRN, 2=FRZ, 3=PAR, 4=PSN
        int      moves[4]       = {UMOVE_THUNDERBOLT, UMOVE_QUICK_ATTACK, UMOVE_IRON_TAIL, UMOVE_PSYCHIC};

        Vec3     home_pos       = {0, -0.72f, -1.5f};
        Vec3     pos            = {0, -0.72f, -1.5f};
        Vec3     lunge_off      = {0, 0, 0};
        Vec3     knockback_off  = {0, 0, 0};
        Vec3     knockback_vel  = {0, 0, 0};
        float    knockback_pitch= 0.0f;
        float    levitate_y     = 0.0f;
        Vec3     levitate_jit   = {0, 0, 0};
        float    scale          = 0.46f;
        float    summon_scale   = 1.0f;
        float    yaw            = 0.0f;

        // 0.15s Pure-White Fresnel HitFlash & Elemental Charge Rim
        float    hit_flash_rem  = 0.0f;
        Vec3     aura_rim_col   = {1, 1, 1};
        float    aura_rim_str   = 0.0f;

        // Skeletal Animation State (PKMA 0..6 for 3DS Pokémon, or PikaAnim 0..23 for Pikachu)
        int      anim_id        = 0;
        int      prev_anim_id   = 0;
        float    anim_time      = 0.0f;
        float    prev_anim_time = 0.0f;
        float    anim_blend     = 1.0f;
        float    blink_tmr      = 2.6f;
        float    blink_dur      = 0.0f;
        int      eye_row        = 0;
        float    gpu_bone_mats[MAX_BONES * 16];

        // 3 Live Dynamic World-Space Anchors + Tail Flame Tip
        Vec3     mouth_world    = {0, -0.3f, -1.5f};
        Vec3     hit_world      = {0, -0.4f, -1.5f};
        Vec3     ground_world   = {0, -0.72f, -1.5f};
        Vec3     head_world     = {0, -0.2f, -1.5f};
        Vec3     tail_tip_world = {0, -0.6f, -2.0f};
    };

    bool  battle_active           = false;
    int   battle_phase            = BPHASE_NONE;
    float battle_timer            = 0.0f;
    float battle_sim_time         = 0.0f;
    int   battle_turn_num         = 1;
    int   battle_queued_move      = -1;   // Card slot 0..3 or direct move (100 + UnifiedMoveId)
    float battle_voice_fire_delay = 0.0f;
    int   battle_hovered_card     = -1;   // 0..3=MoveCards, 4=Rematch, 5=Exit, 6=PlayerRoster, 7=EnemyRoster
    int   battle_flash_card       = -1;
    float battle_card_flash_tmr   = 0.0f;

    // Speed-ordered Two-Action Turn Schedule
    int   turn_first_actor        = 0;    // 0=Player, 1=Enemy
    int   turn_second_actor       = 1;
    int   turn_first_move         = UMOVE_THUNDERBOLT;
    int   turn_second_move        = UMOVE_FIRE_BLAST;
    int   cur_attacker_side       = 0;
    int   cur_defender_side       = 1;
    int   cur_cast_move           = UMOVE_THUNDERBOLT;
    bool  battle_stage2_fired     = false;
    bool  battle_hit_applied      = false;
    int   turn_end_step           = 0;

    // Hitstop, 2-Frame Impact Flash, Arena Shake & KO 0.3x Slow-Mo (100% 72Hz Head-Tracking Safe!)
    float battle_hitstop_rem      = 0.0f;
    int   battle_impact_frames    = 0;
    float battle_shake_amp        = 0.0f;
    float battle_shake_phase      = 0.0f;
    Vec3  battle_dyn_light_pos    = {0, 0, -1.5f};
    Vec3  battle_dyn_light_col    = {0, 0, 0};
    float battle_dyn_light_str    = 0.0f;

    // Active 3-Stage Flagship Skill Runtime State
    float battle_vfx_emit_acc     = 0.0f;
    float bolt_regen_timer        = 0.0f;
    MidpointArc3D thunder_arcs[5];        // 0 = Main Bolt, 1..4 = Forked Sub-Arcs (30ms Midpoint Displacement!)
    DracoMeteorUnit draco_meteors[MAX_METEORS];
    Vec3  draco_rift_pos          = {0, 1.5f, -2.0f};
    float draco_rift_scale        = 0.0f;
    float leaf_inst_mats[MAX_LEAF_INST * 16];
    int   leaf_inst_count         = 0;

    BattleCombatant combatants[2];        // [0] = Player (我方), [1] = Opponent (对手)
    BattleGroundDecal battle_decals[MAX_DECALS];
    BattleVfxOrb battle_vfx[MAX_BATTLE_VFX];

    // Legacy mirror aliases kept synced for telemetry/gaze compatibility
    float pika_hp                 = 220.0f;
    float pika_max_hp             = 220.0f;
    float pika_hp_vis             = 220.0f;
    float enemy_hp                = 260.0f;
    float enemy_max_hp            = 260.0f;
    float enemy_hp_vis            = 260.0f;
    bool  enemy_is_shiny          = false;
    Vec3  enemy_head_world        = {0.34f, -0.10f, -2.00f};

    Vec3  battle_fwd              = {0, 0, -1};
    Vec3  battle_right            = {1, 0, 0};
    float battle_ground_y         = -0.75f;
    Vec3  battle_pika_home        = {-0.30f, -0.75f, -1.15f};
    Vec3  battle_enemy_home       = { 0.34f, -0.75f, -2.15f};

    Vec3  battle_ui_center        = {0, 0, -0.50f};
    Vec3  battle_ui_fwd           = {0, 0, -1};
    Vec3  battle_ui_right         = {1, 0, 0};
    Vec3  battle_ui_up            = {0, 1, 0};
};

static AppState g_state;
static SkinnedModel g_models[NUM_MODELS];

struct PikaFeelConfig {
    float surface_pikachu_scale         = 0.66f;
    float palm_pikachu_scale            = 0.24f;
    float anim_crossfade_speed          = 3.8f;
    float habit_crossfade_speed         = 2.4f;
    float gaze_ik_speed                 = 6.5f;
    float ear_tail_spring_stiffness     = 210.0f;
    float ear_tail_spring_damping       = 9.2f;
    float tail_anti_clip_gain           = 0.56f;

    float hand_occlusion_grace_sec      = 0.095f;
    float pinch_enter_dist_m            = 0.036f;
    float pinch_exit_dist_m             = 0.049f;
    float ui_top_hud_dist_m             = 0.52f;
    float ui_direct_poke_radius_m       = 0.045f;
    float ui_poke_rearm_dist_m          = 0.056f;
    float ui_button_cooldown_sec        = 0.36f;

    float touch_session_lock_sec        = 2.50f;
    float touch_contact_grace_sec       = 0.34f;
    float touch_rearm_cooldown_sec      = 0.34f;
    float sumo_intent_hold_sec          = 0.38f;
    float touch_voice_cooldown_min_sec  = 4.2f;
    float ambient_pika_interval_min_sec = 26.0f;
    float ambient_pika_interval_rand_sec= 14.0f;

    float palm_summon_hold_sec          = 0.34f;
    float palm_flip_jump_off_sec        = 0.48f;
    float side_cuddle_steady_hold_sec   = 0.52f;
    float side_cuddle_trigger_prob      = 0.58f;
    float side_cuddle_abort_hand_speed  = 0.19f;
    float side_cuddle_cooldown_min_sec  = 15.0f;

    float head_tilt_mirror_hold_sec     = 0.42f;
    float head_tilt_mirror_cooldown_sec = 18.0f;
    float mutual_gaze_hold_sec          = 4.5f;
    float mutual_gaze_cooldown_sec      = 26.0f;

    float battle_ui_dist_m              = 0.54f;
    float battle_pika_max_hp            = 180.0f;
    float battle_charizard_max_hp       = 260.0f;
    float battle_shiny_charizard_max_hp = 310.0f;
    float battle_pika_damage_scale      = 1.00f;
    float battle_enemy_damage_scale     = 1.00f;

    float dog_backflip_hold_sec         = 2.00f;
    float dog_backflip_circle_rad       = 4.25f;
    float dog_backflip_min_diam_m       = 0.038f;
    float dog_fist_sit_hold_sec         = 0.44f;
    float dog_down_press_vel_mps        = 0.23f;
    float default_floor_drop_m          = 1.22f;
    float default_floor_fwd_m           = 1.02f;
};

static PikaFeelConfig g_feel;

static void apply_feel_config_text_locked(const char* text) {
    if (!text) return;
    int applied = 0;
    const char* p = text;
    while (*p) {
        const char* line_end = p;
        while (*line_end && *line_end != '\n' && *line_end != '\r') ++line_end;
        // Trim leading whitespace
        const char* s = p;
        while (s < line_end && (*s == ' ' || *s == '\t')) ++s;
        if (s < line_end && *s != '#' && *s != ';' && *s != '[') {
            const char* eq = s;
            while (eq < line_end && *eq != '=') ++eq;
            if (eq < line_end) {
                const char* ke = eq;
                while (ke > s && (ke[-1] == ' ' || ke[-1] == '\t')) --ke;
                size_t klen = (size_t)(ke - s);
                const char* vs = eq + 1;
                while (vs < line_end && (*vs == ' ' || *vs == '\t')) ++vs;
                if (klen > 0 && klen < 63 && vs < line_end) {
                    char key[64] = {0};
                    char val_buf[64] = {0};
                    memcpy(key, s, klen);
                    size_t vlen = (size_t)(line_end - vs);
                    if (vlen > 62) vlen = 62;
                    memcpy(val_buf, vs, vlen);
                    // Strip inline comment if any
                    for (size_t i = 0; i < vlen; ++i) {
                        if (val_buf[i] == '#' || val_buf[i] == ';') { val_buf[i] = '\0'; break; }
                    }
                    char* endptr = nullptr;
                    float v = strtof(val_buf, &endptr);
                    if (endptr != val_buf) {
                        applied++;
                        if      (strcmp(key, "surface_pikachu_scale") == 0)         g_feel.surface_pikachu_scale         = clampf(v, 0.30f, 1.35f);
                        else if (strcmp(key, "palm_pikachu_scale") == 0)            g_feel.palm_pikachu_scale            = clampf(v, 0.14f, 0.42f);
                        else if (strcmp(key, "anim_crossfade_speed") == 0)          g_feel.anim_crossfade_speed          = clampf(v, 1.2f, 12.0f);
                        else if (strcmp(key, "habit_crossfade_speed") == 0)         g_feel.habit_crossfade_speed         = clampf(v, 0.8f,  8.0f);
                        else if (strcmp(key, "gaze_ik_speed") == 0)                 g_feel.gaze_ik_speed                 = clampf(v, 1.5f, 16.0f);
                        else if (strcmp(key, "ear_tail_spring_stiffness") == 0)     g_feel.ear_tail_spring_stiffness     = clampf(v, 80.0f, 420.0f);
                        else if (strcmp(key, "ear_tail_spring_damping") == 0)       g_feel.ear_tail_spring_damping       = clampf(v, 4.0f,  22.0f);
                        else if (strcmp(key, "tail_anti_clip_gain") == 0)           g_feel.tail_anti_clip_gain           = clampf(v, 0.20f, 0.95f);
                        else if (strcmp(key, "hand_occlusion_grace_sec") == 0)      g_feel.hand_occlusion_grace_sec      = clampf(v, 0.0f,  0.25f);
                        else if (strcmp(key, "pinch_enter_dist_m") == 0)            g_feel.pinch_enter_dist_m            = clampf(v, 0.018f, 0.048f);
                        else if (strcmp(key, "pinch_exit_dist_m") == 0)             g_feel.pinch_exit_dist_m             = clampf(v, 0.030f, 0.075f);
                        else if (strcmp(key, "ui_top_hud_dist_m") == 0)             g_feel.ui_top_hud_dist_m             = clampf(v, 0.38f, 0.78f);
                        else if (strcmp(key, "ui_direct_poke_radius_m") == 0)       g_feel.ui_direct_poke_radius_m       = clampf(v, 0.022f, 0.060f);
                        else if (strcmp(key, "ui_poke_rearm_dist_m") == 0)          g_feel.ui_poke_rearm_dist_m          = clampf(v, 0.040f, 0.100f);
                        else if (strcmp(key, "ui_button_cooldown_sec") == 0)        g_feel.ui_button_cooldown_sec        = clampf(v, 0.18f, 1.50f);
                        else if (strcmp(key, "touch_session_lock_sec") == 0)        g_feel.touch_session_lock_sec        = clampf(v, 0.80f, 6.00f);
                        else if (strcmp(key, "touch_contact_grace_sec") == 0)       g_feel.touch_contact_grace_sec       = clampf(v, 0.10f, 1.00f);
                        else if (strcmp(key, "touch_rearm_cooldown_sec") == 0)      g_feel.touch_rearm_cooldown_sec      = clampf(v, 0.08f, 1.50f);
                        else if (strcmp(key, "sumo_intent_hold_sec") == 0)          g_feel.sumo_intent_hold_sec          = clampf(v, 0.18f, 1.20f);
                        else if (strcmp(key, "touch_voice_cooldown_min_sec") == 0)  g_feel.touch_voice_cooldown_min_sec  = clampf(v, 1.50f, 15.0f);
                        else if (strcmp(key, "ambient_pika_interval_min_sec") == 0) g_feel.ambient_pika_interval_min_sec = clampf(v, 10.0f, 180.0f);
                        else if (strcmp(key, "ambient_pika_interval_rand_sec") == 0)g_feel.ambient_pika_interval_rand_sec= clampf(v, 2.0f,  90.0f);
                        else if (strcmp(key, "palm_summon_hold_sec") == 0)          g_feel.palm_summon_hold_sec          = clampf(v, 0.20f, 1.20f);
                        else if (strcmp(key, "palm_flip_jump_off_sec") == 0)        g_feel.palm_flip_jump_off_sec        = clampf(v, 0.22f, 1.50f);
                        else if (strcmp(key, "side_cuddle_steady_hold_sec") == 0)   g_feel.side_cuddle_steady_hold_sec   = clampf(v, 0.20f, 1.50f);
                        else if (strcmp(key, "side_cuddle_trigger_prob") == 0)      g_feel.side_cuddle_trigger_prob      = clampf(v, 0.0f,  1.0f);
                        else if (strcmp(key, "side_cuddle_abort_hand_speed") == 0)  g_feel.side_cuddle_abort_hand_speed  = clampf(v, 0.08f, 0.50f);
                        else if (strcmp(key, "side_cuddle_cooldown_min_sec") == 0)  g_feel.side_cuddle_cooldown_min_sec  = clampf(v, 4.0f,  60.0f);
                        else if (strcmp(key, "head_tilt_mirror_hold_sec") == 0)     g_feel.head_tilt_mirror_hold_sec     = clampf(v, 0.18f, 2.00f);
                        else if (strcmp(key, "head_tilt_mirror_cooldown_sec") == 0) g_feel.head_tilt_mirror_cooldown_sec = clampf(v, 5.0f,  90.0f);
                        else if (strcmp(key, "mutual_gaze_hold_sec") == 0)          g_feel.mutual_gaze_hold_sec          = clampf(v, 1.5f,  15.0f);
                        else if (strcmp(key, "mutual_gaze_cooldown_sec") == 0)      g_feel.mutual_gaze_cooldown_sec      = clampf(v, 8.0f, 120.0f);
                        else if (strcmp(key, "battle_ui_dist_m") == 0)              g_feel.battle_ui_dist_m              = clampf(v, 0.40f, 0.78f);
                        else if (strcmp(key, "battle_pika_max_hp") == 0)            g_feel.battle_pika_max_hp            = clampf(v, 60.0f, 800.0f);
                        else if (strcmp(key, "battle_charizard_max_hp") == 0)       g_feel.battle_charizard_max_hp       = clampf(v, 80.0f, 900.0f);
                        else if (strcmp(key, "battle_shiny_charizard_max_hp") == 0) g_feel.battle_shiny_charizard_max_hp = clampf(v, 90.0f, 1200.0f);
                        else if (strcmp(key, "battle_pika_damage_scale") == 0)      g_feel.battle_pika_damage_scale      = clampf(v, 0.30f, 4.00f);
                        else if (strcmp(key, "battle_enemy_damage_scale") == 0)     g_feel.battle_enemy_damage_scale     = clampf(v, 0.25f, 4.00f);
                        else if (strcmp(key, "dog_backflip_hold_sec") == 0)         g_feel.dog_backflip_hold_sec         = clampf(v, 0.70f, 5.00f);
                        else if (strcmp(key, "dog_backflip_circle_rad") == 0)       g_feel.dog_backflip_circle_rad       = clampf(v, 2.80f, 6.40f);
                        else if (strcmp(key, "dog_backflip_min_diam_m") == 0)       g_feel.dog_backflip_min_diam_m       = clampf(v, 0.020f, 0.160f);
                        else if (strcmp(key, "dog_fist_sit_hold_sec") == 0)         g_feel.dog_fist_sit_hold_sec         = clampf(v, 0.25f, 2.00f);
                        else if (strcmp(key, "dog_down_press_vel_mps") == 0)        g_feel.dog_down_press_vel_mps        = clampf(v, 0.15f, 0.90f);
                        else if (strcmp(key, "default_floor_drop_m") == 0)          g_feel.default_floor_drop_m          = clampf(v, 0.55f, 1.75f);
                        else if (strcmp(key, "default_floor_fwd_m") == 0)           g_feel.default_floor_fwd_m           = clampf(v, 0.65f, 1.75f);
                    }
                }
            }
        }
        p = line_end;
        while (*p == '\n' || *p == '\r') ++p;
    }
    if (g_feel.pinch_exit_dist_m < g_feel.pinch_enter_dist_m + 0.006f) {
        g_feel.pinch_exit_dist_m = g_feel.pinch_enter_dist_m + 0.006f;
    }
    if (g_feel.ui_poke_rearm_dist_m < g_feel.ui_direct_poke_radius_m + 0.012f) {
        g_feel.ui_poke_rearm_dist_m = g_feel.ui_direct_poke_radius_m + 0.012f;
    }
    g_state.surface_base_scale = g_feel.surface_pikachu_scale;
    LOGI("Loaded pika_feel_config.ini (%d keys applied, surface_scale=%.2f, palm_scale=%.2f)",
         applied, g_feel.surface_pikachu_scale, g_feel.palm_pikachu_scale);
}

// ============================================================================
// 4. OpenGL ES 3.0 Shaders, Procedural Primitives & PKMR GPU Uploader
// ============================================================================
struct MeshGL {
    GLuint vao = 0;
    GLuint vbo = 0;
    GLuint ibo = 0;
    GLsizei index_count = 0;
};

static MeshGL g_sphere_mesh;
static MeshGL g_joint_sphere_mesh;
static MeshGL g_cyl_mesh;
static MeshGL g_ring_mesh;
static MeshGL g_quad_mesh;
static MeshGL g_icosa_mesh;
static MeshGL g_spiral_ribbon_mesh;
static MeshGL g_leaf_inst_mesh;
static GLuint g_leaf_inst_vbo = 0;
static MeshGL g_bolt_dyn_mesh;

static GLuint g_prog_skinned    = 0;
static GLuint g_prog_prop       = 0;
static GLuint g_prog_tex        = 0;
static GLuint g_prog_hand       = 0;
static GLuint g_prog_battle_vfx = 0;

static GLuint g_info_textures[NUM_ANIMS]      = {0};
static GLuint g_btn_textures[NUM_BUTTONS]     = {0};
static GLuint g_banner_textures[NUM_BANNERS]  = {0};
static GLuint g_wrist_textures[NUM_WRIST_BTNS]= {0};
static GLuint g_char_textures[NUM_CHAR_TEX]   = {0};
static GLuint g_battle_textures[NUM_BATTLE_TEX] = {0};
static GLuint g_toggle_textures[2]            = {0};

static GLuint g_msaa_fbo = 0;
static GLuint g_msaa_color_rbo = 0;
static GLuint g_msaa_depth_rbo = 0;
static int g_msaa_w = 0, g_msaa_h = 0;
static bool g_msaa_ready = false;

struct HandUniformLocs {
    GLint vp = -1, model = -1, is_bone = -1, bone_params = -1, sphere_pos_rad = -1;
    GLint depth_only = -1, eye_pos = -1, sun_pos = -1, time = -1;
    GLint wrist_pos = -1, forearm_dir = -1, palm_pos = -1, palm_normal = -1;
    GLint finger_tips = -1, pinch_pos = -1, pinch_glow = -1, pose_glow = -1, rest_dim = -1;
};
static HandUniformLocs g_hand_u;

static GLuint compile_shader(GLenum type, const char* src) {
    GLuint sh = glCreateShader(type);
    glShaderSource(sh, 1, &src, nullptr);
    glCompileShader(sh);
    GLint ok = 0;
    glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetShaderInfoLog(sh, sizeof(log), nullptr, log);
        LOGE("Shader compile error: %s", log);
    }
    return sh;
}

static GLuint link_program(const char* vs_src, const char* fs_src) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    GLuint prog = glCreateProgram();
    glAttachShader(prog, vs);
    glAttachShader(prog, fs);
    glLinkProgram(prog);
    GLint ok = 0;
    glGetProgramiv(prog, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[512];
        glGetProgramInfoLog(prog, sizeof(log), nullptr, log);
        LOGE("Program link error: %s", log);
    }
    glDeleteShader(vs);
    glDeleteShader(fs);
    return prog;
}

// Hardware 64-Bone Linear Blend Skinning Shader + Tile-Safe UV Expression Atlas + Anime-PBR Shading
static const char* kSkinnedVS = R"(#version 300 es
precision highp float;
precision highp int;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in uvec4 aJoints;
layout(location = 4) in vec4 aWeights;

uniform mat4 uVP;
uniform mat4 uModel;
uniform mat4 uBoneMats[64];

out vec3 vWorldPos;
out vec3 vWorldNormal;
out vec3 vCharPos;
out vec2 vUV;

void main() {
    mat4 skin = aWeights.x * uBoneMats[aJoints.x]
              + aWeights.y * uBoneMats[aJoints.y]
              + aWeights.z * uBoneMats[aJoints.z]
              + aWeights.w * uBoneMats[aJoints.w];
    vec4 cp = skin * vec4(aPos, 1.0);
    vCharPos = cp.xyz;
    vec4 wp = uModel * cp;
    vWorldPos = wp.xyz;
    vec3 cn = mat3(skin) * aNormal;
    vWorldNormal = normalize(mat3(uModel) * cn);
    vUV = aUV;
    gl_Position = uVP * wp;
}
)";

static const char* kSkinnedFS = R"(#version 300 es
precision highp float;
in vec3 vWorldPos;
in vec3 vWorldNormal;
in vec3 vCharPos;
in vec2 vUV;

uniform sampler2D uAlbedoTex;
uniform int uMatSlot;          // 0=Body, 1=Cheek(1x4), 2=Mouth(2x4), 3=Eye, 4=Iris
uniform vec2 uTileOffset;      // Sprite-sheet UV shift
uniform vec3 uEyePos;
uniform vec3 uLightPos;
uniform float uCheekGlow;
uniform float uIronTailGlow;
uniform float uSummonFlash;
uniform vec3 uTouchGlowPos;
uniform float uTouchGlowStr;
uniform int uIsSpiritBeast;    // 0=Pikachu, 1=SpiritBeast, 2=LegacyCharizard, 3=Official3DSAtlas
uniform float uHitFlash;       // 0.15s Pure-White Fresnel HitFlash
uniform vec4 uAuraRim;         // rgb=Elemental Rim Color, a=Intensity
uniform vec3 uDynLightPos;
uniform vec3 uDynLightCol;
uniform float uDynLightStr;
uniform int uImpactInvert;     // 2-Frame Black/White Stark Impact Frame

out vec4 fragColor;

void main() {
    vec2 uv = vUV;
    vec4 texCol;
    if (uIsSpiritBeast == 3) {
        // Official 3DS 1024x1024 Padded Atlas: Body/Fronds/Flower(0), 4-Row Eye(3), Pupil Iris(4)
        if (uMatSlot == 3) {
            vec2 eyeUV = vec2(uv.x, uv.y + uTileOffset.y);
            texCol = textureLod(uAlbedoTex, eyeUV, 0.0);
        } else {
            texCol = texture(uAlbedoTex, uv);
            if (texCol.a < 0.22) discard;
        }
    } else if (uIsSpiritBeast == 2) {
        if (uMatSlot == 3) {
            vec2 eyeUV = vec2(uv.x, clamp(uv.y, 0.008, 0.242) + uTileOffset.y);
            texCol = textureLod(uAlbedoTex, eyeUV, 0.0);
        } else {
            texCol = texture(uAlbedoTex, uv);
        }
    } else if (uMatSlot == 1) {
        // 1x4 Cheek Atlas: clamp inside base [0,1]x[0,0.25] before row shift to prevent cross-tile bleed!
        vec2 baseUV = vec2(clamp(uv.x, 0.008, 0.992), clamp(uv.y, 0.006, 0.244));
        texCol = textureLod(uAlbedoTex, baseUV + uTileOffset, 0.0);
    } else if (uMatSlot == 2 || uMatSlot == 3) {
        // 2x4 Mouth / Eye Atlas: clamp inside base [0,0.5]x[0,0.25] before (col, row) shift!
        vec2 baseUV = vec2(clamp(uv.x, 0.006, 0.494), clamp(uv.y, 0.006, 0.244));
        texCol = textureLod(uAlbedoTex, baseUV + uTileOffset, 0.0);
    } else {
        texCol = texture(uAlbedoTex, uv);
    }

    vec3 albedo = texCol.rgb;

    // Enhance Pokémon X/Y pastel yellow fur while keeping crimson-red cheeks, blacks & whites 100% pure!
    if (uIsSpiritBeast == 0) {
        if (albedo.r > 0.72 && albedo.g < albedo.r * 0.68) {
            albedo = vec3(min(1.0, albedo.r * 1.06), albedo.g * 0.82, albedo.b * 0.82);
        } else {
            float sat = max(albedo.r, max(albedo.g, albedo.b)) - min(albedo.r, min(albedo.g, albedo.b));
            if (sat > 0.18 && albedo.r > albedo.b * 1.35 && albedo.g > albedo.r * 0.75) {
                albedo = pow(max(albedo, vec3(0.0)), vec3(0.92)) * vec3(1.06, 1.02, 0.88);
            }
        }
    } else if (uIsSpiritBeast >= 2) {
        albedo = pow(max(albedo, vec3(0.0)), vec3(0.94)) * 1.05;
    }

    vec3 N = normalize(vWorldNormal);
    if (!gl_FrontFacing && uIsSpiritBeast == 3) N = -N;
    vec3 V = normalize(uEyePos - vWorldPos);
    vec3 L = normalize(uLightPos - vWorldPos);
    vec3 H = normalize(L + V);

    float ndl = dot(N, L);
    float cel = smoothstep(-0.18, 0.22, ndl);
    vec3 shadowTint = (uIsSpiritBeast == 1) ? vec3(0.42, 0.58, 0.78)
                    : ((uIsSpiritBeast >= 2) ? vec3(0.66, 0.52, 0.50) : vec3(0.72, 0.58, 0.44));
    vec3 litFactor = mix(shadowTint, vec3(1.06, 1.03, 0.98), 0.28 + 0.72 * cel);
    vec3 col = albedo * litFactor;

    bool isRedCheekCircle = (uIsSpiritBeast == 0 && uMatSlot == 1 && albedo.r > 0.70 && albedo.g < albedo.r * 0.70);

    float fresnel = pow(max(1.0 - max(dot(N, V), 0.0), 0.0), 3.0);
    vec3 rimCol = (uIsSpiritBeast == 1) ? vec3(0.55, 0.95, 1.00)
                : ((uIsSpiritBeast >= 2) ? vec3(0.95, 0.82, 0.68)
                : (isRedCheekCircle ? vec3(1.00, 0.24, 0.28) : vec3(1.00, 0.90, 0.50)));
    col += rimCol * fresnel * 0.26;

    // Glossy eye catchlight & sleek skin/fur sheen
    float spec = pow(max(dot(N, H), 0.0), (uMatSlot >= 3) ? 48.0 : 22.0);
    col += vec3(1.0, 0.98, 0.92) * spec * ((uMatSlot >= 3) ? 0.35 : 0.08);

    // Real-Time Dynamic Elemental Skill PointLight Illumination!
    if (uDynLightStr > 0.01) {
        vec3 dVec = uDynLightPos - vWorldPos;
        float dDist = length(dVec);
        vec3 dDir = dVec / max(dDist, 0.001);
        float atten = uDynLightStr / (1.0 + dDist * dDist * 3.8);
        float dDiff = max(dot(N, dDir), 0.0) * 0.75 + 0.25;
        col += (albedo * 0.65 + vec3(0.35)) * uDynLightCol * dDiff * atten;
        col += uDynLightCol * fresnel * atten * 0.55;
    }

    if (isRedCheekCircle) {
        col = mix(col, vec3(1.00, 0.16, 0.20), clamp(0.16 + uCheekGlow * 0.28, 0.0, 0.42));
    }

    if (uIronTailGlow > 0.01 && vCharPos.z < -0.065) {
        float tailMask = smoothstep(-0.065, -0.135, vCharPos.z) * uIronTailGlow;
        float metalSpec = pow(max(dot(N, H), 0.0), 36.0);
        vec3 chrome = mix(vec3(0.62, 0.68, 0.78), vec3(1.0, 0.98, 0.90), fresnel * 0.7 + cel * 0.3)
                    + vec3(1.0, 1.0, 1.0) * metalSpec * 1.15;
        col = mix(col, chrome, tailMask * 0.88);
    }

    if (uTouchGlowStr > 0.01) {
        float td = distance(vWorldPos, uTouchGlowPos);
        float tGlow = exp(-td * 34.0) * uTouchGlowStr;
        vec3 tCol = isRedCheekCircle ? vec3(1.00, 0.22, 0.26) : vec3(1.00, 0.88, 0.48);
        col += tCol * tGlow * 0.52;
    }

    // Elemental Charge Fresnel Aura (Golden Thunderbolt / Magenta Psychic / Cyan Frost)
    if (uAuraRim.a > 0.01) {
        float aFres = pow(max(1.0 - max(dot(N, V), 0.0), 0.0), 1.85);
        col += uAuraRim.rgb * aFres * uAuraRim.a;
    }

    if (uSummonFlash > 0.01) {
        col = mix(col, vec3(1.00, 0.96, 0.78), clamp(uSummonFlash, 0.0, 1.0));
    }

    // 0.15s Pure-White Extreme Fresnel HitFlash Controller!
    if (uHitFlash > 0.005) {
        float hf = clamp(uHitFlash, 0.0, 1.0);
        float wFres = 0.44 + 0.56 * pow(max(1.0 - max(dot(N, V), 0.0), 0.0), 1.45);
        col = mix(col, vec3(1.0, 1.0, 1.0), clamp(hf * wFres * 1.38, 0.0, 1.0));
    }

    // 2-Frame High-Contrast Black & White Impact Frame!
    if (uImpactInvert == 1) {
        float lum = dot(col, vec3(0.299, 0.587, 0.114));
        col = (lum > 0.42) ? vec3(0.05) : vec3(1.0);
    }

    fragColor = vec4(col, 1.0);
}
)";

// ============================================================================
// Next-Gen Flagship 6-Elemental Ultimate VFX Shader (highp FBM, Voronoi, Rift,
// Instanced Glowing-Vein Leaves, Chromatic Psychic Sphere & 5 Ground Decals!)
// ============================================================================
static const char* kBattleVfxVS = R"(#version 300 es
precision highp float;
precision highp int;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;
layout(location = 3) in vec4 aInstCol0;
layout(location = 4) in vec4 aInstCol1;
layout(location = 5) in vec4 aInstCol2;
layout(location = 6) in vec4 aInstCol3;

uniform mat4 uVP;
uniform mat4 uModel;
uniform int uUseInstancing;

out vec3 vLocalPos;
out vec3 vWorldPos;
out vec3 vWorldNormal;
out vec2 vUV;
flat out int vInstId;

void main() {
    mat4 m = (uUseInstancing == 1) ? mat4(aInstCol0, aInstCol1, aInstCol2, aInstCol3) : uModel;
    vLocalPos = aPos;
    vec4 wp = m * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    vec3 wn = mat3(m) * aNormal;
    float wlen = length(wn);
    vWorldNormal = (wlen > 1e-5) ? (wn / wlen) : vec3(0.0, 1.0, 0.0);
    vUV = aUV;
    vInstId = gl_InstanceID;
    gl_Position = uVP * wp;
}
)";

static const char* kBattleVfxFS = R"(#version 300 es
precision highp float;
precision highp int;
in vec3 vLocalPos;
in vec3 vWorldPos;
in vec3 vWorldNormal;
in vec2 vUV;
flat in int vInstId;

uniform int uVfxMode;
uniform vec4 uParamA;   // x=alpha/intensity, y=progress, z=seed/phase, w=extra
uniform vec4 uColorA;
uniform vec4 uColorB;
uniform vec3 uEyePos;
uniform float uTime;

out vec4 fragColor;

float hash31(vec3 p) {
    p = fract(p * 0.1031);
    p += dot(p, p.yzx + 33.33);
    return fract((p.x + p.y) * p.z);
}

float noise3d(vec3 x) {
    vec3 i = floor(x);
    vec3 f = fract(x);
    f = f * f * (3.0 - 2.0 * f);
    return mix(
        mix(mix(hash31(i + vec3(0,0,0)), hash31(i + vec3(1,0,0)), f.x),
            mix(hash31(i + vec3(0,1,0)), hash31(i + vec3(1,1,0)), f.x), f.y),
        mix(mix(hash31(i + vec3(0,0,1)), hash31(i + vec3(1,0,1)), f.x),
            mix(hash31(i + vec3(0,1,1)), hash31(i + vec3(1,1,1)), f.x), f.y), f.z);
}

float fbm3(vec3 p) {
    float v = 0.0;
    float a = 0.52;
    for (int i = 0; i < 4; ++i) {
        v += a * noise3d(p);
        p = p * 2.03 + vec3(17.1, 31.7, 11.3);
        a *= 0.5;
    }
    return v;
}

vec2 hash22(vec2 p) {
    vec3 p3 = fract(vec3(p.xyx) * vec3(0.1031, 0.1030, 0.0973));
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.xx + p3.yz) * p3.zy);
}

float voronoi2d(vec2 x) {
    vec2 n = floor(x);
    vec2 f = fract(x);
    float md = 8.0;
    for (int j = -1; j <= 1; ++j) {
        for (int i = -1; i <= 1; ++i) {
            vec2 g = vec2(float(i), float(j));
            vec2 o = hash22(n + g);
            o = 0.5 + 0.45 * sin(uTime * 5.0 + 6.2831 * o);
            vec2 r = g + o - f;
            md = min(md, dot(r, r));
        }
    }
    return sqrt(max(md, 0.0));
}

float sdSegment2D(vec2 p, vec2 a, vec2 b) {
    vec2 pa = p - a, ba = b - a;
    float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-5), 0.0, 1.0);
    return length(pa - ba * h);
}

// Signed Distance to Kanji '大' (Dai) in [-1, 1]^2!
float sdDaiKanji(vec2 p) {
    // 1. Horizontal bar '一'
    float d1 = sdSegment2D(p, vec2(-0.74, 0.18), vec2(0.74, 0.18)) - 0.095;
    // 2. Center-top sweeping down-left '丿' (2-segment curve)
    float d2a = sdSegment2D(p, vec2(0.0, 0.80), vec2(-0.14, 0.05)) - 0.095;
    float d2b = sdSegment2D(p, vec2(-0.14, 0.05), vec2(-0.72, -0.78)) - 0.090;
    // 3. Center sweeping down-right '捺'
    float d3a = sdSegment2D(p, vec2(-0.02, 0.18), vec2(0.32, -0.32)) - 0.092;
    float d3b = sdSegment2D(p, vec2(0.32, -0.32), vec2(0.76, -0.76)) - 0.095;
    return min(d1, min(min(d2a, d2b), min(d3a, d3b)));
}

void main() {
    vec3 N = normalize(vWorldNormal);
    if (!gl_FrontFacing) N = -N;
    vec3 V = normalize(uEyePos - vWorldPos);
    float ndv = clamp(dot(N, V), 0.0, 1.0);
    float fresnel = pow(max(1.0 - ndv, 0.0), 2.4);
    float alpha = clamp(uParamA.x, 0.0, 1.0);

    // Mode 0: Translucent Holographic AR Battle Arena Boundary Energy Ring (Preserves Pure Black Passthrough!)
    if (uVfxMode == 0) {
        vec2 p = vUV * 2.0 - 1.0;
        float r = length(p);
        if (r > 1.02) discard;
        float ang = atan(p.y, p.x);
        float outerRing = smoothstep(0.026, 0.0, abs(r - 0.95));
        float innerRing = smoothstep(0.014, 0.0, abs(r - 0.84)) * 0.55;
        float centerLine = smoothstep(0.012, 0.0, abs(p.y)) * step(r, 0.84) * 0.36;
        float centerPoke = smoothstep(0.016, 0.0, abs(r - 0.22)) * 0.45;
        float ticks = step(0.65, sin(ang * 36.0 + uTime * 1.4)) * smoothstep(0.05, 0.0, abs(r - 0.90)) * 0.40;
        float sweep = 0.80 + 0.20 * sin(ang * 4.0 - uTime * 3.2);
        float a = clamp((outerRing + innerRing + centerLine + centerPoke + ticks) * sweep * alpha, 0.0, 0.85);
        if (a < 0.015) discard;
        vec3 col = mix(uColorA.rgb, uColorB.rgb, outerRing * 0.7 + ticks);
        fragColor = vec4(col, a);
        return;
    }

    // Mode 1: fire_blast Multi-Layer 3D FBM Turbulence Solar Plasma (Fireball & 5-Pillar '大' Wall!)
    if (uVfxMode == 1) {
        vec3 q = vLocalPos * 3.4 + vec3(0.0, -uTime * 7.5, uTime * 2.8) + uParamA.z;
        float turb = fbm3(q);
        float core = clamp(1.18 - fresnel * 0.85 + (turb - 0.5) * 0.78, 0.0, 1.5);
        vec3 col = mix(vec3(0.92, 0.12, 0.02), vec3(1.0, 0.52, 0.06), smoothstep(0.18, 0.65, core));
        col = mix(col, vec3(1.0, 0.97, 0.80), smoothstep(0.68, 1.15, core));
        float endFade = smoothstep(0.0, 0.08, vUV.y) * smoothstep(1.0, 0.90, vUV.y);
        if (uParamA.w < 0.5) endFade = 1.0; // Sphere mode vs Cylinder pillar mode
        float a = clamp((0.55 + 0.45 * turb) * endFade * alpha, 0.0, 1.0);
        fragColor = vec4(col, a);
        return;
    }

    // Mode 2: hydro_pump High-Brightness Fresnel Refractive Water Core
    if (uVfxMode == 2) {
        float flow = vUV.y * 12.0 - uTime * 22.0;
        float caust = voronoi2d(vec2(vUV.x * 6.0, flow * 0.65));
        float surge = 0.5 + 0.5 * sin(flow * 2.4 + caust * 4.0);
        vec3 deepWater = vec3(0.02, 0.42, 0.96);
        vec3 cyanRefract = vec3(0.32, 0.92, 1.00);
        vec3 whiteFoam = vec3(0.94, 0.99, 1.00);
        vec3 col = mix(deepWater, cyanRefract, fresnel * 0.85 + surge * 0.35);
        col = mix(col, whiteFoam, pow(max(fresnel, 0.0), 1.8) * 0.75 + smoothstep(0.58, 0.85, caust) * 0.55);
        float taper = smoothstep(0.0, 0.05, vUV.y) * smoothstep(1.0, 0.94, vUV.y);
        fragColor = vec4(col, clamp((0.72 + 0.28 * fresnel) * taper * alpha, 0.0, 1.0));
        return;
    }

    // Mode 3: hydro_pump Twin Counter-Rotating Voronoi Foam Spiral Ribbon
    if (uVfxMode == 3) {
        vec2 suv = vec2(vUV.x * 16.0 - uTime * 18.0, vUV.y * 2.5);
        float vd = voronoi2d(suv);
        float foam = smoothstep(0.22, 0.58, vd);
        float edge = sin(clamp(vUV.y, 0.0, 1.0) * 3.14159265);
        float ends = smoothstep(0.0, 0.08, vUV.x) * smoothstep(1.0, 0.88, vUV.x);
        vec3 col = mix(vec3(0.18, 0.82, 1.0), vec3(1.0, 1.0, 1.0), foam * 0.85 + 0.25);
        float a = clamp(edge * ends * (0.42 + 0.58 * foam) * alpha, 0.0, 1.0);
        if (a < 0.02) discard;
        fragColor = vec4(col, a);
        return;
    }

    // Mode 4: thunderbolt Pure-White Core + Golden Bloom Corona & Sawtooth Current Ring
    if (uVfxMode == 4) {
        float cross = abs(vUV.y * 2.0 - 1.0);
        if (uParamA.w > 0.5) {
            // Sawtooth electric shockwave ring!
            vec2 p = vUV * 2.0 - 1.0;
            float r = length(p);
            float ang = atan(p.y, p.x);
            float saw = abs(fract(ang * 9.549 + uTime * 8.0) * 2.0 - 1.0) * 0.085;
            float d = abs(r - (0.78 + saw));
            float glow = exp(-d * 26.0);
            if (glow < 0.02) discard;
            vec3 col = mix(vec3(1.0, 0.82, 0.16), vec3(1.0, 1.0, 1.0), smoothstep(0.45, 0.92, glow));
            fragColor = vec4(col, clamp(glow * alpha, 0.0, 1.0));
            return;
        }
        float whiteCore = smoothstep(0.42, 0.0, cross);
        float goldHalo  = pow(max(1.0 - cross, 0.0), 2.1);
        float flicker   = 0.84 + 0.16 * sin(uTime * 92.0 + vUV.x * 28.0);
        vec3 col = mix(vec3(1.0, 0.80, 0.14), vec3(1.0, 1.0, 1.0), whiteCore);
        float a = clamp(goldHalo * flicker * alpha, 0.0, 1.0);
        if (a < 0.02) discard;
        fragColor = vec4(col, a);
        return;
    }

    // Mode 5: leaf_storm GPU-Instanced Diamond Razor Leaf with Glowing Emerald Leaf-Veins!
    if (uVfxMode == 5) {
        vec2 lp = vUV * 2.0 - 1.0; // x across width [-1,1], y base-to-tip [-1,1]
        float midrib = smoothstep(0.09, 0.0, abs(lp.x));
        float latWave = abs(fract((lp.y - abs(lp.x) * 0.72) * 4.5) - 0.5);
        float latVein = smoothstep(0.08, 0.0, latWave) * (1.0 - abs(lp.x) * 0.65);
        float rimBlade = smoothstep(0.70, 0.98, abs(lp.x) + abs(lp.y) * 0.35);
        float shimmer = 0.82 + 0.18 * sin(uTime * 14.0 + float(vInstId) * 1.7);
        vec3 leafBase = mix(vec3(0.05, 0.56, 0.22), vec3(0.20, 0.94, 0.44), 0.45 + 0.55 * fresnel);
        vec3 veinGlow = vec3(0.86, 1.00, 0.72);
        vec3 col = mix(leafBase, veinGlow, clamp(midrib * 0.90 + latVein * 0.65 + rimBlade * 0.55, 0.0, 1.0)) * shimmer;
        fragColor = vec4(col, alpha);
        return;
    }

    // Mode 6: leaf_storm / draco_meteor Flowing Elemental Wind-Blade & Dragon Wake Ribbon
    if (uVfxMode == 6) {
        float edge = sin(clamp(vUV.y, 0.0, 1.0) * 3.14159265);
        float ends = smoothstep(0.0, 0.10, vUV.x) * smoothstep(1.0, 0.82, vUV.x);
        float streak = 0.62 + 0.38 * sin(vUV.x * 22.0 - uTime * 24.0 + vUV.y * 5.0);
        vec3 col = mix(uColorA.rgb, uColorB.rgb, streak * edge);
        float a = clamp(edge * ends * streak * alpha, 0.0, 1.0);
        if (a < 0.015) discard;
        fragColor = vec4(col, a);
        return;
    }

    // Mode 7: draco_meteor Overhead Rotating Dark-Purple Dimensional Space Rift Vortex!
    if (uVfxMode == 7) {
        vec2 p = vUV * 2.0 - 1.0;
        float r = length(p);
        if (r > 1.0) discard;
        float ang = atan(p.y, p.x);
        float twist = ang + 5.8 / (r + 0.16) - uTime * 4.8;
        float arms = 0.5 + 0.5 * sin(twist * 4.0);
        float n = fbm3(vec3(p * 3.5, uTime * 1.6));
        float rim = smoothstep(1.0, 0.72, r) * smoothstep(0.04, 0.22, r);
        vec3 voidCore = vec3(0.05, 0.01, 0.10);
        vec3 nebula   = mix(vec3(0.46, 0.06, 0.78), vec3(1.00, 0.24, 0.68), arms * n);
        vec3 horizon  = vec3(1.00, 0.72, 0.96) * smoothstep(0.26, 0.10, abs(r - 0.22));
        vec3 col = mix(voidCore, nebula, smoothstep(0.12, 0.42, r)) + horizon;
        float a = clamp((smoothstep(1.0, 0.68, r) * (0.55 + 0.45 * arms * rim)) * alpha, 0.0, 0.96);
        if (a < 0.02) discard;
        fragColor = vec4(col, a);
        return;
    }

    // Mode 8: draco_meteor Charred Volcanic Rock Core (w<0.5) & Multi-Layer FBM Dragon-Flame Cone (w>=0.5)
    if (uVfxMode == 8) {
        if (uParamA.w < 0.5) {
            float cracks = fbm3(vLocalPos * 4.2 + uParamA.z);
            float magma = smoothstep(0.54, 0.76, cracks);
            vec3 basalt = vec3(0.11, 0.08, 0.08) * (0.5 + 0.5 * ndv);
            vec3 lava   = mix(vec3(0.95, 0.20, 0.04), vec3(1.0, 0.88, 0.36), smoothstep(0.62, 0.80, cracks));
            fragColor = vec4(mix(basalt, lava, magma) + vec3(0.9, 0.25, 0.1) * fresnel * 0.45, alpha);
            return;
        } else {
            float n = fbm3(vec3(vUV.x * 8.0, vUV.y * 6.0 - uTime * 16.0, uParamA.z));
            float body = (1.0 - vUV.y) * (0.55 + 0.45 * n);
            vec3 c1 = vec3(0.68, 0.06, 0.28); // Deep dragon crimson-magenta
            vec3 c2 = vec3(1.00, 0.48, 0.06); // Blazing orange
            vec3 c3 = vec3(1.00, 0.96, 0.74); // Incandescent core
            vec3 col = mix(c1, c2, smoothstep(0.15, 0.55, body));
            col = mix(col, c3, smoothstep(0.58, 0.92, body));
            float a = clamp(smoothstep(1.0, 0.12, vUV.y) * (0.45 + 0.55 * n) * alpha, 0.0, 0.95);
            if (a < 0.02) discard;
            fragColor = vec4(col, a);
            return;
        }
    }

    // Mode 9: psychic Chromatic-Dispersion Distortion Sphere (w<0.5) & Holographic Protractor Rings (w>=0.5)
    if (uVfxMode == 9) {
        if (uParamA.w < 0.5) {
            float wave = vLocalPos.y * 9.0 - uTime * 9.5;
            // True RGB Chromatic Dispersion across the psychic containment shell!
            float frR = pow(max(1.0 - ndv + 0.06 * sin(wave), 0.0), 2.1);
            float frG = pow(max(1.0 - ndv + 0.06 * sin(wave + 2.09), 0.0), 2.4);
            float frB = pow(max(1.0 - ndv + 0.06 * sin(wave + 4.18), 0.0), 1.9);
            vec3 col = vec3(frR * 1.0, frG * 0.36, frB * 0.98) + vec3(0.45, 0.85, 1.0) * pow(max(fresnel, 0.0), 3.5) * 0.55;
            float a = clamp((0.18 + 0.72 * max(frR, frB)) * alpha, 0.0, 0.88);
            fragColor = vec4(col, a);
            return;
        } else {
            vec2 p = vUV * 2.0 - 1.0;
            float r = length(p);
            if (r > 1.02 || r < 0.62) discard;
            float ang = atan(p.y, p.x);
            float mainArc = smoothstep(0.022, 0.0, abs(r - 0.90));
            float subArc  = smoothstep(0.014, 0.0, abs(r - 0.76)) * step(0.0, sin(ang * 3.0 + uTime * 5.0));
            float degTicks = step(0.55, cos(ang * 72.0)) * smoothstep(0.055, 0.0, abs(r - 0.83)) * 0.75;
            float majTicks = step(0.92, cos(ang * 12.0)) * smoothstep(0.095, 0.0, abs(r - 0.83));
            float total = clamp(mainArc + subArc + degTicks + majTicks, 0.0, 1.2);
            if (total < 0.03) discard;
            vec3 col = mix(vec3(0.98, 0.18, 0.82), vec3(0.72, 0.96, 1.00), majTicks * 0.7 + mainArc * 0.35);
            fragColor = vec4(col, clamp(total * alpha, 0.0, 0.96));
            return;
        }
    }

    // Mode 10..14: 5 Signature 3s-Fading Ground Decals!
    if (uVfxMode >= 10 && uVfxMode <= 14) {
        vec2 p = vUV * 2.0 - 1.0;
        float r = length(p);
        if (r > 1.0) discard;
        float radialMask = smoothstep(1.0, 0.68, r);

        if (uVfxMode == 10) {
            // fire_blast Glowing '大' Kanji Magma Brand & Charred Scorch!
            float d = sdDaiKanji(p * 1.12);
            float emberGlow = smoothstep(0.08, -0.04, d);
            float halo      = smoothstep(0.24, 0.0, d) * 0.65;
            float charDisk  = smoothstep(0.92, 0.20, r) * 0.42;
            float n = noise3d(vec3(p * 7.0, uTime * 1.5));
            vec3 col = mix(vec3(0.06, 0.03, 0.02), vec3(0.96, 0.26, 0.04), halo * (0.7 + 0.3 * n));
            col = mix(col, vec3(1.0, 0.86, 0.32), emberGlow * alpha);
            float a = clamp(max(charDisk, halo + emberGlow) * radialMask * alpha, 0.0, 0.92);
            if (a < 0.02) discard;
            fragColor = vec4(col, a);
            return;
        }
        if (uVfxMode == 11) {
            // hydro_pump Reflective Wet Water Puddle + Capillary Ripples!
            float n = noise3d(vec3(p * 3.8, 1.2));
            float edge = r + (n - 0.5) * 0.24;
            if (edge > 0.92) discard;
            float rip = sin(r * 26.0 - uTime * 9.0) * 0.5 + 0.5;
            float specRim = smoothstep(0.92, 0.78, edge) * smoothstep(0.62, 0.86, edge);
            vec3 col = mix(vec3(0.05, 0.48, 0.88), vec3(0.68, 0.96, 1.00), rip * 0.42 + specRim * 0.65);
            float a = clamp((0.46 + 0.28 * specRim) * alpha, 0.0, 0.82);
            fragColor = vec4(col, a);
            return;
        }
        if (uVfxMode == 12) {
            // thunderbolt Radial Lichtenberg Cracked Lightning Scorch!
            float ang = atan(p.y, p.x);
            float jitter = (noise3d(vec3(r * 11.0, ang * 3.0, 2.5)) - 0.5) * 0.36;
            float branches = abs(sin((ang + jitter) * 7.0));
            float crack = smoothstep(0.14 * (1.1 - r * 0.5), 0.0, branches) * smoothstep(0.95, 0.08, r);
            float centerBurn = exp(-r * 4.5);
            float a = clamp((crack * 0.9 + centerBurn * 0.65) * radialMask * alpha, 0.0, 0.92);
            if (a < 0.02) discard;
            vec3 col = mix(vec3(0.12, 0.09, 0.04), vec3(1.0, 0.88, 0.28), clamp(crack + centerBurn * 0.5, 0.0, 1.0));
            fragColor = vec4(col, a);
            return;
        }
        if (uVfxMode == 13) {
            // leaf_storm Rotating Emerald Leaf-Petal Rune Halo!
            float ang = atan(p.y, p.x) + uTime * 1.8;
            float petal = 0.68 + 0.16 * cos(ang * 6.0);
            float ring1 = smoothstep(0.045, 0.0, abs(r - petal));
            float ring2 = smoothstep(0.025, 0.0, abs(r - 0.44));
            float veins = smoothstep(0.03, 0.0, abs(sin(ang * 6.0))) * step(r, petal) * 0.35;
            float a = clamp((ring1 + ring2 + veins) * radialMask * alpha, 0.0, 0.90);
            if (a < 0.02) discard;
            vec3 col = mix(vec3(0.12, 0.88, 0.38), vec3(0.84, 1.00, 0.72), ring1 * 0.7);
            fragColor = vec4(col, a);
            return;
        }
        // Mode 14: draco_meteor Glowing Dark-Red Molten Magma Impact Crater!
        float n = fbm3(vec3(p * 4.5, uParamA.z));
        float rim = smoothstep(0.18, 0.0, abs(r - 0.72 + (n - 0.5) * 0.14));
        float pit = smoothstep(0.70, 0.0, r);
        float lavaVeins = smoothstep(0.48, 0.74, n) * pit;
        vec3 col = mix(vec3(0.10, 0.03, 0.03), vec3(0.94, 0.16, 0.04), rim * 0.8 + lavaVeins);
        col = mix(col, vec3(1.0, 0.76, 0.22), lavaVeins * 0.75 * alpha);
        float a = clamp((pit * 0.75 + rim * 0.85) * radialMask * alpha, 0.0, 0.92);
        if (a < 0.02) discard;
        fragColor = vec4(col, a);
        return;
    }

    // Mode 15: 3D Physical Status Entities — Faceted Ice Crystal Shell (w<0.5) & Toxic Poison Bubble (w>=0.5)
    if (uParamA.w < 0.5) {
        vec3 dpx = dFdx(vWorldPos);
        vec3 dpy = dFdy(vWorldPos);
        vec3 flatN = normalize(cross(dpx, dpy));
        float fIce = pow(max(1.0 - abs(dot(flatN, V)), 0.0), 1.7);
        float specIce = pow(max(abs(dot(flatN, normalize(V + vec3(0.2, 0.8, 0.3)))), 0.0), 28.0);
        vec3 col = mix(vec3(0.32, 0.82, 1.00), vec3(0.95, 0.99, 1.00), fIce * 0.75 + specIce);
        fragColor = vec4(col, clamp((0.30 + 0.48 * fIce + 0.25 * specIce) * alpha, 0.0, 0.82));
    } else {
        float swirl = noise3d(vLocalPos * 3.2 + vec3(0.0, -uTime * 3.0, 0.0));
        vec3 col = mix(vec3(0.45, 0.08, 0.72), vec3(0.88, 0.32, 1.00), fresnel * 0.8 + swirl * 0.3);
        fragColor = vec4(col, clamp((0.32 + 0.58 * fresnel) * alpha, 0.0, 0.88));
    }
}
)";

// 3D Props, Lightning Bolts, PokéBall, Oran Berry & Holo-Pad Shader
static const char* kPropVS = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;
layout(location = 2) in vec2 aUV;

uniform mat4 uMVP;
uniform mat4 uModel;

out vec3 vLocalPos;
out vec3 vWorldPos;
out vec3 vWorldNormal;
out vec2 vUV;

void main() {
    vLocalPos = aPos;
    vec4 wp = uModel * vec4(aPos, 1.0);
    vWorldPos = wp.xyz;
    vWorldNormal = normalize(mat3(uModel) * aNormal);
    vUV = aUV;
    gl_Position = uMVP * vec4(aPos, 1.0);
}
)";

static const char* kPropFS = R"(#version 300 es
precision highp float;
in vec3 vLocalPos;
in vec3 vWorldPos;
in vec3 vWorldNormal;
in vec2 vUV;

uniform int uPropMode; // 0=LitProp, 1=Pokeball, 2=EmissiveGlow, 3=HoloPadRing
uniform vec4 uColorA;
uniform vec4 uColorB;
uniform vec3 uEyePos;
uniform vec3 uLightPos;
uniform float uTime;

out vec4 fragColor;

void main() {
    vec3 N = normalize(vWorldNormal);
    vec3 V = normalize(uEyePos - vWorldPos);
    vec3 L = normalize(uLightPos - vWorldPos);
    float ndl = max(dot(N, L), 0.0);
    float fresnel = pow(1.0 - max(dot(N, V), 0.0), 2.5);

    if (uPropMode == 1) {
        // Authentic 3D Red & White PokéBall with Black Equator & Center Button!
        vec3 p = normalize(vLocalPos);
        vec3 base = (p.y > 0.045) ? vec3(0.95, 0.16, 0.20)
                  : ((p.y < -0.045) ? vec3(0.96, 0.96, 0.98) : vec3(0.10, 0.10, 0.12));
        float frontDist = length(vec2(p.x, p.y));
        if (p.z > 0.0 && frontDist < 0.24) {
            base = (frontDist < 0.14) ? vec3(1.0, 0.98, 0.92) : vec3(0.10, 0.10, 0.12);
        }
        vec3 H = normalize(L + V);
        float spec = pow(max(dot(N, H), 0.0), 42.0);
        vec3 col = base * (0.28 + 0.78 * ndl) + vec3(1.0) * spec * 0.55 + vec3(1.0, 0.9, 0.7) * fresnel * 0.25;
        fragColor = vec4(col, uColorA.a);
        return;
    }

    if (uPropMode == 2) {
        // Glowing Electric Bolt / Heart / Star / Electro Ball Core
        vec3 col = mix(uColorA.rgb, uColorB.rgb, fresnel * 0.75);
        fragColor = vec4(col, uColorA.a);
        return;
    }

    if (uPropMode == 3) {
        // Subtle Warm Golden Spatial Ground Holo-Ring beneath Pikachu's feet
        float r = length(vLocalPos.xz);
        float ring1 = smoothstep(0.035, 0.0, abs(r - 0.88));
        float ring2 = smoothstep(0.020, 0.0, abs(r - 0.56)) * 0.55;
        float softFill = (1.0 - smoothstep(0.0, 0.92, r)) * 0.14;
        float pulse = 0.85 + 0.15 * sin(uTime * 3.0 - r * 6.0);
        float alpha = clamp((ring1 * 0.52 + ring2 + softFill) * pulse, 0.0, 0.72) * uColorA.a;
        if (alpha < 0.01) discard;
        fragColor = vec4(uColorA.rgb, alpha);
        return;
    }

    if (uPropMode == 6) {
        // Real-Time Glossy Pokémon 3D Rounded HP Gauge (uColorA.x = hpRatio, uColorA.y = isEnemy)
        vec2 p = vUV * 2.0 - 1.0;
        vec2 q = abs(vec2(p.x * 5.2, p.y)) - vec2(4.35, 0.15);
        float sdf = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - 0.80;
        if (sdf > 0.06) discard;
        float hp = clamp(uColorA.x, 0.0, 1.0);
        vec3 borderCol = (uColorA.y > 0.5) ? vec3(1.00, 0.62, 0.28) : vec3(1.00, 0.86, 0.34);
        if (sdf > -0.22) {
            float edgeA = 1.0 - smoothstep(-0.04, 0.06, sdf);
            fragColor = vec4(borderCol, edgeA * 0.95);
            return;
        }
        float xNorm = clamp((vUV.x - 0.045) / 0.91, 0.0, 1.0);
        vec3 hpCol = (hp > 0.50) ? vec3(0.18, 0.94, 0.46)
                   : ((hp > 0.22) ? vec3(1.00, 0.78, 0.14)
                   : mix(vec3(0.96, 0.16, 0.20), vec3(1.00, 0.50, 0.38), 0.5 + 0.5 * sin(uTime * 11.0)));
        float gloss = smoothstep(0.55, 0.12, vUV.y) * 0.32;
        vec3 fill = (xNorm <= hp && hp > 0.004) ? (hpCol + vec3(gloss)) : vec3(0.08, 0.09, 0.13);
        fragColor = vec4(fill, 0.92);
        return;
    }

    if (uPropMode == 5) {
        // Glossy 3D Striped Pikachu Play Ball (Sunshine Yellow + Coral Red + Sky Cyan Stripes!)
        vec3 p = normalize(vLocalPos);
        float ang = atan(p.z, p.x);
        float stripe = sin(ang * 3.0);
        vec3 base = (stripe > 0.15) ? vec3(1.00, 0.84, 0.16)
                  : ((stripe < -0.15) ? vec3(0.20, 0.78, 0.98) : vec3(0.98, 0.34, 0.38));
        if (abs(p.y) < 0.08) base = vec3(0.98, 0.98, 1.00);
        vec3 H = normalize(L + V);
        float spec = pow(max(dot(N, H), 0.0), 46.0);
        vec3 col = base * (0.32 + 0.74 * ndl) + vec3(1.0) * spec * 0.65 + vec3(1.0, 0.95, 0.75) * fresnel * 0.28;
        fragColor = vec4(col, uColorA.a);
        return;
    }

    if (uPropMode == 4) {
        // Holographic Rounded Surface Boundary for Recognized Real-World Tables / Chairs / Beds!
        vec2 q = abs(vLocalPos.xy) - vec2(0.415);
        float sdf = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - 0.075;
        if (sdf > 0.015) discard;
        float border = smoothstep(0.018, 0.0, abs(sdf));
        float innerLine = smoothstep(0.010, 0.0, abs(sdf + 0.048)) * 0.42;
        float corner = smoothstep(0.26, 0.45, max(abs(vLocalPos.x), abs(vLocalPos.y)));
        float scan = 0.82 + 0.18 * sin(uTime * 3.6 - (vLocalPos.x + vLocalPos.y) * 8.0);
        float fill = 0.045 * (1.0 - smoothstep(-0.35, 0.0, sdf));
        float alpha = clamp((border * (0.58 + 0.42 * corner) + innerLine + fill) * scan, 0.0, 0.82) * uColorA.a;
        if (alpha < 0.008) discard;
        vec3 col = mix(uColorA.rgb, uColorB.rgb, border * corner * 0.65);
        fragColor = vec4(col, alpha);
        return;
    }

    // Mode 0: Lit 3D Oran Berry (Vibrant Cyan-Blue with Top Leaf Accent)
    vec3 p = normalize(vLocalPos);
    vec3 base = (p.y > 0.72) ? vec3(0.28, 0.86, 0.36) : uColorA.rgb;
    vec3 H = normalize(L + V);
    float spec = pow(max(dot(N, H), 0.0), 32.0);
    vec3 col = base * (0.30 + 0.76 * ndl) + vec3(1.0, 0.98, 0.90) * spec * 0.45 + uColorB.rgb * fresnel * 0.30;
    fragColor = vec4(col, uColorA.a);
}
)";

static const char* kTexVS = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
layout(location = 2) in vec2 aUV;
uniform mat4 uMVP;
out vec2 vUV;
void main() {
    vUV = aUV;
    gl_Position = uMVP * vec4(aPos, 1.0);
}
)";

static const char* kTexFS = R"(#version 300 es
precision highp float;
in vec2 vUV;
uniform sampler2D uTex;
uniform vec4 uTint;
out vec4 fragColor;
void main() {
    vec4 c = texture(uTex, vUV) * uTint;
    if (c.a < 0.04) discard;
    fragColor = c;
}
)";

// 2-Pass Depth-Unified Subsurface Pearl Hand Shaders (0% Internal Joint Seams!)
static const char* kHandVS = R"(#version 300 es
precision highp float;
layout(location = 0) in vec3 aPos;
layout(location = 1) in vec3 aNormal;

uniform mat4 uVP;
uniform mat4 uModel;
uniform int uIsBone;
uniform vec3 uBoneParams;
uniform vec4 uSpherePosRad;

out vec3 vWorldPos;
out vec3 vWorldNormal;

void main() {
    if (uIsBone == 1) {
        float r = mix(uBoneParams.x, uBoneParams.y, aPos.y);
        float len = max(uBoneParams.z, 0.001);
        vec3 localPos = vec3(aPos.x * r, aPos.y * len, aPos.z * r);
        float slope = (uBoneParams.x - uBoneParams.y) / max(len, 0.002);
        vec3 localNorm = normalize(vec3(aNormal.x, slope, aNormal.z));
        vec4 wp = uModel * vec4(localPos, 1.0);
        vWorldPos = wp.xyz;
        vWorldNormal = normalize(mat3(uModel) * localNorm);
        gl_Position = uVP * wp;
    } else {
        vec3 wp = uSpherePosRad.xyz + aPos * uSpherePosRad.w;
        vWorldPos = wp;
        vWorldNormal = normalize(aNormal);
        gl_Position = uVP * vec4(wp, 1.0);
    }
}
)";

static const char* kHandFS = R"(#version 300 es
precision highp float;
in vec3 vWorldPos;
in vec3 vWorldNormal;

uniform int uDepthOnly;
uniform vec3 uEyePos;
uniform vec3 uSunPos;
uniform float uTime;
uniform vec3 uWristPos;
uniform vec3 uForearmDir;
uniform vec3 uPalmPos;
uniform vec3 uPalmNormal;
uniform vec3 uFingerTips[5];
uniform vec3 uPinchPos;
uniform float uPinchGlow;
uniform float uPoseGlow;
uniform float uRestDim;

out vec4 fragColor;

void main() {
    float wristDist = dot(vWorldPos - uWristPos, uForearmDir);
    if (wristDist > 0.024) discard;
    if (uDepthOnly == 1) {
        fragColor = vec4(0.0);
        return;
    }

    float wristFade = 1.0 - smoothstep(0.002, 0.022, wristDist) * 0.72;
    vec3 N = normalize(vWorldNormal);
    vec3 V = normalize(uEyePos - vWorldPos);
    float ndv = clamp(dot(N, V), 0.0, 1.0);
    float fresnel = pow(1.0 - ndv, 2.15);
    float rimFine = pow(1.0 - ndv, 4.2);

    vec3 L_sun = normalize(uSunPos - vWorldPos);
    vec3 L_key = normalize(V + vec3(0.18, 0.55, 0.25));
    float wrapSun = clamp(dot(N, L_sun) * 0.5 + 0.5, 0.0, 1.0);
    float keyDiff = max(dot(N, L_key), 0.0);
    vec3 H_key = normalize(L_key + V);
    float spec = pow(max(dot(N, H_key), 0.0), 26.0);

    vec3 cShadow = vec3(0.56, 0.43, 0.30);
    vec3 cBody   = vec3(0.94, 0.80, 0.58);
    vec3 cRim    = vec3(1.00, 0.93, 0.72);
    vec3 col = mix(cShadow, cBody, 0.34 + 0.66 * keyDiff);
    col += vec3(1.00, 0.80, 0.38) * wrapSun * 0.22;
    col = mix(col, cRim, fresnel * 0.62);
    col += vec3(1.00, 0.96, 0.86) * (spec * 0.34 + rimFine * 0.30);

    float dPalm = distance(vWorldPos, uPalmPos);
    float innerSide = clamp(dot(N, uPalmNormal) * 0.5 + 0.5, 0.0, 1.0);
    float palmHeart = exp(-dPalm * 30.0) * (0.45 + 0.55 * innerSide) * (1.0 + 0.50 * uPoseGlow);
    col += vec3(1.00, 0.86, 0.46) * palmHeart * 0.34;

    float tipGlow = 0.0;
    for (int i = 0; i < 5; ++i) {
        tipGlow = max(tipGlow, smoothstep(0.022, 0.002, distance(vWorldPos, uFingerTips[i])));
    }
    col = mix(col, vec3(1.00, 0.95, 0.80), tipGlow * 0.65);

    float pGlow = exp(-distance(vWorldPos, uPinchPos) * 44.0) * uPinchGlow;
    col += vec3(1.00, 0.88, 0.42) * pGlow * 0.55;

    float alpha = (0.26 + 0.45 * fresnel + 0.22 * tipGlow + 0.12 * palmHeart + 0.20 * pGlow + 0.10 * spec) * wristFade * uRestDim;
    fragColor = vec4(col * mix(0.62, 1.0, uRestDim), clamp(alpha, 0.0, 0.86));
}
)";

static void build_cylinder_mesh(MeshGL* out, int slices) {
    int vcount = (slices + 1) * 2;
    int icount = slices * 6;
    float* verts = (float*)malloc(vcount * 8 * sizeof(float));
    uint16_t* idx = (uint16_t*)malloc(icount * sizeof(uint16_t));
    int vi = 0;
    for (int i = 0; i <= slices; ++i) {
        float u = (float)i / (float)slices;
        float theta = u * 2.0f * PI_F;
        float cx = cosf(theta), sz = sinf(theta);
        verts[vi++] = cx; verts[vi++] = 0.0f; verts[vi++] = sz;
        verts[vi++] = cx; verts[vi++] = 0.0f; verts[vi++] = sz;
        verts[vi++] = u;  verts[vi++] = 0.0f;
        verts[vi++] = cx; verts[vi++] = 1.0f; verts[vi++] = sz;
        verts[vi++] = cx; verts[vi++] = 0.0f; verts[vi++] = sz;
        verts[vi++] = u;  verts[vi++] = 1.0f;
    }
    int ii = 0;
    for (int i = 0; i < slices; ++i) {
        uint16_t b0 = (uint16_t)(i * 2), t0 = b0 + 1, b1 = b0 + 2, t1 = b0 + 3;
        idx[ii++] = b0; idx[ii++] = t0; idx[ii++] = b1;
        idx[ii++] = b1; idx[ii++] = t0; idx[ii++] = t1;
    }
    glGenVertexArrays(1, &out->vao);
    glGenBuffers(1, &out->vbo);
    glGenBuffers(1, &out->ibo);
    glBindVertexArray(out->vao);
    glBindBuffer(GL_ARRAY_BUFFER, out->vbo);
    glBufferData(GL_ARRAY_BUFFER, vcount * 8 * sizeof(float), verts, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, icount * sizeof(uint16_t), idx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
    glBindVertexArray(0);
    out->index_count = icount;
    free(verts);
    free(idx);
}

static void build_sphere_mesh(MeshGL* out, int stacks, int slices) {
    int vcount = (stacks + 1) * (slices + 1);
    int icount = stacks * slices * 6;
    float* verts = (float*)malloc(vcount * 8 * sizeof(float));
    uint16_t* idx = (uint16_t*)malloc(icount * sizeof(uint16_t));
    int vi = 0;
    for (int i = 0; i <= stacks; ++i) {
        float v = (float)i / (float)stacks;
        float phi = v * PI_F;
        float sp = sinf(phi), cp = cosf(phi);
        for (int j = 0; j <= slices; ++j) {
            float u = (float)j / (float)slices;
            float theta = u * 2.0f * PI_F;
            float x = sp * cosf(theta), y = cp, z = sp * sinf(theta);
            verts[vi++] = x; verts[vi++] = y; verts[vi++] = z;
            verts[vi++] = x; verts[vi++] = y; verts[vi++] = z;
            verts[vi++] = u; verts[vi++] = v;
        }
    }
    int ii = 0;
    for (int i = 0; i < stacks; ++i) {
        for (int j = 0; j < slices; ++j) {
            uint16_t p0 = (uint16_t)(i * (slices + 1) + j);
            uint16_t p1 = (uint16_t)(p0 + slices + 1);
            idx[ii++] = p0;     idx[ii++] = p1; idx[ii++] = p0 + 1;
            idx[ii++] = p0 + 1; idx[ii++] = p1; idx[ii++] = p1 + 1;
        }
    }
    glGenVertexArrays(1, &out->vao);
    glGenBuffers(1, &out->vbo);
    glGenBuffers(1, &out->ibo);
    glBindVertexArray(out->vao);
    glBindBuffer(GL_ARRAY_BUFFER, out->vbo);
    glBufferData(GL_ARRAY_BUFFER, vcount * 8 * sizeof(float), verts, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, icount * sizeof(uint16_t), idx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
    glBindVertexArray(0);
    out->index_count = icount;
    free(verts);
    free(idx);
}

static void build_ring_mesh(MeshGL* out, float inner_r, float outer_r, int slices) {
    int vcount = (slices + 1) * 2;
    int icount = slices * 6;
    float* verts = (float*)malloc(vcount * 8 * sizeof(float));
    uint16_t* idx = (uint16_t*)malloc(icount * sizeof(uint16_t));
    int vi = 0;
    for (int i = 0; i <= slices; ++i) {
        float u = (float)i / (float)slices;
        float a = u * 2.0f * PI_F;
        float c = cosf(a), s = sinf(a);
        verts[vi++] = c * inner_r; verts[vi++] = 0.0f; verts[vi++] = s * inner_r;
        verts[vi++] = 0.0f;        verts[vi++] = 1.0f; verts[vi++] = 0.0f;
        verts[vi++] = u;           verts[vi++] = 0.0f;
        verts[vi++] = c * outer_r; verts[vi++] = 0.0f; verts[vi++] = s * outer_r;
        verts[vi++] = 0.0f;        verts[vi++] = 1.0f; verts[vi++] = 0.0f;
        verts[vi++] = u;           verts[vi++] = 1.0f;
    }
    int ii = 0;
    for (int i = 0; i < slices; ++i) {
        uint16_t p0 = (uint16_t)(i * 2);
        idx[ii++] = p0;     idx[ii++] = p0 + 1; idx[ii++] = p0 + 2;
        idx[ii++] = p0 + 1; idx[ii++] = p0 + 3; idx[ii++] = p0 + 2;
    }
    glGenVertexArrays(1, &out->vao);
    glGenBuffers(1, &out->vbo);
    glGenBuffers(1, &out->ibo);
    glBindVertexArray(out->vao);
    glBindBuffer(GL_ARRAY_BUFFER, out->vbo);
    glBufferData(GL_ARRAY_BUFFER, vcount * 8 * sizeof(float), verts, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, icount * sizeof(uint16_t), idx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
    glBindVertexArray(0);
    out->index_count = icount;
    free(verts);
    free(idx);
}

static void build_quad_mesh(MeshGL* out) {
    const float verts[] = {
        -0.5f, -0.5f, 0.0f,  0, 0, 1,  0.0f, 1.0f,
         0.5f, -0.5f, 0.0f,  0, 0, 1,  1.0f, 1.0f,
         0.5f,  0.5f, 0.0f,  0, 0, 1,  1.0f, 0.0f,
        -0.5f,  0.5f, 0.0f,  0, 0, 1,  0.0f, 0.0f,
    };
    const uint16_t idx[] = {0, 1, 2, 0, 2, 3};
    glGenVertexArrays(1, &out->vao);
    glGenBuffers(1, &out->vbo);
    glGenBuffers(1, &out->ibo);
    glBindVertexArray(out->vao);
    glBindBuffer(GL_ARRAY_BUFFER, out->vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(idx), idx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
    glBindVertexArray(0);
    out->index_count = 6;
}

// Faceted Subdivided Icosahedron for 3D Ice Crystal Shell (FRZ) & Draco Meteor Volcanic Rock!
static void build_icosa_crystal_mesh(MeshGL* out) {
    const float t = (1.0f + sqrtf(5.0f)) * 0.5f;
    Vec3 base_v[12] = {
        {-1, t, 0}, { 1, t, 0}, {-1,-t, 0}, { 1,-t, 0},
        { 0,-1, t}, { 0, 1, t}, { 0,-1,-t}, { 0, 1,-t},
        { t, 0,-1}, { t, 0, 1}, {-t, 0,-1}, {-t, 0, 1}
    };
    for (int i = 0; i < 12; ++i) base_v[i] = v3_norm(base_v[i]);
    const int base_f[20][3] = {
        {0,11,5},{0,5,1},{0,1,7},{0,7,10},{0,10,11},
        {1,5,9},{5,11,4},{11,10,2},{10,7,6},{7,1,8},
        {3,9,4},{3,4,2},{3,2,6},{3,6,8},{3,8,9},
        {4,9,5},{2,4,11},{6,2,10},{8,6,7},{9,8,1}
    };
    // Subdivide once -> 80 sharp faceted crystal triangles (240 unshared vertices for crisp flat facets!)
    const int vcount = 240;
    float* verts = (float*)malloc(vcount * 8 * sizeof(float));
    uint16_t* idx = (uint16_t*)malloc(vcount * sizeof(uint16_t));
    int vi = 0, ii = 0;
    auto push_tri = [&](Vec3 a, Vec3 b, Vec3 c) {
        Vec3 fn = v3_norm(v3_cross(v3_sub(b, a), v3_sub(c, a)));
        Vec3 tri[3] = {a, b, c};
        float uvs[3][2] = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.5f, 1.0f}};
        for (int k = 0; k < 3; ++k) {
            uint16_t vidx = (uint16_t)(vi / 8);
            verts[vi++] = tri[k].x; verts[vi++] = tri[k].y; verts[vi++] = tri[k].z;
            verts[vi++] = fn.x;     verts[vi++] = fn.y;     verts[vi++] = fn.z;
            verts[vi++] = uvs[k][0]; verts[vi++] = uvs[k][1];
            idx[ii++] = vidx;
        }
    };
    auto pert = [](Vec3 p) -> Vec3 {
        float spike = 1.0f + 0.08f * sinf(p.x * 7.0f + p.y * 5.0f - p.z * 9.0f);
        return v3_scale(v3_norm(p), spike);
    };
    for (int f = 0; f < 20; ++f) {
        Vec3 v0 = pert(base_v[base_f[f][0]]);
        Vec3 v1 = pert(base_v[base_f[f][1]]);
        Vec3 v2 = pert(base_v[base_f[f][2]]);
        Vec3 m01 = pert(v3_add(v0, v1));
        Vec3 m12 = pert(v3_add(v1, v2));
        Vec3 m20 = pert(v3_add(v2, v0));
        push_tri(v0, m01, m20);
        push_tri(v1, m12, m01);
        push_tri(v2, m20, m12);
        push_tri(m01, m12, m20);
    }
    glGenVertexArrays(1, &out->vao);
    glGenBuffers(1, &out->vbo);
    glGenBuffers(1, &out->ibo);
    glBindVertexArray(out->vao);
    glBindBuffer(GL_ARRAY_BUFFER, out->vbo);
    glBufferData(GL_ARRAY_BUFFER, vcount * 8 * sizeof(float), verts, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, vcount * sizeof(uint16_t), idx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
    glBindVertexArray(0);
    out->index_count = vcount;
    free(verts);
    free(idx);
}

// 3D Helical Spiral Ribbon along +Y [0..1] (Hydro Pump Voronoi spirals & Leaf Storm wind blades!)
static void build_spiral_ribbon_mesh(MeshGL* out, int segs, float turns, float half_width) {
    int vcount = (segs + 1) * 2;
    int icount = segs * 6;
    float* verts = (float*)malloc(vcount * 8 * sizeof(float));
    uint16_t* idx = (uint16_t*)malloc(icount * sizeof(uint16_t));
    int vi = 0;
    for (int i = 0; i <= segs; ++i) {
        float u = (float)i / (float)segs;
        float theta = u * turns * 2.0f * PI_F;
        float cx = cosf(theta), sz = sinf(theta);
        // Inner & outer edges of helical ribbon at radius=1.0 around Y axis
        for (int e = 0; e < 2; ++e) {
            float off = (e == 0) ? -half_width : +half_width;
            float r = 1.0f + off * 0.35f;
            float y = u + off * 0.14f;
            verts[vi++] = cx * r; verts[vi++] = y;    verts[vi++] = sz * r;
            verts[vi++] = cx;     verts[vi++] = 0.2f; verts[vi++] = sz;
            verts[vi++] = u;      verts[vi++] = (float)e;
        }
    }
    int ii = 0;
    for (int i = 0; i < segs; ++i) {
        uint16_t p0 = (uint16_t)(i * 2);
        idx[ii++] = p0;     idx[ii++] = p0 + 1; idx[ii++] = p0 + 2;
        idx[ii++] = p0 + 1; idx[ii++] = p0 + 3; idx[ii++] = p0 + 2;
    }
    glGenVertexArrays(1, &out->vao);
    glGenBuffers(1, &out->vbo);
    glGenBuffers(1, &out->ibo);
    glBindVertexArray(out->vao);
    glBindBuffer(GL_ARRAY_BUFFER, out->vbo);
    glBufferData(GL_ARRAY_BUFFER, vcount * 8 * sizeof(float), verts, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, icount * sizeof(uint16_t), idx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
    glBindVertexArray(0);
    out->index_count = icount;
    free(verts);
    free(idx);
}

// 3D Curved Diamond Razor-Leaf + Hardware GPU Instancing VBO (140 Leaves in 1 Draw Call!)
static void build_instanced_leaf_mesh(MeshGL* out, GLuint* out_inst_vbo) {
    // 6-vertex 3D creased diamond blade (base, left-edge, right-edge, mid-crest, upper-mid, sharp tip)
    const float verts[] = {
         0.00f, -1.00f,  0.02f,   0.0f, 0.0f, 1.0f,   0.50f, 0.00f, // 0: Stem base
        -0.44f, -0.15f, -0.05f,  -0.3f, 0.0f, 0.95f,  0.00f, 0.42f, // 1: Left razor wing
         0.00f, -0.10f,  0.07f,   0.0f, 0.0f, 1.0f,   0.50f, 0.45f, // 2: Center midrib ridge
         0.44f, -0.15f, -0.05f,   0.3f, 0.0f, 0.95f,  1.00f, 0.42f, // 3: Right razor wing
         0.00f,  1.00f, -0.03f,   0.0f, 0.1f, 0.99f,  0.50f, 1.00f  // 4: Razor tip
    };
    const uint16_t idx[] = {
        0, 1, 2,   0, 2, 3,
        1, 4, 2,   2, 4, 3
    };
    glGenVertexArrays(1, &out->vao);
    glGenBuffers(1, &out->vbo);
    glGenBuffers(1, &out->ibo);
    glGenBuffers(1, out_inst_vbo);

    glBindVertexArray(out->vao);
    glBindBuffer(GL_ARRAY_BUFFER, out->vbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(verts), verts, GL_STATIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(idx), idx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));

    // Per-instance mat4 attributes at locations 3, 4, 5, 6 (glVertexAttribDivisor = 1)
    glBindBuffer(GL_ARRAY_BUFFER, *out_inst_vbo);
    glBufferData(GL_ARRAY_BUFFER, MAX_LEAF_INST * 16 * sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    for (int col = 0; col < 4; ++col) {
        GLuint loc = (GLuint)(3 + col);
        glEnableVertexAttribArray(loc);
        glVertexAttribPointer(loc, 4, GL_FLOAT, GL_FALSE, 16 * sizeof(float), (void*)(col * 4 * sizeof(float)));
        glVertexAttribDivisor(loc, 1);
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    out->index_count = 12;
}

// Dynamic Camera-Facing Volumetric Ribbon VAO for 30ms 3D Midpoint-Displacement Thunderbolt!
static void init_dynamic_bolt_mesh(MeshGL* out) {
    const int max_pts = DYN_BOLT_SEGS + 1;
    const int vcount  = max_pts * 2;
    const int icount  = DYN_BOLT_SEGS * 6;
    uint16_t* idx = (uint16_t*)malloc(icount * sizeof(uint16_t));
    int ii = 0;
    for (int i = 0; i < DYN_BOLT_SEGS; ++i) {
        uint16_t p0 = (uint16_t)(i * 2);
        idx[ii++] = p0;     idx[ii++] = p0 + 1; idx[ii++] = p0 + 2;
        idx[ii++] = p0 + 1; idx[ii++] = p0 + 3; idx[ii++] = p0 + 2;
    }
    glGenVertexArrays(1, &out->vao);
    glGenBuffers(1, &out->vbo);
    glGenBuffers(1, &out->ibo);
    glBindVertexArray(out->vao);
    glBindBuffer(GL_ARRAY_BUFFER, out->vbo);
    glBufferData(GL_ARRAY_BUFFER, vcount * 8 * sizeof(float), nullptr, GL_DYNAMIC_DRAW);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, out->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, icount * sizeof(uint16_t), idx, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(3 * sizeof(float)));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 8 * sizeof(float), (void*)(6 * sizeof(float)));
    glBindVertexArray(0);
    out->index_count = icount;
    free(idx);
}

static void draw_dynamic_bolt_arc(const MidpointArc3D& arc, Vec3 eye_pos) {
    if (!arc.active || arc.count < 2 || g_bolt_dyn_mesh.vao == 0) return;
    int n = (arc.count > DYN_BOLT_SEGS + 1) ? (DYN_BOLT_SEGS + 1) : arc.count;
    float verts[(DYN_BOLT_SEGS + 1) * 2 * 8];
    int vi = 0;
    for (int i = 0; i < n; ++i) {
        Vec3 p = arc.pts[i];
        Vec3 tang = (i + 1 < n) ? v3_sub(arc.pts[i + 1], p) : v3_sub(p, arc.pts[i - 1]);
        if (v3_len(tang) < 1e-5f) tang = {0.0f, 1.0f, 0.0f};
        else tang = v3_norm(tang);
        Vec3 to_eye = v3_norm(v3_sub(eye_pos, p));
        Vec3 side = v3_cross(tang, to_eye);
        if (v3_len(side) < 1e-4f) side = {1.0f, 0.0f, 0.0f};
        else side = v3_norm(side);
        float u = (float)i / (float)(n - 1);
        float taper = 1.0f - 0.35f * u;
        float hw = arc.width * taper;
        for (int e = 0; e < 2; ++e) {
            Vec3 wp = v3_add(p, v3_scale(side, (e == 0 ? -hw : +hw)));
            verts[vi++] = wp.x;     verts[vi++] = wp.y;     verts[vi++] = wp.z;
            verts[vi++] = to_eye.x; verts[vi++] = to_eye.y; verts[vi++] = to_eye.z;
            verts[vi++] = u;        verts[vi++] = (float)e;
        }
    }
    glBindVertexArray(g_bolt_dyn_mesh.vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_bolt_dyn_mesh.vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, n * 2 * 8 * sizeof(float), verts);
    glDrawElements(GL_TRIANGLES, (n - 1) * 6, GL_UNSIGNED_SHORT, nullptr);
}

static float mat4_from_segment(float* out, Vec3 a, Vec3 b) {
    Vec3 diff = v3_sub(b, a);
    float len = v3_len(diff);
    if (len < 1e-4f) {
        mat4_identity(out);
        return 0.0f;
    }
    Vec3 y_axis = v3_scale(diff, 1.0f / len);
    Vec3 up_ref = (fabsf(y_axis.y) < 0.92f) ? v3(0.0f, 1.0f, 0.0f) : v3(1.0f, 0.0f, 0.0f);
    Vec3 x_axis = v3_norm(v3_cross(up_ref, y_axis));
    Vec3 z_axis = v3_cross(x_axis, y_axis);
    out[0] = x_axis.x; out[4] = y_axis.x; out[8]  = z_axis.x; out[12] = a.x;
    out[1] = x_axis.y; out[5] = y_axis.y; out[9]  = z_axis.y; out[13] = a.y;
    out[2] = x_axis.z; out[6] = y_axis.z; out[10] = z_axis.z; out[14] = a.z;
    out[3] = 0.0f;     out[7] = 0.0f;     out[11] = 0.0f;     out[15] = 1.0f;
    return len;
}

static void ensure_msaa_fbo(int w, int h) {
    if (w <= 0 || h <= 0) return;
    if (g_msaa_ready && g_msaa_w == w && g_msaa_h == h) return;

    if (g_msaa_fbo) { glDeleteFramebuffers(1, &g_msaa_fbo); g_msaa_fbo = 0; }
    if (g_msaa_color_rbo) { glDeleteRenderbuffers(1, &g_msaa_color_rbo); g_msaa_color_rbo = 0; }
    if (g_msaa_depth_rbo) { glDeleteRenderbuffers(1, &g_msaa_depth_rbo); g_msaa_depth_rbo = 0; }
    g_msaa_ready = false;

    GLint max_samples = 0;
    glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
    int samples = (max_samples >= 4) ? 4 : ((max_samples >= 2) ? 2 : 0);
    if (samples < 2) return;

    glGenFramebuffers(1, &g_msaa_fbo);
    glGenRenderbuffers(1, &g_msaa_color_rbo);
    glGenRenderbuffers(1, &g_msaa_depth_rbo);

    glBindRenderbuffer(GL_RENDERBUFFER, g_msaa_color_rbo);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, w, h);
    glBindRenderbuffer(GL_RENDERBUFFER, g_msaa_depth_rbo);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, w, h);

    glBindFramebuffer(GL_FRAMEBUFFER, g_msaa_fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, g_msaa_color_rbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, g_msaa_depth_rbo);

    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE) {
        g_msaa_w = w;
        g_msaa_h = h;
        g_msaa_ready = true;
    } else {
        glDeleteFramebuffers(1, &g_msaa_fbo); g_msaa_fbo = 0;
        glDeleteRenderbuffers(1, &g_msaa_color_rbo); g_msaa_color_rbo = 0;
        glDeleteRenderbuffers(1, &g_msaa_depth_rbo); g_msaa_depth_rbo = 0;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
}

// Parses `.pkmr` binary buffer & uploads 52-byte skinned vertices directly to OpenGL ES 3.0 VAO
static bool load_pkmr_from_memory(int slot, const uint8_t* data, size_t len) {
    if (slot < 0 || slot >= NUM_MODELS || !data || len < 16) return false;
    if (memcmp(data, "PKMR", 4) != 0) return false;

    uint32_t ver = 0, nb = 0, nsm = 0;
    memcpy(&ver, data + 4, 4);
    memcpy(&nb,  data + 8, 4);
    memcpy(&nsm, data + 12, 4);
    if (ver != 1 || nb == 0 || nb > MAX_BONES || nsm == 0 || nsm > MAX_SUBMESHES) return false;

    SkinnedModel& mdl = g_models[slot];
    for (int s = 0; s < mdl.num_submeshes; ++s) {
        if (mdl.submeshes[s].vao) glDeleteVertexArrays(1, &mdl.submeshes[s].vao);
        if (mdl.submeshes[s].vbo) glDeleteBuffers(1, &mdl.submeshes[s].vbo);
        if (mdl.submeshes[s].ibo) glDeleteBuffers(1, &mdl.submeshes[s].ibo);
        mdl.submeshes[s] = {};
    }

    mdl.num_bones = (int)nb;
    mdl.num_submeshes = (int)nsm;
    mdl.idx_head = mdl.idx_end_head = mdl.idx_spine1 = -1;
    mdl.idx_lear_tip = mdl.idx_rear_tip = mdl.idx_tail_tip = -1;
    mdl.idx_lhand_tip = mdl.idx_rhand_tip = -1;

    size_t off = 16;
    for (uint32_t bi = 0; bi < nb; ++bi) {
        if (off + 156 > len) return false;
        BoneInfo& b = mdl.bones[bi];
        memcpy(&b.parent,    data + off + 0,  4);
        memcpy(&b.role,      data + off + 4,  4);
        memcpy(&b.side,      data + off + 8,  4);
        memcpy(&b.chain_idx, data + off + 12, 4);
        memcpy(&b.local_pos, data + off + 16, 12);
        memcpy(&b.local_quat,data + off + 28, 16);
        memcpy(&b.world_pos, data + off + 44, 12);
        memcpy(b.world_rot,  data + off + 56, 36);
        memcpy(b.inv_bind_mat, data + off + 92, 64);
        off += 156;

        // Discover key anatomical anchor bones automatically!
        if (b.role == ROLE_HEAD)   mdl.idx_head = (int)bi;
        if (b.role == ROLE_SPINE1) mdl.idx_spine1 = (int)bi;
        if (b.role == ROLE_EAR && b.side > 0) mdl.idx_lear_tip = (int)bi;
        if (b.role == ROLE_EAR && b.side < 0) mdl.idx_rear_tip = (int)bi;
        if (b.role == ROLE_TAIL)   mdl.idx_tail_tip = (int)bi;
        if (b.role == ROLE_HAND && b.side > 0) mdl.idx_lhand_tip = (int)bi;
        if (b.role == ROLE_HAND && b.side < 0) mdl.idx_rhand_tip = (int)bi;
        if (b.role == ROLE_END && b.parent >= 0 && b.parent < (int)bi) {
            int pr = mdl.bones[b.parent].role;
            int ps = mdl.bones[b.parent].side;
            if (pr == ROLE_HEAD) mdl.idx_end_head = (int)bi;
            else if (pr == ROLE_EAR && ps > 0) mdl.idx_lear_tip = (int)bi;
            else if (pr == ROLE_EAR && ps < 0) mdl.idx_rear_tip = (int)bi;
            else if (pr == ROLE_TAIL) mdl.idx_tail_tip = (int)bi;
            else if (pr == ROLE_HAND && ps > 0) mdl.idx_lhand_tip = (int)bi;
            else if (pr == ROLE_HAND && ps < 0) mdl.idx_rhand_tip = (int)bi;
        }
    }

    for (uint32_t si = 0; si < nsm; ++si) {
        if (off + 12 > len) return false;
        uint32_t mslot = 0, vcount = 0, icount = 0;
        memcpy(&mslot,  data + off + 0, 4);
        memcpy(&vcount, data + off + 4, 4);
        memcpy(&icount, data + off + 8, 4);
        off += 12;

        size_t vbytes = (size_t)vcount * 52;
        size_t ibytes = (size_t)icount * 2;
        size_t ipadded = (ibytes + 3u) & ~3u;
        if (off + vbytes + ipadded > len) return false;

        SubmeshGL& sm = mdl.submeshes[si];
        sm.mat_slot = mslot;
        sm.index_count = (GLsizei)icount;

        glGenVertexArrays(1, &sm.vao);
        glGenBuffers(1, &sm.vbo);
        glGenBuffers(1, &sm.ibo);

        glBindVertexArray(sm.vao);
        glBindBuffer(GL_ARRAY_BUFFER, sm.vbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)vbytes, data + off, GL_STATIC_DRAW);
        glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, sm.ibo);
        glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)ibytes, data + off + vbytes, GL_STATIC_DRAW);

        // Interleaved 52B: pos(0:3f), norm(12:3f), uv(24:2f), joints(32:4u8), weights(36:4f)
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 52, (void*)0);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 52, (void*)12);
        glEnableVertexAttribArray(2);
        glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 52, (void*)24);
        glEnableVertexAttribArray(3);
        glVertexAttribIPointer(3, 4, GL_UNSIGNED_BYTE, 52, (void*)32);
        glEnableVertexAttribArray(4);
        glVertexAttribPointer(4, 4, GL_FLOAT, GL_FALSE, 52, (void*)36);
        glBindVertexArray(0);

        off += vbytes + ipadded;
    }

    mdl.has_pkma = false;
    for (int ci = 0; ci < NUM_PKMA_CLIPS; ++ci) {
        if (mdl.pkma_clips[ci].trs_data) {
            free(mdl.pkma_clips[ci].trs_data);
            mdl.pkma_clips[ci].trs_data = nullptr;
        }
        mdl.pkma_clips[ci] = {};
    }

    // Optional Trailing Official 3DS PKMA v1 Skeletal Animation & Anchor Chunk!
    if (off + 56 <= len && memcmp(data + off, "PKMA", 4) == 0) {
        uint32_t pkma_ver = 0, nclips = 0;
        int32_t  m_bone = -1, h_bone = -1, f_bone = -1;
        memcpy(&pkma_ver, data + off + 4,  4);
        memcpy(&nclips,   data + off + 8,  4);
        memcpy(&m_bone,   data + off + 12, 4);
        memcpy(&h_bone,   data + off + 16, 4);
        memcpy(&f_bone,   data + off + 20, 4);
        memcpy(&mdl.pkma_mouth_local, data + off + 24, 12);
        memcpy(&mdl.pkma_hit_local,   data + off + 36, 12);
        memcpy(&mdl.pkma_height_m,    data + off + 48, 4);
        memcpy(&mdl.pkma_eye_step_v,  data + off + 52, 4);
        off += 56;

        if (pkma_ver == 1 && nclips > 0 && nclips <= NUM_PKMA_CLIPS) {
            mdl.pkma_mouth_bone = m_bone;
            mdl.pkma_hit_bone   = h_bone;
            mdl.pkma_flame_bone = f_bone;
            bool ok_clips = true;
            for (uint32_t ci = 0; ci < nclips; ++ci) {
                if (off + 12 > len) { ok_clips = false; break; }
                uint32_t nsamp = 0, lp = 0;
                float    cfps = 15.0f;
                memcpy(&nsamp, data + off + 0, 4);
                memcpy(&cfps,  data + off + 4, 4);
                memcpy(&lp,    data + off + 8, 4);
                off += 12;
                size_t trs_bytes = (size_t)nsamp * (size_t)nb * 10u * sizeof(float);
                if (nsamp == 0 || off + trs_bytes > len) { ok_clips = false; break; }
                float* buf = (float*)malloc(trs_bytes);
                if (!buf) { ok_clips = false; break; }
                memcpy(buf, data + off, trs_bytes);
                off += trs_bytes;

                mdl.pkma_clips[ci].valid       = true;
                mdl.pkma_clips[ci].num_samples = (int)nsamp;
                mdl.pkma_clips[ci].fps         = (cfps > 1.0f) ? cfps : 15.0f;
                mdl.pkma_clips[ci].loop        = (lp != 0);
                mdl.pkma_clips[ci].trs_data    = buf;
            }
            mdl.has_pkma = ok_clips;
        }
    }

    mdl.ready = true;
    LOGI("Loaded PKMR slot=%d bones=%d submeshes=%d pkma=%d (head=%d mouth=%d flame=%d height=%.2fm)",
         slot, mdl.num_bones, mdl.num_submeshes, mdl.has_pkma ? 1 : 0,
         mdl.idx_head, mdl.pkma_mouth_bone, mdl.pkma_flame_bone, mdl.pkma_height_m);
    return true;
}

// ============================================================================
// 5. NRSDK Session Lifecycle & 21/23/25/26 Bare-Hand Tracking Engine
// ============================================================================
static pthread_mutex_t g_session_lock = PTHREAD_MUTEX_INITIALIZER;
static volatile bool g_stop_requested = false;
static int g_perc_fail_streak = 0;
static int g_api_cycle_count = 0;
static bool g_api_used_service_params = false;
static jobject g_nr_ctx_global = nullptr;
static uint64_t g_last_frame_ns = 0;

static uint64_t now_monotonic_ns() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ULL + (uint64_t)ts.tv_nsec;
}

static float next_rand01_locked() {
    g_state.rng_seed = g_state.rng_seed * 1664525u + 1013904223u;
    return (float)(g_state.rng_seed & 0xFFFFu) / 65535.0f;
}

static void ensure_defaults_locked() {
    if (g_state.defaults_ready) return;
    mat4_identity(g_state.head_pose.m);
    for (int e = 0; e < 2; ++e) {
        mat4_identity(g_state.eye_from_head[e].m);
        g_state.eye_from_head[e].m[12] = (e == 0) ? -0.0315f : 0.0315f;
        g_state.eye_fov[e].left_tan   = -0.435f;
        g_state.eye_fov[e].right_tan  =  0.435f;
        g_state.eye_fov[e].top_tan    =  0.245f;
        g_state.eye_fov[e].bottom_tan = -0.245f;
    }
    for (int b = 0; b < MAX_BONES; ++b) {
        mat4_identity(&g_state.gpu_bone_mats[b * 16]);
    }
    g_state.spatial_ui_expanded = false;
    g_state.ui_open_blend = 0.0f;
    g_state.defaults_ready = true;
}

static void teardown_glasses_control_unlocked(uint64_t gc_h, bool restore_ec, int saved_lv) {
    if (!g_nr.loaded || gc_h == 0) return;
    if (restore_ec && saved_lv > 0 && g_nr.NRGlassesControlSetElectrochromicLevel) {
        int rc_res = g_nr.NRGlassesControlSetElectrochromicLevel(gc_h, saved_lv);
        LOGI("[Electrochromic] Restored pre-game level=%d on exit (rc=%d)", saved_lv, rc_res);
    }
    if (g_nr.NRGlassesControlStop) g_nr.NRGlassesControlStop(gc_h);
    if (g_nr.NRGlassesControlDestroy) g_nr.NRGlassesControlDestroy(gc_h);
}

static void sync_electrochromic_preference_locked() {
    uint64_t gc_h = g_nr.glasses_ctrl_h;
    if (!g_nr.loaded || gc_h == 0 || !g_nr.NRGlassesControlSetElectrochromicLevel) return;
    bool want_clear = g_state.prefer_no_electrochromic && g_state.glass_in_foreground;
    if (want_clear) {
        int cur_lv = -1;
        if (g_nr.NRGlassesControlGetElectrochromicLevel &&
            g_nr.NRGlassesControlGetElectrochromicLevel(gc_h, &cur_lv) == 0 && cur_lv > 0) {
            g_nr.saved_ec_level = cur_lv;
        }
        int rc_ec = g_nr.NRGlassesControlSetElectrochromicLevel(gc_h, 0);
        g_nr.ec_overridden = true;
        LOGI("[Electrochromic] Applied level=0 full-transparent in PikachuXR (saved=%d, rc=%d)", g_nr.saved_ec_level, rc_ec);
    } else if (g_nr.ec_overridden) {
        int restore_lv = (g_nr.saved_ec_level > 0) ? g_nr.saved_ec_level : (!g_state.prefer_no_electrochromic ? 1 : 0);
        if (restore_lv > 0) {
            int rc_ec = g_nr.NRGlassesControlSetElectrochromicLevel(gc_h, restore_lv);
            LOGI("[Electrochromic] Restored level=%d (rc=%d)", restore_lv, rc_ec);
        }
        g_nr.ec_overridden = false;
    }
}

static void teardown_handles_unlocked(
        uint64_t api_h, bool session_started,
        uint64_t hmd_h, uint64_t perc_group_h,
        uint64_t perc_h, bool perc_started,
        uint64_t cfg_h, bool ht_enabled,
        uint64_t head_h) {
    if (!g_nr.loaded) return;
    if (perc_h != 0) {
        if (ht_enabled && cfg_h != 0 && g_nr.NRConfigSetHandTrackingEnabled) {
            g_nr.NRConfigSetHandTrackingEnabled(perc_h, cfg_h, false);
        }
        if (g_nr.NRHandTrackingStop) g_nr.NRHandTrackingStop(perc_h);
        if (cfg_h != 0 && g_nr.NRConfigDestroy) g_nr.NRConfigDestroy(perc_h, cfg_h);
        if (head_h != 0 && g_nr.NRHeadTrackingDestroy) g_nr.NRHeadTrackingDestroy(perc_h, head_h);
        if (perc_started && g_nr.NRPerceptionStop) g_nr.NRPerceptionStop(perc_h);
        if (g_nr.NRPerceptionDestroy) g_nr.NRPerceptionDestroy(perc_h);
    }
    if (perc_group_h != 0 && g_nr.NRPerceptionGroupDestroy) {
        g_nr.NRPerceptionGroupDestroy(perc_group_h);
    }
    if (hmd_h != 0) {
        if (g_nr.NRHMDStop) g_nr.NRHMDStop(hmd_h);
        if (g_nr.NRHMDDestroy) g_nr.NRHMDDestroy(hmd_h);
    }
    if (api_h != 0) {
        if (g_nr.NRGlassDisconnect) g_nr.NRGlassDisconnect(api_h);
        if (session_started && g_nr.NRAPIStop) g_nr.NRAPIStop(api_h);
        if (g_nr.NRAPIDestroy) g_nr.NRAPIDestroy(api_h);
    }
}

static bool query_hmd_optics_unlocked(JNIEnv* env, uint64_t hmd_h,
                                      NRFov4f local_fov[2], bool have_fov[2],
                                      NRMat4f local_eye[2], bool have_eye[2]) {
    if (hmd_h == 0) return false;
    bool ok = false;
    for (int e = 0; e < 2; ++e) {
        NRFov4f fov = local_fov[e];
        if (g_nr.NRHMDGetComponentFov && g_nr.NRHMDGetComponentFov(hmd_h, e, &fov) == 0) {
            if (fabsf(fov.left_tan) > 0.05f && fabsf(fov.right_tan) > 0.05f) {
                local_fov[e] = fov;
                have_fov[e] = true;
                ok = true;
            }
        }
        clear_jni_exc(env);
        NRMat4f eye_mat;
        mat4_identity(eye_mat.m);
        if (g_nr.NRHMDGetComponentPoseFromHead && g_nr.NRHMDGetComponentPoseFromHead(hmd_h, e, &eye_mat) == 0) {
            if (fabsf(eye_mat.m[12]) > 0.005f) {
                local_eye[e] = eye_mat;
                have_eye[e] = true;
            }
        }
        clear_jni_exc(env);
    }
    return ok;
}

static bool  g_has_prev_head_rot = false;
static float g_prev_head_rot[9]  = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
static int   g_perc_6dof_wait_attempts = 0;

// Zero-ADB Diagnostic Snapshot State
static char     g_diag_gl_renderer[128] = "uninitialized";
static char     g_diag_gl_vendor[128]   = "uninitialized";
static char     g_diag_gl_version[128]  = "uninitialized";
static int      g_diag_max_tex_size     = 0;
static int      g_diag_vp_w             = 0;
static int      g_diag_vp_h             = 0;
static uint64_t g_diag_rendered_frames  = 0;
static float    g_diag_smooth_fps       = 72.0f;
static int      g_diag_last_api_rc      = 0;
static int      g_diag_last_perc_rc     = 0;
static int      g_diag_active_pid       = -1;
static bool     g_diag_perc_is_6dof     = false;
static bool     g_diag_has_6dof_cand    = false;
static char     g_diag_perc_group[1024] = {0};

static bool try_start_nrsdk_session_sync(JNIEnv* env, jobject activity_or_ctx) {
    pthread_mutex_lock(&g_session_lock);
    if (g_stop_requested) {
        pthread_mutex_unlock(&g_session_lock);
        return false;
    }
    if (g_nr.session_active && g_nr.perception_active) {
        bool same_ctx = (g_nr_ctx_global != nullptr && activity_or_ctx != nullptr)
                        ? (env->IsSameObject(g_nr_ctx_global, activity_or_ctx) == JNI_TRUE)
                        : true;
        bool has_live_6dof = false;
        pthread_mutex_lock(&g_state.lock);
        has_live_6dof = g_state.has_6dof_pose;
        pthread_mutex_unlock(&g_state.lock);
        if (same_ctx || has_live_6dof) {
            pthread_mutex_unlock(&g_session_lock);
            return true;
        }
        // New PikaGlassActivity arrived while previous context had zero live 6DoF poses: rebind cleanly!
        LOGI("Rebinding NRSDK session to newly active GlassActivity context");
        teardown_glasses_control_unlocked(g_nr.glasses_ctrl_h, g_nr.ec_overridden, g_nr.saved_ec_level);
        teardown_handles_unlocked(g_nr.api_h, g_nr.session_active, g_nr.hmd_h, g_nr.perc_group_h,
                                  g_nr.perc_h, g_nr.perception_active, g_nr.cfg_h, g_nr.hand_tracking_enabled, g_nr.head_h);
        clear_jni_exc(env);
        if (g_nr_ctx_global) {
            env->DeleteGlobalRef(g_nr_ctx_global);
            g_nr_ctx_global = nullptr;
        }
        pthread_mutex_lock(&g_state.lock);
        g_nr.api_h = g_nr.hmd_h = g_nr.glasses_ctrl_h = g_nr.perc_group_h = g_nr.perc_h = g_nr.cfg_h = g_nr.head_h = 0;
        g_nr.saved_ec_level = -1;
        g_nr.ec_overridden = false;
        g_nr.hmd_calibrated = g_nr.hand_tracking_enabled = g_nr.plane_finding_enabled = false;
        g_nr.perception_active = g_nr.session_active = false;
        g_has_prev_head_rot = false;
        pthread_mutex_unlock(&g_state.lock);
    }

    if (!load_nrsdk_loader()) {
        pthread_mutex_lock(&g_state.lock);
        snprintf(g_state.status_line, sizeof(g_state.status_line),
                 "手机触控 + 3DoF 模式 (未检测到 Nebula 空间服务)");
        pthread_mutex_unlock(&g_state.lock);
        pthread_mutex_unlock(&g_session_lock);
        return false;
    }

    char service_params[512] = {0};
    NRFov4f local_fov[2];
    NRMat4f local_eye_mat[2];
    bool have_fov[2] = {false, false};
    bool have_eye_mat[2] = {false, false};

    pthread_mutex_lock(&g_state.lock);
    ensure_defaults_locked();
    snprintf(service_params, sizeof(service_params), "%s", g_state.service_params);
    local_fov[0] = g_state.eye_fov[0];
    local_fov[1] = g_state.eye_fov[1];
    local_eye_mat[0] = g_state.eye_from_head[0];
    local_eye_mat[1] = g_state.eye_from_head[1];
    pthread_mutex_unlock(&g_state.lock);

    uint64_t api_h = g_nr.api_h;
    uint64_t hmd_h = g_nr.hmd_h;
    uint64_t perc_group_h = g_nr.perc_group_h;
    bool hmd_cal = g_nr.hmd_calibrated;

    if (!g_nr.session_active || api_h == 0) {
        if (g_nr_ctx_global) {
            env->DeleteGlobalRef(g_nr_ctx_global);
            g_nr_ctx_global = nullptr;
        }
        g_nr_ctx_global = env->NewGlobalRef(activity_or_ctx);
        jobject ctx_arg = g_nr_ctx_global ? g_nr_ctx_global : activity_or_ctx;

        int rc = g_nr.NRAPICreate(ctx_arg, &api_h);
        g_diag_last_api_rc = rc;
        clear_jni_exc(env);
        install_nebula_dlopen_hooks();
        if (!g_nr.NRHandTrackingStop) {
            g_nr.NRHandTrackingStop = reinterpret_cast<PFN_NRHandTrackingStop>(dlsym(RTLD_DEFAULT, "NRHandTrackingStop"));
        }
        if (!g_nr.NRGlassDisconnect) {
            g_nr.NRGlassDisconnect = reinterpret_cast<PFN_NRGlassDisconnect>(dlsym(RTLD_DEFAULT, "NRGlassDisconnect"));
        }
        (void)::dlerror();

        if (rc != 0 || api_h == 0 || g_stop_requested) {
            if (api_h != 0 && g_nr.NRAPIDestroy) g_nr.NRAPIDestroy(api_h);
            clear_jni_exc(env);
            if (g_nr_ctx_global) {
                env->DeleteGlobalRef(g_nr_ctx_global);
                g_nr_ctx_global = nullptr;
            }
            pthread_mutex_lock(&g_state.lock);
            snprintf(g_state.status_line, sizeof(g_state.status_line),
                     "正在连接 XREAL 空间服务 (NRAPICreate rc=%d)...", rc);
            pthread_mutex_unlock(&g_state.lock);
            pthread_mutex_unlock(&g_session_lock);
            return false;
        }

        if (service_params[0] != '\0' && g_nr.NRAPIInitSetChannelIdentifier) {
            g_nr.NRAPIInitSetChannelIdentifier(api_h, service_params);
            clear_jni_exc(env);
            g_api_used_service_params = true;
        } else {
            g_api_used_service_params = false;
        }

        rc = g_nr.NRAPIStart(api_h);
        clear_jni_exc(env);
        if (rc != 0 || g_stop_requested) {
            teardown_handles_unlocked(api_h, rc == 0, 0, 0, 0, false, 0, false, 0);
            clear_jni_exc(env);
            g_api_used_service_params = false;
            if (g_nr_ctx_global) {
                env->DeleteGlobalRef(g_nr_ctx_global);
                g_nr_ctx_global = nullptr;
            }
            pthread_mutex_lock(&g_state.lock);
            snprintf(g_state.status_line, sizeof(g_state.status_line),
                     "正在启动 XREAL 空间会话 (NRAPIStart rc=%d)...", rc);
            pthread_mutex_unlock(&g_state.lock);
            pthread_mutex_unlock(&g_session_lock);
            return false;
        }

        if (g_nr.NRHMDCreate && g_nr.NRHMDStart) {
            if (g_nr.NRHMDCreate(&hmd_h) == 0 && hmd_h != 0) {
                g_nr.NRHMDStart(hmd_h);
                clear_jni_exc(env);
                if (query_hmd_optics_unlocked(env, hmd_h, local_fov, have_fov, local_eye_mat, have_eye_mat)) {
                    hmd_cal = true;
                }
            }
        }
    }

    int sixdof_tier1[16] = {0}, sixdof_tier2[16] = {0}, sixdof_pids[16] = {0}, fallback_pids[16] = {0};
    int tier1_cnt = 0, tier2_cnt = 0, sixdof_count = 0, fallback_count = 0;
    int pcount = 0;
    char group_info[1024] = {0};
    size_t gpos = 0;

    if (g_nr.NRPerceptionGroupCreate) {
        if (perc_group_h == 0) {
            g_nr.NRPerceptionGroupCreate(&perc_group_h);
            clear_jni_exc(env);
        }
        if (perc_group_h != 0) {
            g_nr.NRPerceptionGroupGetCount(perc_group_h, &pcount);
            for (int i = 0; i < pcount && i < 32; ++i) {
                const char* desc = nullptr;
                uint32_t dlen = 0;
                uint64_t features = 0;
                int pid = 0;
                bool type0_6dof = g_nr.NRPerceptionGroupCheckPerceptionType
                                      ? g_nr.NRPerceptionGroupCheckPerceptionType(perc_group_h, i, 0)
                                      : false;
                bool type1_3dof = g_nr.NRPerceptionGroupCheckPerceptionType
                                      ? g_nr.NRPerceptionGroupCheckPerceptionType(perc_group_h, i, 1)
                                      : false;
                if (g_nr.NRPerceptionGroupGetDescription) {
                    g_nr.NRPerceptionGroupGetDescription(perc_group_h, i, &desc, &dlen);
                }
                if (g_nr.NRPerceptionGroupGetSupportedFeatures) {
                    g_nr.NRPerceptionGroupGetSupportedFeatures(perc_group_h, i, &features);
                }
                g_nr.NRPerceptionGroupGetPerceptionId(perc_group_h, i, &pid);

                // Strictly exclude Bluetooth/USB controller IMU, calibration, and 0DoF stubs!
                bool desc_excluded = (desc && (strstr(desc, "controller") || strstr(desc, "motion")
                                               || strstr(desc, "nio_") || strstr(desc, "NIO")
                                               || strstr(desc, "bmw_") || strstr(desc, "calibration")
                                               || strstr(desc, "ext_") || strstr(desc, "0dof") || strstr(desc, "0DoF")));
                bool desc_3dof = (desc && (strstr(desc, "3dof") || strstr(desc, "3DoF") || strstr(desc, "3DOF") || strstr(desc, "_eis")));
                bool desc_6dof = (desc && (strstr(desc, "6dof") || strstr(desc, "6DoF") || strstr(desc, "6DOF")
                                           || strstr(desc, "slam") || strstr(desc, "SLAM") || strstr(desc, "dual_agent")));
                bool is_true_6dof  = !desc_excluded && !desc_3dof && (type0_6dof || desc_6dof);
                bool is_valid_3dof = !desc_excluded && !is_true_6dof && (type1_3dof || desc_3dof || features != 0);

                if (gpos + 36 < sizeof(group_info)) {
                    int n = snprintf(group_info + gpos, sizeof(group_info) - gpos,
                                     "%s[%d:pid=%d,6d=%d,f=0x%llx,%s]",
                                     (gpos > 0 ? " " : ""), i, pid, is_true_6dof ? 1 : 0,
                                     (unsigned long long)features, (desc && desc[0]) ? desc : "null");
                    if (n > 0) gpos += (size_t)n;
                }
                if (pid <= 0) continue;
                if (is_true_6dof) {
                    if (type0_6dof && features != 0) {
                        if (tier1_cnt < 16) sixdof_tier1[tier1_cnt++] = pid;
                    } else {
                        if (tier2_cnt < 16) sixdof_tier2[tier2_cnt++] = pid;
                    }
                } else if (is_valid_3dof) {
                    if (fallback_count < 16) fallback_pids[fallback_count++] = pid;
                }
            }
        }
    }
    for (int i = 0; i < tier1_cnt && sixdof_count < 16; ++i) sixdof_pids[sixdof_count++] = sixdof_tier1[i];
    for (int i = 0; i < tier2_cnt && sixdof_count < 16; ++i) sixdof_pids[sixdof_count++] = sixdof_tier2[i];
    if (sixdof_count == 0 && fallback_count == 0 && pcount == 0) {
        sixdof_pids[sixdof_count++] = 1;
        fallback_pids[fallback_count++] = 2;
    }

    uint64_t perc_h = 0;
    bool perc_active = false;
    bool perc_is_6dof = false;
    int active_pid = -1;
    int last_perc_rc = 0;

    // 1. Always try true 6DoF VI-SLAM candidates first!
    for (int ci = 0; ci < sixdof_count && !g_stop_requested; ++ci) {
        int pid = sixdof_pids[ci];
        uint64_t ph = 0;
        int rc_create = g_nr.NRPerceptionCreate(pid, &ph);
        clear_jni_exc(env);
        if (rc_create == 0 && ph != 0) {
            int rc_pstart = g_nr.NRPerceptionStart(ph);
            last_perc_rc = rc_pstart;
            clear_jni_exc(env);
            if (rc_pstart == 0) {
                perc_h = ph;
                perc_active = true;
                perc_is_6dof = true;
                active_pid = pid;
                g_perc_6dof_wait_attempts = 0;
                break;
            } else if (g_nr.NRPerceptionDestroy) {
                g_nr.NRPerceptionDestroy(ph);
                clear_jni_exc(env);
            }
        } else {
            last_perc_rc = rc_create;
        }
    }

    // 2. Do NOT prematurely trap session in 3DoF during first ~6.0s (12 attempts) while Nebula releases SLAM cameras!
    if (!perc_active) {
        if (sixdof_count > 0 && g_perc_6dof_wait_attempts < 12) {
            g_perc_6dof_wait_attempts++;
        } else {
            for (int ci = 0; ci < fallback_count && !g_stop_requested; ++ci) {
                int pid = fallback_pids[ci];
                uint64_t ph = 0;
                int rc_create = g_nr.NRPerceptionCreate(pid, &ph);
                clear_jni_exc(env);
                if (rc_create == 0 && ph != 0) {
                    int rc_pstart = g_nr.NRPerceptionStart(ph);
                    last_perc_rc = rc_pstart;
                    clear_jni_exc(env);
                    if (rc_pstart == 0) {
                        perc_h = ph;
                        perc_active = true;
                        perc_is_6dof = false;
                        active_pid = pid;
                        break;
                    } else if (g_nr.NRPerceptionDestroy) {
                        g_nr.NRPerceptionDestroy(ph);
                        clear_jni_exc(env);
                    }
                } else {
                    last_perc_rc = rc_create;
                }
            }
        }
    }

    g_diag_last_perc_rc  = last_perc_rc;
    g_diag_active_pid    = active_pid;
    g_diag_perc_is_6dof  = perc_is_6dof;
    g_diag_has_6dof_cand = (sixdof_count > 0);
    if (group_info[0] != '\0') {
        snprintf(g_diag_perc_group, sizeof(g_diag_perc_group), "%s", group_info);
    }

    uint64_t head_h = 0;
    uint64_t cfg_h = 0;
    bool ht_enabled = false;
    bool pf_enabled = false;
    if (perc_active && perc_h != 0 && !g_stop_requested) {
        if (!hmd_cal && hmd_h != 0) {
            if (query_hmd_optics_unlocked(env, hmd_h, local_fov, have_fov, local_eye_mat, have_eye_mat)) {
                hmd_cal = true;
            }
        }
        if (g_nr.NRHeadTrackingCreate) {
            g_nr.NRHeadTrackingCreate(perc_h, &head_h);
            clear_jni_exc(env);
        }
        bool want_hand_cv = false;
        pthread_mutex_lock(&g_state.lock);
        want_hand_cv = g_state.bare_hand_cv_enabled;
        pthread_mutex_unlock(&g_state.lock);

        if (g_nr.NRConfigCreate) {
            if (g_nr.NRConfigCreate(perc_h, &cfg_h) == 0 && cfg_h != 0 && g_nr.NRConfigSetHandTrackingEnabled) {
                int rc_ht = g_nr.NRConfigSetHandTrackingEnabled(perc_h, cfg_h, want_hand_cv);
                clear_jni_exc(env);
                ht_enabled = want_hand_cv;
                LOGI("NRConfigSetHandTrackingEnabled(%d) rc=%d", (int)want_hand_cv, rc_ht);
            }
        }
    }

    if (g_stop_requested) {
        teardown_handles_unlocked(api_h, true, hmd_h, perc_group_h, perc_h, perc_active, cfg_h, ht_enabled, head_h);
        clear_jni_exc(env);
        pthread_mutex_unlock(&g_session_lock);
        return false;
    }

    if (!perc_active) {
        if (perc_group_h != 0 && g_nr.NRPerceptionGroupDestroy) {
            g_nr.NRPerceptionGroupDestroy(perc_group_h);
            clear_jni_exc(env);
            perc_group_h = 0;
        }
        g_perc_fail_streak++;
        if (g_perc_fail_streak >= 3 && g_api_cycle_count < 1 && g_api_used_service_params) {
            g_perc_fail_streak = 0;
            g_api_cycle_count++;
            g_api_used_service_params = false;
            teardown_handles_unlocked(api_h, true, hmd_h, 0, 0, false, 0, false, 0);
            clear_jni_exc(env);
            if (g_nr_ctx_global) {
                env->DeleteGlobalRef(g_nr_ctx_global);
                g_nr_ctx_global = nullptr;
            }
            pthread_mutex_lock(&g_state.lock);
            g_state.service_params[0] = '\0';
            g_nr.api_h = g_nr.hmd_h = g_nr.perc_group_h = g_nr.perc_h = g_nr.cfg_h = g_nr.head_h = 0;
            g_nr.hmd_calibrated = g_nr.hand_tracking_enabled = g_nr.perception_active = g_nr.session_active = false;
            pthread_mutex_unlock(&g_state.lock);
            pthread_mutex_unlock(&g_session_lock);
            return false;
        }
    } else {
        g_perc_fail_streak = 0;
    }

    uint64_t gc_h = g_nr.glasses_ctrl_h;
    if (perc_active && gc_h == 0 && !g_stop_requested &&
        g_nr.NRGlassesControlCreate && g_nr.NRGlassesControlStart) {
        uint64_t tmp_gc = 0;
        if (g_nr.NRGlassesControlCreate(&tmp_gc) == 0 && tmp_gc != 0) {
            clear_jni_exc(env);
            if (g_nr.NRGlassesControlStart(tmp_gc) == 0) {
                clear_jni_exc(env);
                gc_h = tmp_gc;
            } else if (g_nr.NRGlassesControlDestroy) {
                g_nr.NRGlassesControlDestroy(tmp_gc);
                clear_jni_exc(env);
            }
        }
    }

    pthread_mutex_lock(&g_state.lock);
    for (int e = 0; e < 2; ++e) {
        if (have_fov[e]) g_state.eye_fov[e] = local_fov[e];
        if (have_eye_mat[e]) g_state.eye_from_head[e] = local_eye_mat[e];
    }
    g_nr.api_h = api_h;
    g_nr.hmd_h = hmd_h;
    g_nr.glasses_ctrl_h = gc_h;
    g_nr.perc_group_h = perc_group_h;
    g_nr.perc_h = perc_h;
    g_nr.cfg_h = cfg_h;
    g_nr.head_h = head_h;
    g_nr.hmd_calibrated = hmd_cal;
    g_nr.hand_tracking_enabled = ht_enabled;
    g_nr.plane_finding_enabled = pf_enabled;
    g_nr.perception_active = perc_active;
    g_nr.session_active = (api_h != 0);
    if (perc_active) {
        g_state.glass_in_foreground = true;
        g_state.ec_guard_timer = 0.0f;
        g_state.ec_guard_stage = 0;
        sync_electrochromic_preference_locked();
        snprintf(g_state.status_line, sizeof(g_state.status_line),
                 "6DoF+裸手+平面识别在线(ID=%d) | 皮卡丘空间伙伴就绪", active_pid);
    } else {
        snprintf(g_state.status_line, sizeof(g_state.status_line),
                 "双目 3D SBS 已激活 | 正在唤醒眼镜双目手势相机...");
    }
    pthread_mutex_unlock(&g_state.lock);

    pthread_mutex_unlock(&g_session_lock);
    return perc_active;
}

static void stop_nrsdk_session(JNIEnv* env) {
    g_stop_requested = true;
    pthread_mutex_lock(&g_session_lock);

    pthread_mutex_lock(&g_state.lock);
    uint64_t api_h = g_nr.api_h;
    bool session_started = g_nr.session_active;
    uint64_t hmd_h = g_nr.hmd_h;
    uint64_t gc_h = g_nr.glasses_ctrl_h;
    bool restore_ec = g_nr.ec_overridden;
    int saved_ec = g_nr.saved_ec_level;
    uint64_t perc_group_h = g_nr.perc_group_h;
    uint64_t perc_h = g_nr.perc_h;
    bool perc_started = g_nr.perception_active;
    uint64_t cfg_h = g_nr.cfg_h;
    bool ht_enabled = g_nr.hand_tracking_enabled;
    uint64_t head_h = g_nr.head_h;

    g_nr.api_h = g_nr.hmd_h = g_nr.glasses_ctrl_h = g_nr.perc_group_h = g_nr.perc_h = g_nr.cfg_h = g_nr.head_h = 0;
    g_nr.saved_ec_level = -1;
    g_nr.ec_overridden = false;
    g_nr.hmd_calibrated = g_nr.session_active = g_nr.perception_active = g_nr.hand_tracking_enabled = false;
    g_nr.plane_finding_enabled = false;
    g_has_prev_head_rot = false;
    g_state.has_6dof_pose = false;
    g_state.anchored_6dof = false;
    g_state.has_valid_head_pos = false;
    g_state.spatial_auto_started = false;
    g_state.spatial_ui_expanded = false;
    g_state.ui_open_blend = 0.0f;
    pthread_mutex_unlock(&g_state.lock);

    if (g_nr.loaded && gc_h != 0) {
        teardown_glasses_control_unlocked(gc_h, restore_ec, saved_ec);
    }
    if (g_nr.loaded && (api_h != 0 || perc_h != 0 || hmd_h != 0 || perc_group_h != 0)) {
        teardown_handles_unlocked(api_h, session_started, hmd_h, perc_group_h, perc_h, perc_started, cfg_h, ht_enabled, head_h);
    }
    g_api_used_service_params = false;
    if (env) {
        clear_jni_exc(env);
        if (g_nr_ctx_global) {
            env->DeleteGlobalRef(g_nr_ctx_global);
            g_nr_ctx_global = nullptr;
        }
    }
    pthread_mutex_unlock(&g_session_lock);
}

static void reset_single_hand_tracking_locked(HandData& hd) {
    hd.tracked = false;
    hd.prev_tracked = false;
    hd.lost_grace_tmr = 0.0f;
    hd.ui_poke_armed = true;
    hd.is_cmd_pointing = false;
    hd.point_cmd_hold = 0.0f;
    hd.point_cmd_armed = false;
    hd.point_cmd_arm_rem = 0.0f;
    hd.circle_pt_count = 0;
    hd.pinching = false;
    hd.just_pinched = false;
    hd.just_released = false;
    hd.mid_pinching = false;
    hd.just_mid_pinched = false;
    hd.ray_valid = false;
    hd.ray_hover_btn = -1;
    hd.ray_hover_toggle = false;
    hd.ray_hover_char = false;
    hd.in_rest_zone = false;
    hd.rest_fade = 0.0f;
    hd.pose = GEST_NONE;
    hd.fist_hold = 0.0f;
    hd.open_palm_hold = 0.0f;
    hd.victory_hold = 0.0f;
    hd.thumbs_up_hold = 0.0f;
    hd.fist_rearm_needed = false;
    hd.trail_count = 0;
}

// Validates NRHeadPoseGetPose 4x4 matrix, orthonormalizes SO(3) rotation so view matrix NEVER collapses
// when looking straight down at close/featureless floors, and seamlessly rebases world anchors if VIO
// snaps or resets head translation (>0.45m in 1 frame) on downward tracking recovery!
static bool sanitize_and_accept_head_pose_locked(const NRMat4f& raw_in) {
    for (int k = 0; k < 16; ++k) {
        if (!isfinite(raw_in.m[k])) return false;
    }
    if (fabsf(raw_in.m[12]) > 60.0f || fabsf(raw_in.m[13]) > 60.0f || fabsf(raw_in.m[14]) > 60.0f) {
        return false;
    }

    NRMat4f mat = raw_in;
    if (g_state.z_sign < 0) {
        mat.m[2] = -mat.m[2]; mat.m[6] = -mat.m[6];
        mat.m[8] = -mat.m[8]; mat.m[9] = -mat.m[9];
        mat.m[14] = -mat.m[14];
    }

    Vec3 c0 = {mat.m[0], mat.m[1], mat.m[2]};
    Vec3 c1 = {mat.m[4], mat.m[5], mat.m[6]};
    Vec3 c2 = {mat.m[8], mat.m[9], mat.m[10]};
    float l0 = v3_len(c0), l1 = v3_len(c1), l2 = v3_len(c2);
    if (l0 < 0.70f || l0 > 1.30f || l1 < 0.70f || l1 > 1.30f || l2 < 0.70f || l2 > 1.30f) {
        return false; // Reject zeroed/degenerate VIO pose when looking down at blank surfaces!
    }

    // Gram-Schmidt SO(3) orthonormalization (guarantees exact rigid inverse in render_viewport_scene!)
    Vec3 r = v3_scale(c0, 1.0f / l0);
    Vec3 u_orth = v3_sub(c1, v3_scale(r, v3_dot(c1, r)));
    float ul = v3_len(u_orth);
    if (ul < 0.50f) return false;
    Vec3 u = v3_scale(u_orth, 1.0f / ul);
    Vec3 b = v3_cross(r, u);
    if (v3_len(b) < 0.50f) return false;
    b = v3_norm(b);

    mat.m[0] = r.x; mat.m[4] = u.x; mat.m[8]  = b.x;
    mat.m[1] = r.y; mat.m[5] = u.y; mat.m[9]  = b.y;
    mat.m[2] = r.z; mat.m[6] = u.z; mat.m[10] = b.z;
    mat.m[3] = 0.0f; mat.m[7] = 0.0f; mat.m[11] = 0.0f; mat.m[15] = 1.0f;

    // Reject frozen exact-Identity or dead unchanging matrix before locking 6DoF!
    if (!g_state.has_6dof_pose) {
        float off_identity = fabsf(mat.m[0] - 1.0f) + fabsf(mat.m[5] - 1.0f) + fabsf(mat.m[10] - 1.0f) +
                             fabsf(mat.m[1]) + fabsf(mat.m[2]) + fabsf(mat.m[4]) + fabsf(mat.m[6]) +
                             fabsf(mat.m[8]) + fabsf(mat.m[9]) + fabsf(mat.m[12]) + fabsf(mat.m[13]) + fabsf(mat.m[14]);
        if (off_identity < 1e-4f) {
            return false;
        }
        const float cur_rot[9] = {
            mat.m[0], mat.m[1], mat.m[2],
            mat.m[4], mat.m[5], mat.m[6],
            mat.m[8], mat.m[9], mat.m[10]
        };
        float rot_delta = 0.0f;
        if (g_has_prev_head_rot) {
            for (int ri = 0; ri < 9; ++ri) rot_delta += fabsf(cur_rot[ri] - g_prev_head_rot[ri]);
        }
        for (int ri = 0; ri < 9; ++ri) g_prev_head_rot[ri] = cur_rot[ri];
        bool had_prev = g_has_prev_head_rot;
        g_has_prev_head_rot = true;
        if (!had_prev || rot_delta < 1e-6f) {
            return false;
        }
    }

    Vec3 new_pos = {mat.m[12], mat.m[13], mat.m[14]};
    if (g_state.has_valid_head_pos) {
        Vec3 delta = v3_sub(new_pos, g_state.last_valid_head_pos);
        float jump_d = v3_len(delta);
        if (jump_d > 0.45f) {
            // VIO relocalized or snapped back to (0,0,0) during downward pitch -> rebase world so Pikachu stays rock-solid!
            g_state.char_pos         = v3_add(g_state.char_pos, delta);
            g_state.walk_target      = v3_add(g_state.walk_target, delta);
            g_state.jump_start_pos   = v3_add(g_state.jump_start_pos, delta);
            g_state.jump_end_pos     = v3_add(g_state.jump_end_pos, delta);
            g_state.ball_drop_start  = v3_add(g_state.ball_drop_start, delta);
            g_state.ball_drop_target = v3_add(g_state.ball_drop_target, delta);
            g_state.pokeball_pos     = v3_add(g_state.pokeball_pos, delta);
            g_state.hud_center       = v3_add(g_state.hud_center, delta);
            g_state.floor_y         += delta.y;
            g_state.fetch_ground_y  += delta.y;
            for (int i = 0; i < MAX_PLATFORMS; ++i) {
                if (g_state.platforms[i].active) {
                    g_state.platforms[i].center = v3_add(g_state.platforms[i].center, delta);
                }
            }
            if (g_state.battle_active) {
                g_state.battle_ground_y    += delta.y;
                g_state.battle_pika_home    = v3_add(g_state.battle_pika_home, delta);
                g_state.battle_enemy_home   = v3_add(g_state.battle_enemy_home, delta);
                g_state.battle_ui_center    = v3_add(g_state.battle_ui_center, delta);
                g_state.combatants[0].home_pos = v3_add(g_state.combatants[0].home_pos, delta);
                g_state.combatants[0].pos      = v3_add(g_state.combatants[0].pos, delta);
                g_state.combatants[1].home_pos = v3_add(g_state.combatants[1].home_pos, delta);
                g_state.combatants[1].pos      = v3_add(g_state.combatants[1].pos, delta);
            }
            g_state.spring_init = false;
            LOGW("[HeadPoseGuard] Rebased VIO translation jump %.2fm seamlessly", jump_d);
        }
    }

    g_state.head_pose = mat;
    g_state.last_valid_head_pos = new_pos;
    g_state.has_valid_head_pos = true;
    g_state.has_6dof_pose = true;
    g_state.head_pose_frames++;
    if (!g_state.anchored_6dof) {
        g_state.anchored_6dof = true;
        g_state.needs_reanchor = true;
    }
    return true;
}

static void poll_nrsdk_tracking_locked(float dt) {
    if (!g_nr.perception_active || g_nr.perc_h == 0) {
        if (!g_state.ext_glasses_connected && !g_state.has_6dof_pose && g_state.has_sensor_quat) {
            quat_to_mat4(g_state.head_pose.m, g_state.sensor_quat);
        }
        return;
    }

    if (g_state.ec_sync_requested) {
        g_state.ec_sync_requested = false;
        sync_electrochromic_preference_locked();
    } else if (g_nr.glasses_ctrl_h != 0 && g_state.prefer_no_electrochromic &&
               g_state.glass_in_foreground && g_state.ec_guard_stage < 3) {
        g_state.ec_guard_timer += dt;
        const float kGuardMarks[3] = {0.55f, 1.25f, 2.20f};
        if (g_state.ec_guard_timer >= kGuardMarks[g_state.ec_guard_stage]) {
            g_state.ec_guard_stage++;
            int cur_lv = -1;
            if (g_nr.NRGlassesControlGetElectrochromicLevel &&
                g_nr.NRGlassesControlGetElectrochromicLevel(g_nr.glasses_ctrl_h, &cur_lv) == 0 && cur_lv > 0) {
                g_nr.saved_ec_level = cur_lv;
                if (g_nr.NRGlassesControlSetElectrochromicLevel) {
                    g_nr.NRGlassesControlSetElectrochromicLevel(g_nr.glasses_ctrl_h, 0);
                }
                g_nr.ec_overridden = true;
                LOGI("[ElectrochromicGuard] Caught delayed auto-dim (lv=%d) -> restored level=0", cur_lv);
            }
        }
    }

    uint64_t hmd_time = 0;
    if (g_nr.NRPerceptionGetHMDTimeNanos) {
        g_nr.NRPerceptionGetHMDTimeNanos(g_nr.perc_h, &hmd_time);
    }

    // Iron Law 5: +14ms predictive 6DoF head pose (with NaN/degenerate/jump protection!)
    if (g_nr.head_h != 0 && g_nr.NRHeadTrackingAcquireHeadPose && g_nr.NRHeadPoseGetPose) {
        uint64_t hp = 0;
        uint64_t query_time = (hmd_time > 0) ? (hmd_time + 14000000ULL) : 0ULL;
        int rc = g_nr.NRHeadTrackingAcquireHeadPose(g_nr.perc_h, g_nr.head_h, query_time, &hp);
        if (rc != 0 || hp == 0) {
            rc = g_nr.NRHeadTrackingAcquireHeadPose(g_nr.perc_h, g_nr.head_h, hmd_time, &hp);
        }
        if (rc == 0 && hp != 0) {
            NRMat4f mat;
            mat4_identity(mat.m);
            if (g_nr.NRHeadPoseGetPose(g_nr.perc_h, hp, &mat) == 0) {
                sanitize_and_accept_head_pose_locked(mat);
            }
            g_nr.NRHeadPoseDestroy(g_nr.perc_h, hp);
        }
    }

    // Bare-Hand CV Switch (1:1 aligned with TokyoSkyWarXR: sleeps at boot, wakes cleanly on single-edge toggle!)
    if (g_nr.cfg_h == 0 && g_nr.NRConfigCreate) {
        g_nr.NRConfigCreate(g_nr.perc_h, &g_nr.cfg_h);
    }
    if (g_nr.cfg_h != 0 && g_nr.NRConfigSetHandTrackingEnabled &&
        (g_nr.hand_tracking_enabled != g_state.bare_hand_cv_enabled || g_state.hand_cv_rearm_requested)) {
        g_state.hand_cv_rearm_requested = false;
        int rc_ht = g_nr.NRConfigSetHandTrackingEnabled(g_nr.perc_h, g_nr.cfg_h, g_state.bare_hand_cv_enabled);
        g_nr.hand_tracking_enabled = g_state.bare_hand_cv_enabled;
        if (!g_state.bare_hand_cv_enabled) {
            reset_single_hand_tracking_locked(g_state.hands[0]);
            reset_single_hand_tracking_locked(g_state.hands[1]);
        }
        LOGI("[HandSwitch] NRConfigSetHandTrackingEnabled(%d) rc=%d", (int)g_state.bare_hand_cv_enabled, rc_ht);
    }

    // Poll 21/23/25/26 Bare-Hand Tracking with automatic layout alignment (active when Gesture Switch is ON!)
    if (g_state.bare_hand_cv_enabled && g_nr.NRHandTrackingDataAcquire && g_nr.NRHandTrackingDataGetHandsCount) {
        uint64_t hdata = 0;
        int rc = g_nr.NRHandTrackingDataAcquire(g_nr.perc_h, hmd_time, &hdata);
        if (rc != 0 || hdata == 0) {
            rc = g_nr.NRHandTrackingDataAcquire(g_nr.perc_h, 0ULL, &hdata);
        }
        if (rc == 0 && hdata != 0) {
            uint32_t hcount = 0;
            g_nr.NRHandTrackingDataGetHandsCount(hdata, &hcount);

            bool seen[2] = {false, false};
            struct RawHandPkt {
                int      htype = 0;
                int      gtype = 0;
                uint32_t jcount = 0;
                bool     has_j[MAX_JOINTS] = {false};
                Vec3     raw_j[MAX_JOINTS];
                Vec3     approx_wrist = {0, 0, 0};
            };
            RawHandPkt pkts[2];
            int num_pkts = 0;

            for (uint32_t hi = 0; hi < hcount && num_pkts < 2; ++hi) {
                uint64_t hstate = 0;
                if (g_nr.NRHandStateCreate(hdata, hi, &hstate) != 0 || hstate == 0) continue;

                bool is_tracked = false;
                g_nr.NRHandStateIsTracked(hstate, &is_tracked);
                int htype = (int)hi;
                if (g_nr.NRHandStateGetHandType) g_nr.NRHandStateGetHandType(hstate, &htype);
                int gtype = 0;
                if (g_nr.NRHandStateGetGestureType) g_nr.NRHandStateGetGestureType(hstate, &gtype);
                uint32_t jcount = 0;
                if (g_nr.NRHandStateGetHandJointCount) g_nr.NRHandStateGetHandJointCount(hstate, &jcount);

                if (is_tracked && jcount > 0) {
                    RawHandPkt& pk = pkts[num_pkts];
                    pk.htype  = htype;
                    pk.gtype  = gtype;
                    pk.jcount = (jcount < MAX_JOINTS) ? jcount : MAX_JOINTS;
                    for (uint32_t ji = 0; ji < pk.jcount; ++ji) {
                        uint64_t jh = 0;
                        if (g_nr.NRHandJointCreate(hstate, ji, &jh) == 0 && jh != 0) {
                            NRMat4f jmat;
                            mat4_identity(jmat.m);
                            int jid = (int)ji;
                            if (g_nr.NRHandJointGetType) g_nr.NRHandJointGetType(jh, &jid);
                            if (g_nr.NRHandJointGetPose(jh, &jmat) == 0) {
                                Vec3 jp = {jmat.m[12], jmat.m[13], jmat.m[14] * (float)g_state.z_sign};
                                int dst_idx = (jid >= 0 && jid < MAX_JOINTS) ? jid : (int)ji;
                                pk.has_j[dst_idx] = true;
                                pk.raw_j[dst_idx] = jp;
                            }
                            g_nr.NRHandJointDestroy(jh);
                        }
                    }
                    pk.approx_wrist = pk.has_j[0] ? pk.raw_j[0] : pk.raw_j[1];
                    num_pkts++;
                }
                g_nr.NRHandStateDestroy(hstate);
            }

            // 3D Spatial Continuity Slot Assignment (0 = Left Hand, 1 = Right Hand — NEVER swaps when 2nd hand appears!)
            Vec3 hp_cur = {g_state.head_pose.m[12], g_state.head_pose.m[13], g_state.head_pose.m[14]};
            Vec3 hr_cur = v3_norm({g_state.head_pose.m[0], g_state.head_pose.m[1], g_state.head_pose.m[2]});
            auto calc_slot_cost = [&](int pi, int sl) -> float {
                float side_x = v3_dot(v3_sub(pkts[pi].approx_wrist, hp_cur), hr_cur);
                float cost   = (sl == 0) ? fmaxf(0.0f, side_x + 0.02f) * 2.2f
                                         : fmaxf(0.0f, -side_x + 0.02f) * 2.2f;
                if (g_state.hands[sl].prev_tracked) {
                    float dp = v3_dist(pkts[pi].approx_wrist, g_state.hands[sl].wrist);
                    if (dp < 0.24f) cost -= (0.24f - dp) * 16.0f;
                    else            cost += dp * 4.0f;
                }
                int hint_sl = (pkts[pi].htype == 1) ? 1 : 0;
                if (hint_sl != sl) cost += 0.12f;
                return cost;
            };

            int assigned_slot[2] = {0, 1};
            if (num_pkts == 1) {
                assigned_slot[0] = (calc_slot_cost(0, 0) <= calc_slot_cost(0, 1)) ? 0 : 1;
            } else if (num_pkts == 2) {
                float c_norm = calc_slot_cost(0, 0) + calc_slot_cost(1, 1);
                float c_swap = calc_slot_cost(0, 1) + calc_slot_cost(1, 0);
                if (c_swap < c_norm) { assigned_slot[0] = 1; assigned_slot[1] = 0; }
            }

            for (int pi = 0; pi < num_pkts; ++pi) {
                int slot = assigned_slot[pi];
                const RawHandPkt& pk = pkts[pi];
                HandData& hd = g_state.hands[slot];
                hd.tracked = true;
                hd.lost_grace_tmr = g_feel.hand_occlusion_grace_sec; // ~6 frames @ 72Hz short occlusion coasting
                hd.hand_type = slot;
                hd.sdk_gesture = pk.gtype;
                hd.joint_count = pk.jcount;

                const bool* has_j = pk.has_j;
                bool jump_reset = (!hd.prev_tracked) || (v3_dist(pk.approx_wrist, hd.wrist) > 0.18f);
                for (uint32_t dst_idx = 0; dst_idx < MAX_JOINTS; ++dst_idx) {
                    if (!has_j[dst_idx]) continue;
                    Vec3 jp = pk.raw_j[dst_idx];
                    hd.raw_joints[dst_idx] = jp;
                    if (jump_reset) {
                        hd.joints[dst_idx] = jp;
                    } else {
                        float spd = v3_dist(jp, hd.joints[dst_idx]) / fmaxf(0.004f, dt);
                        float alpha = clampf(0.36f + spd * 1.65f, 0.32f, 0.95f);
                        hd.joints[dst_idx] = v3_lerp(hd.joints[dst_idx], jp, alpha);
                    }
                }

                {
                    float jump_M = v3_dist(hd.joints[4],  hd.joints[5])  + v3_dist(hd.joints[8],  hd.joints[9])  +
                                   v3_dist(hd.joints[12], hd.joints[13]) + v3_dist(hd.joints[16], hd.joints[17]);
                    float jump_N = has_j[22] ? (v3_dist(hd.joints[5],  hd.joints[6])  + v3_dist(hd.joints[9],  hd.joints[10]) +
                                                v3_dist(hd.joints[13], hd.joints[14]) + v3_dist(hd.joints[17], hd.joints[18])) : -1.0f;
                    float jump_W = has_j[24] ? (v3_dist(hd.joints[4],  hd.joints[5])  + v3_dist(hd.joints[9],  hd.joints[10]) +
                                                v3_dist(hd.joints[14], hd.joints[15]) + v3_dist(hd.joints[19], hd.joints[20])) : -1.0f;
                    float jump_X = has_j[25] ? (v3_dist(hd.joints[5],  hd.joints[6])  + v3_dist(hd.joints[10], hd.joints[11]) +
                                                v3_dist(hd.joints[15], hd.joints[16]) + v3_dist(hd.joints[20], hd.joints[21])) : -1.0f;

                    int layout = 21;
                    float best_jump = jump_M;
                    if (jump_N > best_jump) { best_jump = jump_N; layout = 23; }
                    if (jump_W > best_jump) { best_jump = jump_W; layout = 25; }
                    if (jump_X > best_jump) { best_jump = jump_X; layout = 26; }
                    hd.detected_layout = layout;

                    Vec3 new_palm = {0, 0, 0};
                    if (layout == 26) {
                        hd.cjoints[0] = hd.joints[1];
                        for (int k = 0; k < 4; ++k) {
                            hd.cjoints[1  + k] = hd.joints[2  + k];
                            hd.cjoints[5  + k] = hd.joints[7  + k];
                            hd.cjoints[9  + k] = hd.joints[12 + k];
                            hd.cjoints[13 + k] = hd.joints[17 + k];
                            hd.cjoints[17 + k] = hd.joints[22 + k];
                        }
                        hd.metacarpals[0] = hd.joints[6];
                        hd.metacarpals[1] = hd.joints[11];
                        hd.metacarpals[2] = hd.joints[16];
                        hd.metacarpals[3] = hd.joints[21];
                        Vec3 gp = v3_lerp(hd.cjoints[0], hd.cjoints[9], 0.52f);
                        new_palm = has_j[0] ? v3_lerp(hd.joints[0], gp, 0.35f) : gp;
                    } else if (layout == 25) {
                        hd.cjoints[0] = hd.joints[0];
                        for (int k = 0; k < 4; ++k) {
                            hd.cjoints[1  + k] = hd.joints[1  + k];
                            hd.cjoints[5  + k] = hd.joints[6  + k];
                            hd.cjoints[9  + k] = hd.joints[11 + k];
                            hd.cjoints[13 + k] = hd.joints[16 + k];
                            hd.cjoints[17 + k] = hd.joints[21 + k];
                        }
                        hd.metacarpals[0] = hd.joints[5];
                        hd.metacarpals[1] = hd.joints[10];
                        hd.metacarpals[2] = hd.joints[15];
                        hd.metacarpals[3] = hd.joints[20];
                        new_palm = v3_lerp(hd.cjoints[0], hd.cjoints[9], 0.52f);
                    } else if (layout == 23) {
                        hd.cjoints[0] = hd.joints[0];
                        for (int k = 0; k < 4; ++k) {
                            hd.cjoints[1  + k] = hd.joints[2  + k];
                            hd.cjoints[5  + k] = hd.joints[6  + k];
                            hd.cjoints[9  + k] = hd.joints[10 + k];
                            hd.cjoints[13 + k] = hd.joints[14 + k];
                            hd.cjoints[17 + k] = hd.joints[19 + k];
                        }
                        hd.metacarpals[0] = v3_lerp(hd.cjoints[0], hd.cjoints[5],  0.32f);
                        hd.metacarpals[1] = v3_lerp(hd.cjoints[0], hd.cjoints[9],  0.30f);
                        hd.metacarpals[2] = v3_lerp(hd.cjoints[0], hd.cjoints[13], 0.34f);
                        hd.metacarpals[3] = hd.joints[18];
                        Vec3 gp = v3_lerp(hd.cjoints[0], hd.cjoints[9], 0.52f);
                        new_palm = has_j[1] ? v3_lerp(hd.joints[1], gp, 0.35f) : gp;
                    } else {
                        for (int k = 0; k < 21; ++k) hd.cjoints[k] = hd.joints[k];
                        hd.metacarpals[0] = v3_lerp(hd.cjoints[0], hd.cjoints[5],  0.32f);
                        hd.metacarpals[1] = v3_lerp(hd.cjoints[0], hd.cjoints[9],  0.30f);
                        hd.metacarpals[2] = v3_lerp(hd.cjoints[0], hd.cjoints[13], 0.34f);
                        hd.metacarpals[3] = v3_lerp(hd.cjoints[0], hd.cjoints[17], 0.42f);
                        new_palm = v3_lerp(hd.cjoints[0], hd.cjoints[9], 0.52f);
                    }

                    Vec3 u_across = (slot == 0) ? v3_sub(hd.cjoints[5], hd.cjoints[17])
                                                : v3_sub(hd.cjoints[17], hd.cjoints[5]);
                    Vec3 v_along  = v3_sub(hd.cjoints[9], hd.cjoints[0]);
                    hd.palm_normal = v3_norm(v3_cross(u_across, v_along));

                    Vec3 new_idx = hd.cjoints[8];
                    if (hd.prev_tracked && !jump_reset && v3_dist(new_palm, hd.prev_palm_center) < 0.16f) {
                        Vec3 inst_pvel = v3_scale(v3_sub(new_palm, hd.prev_palm_center), 1.0f / fmaxf(0.004f, dt));
                        Vec3 inst_ivel = v3_scale(v3_sub(new_idx, hd.prev_index_tip), 1.0f / fmaxf(0.004f, dt));
                        hd.palm_vel  = v3_lerp(hd.palm_vel, inst_pvel, 0.42f);
                        hd.index_vel = v3_lerp(hd.index_vel, inst_ivel, 0.48f);
                    } else {
                        hd.palm_vel  = {0, 0, 0};
                        hd.index_vel = {0, 0, 0};
                        hd.trail_count = 0;
                    }
                    hd.prev_palm_center = new_palm;
                    hd.prev_index_tip   = new_idx;
                    hd.prev_tracked     = true;

                    hd.wrist       = hd.cjoints[0];
                    hd.thumb_tip   = hd.cjoints[4];
                    hd.index_tip   = hd.cjoints[8];
                    hd.middle_tip  = hd.cjoints[12];
                    hd.ring_tip    = hd.cjoints[16];
                    hd.pinky_tip   = hd.cjoints[20];
                    hd.palm_center = new_palm;
                    hd.pinch_pos   = v3_lerp(hd.thumb_tip, hd.index_tip, 0.5f);

                    float hand_span = clampf(v3_dist(hd.wrist, hd.cjoints[9]), 0.055f, 0.115f);
                    hd.hand_span = hand_span;

                    float cos_idx = v3_dot(v3_norm(v3_sub(hd.cjoints[6],  hd.cjoints[5])),  v3_norm(v3_sub(hd.cjoints[8],  hd.cjoints[6])));
                    float cos_mid = v3_dot(v3_norm(v3_sub(hd.cjoints[10], hd.cjoints[9])),  v3_norm(v3_sub(hd.cjoints[12], hd.cjoints[10])));
                    float cos_rng = v3_dot(v3_norm(v3_sub(hd.cjoints[14], hd.cjoints[13])), v3_norm(v3_sub(hd.cjoints[16], hd.cjoints[14])));
                    float cos_pnk = v3_dot(v3_norm(v3_sub(hd.cjoints[18], hd.cjoints[17])), v3_norm(v3_sub(hd.cjoints[20], hd.cjoints[18])));

                    float d_idx = v3_dist(hd.index_tip,  hd.wrist) / hand_span;
                    float d_mid = v3_dist(hd.middle_tip, hd.wrist) / hand_span;
                    float d_rng = v3_dist(hd.ring_tip,   hd.wrist) / hand_span;
                    float d_pnk = v3_dist(hd.pinky_tip,  hd.wrist) / hand_span;
                    float d_thm = v3_dist(hd.thumb_tip,  hd.cjoints[5]) / hand_span;

                    bool idx_ext = (cos_idx > 0.45f && d_idx > 1.28f);
                    bool mid_ext = (cos_mid > 0.45f && d_mid > 1.28f);
                    bool rng_ext = (cos_rng > 0.40f && d_rng > 1.22f);
                    bool pnk_ext = (cos_pnk > 0.38f && d_pnk > 1.16f);

                    bool idx_curl = (cos_idx < 0.28f || d_idx < 1.26f);
                    bool mid_curl = (cos_mid < 0.28f || d_mid < 1.26f);
                    bool rng_curl = (cos_rng < 0.28f || d_rng < 1.22f);
                    bool pnk_curl = (cos_pnk < 0.30f || d_pnk < 1.20f);

                    bool idx_fist = (cos_idx < 0.12f && v3_dist(hd.index_tip,  hd.palm_center) < hand_span * 1.05f);
                    bool mid_fist = (cos_mid < 0.12f && v3_dist(hd.middle_tip, hd.palm_center) < hand_span * 1.05f);
                    bool rng_fist = (cos_rng < 0.12f && v3_dist(hd.ring_tip,   hd.palm_center) < hand_span * 1.03f);
                    bool pnk_fist = (cos_pnk < 0.14f && v3_dist(hd.pinky_tip,  hd.palm_center) < hand_span * 1.03f);
                    bool all_four_fist = (idx_fist && mid_fist && rng_fist && pnk_fist);

                    int straight_cnt = (cos_idx > 0.30f ? 1 : 0) + (cos_mid > 0.30f ? 1 : 0) +
                                       (cos_rng > 0.30f ? 1 : 0) + (cos_pnk > 0.30f ? 1 : 0);
                    if (straight_cnt >= 2) hd.fist_rearm_needed = false;

                    hd.pinch_dist = v3_dist(hd.thumb_tip, hd.index_tip);
                    bool was_pinch = hd.pinching;
                    if (!was_pinch && hd.pinch_dist < g_feel.pinch_enter_dist_m && !all_four_fist) hd.pinching = true;
                    else if (was_pinch && hd.pinch_dist > g_feel.pinch_exit_dist_m) hd.pinching = false;

                    hd.just_pinched  = (hd.pinching && !was_pinch);
                    hd.just_released = (!hd.pinching && was_pinch);
                    if (hd.just_pinched) {
                        hd.pinch_hold_sec = 0.0f;
                        hd.pinch_down_pos = hd.pinch_pos;
                        hd.pinch_dragged = false;
                    } else if (hd.pinching) {
                        hd.pinch_hold_sec += dt;
                        if (v3_dist(hd.pinch_pos, hd.pinch_down_pos) > 0.026f) {
                            hd.pinch_dragged = true;
                        }
                    }

                    float mid_pdist = v3_dist(hd.thumb_tip, hd.middle_tip);
                    bool was_mid_p = hd.mid_pinching;
                    if (!hd.pinching && idx_ext) {
                        if (!was_mid_p && mid_pdist < 0.027f) hd.mid_pinching = true;
                        else if (was_mid_p && mid_pdist > 0.041f) hd.mid_pinching = false;
                    } else {
                        hd.mid_pinching = false;
                    }
                    hd.just_mid_pinched = (hd.mid_pinching && !was_mid_p);

                    if (hd.fist_recent_timer > 0.0f) hd.fist_recent_timer -= dt;

                    if (hd.pinching) {
                        hd.pose = GEST_PINCH;
                        hd.fist_hold = hd.open_palm_hold = hd.victory_hold = hd.thumbs_up_hold = 0.0f;
                    } else if (hd.mid_pinching) {
                        hd.pose = GEST_MIDDLE_PINCH;
                        hd.fist_hold = hd.open_palm_hold = hd.victory_hold = hd.thumbs_up_hold = 0.0f;
                    } else if (idx_curl && mid_curl && rng_curl && pnk_curl) {
                        Vec3 cur_up = v3_norm({g_state.head_pose.m[4], g_state.head_pose.m[5], g_state.head_pose.m[6]});
                        bool thumb_up = (d_thm > 0.76f) && (v3_dot(v3_sub(hd.thumb_tip, hd.cjoints[2]), cur_up) > 0.028f);
                        if (thumb_up) {
                            hd.pose = GEST_THUMBS_UP;
                            hd.thumbs_up_hold += dt;
                            hd.fist_hold = 0.0f;
                        } else if (all_four_fist) {
                            hd.pose = GEST_FIST;
                            hd.fist_hold += dt;
                            hd.fist_recent_timer = 0.75f;
                            hd.thumbs_up_hold = 0.0f;
                        } else {
                            hd.pose = GEST_NONE;
                            hd.fist_hold = hd.thumbs_up_hold = 0.0f;
                        }
                        hd.open_palm_hold = hd.victory_hold = 0.0f;
                    } else if (idx_ext && mid_ext && rng_curl && pnk_curl &&
                               v3_dist(hd.index_tip, hd.middle_tip) > 0.018f) {
                        hd.pose = GEST_VICTORY_V;
                        hd.victory_hold += dt;
                        hd.fist_hold = hd.open_palm_hold = hd.thumbs_up_hold = 0.0f;
                    } else if (idx_ext && mid_curl && rng_curl && !pnk_ext) {
                        hd.pose = GEST_POINTING;
                        hd.fist_hold = hd.open_palm_hold = hd.victory_hold = hd.thumbs_up_hold = 0.0f;
                    } else if (idx_ext && mid_ext && (rng_ext || pnk_ext)) {
                        // Matches TokyoSkyWarXR open-palm sensitivity (forgiving downward-fisheye pinky foreshortening!)
                        hd.pose = GEST_OPEN_PALM;
                        hd.open_palm_hold += dt;
                        hd.fist_hold = hd.victory_hold = hd.thumbs_up_hold = 0.0f;
                    } else {
                        hd.pose = GEST_NONE;
                        hd.fist_hold = hd.open_palm_hold = hd.victory_hold = hd.thumbs_up_hold = 0.0f;
                    }

                    hd.is_cmd_pointing = (cos_idx > 0.40f && d_idx > 1.24f &&
                                          !mid_ext && !rng_ext && !hd.pinching);

                    seen[slot] = true;
                    g_state.hand_frames++;
                }
            }

            for (int s = 0; s < 2; ++s) {
                if (!seen[s]) {
                    HandData& hd = g_state.hands[s];
                    if (hd.tracked && hd.lost_grace_tmr > 0.0f && v3_len(hd.palm_vel) < 0.85f) {
                        // Coast smoothly through 1~5 frame fisheye self-occlusion without dropping pinch or palm perch!
                        hd.lost_grace_tmr -= dt;
                        hd.just_pinched = false;
                        hd.just_released = false;
                        hd.just_mid_pinched = false;
                        hd.palm_vel  = v3_scale(hd.palm_vel, 0.75f);
                        hd.index_vel = v3_scale(hd.index_vel, 0.75f);
                    } else {
                        hd.tracked = false;
                        hd.prev_tracked = false;
                        hd.lost_grace_tmr = 0.0f;
                        hd.ui_poke_armed = true;
                        hd.is_cmd_pointing = false;
                        hd.point_cmd_hold = 0.0f;
                        hd.point_cmd_armed = false;
                        hd.point_cmd_arm_rem = 0.0f;
                        hd.circle_pt_count = 0;
                        hd.pinching = false;
                        hd.just_pinched = false;
                        hd.just_released = false;
                        hd.mid_pinching = false;
                        hd.just_mid_pinched = false;
                        hd.ray_valid = false;
                        hd.ray_hover_btn = -1;
                        hd.ray_hover_toggle = false;
                        hd.ray_hover_char = false;
                        hd.in_rest_zone = false;
                        hd.rest_fade = 0.0f;
                        hd.pose = GEST_NONE;
                        hd.fist_hold = 0.0f;
                        hd.open_palm_hold = 0.0f;
                        hd.fist_rearm_needed = false;
                        hd.trail_count = 0;
                    }
                }
            }
            g_nr.NRHandTrackingDataDestroy(hdata);
        }
    }
}

// ============================================================================
// 5B. Room-Scale Environment Surface Recognition (NRSDK SLAM + Hand-Pat + Furniture AI)
// ============================================================================
static float wrap_angle_pi(float a) {
    if (!isfinite(a)) return 0.0f;
    a = fmodf(a + PI_F, 2.0f * PI_F);
    if (a < 0.0f) a += 2.0f * PI_F;
    return a - PI_F;
}

static Vec3 get_char_up_world() {
    if (g_state.battle_active) {
        return {0.0f, 1.0f, 0.0f};
    }
    if (g_state.spatial_pet_mode) {
        if (g_state.pet_loco_state == PET_ON_HAND) {
            return v3_norm(v3_lerp({0.0f, 1.0f, 0.0f}, g_state.perch_up_smooth, 0.28f));
        }
        return {0.0f, 1.0f, 0.0f};
    }
    return g_state.anchor_up;
}

static Vec3 get_char_front_world() {
    if (g_state.spatial_pet_mode || g_state.battle_active) {
        return {sinf(g_state.char_yaw), 0.0f, cosf(g_state.char_yaw)};
    }
    Vec3 z_f = v3_scale(g_state.anchor_fwd, -1.0f);
    Vec3 r   = g_state.anchor_right;
    return v3_norm(v3_add(v3_scale(z_f, cosf(g_state.char_yaw)), v3_scale(r, sinf(g_state.char_yaw))));
}

static int classify_platform_kind_locked(float y) {
    float dy = y - g_state.floor_y;
    if (dy < 0.22f) return PLAT_FLOOR;
    if (dy < 0.58f) return PLAT_LOW;  // Chair / Bed / Sofa (+0.22m ~ +0.58m)
    return PLAT_HIGH;                 // Desk / Table / Counter (+0.58m+)
}

static int register_or_update_platform_locked(uint64_t tid, int source, Vec3 center,
                                              float hx, float hz, float yaw, bool flash_glow) {
    if (!v3_finite(center) || !isfinite(hx) || !isfinite(hz) || !isfinite(yaw)) return 0;
    Vec3 head_ref = {g_state.head_pose.m[12], g_state.head_pose.m[13], g_state.head_pose.m[14]};
    if (center.y < head_ref.y - 1.85f || center.y > head_ref.y + 0.35f) return 0;

    hx = clampf(hx, 0.16f, 1.25f);
    hz = clampf(hz, 0.16f, 1.25f);

    // If very close to floor height, refine floor platform [0] safely within human room bounds!
    if (source == 1 && center.y < g_state.floor_y + 0.18f && center.y > head_ref.y - 1.65f) {
        if (!g_state.floor_from_slam || center.y < g_state.floor_y + 0.06f) {
            g_state.floor_y = g_state.floor_from_slam ? (g_state.floor_y * 0.7f + center.y * 0.3f) : center.y;
            g_state.floor_from_slam = true;
            g_state.platforms[0].active = true;
            g_state.platforms[0].kind = PLAT_FLOOR;
            g_state.platforms[0].center.y = g_state.floor_y;
            g_state.platforms[0].last_seen = g_state.real_time;
        }
        return 0;
    }

    int match_idx = -1;
    for (int i = 1; i < MAX_PLATFORMS; ++i) {
        if (!g_state.platforms[i].active) continue;
        if (tid != 0 && g_state.platforms[i].trackable_id == tid) {
            match_idx = i;
            break;
        }
        float dh = hypotf(g_state.platforms[i].center.x - center.x, g_state.platforms[i].center.z - center.z);
        float dv = fabsf(g_state.platforms[i].center.y - center.y);
        if (dh < 0.32f && dv < 0.14f) {
            match_idx = i;
            break;
        }
    }

    if (match_idx < 0) {
        for (int i = 1; i < MAX_PLATFORMS; ++i) {
            if (!g_state.platforms[i].active) { match_idx = i; break; }
        }
        if (match_idx < 0) {
            // Reuse oldest non-current platform
            float oldest = 1e9f;
            for (int i = 1; i < MAX_PLATFORMS; ++i) {
                if (i == g_state.cur_platform || i == g_state.dst_platform) continue;
                if (g_state.platforms[i].last_seen < oldest) {
                    oldest = g_state.platforms[i].last_seen;
                    match_idx = i;
                }
            }
        }
        if (match_idx < 1) return 0;
        EnvPlatform& pl = g_state.platforms[match_idx];
        pl.active = true;
        pl.trackable_id = tid;
        pl.source = source;
        pl.center = center;
        pl.half_x = hx;
        pl.half_z = hz;
        pl.yaw = yaw;
        pl.kind = classify_platform_kind_locked(center.y);
        pl.reveal_glow = flash_glow ? 1.0f : 0.65f;
        pl.last_seen = g_state.real_time;
        return match_idx;
    } else {
        EnvPlatform& pl = g_state.platforms[match_idx];
        if (tid != 0) pl.trackable_id = tid;
        pl.center = v3_lerp(pl.center, center, 0.35f);
        pl.half_x = fmaxf(pl.half_x * 0.85f + hx * 0.15f, hx);
        pl.half_z = fmaxf(pl.half_z * 0.85f + hz * 0.15f, hz);
        pl.yaw = yaw;
        pl.kind = classify_platform_kind_locked(pl.center.y);
        if (flash_glow) pl.reveal_glow = 1.0f;
        pl.last_seen = g_state.real_time;
        return match_idx;
    }
}

// Polls NRSDK Horizontal Planes at 4 Hz using verified AArch64 ABI (2-arg or 3-arg)
static void poll_nrsdk_planes_locked(float dt) {
    if (!g_nr.perception_active || g_nr.perc_h == 0 || !g_nr.plane_finding_enabled) return;
    g_state.plane_poll_timer += dt;
    if (g_state.plane_poll_timer < 0.25f) return;
    g_state.plane_poll_timer = 0.0f;

    if (g_nr.plane_api_arity == 0) {
        verify_nr_plane_api_abi();
    }
    if (g_nr.plane_api_arity != 2 && g_nr.plane_api_arity != 3) return;
    if (!g_nr.NRPerceptionObjectListCreate || !g_nr.NRPerceptionObjectListDestroy ||
        !g_nr.NRPerceptionUpdateTrackables || !g_nr.NRPerceptionObjectListGetSize ||
        !g_nr.NRPerceptionObjectListAcquireItem || !g_nr.fn_NRTrackablePlaneGetCenterPose ||
        !g_nr.fn_NRTrackablePlaneGetExtentX || !g_nr.fn_NRTrackablePlaneGetExtentZ) {
        return;
    }

    uint64_t list_h = 0;
    if (g_nr.NRPerceptionObjectListCreate(g_nr.perc_h, &list_h) != 0 || list_h == 0) return;

    // Query NR_TRACKABLE_TYPE_PLANE (try type 1 first, fallback 0 if empty)
    int count = 0;
    if (g_nr.NRPerceptionUpdateTrackables(g_nr.perc_h, 1, list_h) == 0) {
        g_nr.NRPerceptionObjectListGetSize(g_nr.perc_h, list_h, &count);
    }
    if (count <= 0 && g_nr.NRPerceptionUpdateTrackables(g_nr.perc_h, 0, list_h) == 0) {
        g_nr.NRPerceptionObjectListGetSize(g_nr.perc_h, list_h, &count);
    }

    Vec3 head_p = {g_state.head_pose.m[12], g_state.head_pose.m[13], g_state.head_pose.m[14]};
    int max_check = (count > 24) ? 24 : count;
    for (int i = 0; i < max_check; ++i) {
        uint64_t item_h = 0;
        if (g_nr.NRPerceptionObjectListAcquireItem(g_nr.perc_h, list_h, i, &item_h) != 0 || item_h == 0) {
            continue;
        }

        int track_state = 1; // 1 = TRACKING in NRTrackingState (0=INITIALIZING/STOPPED or 1=TRACKING)
        if (g_nr.fn_NRTrackableGetTrackingState) {
            if (g_nr.plane_api_arity == 3) {
                reinterpret_cast<PFN_TrackableInt_3>(g_nr.fn_NRTrackableGetTrackingState)(g_nr.perc_h, item_h, &track_state);
            } else {
                reinterpret_cast<PFN_TrackableInt_2>(g_nr.fn_NRTrackableGetTrackingState)(item_h, &track_state);
            }
        }

        if (track_state != 1) {
            continue;
        }

        NRMat4f pmat;
        memset(pmat.m, 0, sizeof(pmat.m));
        int rc_pose = (g_nr.plane_api_arity == 3)
            ? reinterpret_cast<PFN_PlanePose_3>(g_nr.fn_NRTrackablePlaneGetCenterPose)(g_nr.perc_h, item_h, &pmat)
            : reinterpret_cast<PFN_PlanePose_2>(g_nr.fn_NRTrackablePlaneGetCenterPose)(item_h, &pmat);

        float ext_x = 0.0f, ext_z = 0.0f;
        int rc_ex = (g_nr.plane_api_arity == 3)
            ? reinterpret_cast<PFN_PlaneFloat_3>(g_nr.fn_NRTrackablePlaneGetExtentX)(g_nr.perc_h, item_h, &ext_x)
            : reinterpret_cast<PFN_PlaneFloat_2>(g_nr.fn_NRTrackablePlaneGetExtentX)(item_h, &ext_x);
        int rc_ez = (g_nr.plane_api_arity == 3)
            ? reinterpret_cast<PFN_PlaneFloat_3>(g_nr.fn_NRTrackablePlaneGetExtentZ)(g_nr.perc_h, item_h, &ext_z)
            : reinterpret_cast<PFN_PlaneFloat_2>(g_nr.fn_NRTrackablePlaneGetExtentZ)(item_h, &ext_z);

        uint64_t tid = (uint64_t)(i + 1);
        if (g_nr.fn_NRTrackableGetIdentifier) {
            if (g_nr.plane_api_arity == 3) {
                reinterpret_cast<PFN_TrackableId_3>(g_nr.fn_NRTrackableGetIdentifier)(g_nr.perc_h, item_h, &tid);
            } else {
                reinterpret_cast<PFN_TrackableId_2>(g_nr.fn_NRTrackableGetIdentifier)(item_h, &tid);
            }
        }

        bool mat_ok = (rc_pose == 0 && rc_ex == 0 && rc_ez == 0 &&
                       isfinite(ext_x) && isfinite(ext_z) && ext_x >= 0.25f && ext_x <= 12.0f && ext_z >= 0.25f && ext_z <= 12.0f);
        for (int k = 0; mat_ok && k < 16; ++k) {
            if (!isfinite(pmat.m[k])) mat_ok = false;
        }
        // Reject 7-float NRPosef or row-major structs masquerading as column-major NRMat4f!
        if (mat_ok && (fabsf(pmat.m[3]) > 1e-3f || fabsf(pmat.m[7]) > 1e-3f ||
                       fabsf(pmat.m[11]) > 1e-3f || fabsf(pmat.m[15] - 1.0f) > 1e-2f)) {
            mat_ok = false;
        }

        Vec3 plane_up = v3_norm({pmat.m[4], pmat.m[5], pmat.m[6] * (float)g_state.z_sign});
        Vec3 center = {pmat.m[12], pmat.m[13], pmat.m[14] * (float)g_state.z_sign};
        if (mat_ok && fabsf(plane_up.y) > 0.78f &&
            center.y > head_p.y - 1.65f && center.y < head_p.y - 0.22f &&
            hypotf(center.x - head_p.x, center.z - head_p.z) < 3.2f) {
            float pyaw = atan2f(pmat.m[8] * (float)g_state.z_sign, pmat.m[10] * (float)g_state.z_sign);
            register_or_update_platform_locked(tid ? tid : (uint64_t)(1000 + i), 1,
                                               center, ext_x * 0.5f, ext_z * 0.5f, pyaw, false);
        }
    }

    g_nr.NRPerceptionObjectListDestroy(g_nr.perc_h, list_h);
}

// ============================================================================
// 6. 24 Full-Body Skeletal Animations, Pose Cross-Fader, Spring Physics & IK
// ============================================================================
static void spawn_particle_locked(int kind, Vec3 pos, Vec3 vel, float size, float max_life) {
    int slot = 0;
    float best_rem = 999.0f;
    for (int i = 0; i < MAX_PARTICLES; ++i) {
        if (!g_state.particles[i].active) { slot = i; break; }
        float rem = g_state.particles[i].max_life - g_state.particles[i].life;
        if (rem < best_rem) { best_rem = rem; slot = i; }
    }
    FloatingParticle& pt = g_state.particles[slot];
    pt.active = true;
    pt.kind = kind;
    pt.pos = pos;
    pt.vel = vel;
    pt.size = size;
    pt.life = 0.0f;
    pt.max_life = max_life;
}

static void spawn_lightning_bolt_locked(Vec3 start_p, Vec3 end_p, float jitter_amp, float max_life) {
    int slot = 0;
    float best_rem = 999.0f;
    for (int i = 0; i < MAX_LIGHTNING; ++i) {
        if (!g_state.bolts[i].active) { slot = i; break; }
        float rem = g_state.bolts[i].max_life - g_state.bolts[i].life;
        if (rem < best_rem) { best_rem = rem; slot = i; }
    }
    LightningBolt& b = g_state.bolts[slot];
    b.active = true;
    b.life = 0.0f;
    b.max_life = max_life;
    for (int k = 0; k < BOLT_PTS; ++k) {
        float u = (float)k / (float)(BOLT_PTS - 1);
        Vec3 base = v3_lerp(start_p, end_p, u);
        if (k > 0 && k < BOLT_PTS - 1) {
            float env = sinf(u * PI_F);
            base.x += (next_rand01_locked() - 0.5f) * 2.0f * jitter_amp * env;
            base.y += (next_rand01_locked() - 0.5f) * 2.0f * jitter_amp * env;
            base.z += (next_rand01_locked() - 0.5f) * 2.0f * jitter_amp * env;
        }
        b.pts[k] = base;
    }
}

static void set_banner_locked(int idx, float hold_sec) {
    if (idx >= 0 && idx < NUM_BANNERS) {
        g_state.active_banner_idx = idx;
        g_state.banner_hold_timer = hold_sec;
    }
}

static void trigger_berry_feed_locked(Vec3 launch_origin, bool from_hand) {
    Vec3 c_up = get_char_up_world();
    g_state.berry_active      = true;
    g_state.berry_held        = false;
    g_state.berry_in_hand_idx = -1;
    g_state.berry_food_kind   = (g_state.berry_food_kind + 1) % 3;
    g_state.berry_scale       = 1.0f;
    g_state.berry_timer       = 0.0f;
    g_state.berry_pos         = launch_origin;
    Vec3 target = v3_add(g_state.char_pos, v3_scale(c_up, 0.14f * g_state.char_scale / 0.54f));
    float flight_t = 0.52f;
    Vec3 diff = v3_sub(target, launch_origin);
    g_state.berry_vel = {
        diff.x / flight_t,
        (diff.y + 0.5f * 1.8f * flight_t * flight_t) / flight_t,
        diff.z / flight_t
    };
    if (g_state.has_base_pose) {
        g_state.blend_from_pose   = g_state.base_action_pose;
        g_state.use_pose_snapshot = true;
    }
    if (g_state.current_anim != 10) {
        g_state.prev_anim = g_state.current_anim;
        g_state.prev_anim_time = g_state.anim_time;
        g_state.current_anim = 10; // Action 11 (0-indexed = 10): Eat Oran Berry!
        g_state.anim_time = 0.0f;
        g_state.anim_blend = 0.0f;
    } else {
        g_state.anim_time = 0.0f;
        g_state.anim_blend = 0.0f;
    }
    if (from_hand) {
        set_banner_locked(9, 2.4f);
    }
}

// Materializes a juicy 3D Berry / Sweet Apple right at the user's fingertips for direct hand-to-mouth feeding!
static void spawn_food_in_hand_locked(int hand_idx) {
    if (hand_idx < 0 || hand_idx > 1 || !g_state.hands[hand_idx].tracked) return;
    const HandData& hd = g_state.hands[hand_idx];
    g_state.berry_active      = true;
    g_state.berry_held        = false;
    g_state.berry_in_hand_idx = hand_idx;
    g_state.berry_food_kind   = (g_state.berry_food_kind + 1) % 3;
    g_state.berry_scale       = 1.0f;
    g_state.berry_timer       = 0.0f;
    g_state.berry_pos         = v3_add(v3_lerp(hd.thumb_tip, hd.index_tip, 0.5f), {0.0f, 0.012f, 0.0f});
    g_state.berry_vel         = {0, 0, 0};
    set_banner_locked(30, 3.0f);
    g_state.pending_event_type = 7; // Crisp chime as food pops into your fingers!
    g_state.pending_event_arg  = 5;
}

// Materializes the 3D Play Ball inside the user's hand ready to throw for Pikachu to fetch!
static void grab_fetch_ball_in_hand_locked(int hand_idx) {
    if (hand_idx < 0 || hand_idx > 1 || !g_state.hands[hand_idx].tracked) return;
    const HandData& hd = g_state.hands[hand_idx];
    g_state.fetch_state     = FETCH_IN_USER_HAND;
    g_state.fetch_hand_idx  = hand_idx;
    g_state.fetch_ball_pos  = v3_add(hd.palm_center, v3_scale(hd.palm_normal, 0.028f));
    g_state.fetch_ball_vel  = {0, 0, 0};
    g_state.fetch_throw_vel = {0, 0, 0};
    g_state.fetch_timer     = 0.0f;
    set_banner_locked(32, 3.2f);
    g_state.pending_event_type = 7;
    g_state.pending_event_arg  = 6;
}

// Launches the 3D Play Ball into the room & starts Pikachu's excited quadruped fetch sequence!
static void launch_fetch_ball_throw_locked(Vec3 origin, Vec3 raw_vel, Vec3 head_p, Vec3 gaze_fwd) {
    Vec3 h_fwd = extract_stable_horiz_fwd(g_state.head_pose.m, gaze_fwd);

    g_state.fetch_return_hand = -1;
    if (g_state.spatial_pet_mode) {
        if (!g_state.platforms[0].active) {
            g_state.floor_y = head_p.y - g_feel.default_floor_drop_m;
            g_state.platforms[0].active = true;
            g_state.platforms[0].kind   = PLAT_FLOOR;
            g_state.platforms[0].center = {head_p.x + h_fwd.x * g_feel.default_floor_fwd_m, g_state.floor_y, head_p.z + h_fwd.z * g_feel.default_floor_fwd_m};
            g_state.platforms[0].half_x = 1.45f;
            g_state.platforms[0].half_z = 1.45f;
        }
        g_state.fetch_ground_y = g_state.platforms[0].center.y;
        // If Pikachu was perched on your palm, remember that palm so Pikachu can jump back onto it with the ball!
        if (g_state.pet_loco_state == PET_ON_HAND) {
            g_state.fetch_return_hand = g_state.perch_hand_idx;
        }
        if (g_state.pet_loco_state == PET_ON_HAND || g_state.cur_platform != 0) {
            g_state.perch_hand_idx = -1;
            g_state.jump_to_hand   = false;
            g_state.cur_platform   = 0;
            g_state.char_pos.y     = g_state.fetch_ground_y;
            g_state.char_scale     = g_state.surface_base_scale;
        }
        g_state.pet_loco_state = PET_SURFACE_IDLE;
        g_state.fetch_home_pos = {head_p.x + h_fwd.x * 0.80f, g_state.fetch_ground_y, head_p.z + h_fwd.z * 0.80f};
    } else {
        g_state.fetch_ground_y = g_state.char_pos.y;
        g_state.fetch_home_pos = g_state.char_pos;
    }

    // Blend user's real arm swing direction with forward room gaze so every toss lands nicely 1.2m~2.3m out!
    Vec3 h_vel = {raw_vel.x, 0.0f, raw_vel.z};
    float h_spd = v3_len(h_vel);
    Vec3 dir_xz = (h_spd > 0.25f)
                ? v3_norm(v3_add(v3_scale(v3_norm(h_vel), 0.72f), v3_scale(h_fwd, 0.28f)))
                : h_fwd;
    float launch_spd = clampf(h_spd * 2.1f, 1.55f, 2.75f);
    float up_vel     = clampf(raw_vel.y * 0.9f + 0.75f, 0.45f, 1.35f);

    g_state.fetch_state     = FETCH_BALL_FLYING;
    g_state.fetch_hand_idx  = -1;
    g_state.fetch_ball_pos  = origin;
    g_state.fetch_ball_vel  = {dir_xz.x * launch_spd, up_vel, dir_xz.z * launch_spd};
    g_state.fetch_timer     = 0.0f;
    g_state.touch_lock_kind = TSESS_NONE;
    g_state.aff_mode        = AFF_NONE;
    g_state.aff_blend       = 0.0f;
    g_state.dog_trick_kind  = DTRICK_NONE;
    g_state.dog_trick_blend = 0.0f;
    g_state.dog_come_sit_pending = false;

    // Pikachu immediately bolts after the flying ball in 16 四足欢快小跑!
    if (g_state.has_base_pose) {
        g_state.blend_from_pose   = g_state.base_action_pose;
        g_state.use_pose_snapshot = true;
    }
    g_state.prev_anim      = g_state.current_anim;
    g_state.prev_anim_time = g_state.anim_time;
    g_state.current_anim   = 15; // 16 四足小跑!
    g_state.anim_time      = 0.0f;
    g_state.anim_blend     = 0.0f;

    g_state.pending_event_type = 1;
    g_state.pending_event_arg  = 8; // Crisp excited "Pi-ka!" sprint bark!
    g_state.ambient_pika_timer = 28.0f;
}

static void play_anim_locked(int anim_idx) {
    int clamped = anim_idx % NUM_ANIMS;
    if (clamped < 0) clamped += NUM_ANIMS;
    if (g_state.has_base_pose) {
        g_state.blend_from_pose   = g_state.base_action_pose;
        g_state.use_pose_snapshot = true;
    }
    g_state.prev_anim = g_state.current_anim;
    g_state.prev_anim_time = g_state.anim_time;
    g_state.current_anim = clamped;
    g_state.anim_time = 0.0f;
    g_state.anim_blend = 0.0f;

    Vec3 c_up  = get_char_up_world();
    Vec3 c_fwd = get_char_front_world();

    // Trigger special 3D props for prop-driven animations!
    if (clamped == 5 || clamped == 9) { // 06 Thunderbolt or 10 Volt Tackle
        g_state.shockwave_prog = 0.0f;
    } else if (clamped == 7) { // 08 Electro Ball
        g_state.eball_active = true;
        g_state.eball_life = 0.0f;
        g_state.eball_radius = 0.012f;
    } else if (clamped == 10) { // 11 Eat Oran Berry
        float sc_r = g_state.char_scale / 0.54f;
        Vec3 front_air = v3_add(g_state.char_pos,
                         v3_add(v3_scale(c_fwd, 0.24f * sc_r),
                                v3_scale(c_up,  0.22f * sc_r)));
        trigger_berry_feed_locked(front_air, false);
    } else if (clamped == 23) { // 24 PokéBall Summon Show
        g_state.pokeball_active = true;
        g_state.pokeball_open = 0.0f;
        g_state.pokeball_wobble = 0.0f;
        g_state.pokeball_pos = v3_add(g_state.char_pos, v3_scale(c_up, 0.045f));
    }
}

// Starts the Opening 3D Pokeball Gravity Arc Drop from in front of player's eyes onto a comfortable AR companion plane!
static void start_pokeball_floor_drop_locked(Vec3 head_p, Vec3 gaze_fwd) {
    Vec3 h_fwd = extract_stable_horiz_fwd(g_state.head_pose.m, gaze_fwd);

    if (!g_state.floor_from_slam || g_state.floor_y < head_p.y - 1.85f || g_state.floor_y > head_p.y - 0.55f) {
        g_state.floor_y = head_p.y - g_feel.default_floor_drop_m; // ~1.22m below eye level on the real floor!
        g_state.floor_from_slam = false;
    }

    EnvPlatform& fl = g_state.platforms[0];
    fl.active = true;
    fl.source = 0;
    fl.kind = PLAT_FLOOR;
    fl.center = {head_p.x + h_fwd.x * g_feel.default_floor_fwd_m, g_state.floor_y, head_p.z + h_fwd.z * g_feel.default_floor_fwd_m};
    fl.half_x = 1.25f;
    fl.half_z = 1.25f;
    fl.yaw = atan2f(h_fwd.x, h_fwd.z);
    fl.reveal_glow = 0.85f;
    fl.last_seen = g_state.real_time;

    g_state.spatial_pet_mode = true;
    g_state.pet_loco_state   = PET_POKEBALL_DROP;
    g_state.loco_timer       = 0.0f;
    g_state.loco_duration    = 1.48f;
    g_state.cur_platform     = 0;
    g_state.dst_platform     = 0;
    g_state.perch_hand_idx   = -1;
    g_state.jump_to_hand     = false;

    // Launch Pokeball right in front of current gaze so your eyes follow it down onto the ~1.22m floor!
    g_state.ball_drop_start  = v3_add(head_p, v3_add(v3_scale(gaze_fwd, 0.48f), {0.0f, -0.02f, 0.0f}));
    g_state.ball_drop_target = {head_p.x + h_fwd.x * g_feel.default_floor_fwd_m, g_state.floor_y, head_p.z + h_fwd.z * g_feel.default_floor_fwd_m};
    g_state.drop_b1_sfx      = false;
    g_state.drop_b2_sfx      = false;
    g_state.drop_open_sfx    = false;

    g_state.char_pos         = g_state.ball_drop_target;
    g_state.char_scale       = 0.04f;
    g_state.char_yaw         = atan2f(head_p.x - g_state.char_pos.x, head_p.z - g_state.char_pos.z);
    g_state.char_pitch       = 0.0f;
    g_state.pokeball_active  = true;
    g_state.pokeball_pos     = g_state.ball_drop_start;
    g_state.pokeball_open    = 0.0f;
    g_state.pokeball_wobble  = 0.0f;
    set_banner_locked(16, 3.6f);
}

static void trigger_jump_to_platform_locked(int target_plat, Vec3 custom_pt, bool has_custom_pt) {
    if (target_plat < 0 || target_plat >= MAX_PLATFORMS || !g_state.platforms[target_plat].active) return;
    const EnvPlatform& dst = g_state.platforms[target_plat];
    Vec3 p1 = custom_pt;
    if (!has_custom_pt) {
        float rx = (next_rand01_locked() - 0.5f) * 1.05f * fminf(dst.half_x, 0.45f);
        float rz = (next_rand01_locked() - 0.5f) * 1.05f * fminf(dst.half_z, 0.45f);
        float cy = cosf(dst.yaw), sy = sinf(dst.yaw);
        p1 = {
            dst.center.x + rx * cy + rz * sy,
            dst.center.y,
            dst.center.z - rx * sy + rz * cy
        };
    }

    float dh = hypotf(p1.x - g_state.char_pos.x, p1.z - g_state.char_pos.z);
    float dy = p1.y - g_state.char_pos.y;

    g_state.dst_platform      = target_plat;
    g_state.jump_start_pos    = g_state.char_pos;
    g_state.jump_end_pos      = p1;
    g_state.jump_start_scale  = g_state.char_scale;
    g_state.jump_target_scale = g_state.surface_base_scale;
    g_state.jump_arc_height   = clampf(0.20f + dh * 0.22f + fmaxf(0.0f, dy) * 0.36f, 0.18f, 0.58f);
    g_state.jump_to_hand      = false;
    g_state.perch_hand_idx    = -1;

    g_state.pet_loco_state    = PET_JUMP_PREP;
    g_state.loco_timer        = 0.0f;
    g_state.loco_duration     = clampf(0.46f + dh * 0.26f + fabsf(dy) * 0.18f, 0.46f, 0.90f);
    g_state.jump_cooldown     = 16.0f + next_rand01_locked() * 10.0f;
}

static void trigger_jump_to_hand_locked(int hand_idx) {
    if (hand_idx < 0 || hand_idx > 1 || !g_state.hands[hand_idx].tracked) return;
    const HandData& hd = g_state.hands[hand_idx];
    Vec3 p1 = v3_add(hd.palm_center, {0.0f, 0.010f, 0.0f});
    float dh = hypotf(p1.x - g_state.char_pos.x, p1.z - g_state.char_pos.z);
    float dy = p1.y - g_state.char_pos.y;

    g_state.perch_hand_idx    = hand_idx;
    g_state.perch_up_smooth   = {0.0f, 1.0f, 0.0f};
    g_state.perch_lost_timer  = 0.0f;
    g_state.perch_flip_timer  = 0.0f;
    g_state.jump_to_hand      = true;
    g_state.jump_start_pos    = g_state.char_pos;
    g_state.jump_end_pos      = p1;
    g_state.jump_start_scale  = g_state.char_scale;
    g_state.jump_target_scale = g_feel.palm_pikachu_scale; // ~12.3cm adorable palm-sized Pikachu!
    g_state.jump_arc_height   = clampf(0.18f + dh * 0.20f + fmaxf(0.0f, dy) * 0.30f, 0.16f, 0.52f);

    g_state.pet_loco_state    = PET_JUMP_PREP;
    g_state.loco_timer        = 0.0f;
    g_state.loco_duration     = clampf(0.44f + dh * 0.24f + fabsf(dy) * 0.16f, 0.44f, 0.85f);
    g_state.palm_summon_armed = false;
    set_banner_locked(17, 3.0f);
    g_state.pending_event_type = 1;
    g_state.pending_event_arg  = 106; // Cheerful Pika-pi! response when summoned to palm!
}

// Spawns / refreshes surrounding Chair, Bed & Desk surfaces around the user for instant multi-level jumping!
static void spawn_demo_furniture_platforms_locked(Vec3 head_p, Vec3 gaze_fwd) {
    Vec3 h_fwd = extract_stable_horiz_fwd(g_state.head_pose.m, gaze_fwd);
    Vec3 h_right = {-h_fwd.z, 0.0f, h_fwd.x};
    float base_yaw = atan2f(h_fwd.x, h_fwd.z);

    // Ensure floor is active
    if (!g_state.platforms[0].active) {
        g_state.floor_y = head_p.y - g_feel.default_floor_drop_m;
        g_state.platforms[0].active = true;
        g_state.platforms[0].kind = PLAT_FLOOR;
        g_state.platforms[0].center = {head_p.x + h_fwd.x * g_feel.default_floor_fwd_m, g_state.floor_y, head_p.z + h_fwd.z * g_feel.default_floor_fwd_m};
        g_state.platforms[0].half_x = 1.25f;
        g_state.platforms[0].half_z = 1.25f;
    }
    g_state.platforms[0].reveal_glow = 0.75f;

    // 1. Left-Front Chair / Bedside (+0.43m above floor)
    Vec3 chair_c = {
        head_p.x + h_fwd.x * 0.92f - h_right.x * 0.46f,
        g_state.floor_y + 0.43f,
        head_p.z + h_fwd.z * 0.92f - h_right.z * 0.46f
    };
    register_or_update_platform_locked(9001, 3, chair_c, 0.27f, 0.27f, base_yaw, true);

    // 2. Right-Front Desk / Table (+0.73m above floor)
    Vec3 desk_c = {
        head_p.x + h_fwd.x * 0.88f + h_right.x * 0.44f,
        g_state.floor_y + 0.73f,
        head_p.z + h_fwd.z * 0.88f + h_right.z * 0.44f
    };
    int desk_idx = register_or_update_platform_locked(9002, 3, desk_c, 0.36f, 0.28f, base_yaw, true);

    // 3. Center-Far Bed / Sofa Lounge (+0.48m above floor)
    Vec3 bed_c = {
        head_p.x + h_fwd.x * 1.38f,
        g_state.floor_y + 0.48f,
        head_p.z + h_fwd.z * 1.38f
    };
    register_or_update_platform_locked(9003, 3, bed_c, 0.48f, 0.34f, base_yaw, true);

    set_banner_locked(18, 2.8f);
    if (g_state.spatial_pet_mode && g_state.pet_loco_state != PET_ON_HAND && desk_idx > 0) {
        trigger_jump_to_platform_locked(desk_idx, desk_c, false);
    }
}

// Evaluates any of the 24 full-body skeletal + facial animations in Character-Space!
// Convention in Character Space (+X = Left, +Y = Up, +Z = Forward toward viewer):
//   rx > 0: pitch forward/down | rx < 0: pitch backward/up (raises arms, swings leg forward!)
//   ry > 0: yaw toward Left (+X) | ry < 0: yaw toward Right (-X)
//   rz > 0: roll tilt toward Right (-X) / lift Left (+X) | rz < 0: tilt toward Left (+X)
static CharPose eval_action_pose(int anim_id, float t, bool is_spirit_beast) {
    CharPose p;

    // Base natural arm relaxation for Pikachu (bind pose has arms extended 45 deg forward)
    const float base_arm_rx = is_spirit_beast ? 0.0f : 0.42f;
    const float base_arm_ry = is_spirit_beast ? 0.0f : -0.18f;
    p.larm_rot  = {base_arm_rx,  base_arm_ry, 0.0f};
    p.rarm_rot  = {base_arm_rx, -base_arm_ry, 0.0f};
    p.lfore_rot = {0.0f, is_spirit_beast ? 0.0f : -0.20f, 0.0f};
    p.rfore_rot = {0.0f, is_spirit_beast ? 0.0f :  0.20f, 0.0f};

    switch (anim_id) {
        case 0: { // 01. 灵动待机呼吸 (Idle Alive + Ear Twitch + Tail Sway)
            float br = sinf(t * 2.6f);
            p.waist_offset = {sinf(t * 1.3f) * 0.004f, br * 0.004f, 0.0f};
            p.spine1_rot   = {br * 0.035f, sinf(t * 1.3f) * 0.05f, 0.0f};
            p.spine2_rot   = {-br * 0.045f, 0.0f, sinf(t * 1.3f) * 0.03f};
            p.head_rot     = {sinf(t * 2.1f) * 0.04f, sinf(t * 0.9f) * 0.08f, sinf(t * 1.7f) * 0.05f};
            p.larm_rot.x  += br * 0.06f;
            p.rarm_rot.x  += br * 0.06f;
            // Cute periodic ear twitch every 2.8s
            float tw = powf(fmaxf(0.0f, sinf(t * 2.2f)), 12.0f) * 0.24f;
            p.lear_rot[0]  = {0.0f, 0.0f, -tw};
            p.rear_rot[0]  = {0.0f, 0.0f,  0.05f * sinf(t * 2.6f)};
            for (int k = 0; k < 3; ++k) {
                p.tail_rot[k] = {0.0f, sinf(t * 3.2f - k * 0.55f) * 0.16f, cosf(t * 1.6f) * 0.05f};
            }
            p.eye_tile   = EYE_NORMAL;
            p.mouth_tile = MOUTH_CAT_SMILE;
            break;
        }

        case 1: { // 02. 开心挥手打招呼 (Wave Hello "Pika!")
            float wave = sinf(t * 9.5f);
            float bob  = fabsf(sinf(t * 4.75f));
            p.waist_offset = {0.0f, bob * 0.012f, 0.0f};
            p.spine1_rot   = {0.0f, 0.10f, 0.08f};
            p.head_rot     = {-0.08f, 0.08f, -0.22f + 0.05f * wave};
            // Right arm raised high waving left-right!
            p.rsho_rot     = {-0.35f, 0.0f, -0.25f};
            p.rarm_rot     = {-1.22f, 0.15f, -0.20f + wave * 0.34f};
            p.rfore_rot    = {-0.18f, 0.0f, wave * 0.26f};
            // Left paw resting cutely near tummy
            p.larm_rot     = {0.35f, -0.42f, 0.0f};
            p.lear_rot[0]  = {0.0f, 0.0f, -0.10f + 0.08f * wave};
            p.rear_rot[0]  = {0.0f, 0.0f,  0.14f + 0.08f * wave};
            for (int k = 0; k < 3; ++k) p.tail_rot[k] = {0.0f, sinf(t * 7.0f - k * 0.5f) * 0.25f, 0.0f};
            p.eye_tile   = (fmodf(t, 2.4f) > 1.2f) ? EYE_HAPPY : EYE_NORMAL;
            p.mouth_tile = (bob > 0.55f) ? MOUTH_OPEN_SMILE : MOUTH_CAT_SMILE;
            break;
        }

        case 2: { // 03. 欢呼原地连跳 (Happy Double Jump)
            float cyc = fmodf(t, 1.35f) / 1.35f;
            float y = 0.0f, crouch = 0.0f, air = 0.0f;
            if (cyc < 0.22f) {
                crouch = sinf((cyc / 0.22f) * PI_F);
                y = -0.038f * crouch;
            } else if (cyc < 0.78f) {
                float u = (cyc - 0.22f) / 0.56f;
                air = sinf(u * PI_F);
                y = 0.145f * air;
            } else {
                float u = (cyc - 0.78f) / 0.22f;
                crouch = sinf(u * PI_F) * 0.65f;
                y = -0.022f * crouch;
            }
            p.waist_offset = {0.0f, y, 0.0f};
            p.spine1_rot   = {0.22f * crouch - 0.16f * air, 0.0f, 0.0f};
            p.head_rot     = {-0.22f * air + 0.12f * crouch, 0.0f, 0.0f};
            p.larm_rot     = {base_arm_rx - 1.35f * air + 0.25f * crouch, 0.15f * air,  0.28f * air};
            p.rarm_rot     = {base_arm_rx - 1.35f * air + 0.25f * crouch,-0.15f * air, -0.28f * air};
            p.lthigh_rot   = {-0.55f * crouch + 0.42f * air, 0.0f, 0.0f};
            p.rthigh_rot   = {-0.55f * crouch + 0.42f * air, 0.0f, 0.0f};
            p.lshin_rot    = { 0.85f * crouch + 0.30f * air, 0.0f, 0.0f};
            p.rshin_rot    = { 0.85f * crouch + 0.30f * air, 0.0f, 0.0f};
            p.lfoot_rot    = {-0.30f * crouch + 0.45f * air, 0.0f, 0.0f};
            p.rfoot_rot    = {-0.30f * crouch + 0.45f * air, 0.0f, 0.0f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {0.22f * air - 0.12f * crouch, 0.0f, 0.12f * crouch};
                p.rear_rot[k] = {0.22f * air - 0.12f * crouch, 0.0f,-0.12f * crouch};
                p.tail_rot[k] = {-0.20f * air, sinf(t * 8.0f) * 0.18f, 0.0f};
            }
            p.eye_tile   = (air > 0.3f) ? EYE_HAPPY : EYE_NORMAL;
            p.mouth_tile = (air > 0.2f) ? MOUTH_BIG_LAUGH : MOUTH_CAT_SMILE;
            break;
        }

        case 3: { // 04. 摸头享受撒娇 (Petted Head Bliss)
            float sway = sinf(t * 3.4f);
            p.waist_offset = {sway * 0.008f, -0.010f + fabsf(sway) * 0.005f, 0.012f};
            p.spine1_rot   = {-0.06f, sway * 0.08f, sway * 0.06f};
            p.spine2_rot   = {-0.10f, 0.0f, sway * 0.08f};
            p.head_rot     = {-0.26f, sway * 0.12f, sway * 0.18f};
            p.larm_rot     = {0.25f, -0.52f, 0.10f};
            p.rarm_rot     = {0.25f,  0.52f,-0.10f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {0.10f, 0.0f,  0.22f + 0.04f * sinf(t * 7.0f + k)};
                p.rear_rot[k] = {0.10f, 0.0f, -0.22f - 0.04f * sinf(t * 7.0f + k)};
                p.tail_rot[k] = {0.0f, sinf(t * 9.0f - k * 0.5f) * 0.26f, 0.0f};
            }
            p.eye_tile   = EYE_HAPPY;
            p.mouth_tile = MOUTH_CAT_SMILE;
            p.cheek_tile = CHEEK_WARM_BLUSH;
            p.cheek_glow = 0.45f;
            break;
        }

        case 4: { // 05. 戳肚皮哈哈大笑 (Belly Tickle Laugh)
            float gig = sinf(t * 16.0f);
            float slow = sinf(t * 5.0f);
            p.waist_offset = {slow * 0.010f, -0.018f + fabsf(gig) * 0.010f, -0.010f};
            p.spine1_rot   = {-0.24f + gig * 0.05f, slow * 0.12f, slow * 0.10f};
            p.belly_rot    = {gig * 0.12f, 0.0f, 0.0f};
            p.head_rot     = {-0.22f + gig * 0.06f, slow * 0.15f, slow * 0.14f};
            // Both paws patting belly rapidly!
            p.larm_rot     = {0.32f + gig * 0.25f, -0.55f, 0.0f};
            p.rarm_rot     = {0.32f - gig * 0.25f,  0.55f, 0.0f};
            p.lthigh_rot   = {-0.35f + gig * 0.28f, 0.0f, 0.0f};
            p.rthigh_rot   = {-0.35f - gig * 0.28f, 0.0f, 0.0f};
            for (int k = 0; k < 3; ++k) p.tail_rot[k] = {0.0f, sinf(t * 14.0f - k * 0.4f) * 0.22f, 0.0f};
            p.eye_tile   = EYE_HAPPY;
            p.mouth_tile = MOUTH_BIG_LAUGH;
            p.cheek_tile = CHEEK_WARM_BLUSH;
            break;
        }

        case 5: { // 06. 十万伏特大招 (Thunderbolt 100,000V!)
            float cyc = fmodf(t, 2.8f);
            if (cyc < 0.85f) {
                // Phase 1: Intense Electric Charge Crouch!
                float u = cyc / 0.85f;
                float vib = sinf(t * 48.0f) * 0.035f * u;
                p.waist_offset = {vib * 0.12f, -0.055f * u, -0.02f * u};
                p.spine1_rot   = {0.38f * u, vib, 0.0f};
                p.head_rot     = {0.22f * u, vib, 0.0f};
                p.larm_rot     = {0.55f, -0.45f, 0.0f};
                p.rarm_rot     = {0.55f,  0.45f, 0.0f};
                p.lthigh_rot   = {-0.65f * u, 0.0f, 0.0f};
                p.rthigh_rot   = {-0.65f * u, 0.0f, 0.0f};
                p.lshin_rot    = { 0.95f * u, 0.0f, 0.0f};
                p.rshin_rot    = { 0.95f * u, 0.0f, 0.0f};
                p.eye_tile     = EYE_WINCE;
                p.mouth_tile   = MOUTH_GRIMACE;
                p.cheek_tile   = CHEEK_YELLOW_ZAP;
                p.cheek_glow   = 0.6f + 0.4f * u;
            } else if (cyc < 2.15f) {
                // Phase 2: Mid-Air Full-Power Lightning Unleash ("CHUUUUUU!!")
                float u = (cyc - 0.85f) / 1.30f;
                float hover = sinf(fminf(1.0f, u * 1.4f) * PI_F * 0.65f);
                float vib = sinf(t * 55.0f) * 0.03f;
                p.waist_offset = {vib * 0.08f, 0.14f * hover, 0.0f};
                p.spine1_rot   = {-0.32f, 0.0f, 0.0f};
                p.spine2_rot   = {-0.22f, 0.0f, 0.0f};
                p.head_rot     = {-0.38f + vib, 0.0f, 0.0f};
                p.larm_rot     = {-0.85f,  0.45f,  0.45f};
                p.rarm_rot     = {-0.85f, -0.45f, -0.45f};
                p.lthigh_rot   = {0.45f, 0.0f,  0.18f};
                p.rthigh_rot   = {0.45f, 0.0f, -0.18f};
                for (int k = 0; k < 3; ++k) {
                    p.lear_rot[k] = {-0.18f, 0.0f, -0.12f};
                    p.rear_rot[k] = {-0.18f, 0.0f,  0.12f};
                    p.tail_rot[k] = {-0.25f, sinf(t * 28.0f - k) * 0.25f, 0.0f};
                }
                p.eye_tile   = (u < 0.35f) ? EYE_ANGRY : EYE_WINCE;
                p.mouth_tile = MOUTH_BIG_LAUGH;
                p.cheek_tile = CHEEK_WHITE_BOLT;
                p.cheek_glow = 1.35f;
            } else {
                // Phase 3: Heroic Landing
                float u = (cyc - 2.15f) / 0.65f;
                float settle = sinf(u * PI_F) * (1.0f - u);
                p.waist_offset = {0.0f, -0.025f * settle, 0.0f};
                p.spine1_rot   = {0.15f * settle, 0.0f, 0.0f};
                p.eye_tile     = EYE_ANGRY;
                p.mouth_tile   = MOUTH_CAT_SMILE;
                p.cheek_tile   = CHEEK_YELLOW_ZAP;
                p.cheek_glow   = 0.35f;
            }
            break;
        }

        case 6: { // 07. 铁尾回旋劈击 (Iron Tail 360° Slam!)
            float cyc = fmodf(t, 2.0f) / 2.0f;
            p.iron_tail_glow = 1.0f;
            if (cyc < 0.25f) {
                float u = cyc / 0.25f;
                p.waist_offset = {0.0f, -0.04f * u, 0.0f};
                p.waist_rot    = {0.25f * u, -0.45f * u, 0.0f};
                p.eye_tile     = EYE_ANGRY;
                p.mouth_tile   = MOUTH_GRIMACE;
            } else if (cyc < 0.75f) {
                float u = (cyc - 0.25f) / 0.50f;
                float arc = sinf(u * PI_F);
                // Full 360° aerial front-diagonal spin whip!
                p.waist_offset = {0.0f, 0.16f * arc, 0.04f * sinf(u * PI_F)};
                p.waist_rot    = {u * 2.0f * PI_F, sinf(u * PI_F) * 0.55f, 0.0f};
                p.larm_rot     = {-0.65f, 0.2f, 0.3f};
                p.rarm_rot     = {-0.65f,-0.2f,-0.3f};
                for (int k = 0; k < 3; ++k) p.tail_rot[k] = {-0.38f * arc, 0.0f, 0.0f};
                p.eye_tile     = EYE_ANGRY;
                p.mouth_tile   = MOUTH_BIG_LAUGH;
            } else {
                float u = (cyc - 0.75f) / 0.25f;
                float bounce = (1.0f - u);
                p.waist_offset = {0.0f, -0.025f * bounce, 0.0f};
                for (int k = 0; k < 3; ++k) p.tail_rot[k] = {0.28f * bounce, 0.0f, 0.0f};
                p.eye_tile     = EYE_ANGRY;
                p.mouth_tile   = MOUTH_OPEN_SMILE;
            }
            break;
        }

        case 7: { // 08. 电球蓄力发射 (Electro Ball Toss)
            float cyc = fmodf(t, 2.2f);
            if (cyc < 1.2f) {
                float u = cyc / 1.2f;
                p.waist_offset = {0.0f, -0.02f * u, 0.0f};
                p.spine1_rot   = {0.15f * u, 0.0f, 0.0f};
                // Bring both paws & tail forward/up to channel plasma sphere!
                p.larm_rot     = {-0.35f, -0.52f, 0.0f};
                p.rarm_rot     = {-0.35f,  0.52f, 0.0f};
                for (int k = 0; k < 3; ++k) p.tail_rot[k] = {-0.48f * u, sinf(t * 22.0f) * 0.14f, 0.0f};
                p.eye_tile     = EYE_ANGRY;
                p.mouth_tile   = MOUTH_GRIMACE;
                p.cheek_tile   = CHEEK_YELLOW_ZAP;
                p.cheek_glow   = 0.85f * u;
            } else {
                float u = fminf(1.0f, (cyc - 1.2f) / 0.55f);
                p.waist_rot    = {0.0f, u * 2.0f * PI_F, 0.0f};
                p.waist_offset = {0.0f, sinf(u * PI_F) * 0.08f, 0.03f * sinf(u * PI_F)};
                p.larm_rot     = {-0.75f, 0.3f, 0.2f};
                p.rarm_rot     = {-0.75f,-0.3f,-0.2f};
                p.eye_tile     = EYE_HAPPY;
                p.mouth_tile   = MOUTH_BIG_LAUGH;
                p.cheek_tile   = CHEEK_WHITE_BOLT;
                p.cheek_glow   = 0.6f * (1.0f - u);
            }
            break;
        }

        case 8: { // 09. 电光一闪冲刺 (Quick Attack Zig-Zag!)
            float ph = t * 5.2f;
            float zx = sinf(ph) * 0.16f;
            float zz = sinf(ph * 2.0f) * 0.07f;
            float vx = cosf(ph);
            p.waist_offset = {zx, -0.045f + fabsf(sinf(ph * 2.0f)) * 0.035f, zz};
            p.waist_rot    = {0.58f, vx * 0.65f, -vx * 0.28f};
            p.head_rot     = {-0.42f, 0.0f, 0.0f};
            float stride = sinf(ph * 2.0f);
            p.larm_rot     = {-0.35f + stride * 0.65f, 0.0f, 0.0f};
            p.rarm_rot     = {-0.35f - stride * 0.65f, 0.0f, 0.0f};
            p.lthigh_rot   = {-stride * 0.70f, 0.0f, 0.0f};
            p.rthigh_rot   = { stride * 0.70f, 0.0f, 0.0f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {0.32f, 0.0f, 0.0f};
                p.rear_rot[k] = {0.32f, 0.0f, 0.0f};
                p.tail_rot[k] = {-0.34f + k * 0.10f, -vx * 0.28f, 0.0f};
            }
            p.eye_tile   = EYE_ANGRY;
            p.mouth_tile = MOUTH_GRIMACE;
            break;
        }

        case 9: { // 10. 伏特攻击冲锋 (Volt Tackle Golden Shield Rush!)
            float rush = sinf(t * 9.0f);
            p.waist_offset = {0.0f, 0.04f + rush * 0.02f, sinf(t * 3.5f) * 0.09f};
            p.waist_rot    = {0.68f, 0.0f, sinf(t * 6.0f) * 0.08f};
            p.head_rot     = {-0.48f, 0.0f, 0.0f};
            p.larm_rot     = {0.75f, 0.2f,  0.25f};
            p.rarm_rot     = {0.75f,-0.2f, -0.25f};
            p.lthigh_rot   = {0.55f + rush * 0.35f, 0.0f, 0.0f};
            p.rthigh_rot   = {0.55f - rush * 0.35f, 0.0f, 0.0f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {0.38f, 0.0f, 0.0f};
                p.rear_rot[k] = {0.38f, 0.0f, 0.0f};
                p.tail_rot[k] = {-0.38f + k * 0.11f - rush * 0.05f, rush * 0.20f, 0.0f};
            }
            p.eye_tile   = EYE_ANGRY;
            p.mouth_tile = MOUTH_BIG_LAUGH;
            p.cheek_tile = CHEEK_WHITE_BOLT;
            p.cheek_glow = 1.2f;
            break;
        }

        case 10: { // 11. 投喂捧吃树果 (Catch & Munch Oran Berry!)
            float cyc = fmodf(t, 3.4f);
            if (cyc < 0.55f) {
                // Reach arms out eagerly to catch the incoming berry!
                float u = cyc / 0.55f;
                p.waist_offset = {0.0f, sinf(u * PI_F) * 0.035f, 0.02f * u};
                p.head_rot     = {-0.18f, 0.0f, 0.0f};
                p.larm_rot     = {-0.42f * u, -0.45f * u, 0.0f};
                p.rarm_rot     = {-0.42f * u,  0.45f * u, 0.0f};
                p.eye_tile     = EYE_NORMAL;
                p.mouth_tile   = MOUTH_SURPRISE_O;
            } else if (cyc < 2.45f) {
                // Hold berry snugly between both paws right at mouth & munch 4 bites!
                float chew = sinf((cyc - 0.55f) * 14.0f);
                p.waist_offset = {0.0f, -0.012f + fabsf(chew) * 0.006f, 0.0f};
                p.spine2_rot   = {0.14f + chew * 0.04f, 0.0f, 0.0f};
                p.head_rot     = {0.16f + chew * 0.07f, 0.0f, sinf(cyc * 4.0f) * 0.08f};
                p.larm_rot     = {-0.28f, -0.62f, 0.0f};
                p.lfore_rot    = {-0.22f, -0.45f, 0.0f};
                p.rarm_rot     = {-0.28f,  0.62f, 0.0f};
                p.rfore_rot    = {-0.22f,  0.45f, 0.0f};
                for (int k = 0; k < 3; ++k) p.tail_rot[k] = {0.0f, sinf(t * 10.0f - k * 0.4f) * 0.24f, 0.0f};
                p.eye_tile     = EYE_HAPPY;
                p.mouth_tile   = (chew > 0.1f) ? MOUTH_SURPRISE_O : MOUTH_CAT_SMILE;
                p.cheek_tile   = CHEEK_WARM_BLUSH;
            } else {
                // Joyful celebration hop after finishing berry!
                float u = (cyc - 2.45f) / 0.95f;
                float hop = fabsf(sinf(u * PI_F * 2.0f));
                p.waist_offset = {0.0f, hop * 0.055f, 0.0f};
                p.larm_rot     = {-1.15f * hop, 0.0f,  0.25f};
                p.rarm_rot     = {-1.15f * hop, 0.0f, -0.25f};
                p.eye_tile     = EYE_HAPPY;
                p.mouth_tile   = MOUTH_BIG_LAUGH;
                p.cheek_tile   = CHEEK_WARM_BLUSH;
            }
            break;
        }

        case 11: { // 12. 打瞌睡点头蜷眠 (Sleepy Nod & Curl Nap)
            if (t < 1.8f) {
                // Drowsy head nodding twice
                float nod = powf(fmaxf(0.0f, sinf(t * 3.5f)), 2.0f);
                p.spine1_rot   = {0.14f * nod, 0.0f, 0.0f};
                p.head_rot     = {0.36f * nod, 0.0f, 0.06f * sinf(t * 1.8f)};
                p.lear_rot[0]  = {0.0f, 0.0f,  0.22f};
                p.rear_rot[0]  = {0.0f, 0.0f, -0.22f};
                p.eye_tile     = (nod > 0.5f) ? EYE_CLOSED : EYE_HALF_LID;
                p.mouth_tile   = (nod > 0.6f) ? MOUTH_SURPRISE_O : MOUTH_CAT_SMILE;
            } else {
                // Curled peacefully asleep with slow gentle breathing
                float u = clampf((t - 1.8f) / 0.6f, 0.0f, 1.0f);
                float slp_br = sinf(t * 1.6f);
                p.waist_offset = {0.0f, -0.072f * u + slp_br * 0.004f, 0.0f};
                p.waist_rot    = {0.42f * u, 0.0f, 0.14f * u};
                p.spine1_rot   = {0.22f * u + slp_br * 0.04f, 0.15f * u, 0.0f};
                p.head_rot     = {0.15f * u, 0.28f * u, -0.18f * u};
                p.larm_rot     = {0.20f, -0.58f, 0.0f};
                p.rarm_rot     = {0.20f,  0.58f, 0.0f};
                p.lthigh_rot   = {-0.85f * u, 0.0f, 0.0f};
                p.rthigh_rot   = {-0.85f * u, 0.0f, 0.0f};
                p.lshin_rot    = { 1.10f * u, 0.0f, 0.0f};
                p.rshin_rot    = { 1.10f * u, 0.0f, 0.0f};
                for (int k = 0; k < 3; ++k) {
                    p.lear_rot[k] = {0.14f * u, 0.0f,  0.28f * u};
                    p.rear_rot[k] = {0.14f * u, 0.0f, -0.28f * u};
                    p.tail_rot[k] = {(-0.24f + k * 0.07f) * u, 0.35f * u, 0.0f};
                }
                p.eye_tile   = EYE_CLOSED;
                p.mouth_tile = (slp_br > 0.6f) ? MOUTH_SURPRISE_O : MOUTH_CAT_SMILE;
            }
            break;
        }

        case 12: { // 13. 惊醒激灵抖毛 (Startled Wake & Full-Body Fluffy Shake!)
            float cyc = fmodf(t, 2.0f);
            if (cyc < 0.38f) {
                float u = cyc / 0.38f;
                float pop = sinf(u * PI_F);
                p.waist_offset = {0.0f, 0.075f * pop, -0.02f * pop};
                p.larm_rot     = {-0.85f * pop, 0.3f,  0.3f};
                p.rarm_rot     = {-0.85f * pop,-0.3f, -0.3f};
                p.lear_rot[0]  = {-0.18f * pop, 0.0f, -0.15f * pop};
                p.rear_rot[0]  = {-0.18f * pop, 0.0f,  0.15f * pop};
                p.eye_tile     = EYE_NORMAL;
                p.mouth_tile   = MOUTH_SURPRISE_O;
            } else if (cyc < 1.55f) {
                // Rapid phase-propagating shake from Head -> Spine -> Hips -> Tail!
                float u = (cyc - 0.38f) / 1.17f;
                float env = sinf(u * PI_F);
                float w = t * 38.0f;
                p.head_rot     = {0.08f, sinf(w) * 0.32f * env, cosf(w) * 0.38f * env};
                p.spine2_rot   = {0.0f,  sinf(w - 0.7f) * 0.24f * env, cosf(w - 0.7f) * 0.25f * env};
                p.spine1_rot   = {0.0f,  sinf(w - 1.4f) * 0.20f * env, 0.0f};
                p.hips_rot     = {0.0f,  sinf(w - 2.1f) * 0.26f * env, 0.0f};
                for (int k = 0; k < 3; ++k) {
                    p.lear_rot[k] = {0.0f, 0.0f, cosf(w - k * 0.4f) * 0.28f * env};
                    p.rear_rot[k] = {0.0f, 0.0f, cosf(w - k * 0.4f) * 0.28f * env};
                    p.tail_rot[k] = {0.0f, sinf(w - 2.6f - k * 0.5f) * 0.36f * env, 0.0f};
                }
                p.eye_tile   = EYE_WINCE;
                p.mouth_tile = MOUTH_CAT_SMILE;
            } else {
                p.eye_tile   = EYE_NORMAL;
                p.mouth_tile = MOUTH_OPEN_SMILE;
            }
            break;
        }

        case 13: { // 14. 歪头好奇观察 (Curious Head-Tilt Sniff)
            float tilt = clampf(sinf(t * 2.2f) * 1.4f, -1.0f, 1.0f);
            float sniff = sinf(t * 12.0f) * 0.03f;
            p.waist_offset = {tilt * 0.015f, 0.0f, 0.025f};
            p.spine1_rot   = {0.14f, tilt * 0.10f, 0.0f};
            p.spine2_rot   = {0.10f, 0.0f, tilt * 0.12f};
            p.head_rot     = {-0.14f + sniff, tilt * 0.12f, tilt * 0.46f}; // Big 26° cute head tilt!
            // Asymmetric inquisitive ears: one perks up, the other tilts!
            p.lear_rot[0]  = {0.0f, 0.0f, (tilt > 0) ? 0.26f : -0.10f};
            p.rear_rot[0]  = {0.0f, 0.0f, (tilt < 0) ? -0.26f : 0.10f};
            p.larm_rot     = {0.28f, -0.42f, 0.0f};
            p.rarm_rot     = {0.28f,  0.42f, 0.0f};
            for (int k = 0; k < 3; ++k) p.tail_rot[k] = {0.0f, sinf(t * 3.5f - k * 0.5f) * 0.18f, 0.0f};
            p.eye_tile   = EYE_NORMAL;
            p.mouth_tile = (fabsf(tilt) > 0.75f) ? MOUTH_SURPRISE_O : MOUTH_CAT_SMILE;
            break;
        }

        case 14: { // 15. 卖萌比耶眨眼 (Cute Pose & Peace Wink!)
            float bounce = sinf(t * 4.2f);
            p.waist_offset = {0.012f, fabsf(bounce) * 0.015f, 0.0f};
            p.waist_rot    = {0.0f, -0.12f, -0.10f};
            p.head_rot     = {-0.10f, 0.14f, -0.32f + bounce * 0.04f};
            // Iconic right paw held right beside rosy cheek, left arm outstretched!
            p.rarm_rot     = {-0.95f, 0.35f, -0.18f + bounce * 0.08f};
            p.rfore_rot    = {-0.35f, 0.25f, 0.0f};
            p.larm_rot     = {-0.25f, 0.35f, 0.35f};
            // Pop left heel cutely!
            p.lthigh_rot   = {-0.38f, 0.0f, 0.15f};
            p.lshin_rot    = { 0.52f, 0.0f, 0.0f};
            for (int k = 0; k < 3; ++k) p.tail_rot[k] = {0.0f, 0.25f + bounce * 0.18f, 0.0f};
            p.eye_tile     = EYE_HAPPY;
            p.mouth_tile   = MOUTH_OPEN_SMILE;
            p.cheek_tile   = CHEEK_WARM_BLUSH;
            break;
        }

        case 15: { // 16. 四足欢快小跑 (True Non-Humanoid Quadruped Gallop Cycle!)
            float g = t * 8.5f;
            float s1 = sinf(g);
            float c1 = cosf(g);
            p.waist_offset = {0.0f, -0.052f + fabsf(c1) * 0.032f, sinf(t * 2.5f) * 0.03f};
            // Pitch body horizontal onto all four limbs!
            p.waist_rot    = {0.66f + c1 * 0.12f, 0.0f, 0.0f};
            p.spine1_rot   = {-0.10f * c1, 0.0f, 0.0f};
            p.head_rot     = {-0.54f - c1 * 0.08f, 0.0f, 0.0f};
            // Bounding quadruped gait: front paws reach & push opposite to hind legs!
            p.larm_rot     = {-0.45f + s1 * 0.58f, 0.0f, 0.0f};
            p.rarm_rot     = {-0.45f + sinf(g + 0.55f) * 0.58f, 0.0f, 0.0f};
            p.lthigh_rot   = {-s1 * 0.65f, 0.0f, 0.0f};
            p.rthigh_rot   = {-sinf(g + 0.55f) * 0.65f, 0.0f, 0.0f};
            p.lshin_rot    = {0.35f + fmaxf(0.0f, s1) * 0.45f, 0.0f, 0.0f};
            p.rshin_rot    = {0.35f + fmaxf(0.0f, sinf(g + 0.55f)) * 0.45f, 0.0f, 0.0f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {0.26f + c1 * 0.08f, 0.0f, 0.0f};
                p.rear_rot[k] = {0.26f + c1 * 0.08f, 0.0f, 0.0f};
                p.tail_rot[k] = {-0.38f + k * 0.11f - c1 * 0.07f, 0.0f, 0.0f};
            }
            p.eye_tile   = EYE_NORMAL;
            p.mouth_tile = MOUTH_OPEN_SMILE;
            break;
        }

        case 16: { // 17. 双足俏皮散步 (Bipedal Waddle Walk)
            float w = t * 5.8f;
            float sw = sinf(w);
            p.waist_offset = {sw * 0.016f, fabsf(cosf(w)) * 0.018f, 0.0f};
            p.waist_rot    = {0.04f, -sw * 0.12f, sw * 0.10f};
            p.head_rot     = {0.0f, sw * 0.08f, -sw * 0.08f};
            p.lthigh_rot   = {-sw * 0.55f, 0.0f, 0.0f};
            p.rthigh_rot   = { sw * 0.55f, 0.0f, 0.0f};
            p.lshin_rot    = {fmaxf(0.0f,  sw) * 0.55f, 0.0f, 0.0f};
            p.rshin_rot    = {fmaxf(0.0f, -sw) * 0.55f, 0.0f, 0.0f};
            p.larm_rot     = {base_arm_rx + sw * 0.48f, base_arm_ry, 0.0f};
            p.rarm_rot     = {base_arm_rx - sw * 0.48f,-base_arm_ry, 0.0f};
            for (int k = 0; k < 3; ++k) p.tail_rot[k] = {0.0f, sw * 0.24f, 0.0f};
            p.eye_tile   = EYE_NORMAL;
            p.mouth_tile = MOUTH_CAT_SMILE;
            break;
        }

        case 17: { // 18. 开心律动热舞 (Happy Dance Groove!)
            float beat = t * 6.4f;
            float side = sinf(beat);
            float pump = fabsf(sinf(beat * 2.0f));
            p.waist_offset = {side * 0.032f, -0.015f + pump * 0.028f, 0.0f};
            p.hips_rot     = {0.0f, side * 0.28f, -side * 0.18f};
            p.spine1_rot   = {0.0f, -side * 0.15f, side * 0.14f};
            p.head_rot     = {-0.08f * pump, side * 0.18f, -side * 0.20f};
            // Alternating upbeat paw pumps!
            float la = fmaxf(0.0f,  side);
            float ra = fmaxf(0.0f, -side);
            p.larm_rot     = {base_arm_rx - 1.30f * la, 0.0f,  0.25f * la};
            p.rarm_rot     = {base_arm_rx - 1.30f * ra, 0.0f, -0.25f * ra};
            p.lthigh_rot   = {-0.35f * ra, 0.0f, 0.10f * side};
            p.rthigh_rot   = {-0.35f * la, 0.0f, 0.10f * side};
            for (int k = 0; k < 3; ++k) {
                p.tail_rot[k] = {cosf(beat * 2.0f) * 0.10f, side * 0.32f, 0.0f};
            }
            p.eye_tile   = EYE_HAPPY;
            p.mouth_tile = (pump > 0.5f) ? MOUTH_BIG_LAUGH : MOUTH_OPEN_SMILE;
            break;
        }

        case 18: { // 19. 360°后空翻特技 (Backflip Sommersault!)
            float cyc = fmodf(t, 1.9f) / 1.9f;
            if (cyc < 0.24f) {
                float u = sinf((cyc / 0.24f) * PI_F * 0.5f);
                p.waist_offset = {0.0f, -0.048f * u, 0.0f};
                p.spine1_rot   = {0.32f * u, 0.0f, 0.0f};
                p.lthigh_rot   = {-0.65f * u, 0.0f, 0.0f};
                p.rthigh_rot   = {-0.65f * u, 0.0f, 0.0f};
                p.lshin_rot    = { 0.90f * u, 0.0f, 0.0f};
                p.rshin_rot    = { 0.90f * u, 0.0f, 0.0f};
            } else if (cyc < 0.80f) {
                float u = (cyc - 0.24f) / 0.56f;
                float air = sinf(u * PI_F);
                p.waist_offset = {0.0f, 0.18f * air, -0.02f * air};
                p.waist_rot    = {-u * 2.0f * PI_F, 0.0f, 0.0f}; // Clean 360° backward flip!
                p.larm_rot     = {-0.55f, -0.3f, 0.0f};
                p.rarm_rot     = {-0.55f,  0.3f, 0.0f};
                p.lthigh_rot   = {-0.75f * air, 0.0f, 0.0f};
                p.rthigh_rot   = {-0.75f * air, 0.0f, 0.0f};
                p.lshin_rot    = { 0.85f * air, 0.0f, 0.0f};
                p.rshin_rot    = { 0.85f * air, 0.0f, 0.0f};
                p.eye_tile     = EYE_HAPPY;
                p.mouth_tile   = MOUTH_BIG_LAUGH;
            } else {
                float u = (cyc - 0.80f) / 0.20f;
                float b = sinf(u * PI_F);
                p.waist_offset = {0.0f, -0.032f * b, 0.0f};
                p.larm_rot     = {-0.95f * (1.0f - u), 0.3f,  0.3f};
                p.rarm_rot     = {-0.95f * (1.0f - u),-0.3f, -0.3f};
                p.eye_tile     = EYE_HAPPY;
                p.mouth_tile   = MOUTH_OPEN_SMILE;
            }
            break;
        }

        case 19: { // 20. 生气鼓脸跺脚 (Angry Stomp & Cheek Sparks!)
            float st = sinf(t * 15.0f);
            float ls = fmaxf(0.0f,  st);
            float rs = fmaxf(0.0f, -st);
            p.waist_offset = {st * 0.008f, -0.015f + fabsf(st) * 0.012f, 0.015f};
            p.spine1_rot   = {0.16f, -st * 0.08f, st * 0.08f};
            p.head_rot     = {0.12f, 0.0f, 0.0f};
            // Clenched arms pumped at sides + rapid left/right foot stomping!
            p.larm_rot     = {0.55f,  0.22f,  0.28f};
            p.rarm_rot     = {0.55f, -0.22f, -0.28f};
            p.lthigh_rot   = {-0.65f * ls, 0.0f, 0.0f};
            p.lshin_rot    = { 0.55f * ls, 0.0f, 0.0f};
            p.rthigh_rot   = {-0.65f * rs, 0.0f, 0.0f};
            p.rshin_rot    = { 0.55f * rs, 0.0f, 0.0f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {0.14f, 0.0f, -0.14f};
                p.rear_rot[k] = {0.14f, 0.0f,  0.14f};
                p.tail_rot[k] = {-0.15f, st * 0.25f, 0.0f};
            }
            p.eye_tile   = EYE_ANGRY;
            p.mouth_tile = MOUTH_GRIMACE;
            p.cheek_tile = CHEEK_YELLOW_ZAP;
            p.cheek_glow = 0.75f;
            break;
        }

        case 20: { // 21. 委屈垂耳低头 (Sad / Apologetic Droop)
            float fid = sinf(t * 4.5f);
            p.waist_offset = {0.0f, -0.022f, -0.015f};
            p.spine1_rot   = {0.22f, 0.0f, 0.0f};
            p.spine2_rot   = {0.16f, 0.0f, 0.0f};
            p.head_rot     = {0.28f, sinf(t * 1.4f) * 0.10f, 0.0f};
            // Fidgeting paws shyly together in front of tummy
            p.larm_rot     = {0.28f, -0.58f + fid * 0.06f, 0.0f};
            p.rarm_rot     = {0.28f,  0.58f - fid * 0.06f, 0.0f};
            // Ears drooped completely flat outward/downward!
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {0.12f, 0.0f,  0.36f};
                p.rear_rot[k] = {0.12f, 0.0f, -0.36f};
                p.tail_rot[k] = {0.32f, sinf(t * 1.8f) * 0.06f, 0.0f};
            }
            p.eye_tile   = EYE_SAD;
            p.mouth_tile = MOUTH_SAD_FROWN;
            break;
        }

        case 21: { // 22. 受击晕眩转星 (Dizzy Wobble + 3D Orbiting Stars!)
            float w = t * 4.6f;
            p.waist_offset = {cosf(w) * 0.022f, -0.018f, sinf(w) * 0.022f};
            p.spine1_rot   = {sinf(w) * 0.22f, 0.0f, cosf(w) * 0.22f};
            p.head_rot     = {sinf(w + 0.8f) * 0.30f, 0.0f, cosf(w + 0.8f) * 0.32f};
            p.larm_rot     = {0.15f, 0.25f,  0.35f + sinf(w) * 0.20f};
            p.rarm_rot     = {0.15f,-0.25f, -0.35f + sinf(w) * 0.20f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {0.0f, 0.0f,  0.24f};
                p.rear_rot[k] = {0.0f, 0.0f, -0.24f};
            }
            p.eye_tile   = EYE_WINCE;
            p.mouth_tile = MOUTH_SURPRISE_O;
            break;
        }

        case 22: { // 23. 摇尾讨好求摸 (Excited Tail Wag & Beg!)
            float wag = sinf(t * 15.0f);
            float pant = sinf(t * 6.0f);
            p.waist_offset = {0.0f, -0.026f + fabsf(pant) * 0.008f, 0.022f};
            p.spine1_rot   = {0.18f, 0.0f, 0.0f};
            p.head_rot     = {-0.30f, wag * 0.04f, sinf(t * 2.5f) * 0.12f};
            // Paws held up eagerly at chest like a begging puppy!
            p.larm_rot     = {-0.18f, -0.46f, 0.0f};
            p.lfore_rot    = { 0.45f,  0.0f,  0.0f};
            p.rarm_rot     = {-0.18f,  0.46f, 0.0f};
            p.rfore_rot    = { 0.45f,  0.0f,  0.0f};
            p.hips_rot     = {0.0f, wag * 0.14f, 0.0f};
            for (int k = 0; k < 3; ++k) {
                p.tail_rot[k] = {-0.10f, sinf(t * 15.0f - k * 0.45f) * 0.36f, 0.0f};
            }
            p.eye_tile   = EYE_NORMAL;
            p.mouth_tile = (pant > 0.0f) ? MOUTH_OPEN_SMILE : MOUTH_CAT_SMILE;
            p.cheek_tile = CHEEK_WARM_BLUSH;
            break;
        }

        case 23: // 24. 精灵球登场演出 (PokéBall Wobble -> Open -> Materialize Leap!)
        default: {
            float cyc = fmodf(t, 3.6f);
            if (cyc < 1.15f) {
                // Inside wobbling PokéBall!
                p.summon_scale = 0.02f;
                p.summon_flash = 1.0f;
            } else if (cyc < 2.25f) {
                float u = (cyc - 1.15f) / 1.10f;
                p.summon_scale = smoothstepf(0.0f, 0.55f, u);
                p.summon_flash = fmaxf(0.0f, 1.0f - u * 1.45f);
                float arc = sinf(u * PI_F);
                p.waist_offset = {0.0f, 0.16f * arc, 0.03f * u};
                p.waist_rot    = {0.0f, (1.0f - u) * 2.0f * PI_F, 0.0f};
                p.larm_rot     = {-1.25f * arc, 0.25f,  0.35f};
                p.rarm_rot     = {-1.25f * arc,-0.25f, -0.35f};
                p.eye_tile     = EYE_HAPPY;
                p.mouth_tile   = MOUTH_BIG_LAUGH;
            } else {
                float u = (cyc - 2.25f) / 1.35f;
                float wv = sinf(u * 10.0f);
                p.rarm_rot   = {-1.18f, 0.15f, -0.20f + wv * 0.30f};
                p.head_rot   = {-0.10f, 0.0f, -0.18f};
                p.eye_tile   = EYE_HAPPY;
                p.mouth_tile = MOUTH_OPEN_SMILE;
            }
            break;
        }
    }
    return p;
}

// Evaluates a single Bare-Hand / Fingertip Affection Pose so mode switches crossfade with 100% C1 smoothness!
static void apply_single_aff_pose(CharPose& cur_p, int mode, int av, float t, float lx, float ly, float lz, float w) {
    switch (mode) {
        case AFF_CHEEK_PALM_NUZZLE: {
            float side = (lx >= 0.0f) ? 1.0f : -1.0f;
            float rub  = (av % 3 == 1) ? sinf(t * 5.2f) : (sinf(t * 2.4f) * 0.35f);
            cur_p.waist_offset.x += clampf(lx - side * 0.075f, -0.085f, 0.085f) * w;
            cur_p.waist_offset.z += clampf(lz - 0.07f, -0.035f, 0.075f) * w;
            cur_p.waist_offset.y += (clampf(ly - 0.33f, -0.045f, 0.030f) + rub * 0.008f) * w;

            cur_p.spine1_rot.z   -= side * 0.15f * w;
            cur_p.spine2_rot.z   -= side * 0.13f * w;
            cur_p.head_rot.z     -= side * (0.34f + 0.05f * rub) * w;
            cur_p.head_rot.y     += side * (0.18f + 0.07f * rub) * w;
            cur_p.head_rot.x     += (-0.08f + 0.07f * rub) * w;

            if (av % 3 == 2) {
                cur_p.larm_rot = v3_lerp(cur_p.larm_rot, {-0.45f, -0.35f + side * 0.25f,  0.15f}, w);
                cur_p.rarm_rot = v3_lerp(cur_p.rarm_rot, {-0.45f,  0.35f + side * 0.25f, -0.15f}, w);
            } else if (side > 0.0f) {
                cur_p.larm_rot = v3_lerp(cur_p.larm_rot, {-0.38f, -0.22f, 0.18f}, w * 0.85f);
            } else {
                cur_p.rarm_rot = v3_lerp(cur_p.rarm_rot, {-0.38f,  0.22f,-0.18f}, w * 0.85f);
            }

            for (int k = 0; k < 3; ++k) {
                if (side > 0.0f) {
                    cur_p.lear_rot[k].x += 0.32f * w;
                    cur_p.lear_rot[k].z += 0.34f * w;
                    cur_p.rear_rot[k].z -= 0.08f * sinf(t * 5.0f) * w;
                } else {
                    cur_p.rear_rot[k].x += 0.32f * w;
                    cur_p.rear_rot[k].z -= 0.34f * w;
                    cur_p.lear_rot[k].z += 0.08f * sinf(t * 5.0f) * w;
                }
                cur_p.tail_rot[k].y += sinf(t * 10.0f - k * 0.45f) * 0.26f * w;
            }
            cur_p.eye_tile   = EYE_HAPPY;
            cur_p.mouth_tile = (av % 2 == 0) ? MOUTH_CAT_SMILE : MOUTH_OPEN_SMILE;
            cur_p.cheek_glow = fmaxf(cur_p.cheek_glow, 0.45f * w);
            break;
        }

        case AFF_CHIN_SCRATCH: {
            float purr = sinf(t * 10.5f);
            cur_p.waist_offset.z += 0.030f * w;
            cur_p.spine1_rot.x   -= 0.15f * w;
            cur_p.head_rot.x     -= (0.42f + 0.03f * purr) * w;
            cur_p.head_rot.z     += sinf(t * 4.5f) * 0.12f * w;
            cur_p.larm_rot        = v3_lerp(cur_p.larm_rot, {0.10f, -0.45f, 0.0f}, w * 0.8f);
            cur_p.rarm_rot        = v3_lerp(cur_p.rarm_rot, {0.10f,  0.45f, 0.0f}, w * 0.8f);
            cur_p.lthigh_rot.x   -= fmaxf(0.0f, purr) * 0.22f * w;
            for (int k = 0; k < 3; ++k) {
                cur_p.lear_rot[k].x += 0.22f * w;
                cur_p.rear_rot[k].x += 0.22f * w;
                cur_p.tail_rot[k].y += sinf(t * 12.0f - k * 0.4f) * 0.28f * w;
            }
            cur_p.eye_tile   = EYE_HAPPY;
            cur_p.mouth_tile = MOUTH_OPEN_SMILE;
            break;
        }

        case AFF_FINGER_SNIFF_BOOP: {
            float sniff = sinf(t * 14.0f);
            float tilt  = ((av & 1) ? 1.0f : -1.0f) * (0.20f + 0.05f * sinf(t * 3.0f));
            cur_p.waist_offset.z += clampf(lz - 0.13f, -0.02f, 0.075f) * w;
            cur_p.waist_offset.x += clampf(lx * 0.50f, -0.055f, 0.055f) * w;
            cur_p.spine1_rot.x   += 0.20f * w;
            cur_p.head_rot.x     += (clampf((0.33f - ly) * 1.5f, -0.34f, 0.28f) + sniff * 0.020f) * w;
            cur_p.head_rot.y     += clampf(lx * 2.0f, -0.42f, 0.42f) * w;
            cur_p.head_rot.z     += tilt * w;
            for (int k = 0; k < 3; ++k) {
                cur_p.lear_rot[k].x -= (0.10f + 0.06f * fmaxf(0.0f, sniff)) * w;
                cur_p.rear_rot[k].z -= 0.14f * w;
                cur_p.tail_rot[k].y += sinf(t * 7.5f) * 0.18f * w;
            }
            cur_p.eye_tile   = EYE_NORMAL;
            cur_p.mouth_tile = (sniff > 0.35f) ? MOUTH_SURPRISE_O : MOUTH_CAT_SMILE;
            break;
        }

        case AFF_FINGER_PAW_HUG: {
            float aim_rx = clampf(0.16f - (ly - 0.23f) * 2.9f, -0.95f, 0.58f);
            float sway   = sinf(t * 4.8f) * 0.055f;
            cur_p.waist_offset.z += clampf(lz - 0.16f, -0.02f, 0.068f) * w;
            cur_p.spine1_rot.x   += 0.12f * w;
            cur_p.head_rot.z     += (0.15f + sway) * w;
            cur_p.larm_rot  = v3_lerp(cur_p.larm_rot,  {aim_rx, clampf(-0.48f + lx * 1.6f, -0.75f, 0.18f),  0.16f}, w);
            cur_p.rarm_rot  = v3_lerp(cur_p.rarm_rot,  {aim_rx, clampf( 0.48f + lx * 1.6f, -0.18f, 0.75f), -0.16f}, w);
            cur_p.lfore_rot = v3_lerp(cur_p.lfore_rot, {0.26f, -0.34f, 0.0f}, w);
            cur_p.rfore_rot = v3_lerp(cur_p.rfore_rot, {0.26f,  0.34f, 0.0f}, w);
            for (int k = 0; k < 3; ++k) {
                cur_p.tail_rot[k].y += sinf(t * 11.0f - k * 0.4f) * 0.26f * w;
            }
            cur_p.eye_tile   = EYE_HAPPY;
            cur_p.mouth_tile = MOUTH_OPEN_SMILE;
            break;
        }

        case AFF_FINGER_PAW_TAP: {
            // Playful cat-like finger teasing: tilts head watching your finger & bats/taps at it smoothly!
            float aim_rx = clampf(0.06f - (ly - 0.24f) * 3.0f, -1.08f, 0.55f);
            float swat   = sinf(t * 7.2f) * 0.13f;
            bool use_left = (lx >= -0.01f);
            cur_p.waist_offset.z += clampf(lz - 0.17f, -0.02f, 0.055f) * w;
            cur_p.waist_offset.x += clampf(lx * 0.35f, -0.045f, 0.045f) * w;
            cur_p.head_rot.y     += clampf(lx * 1.8f, -0.38f, 0.38f) * w;
            cur_p.head_rot.x     += clampf((0.30f - ly) * 1.3f, -0.30f, 0.22f) * w;
            cur_p.head_rot.z     += (use_left ? -0.16f : 0.16f) * w;
            if (use_left) {
                cur_p.larm_rot  = v3_lerp(cur_p.larm_rot,  {aim_rx + swat, clampf((lx - 0.06f) * 2.0f, -0.55f, 0.52f), 0.10f}, w);
                cur_p.lfore_rot = v3_lerp(cur_p.lfore_rot, {0.14f, -0.20f, 0.0f}, w);
            } else {
                cur_p.rarm_rot  = v3_lerp(cur_p.rarm_rot,  {aim_rx + swat, clampf((lx + 0.06f) * 2.0f, -0.52f, 0.55f),-0.10f}, w);
                cur_p.rfore_rot = v3_lerp(cur_p.rfore_rot, {0.14f,  0.20f, 0.0f}, w);
            }
            for (int k = 0; k < 3; ++k) cur_p.tail_rot[k].y += sinf(t * 9.5f - k * 0.35f) * 0.24f * w;
            cur_p.eye_tile   = (av & 1) ? EYE_HAPPY : EYE_NORMAL;
            cur_p.mouth_tile = MOUTH_OPEN_SMILE;
            break;
        }

        case AFF_HIGH_FIVE: {
            float aim_rx = clampf(-0.05f - (ly - 0.26f) * 2.8f, -1.20f, 0.35f);
            float hop    = fabsf(sinf(t * 6.5f)) * 0.020f;
            cur_p.waist_offset.y += (0.018f + hop) * w;
            cur_p.waist_offset.z += clampf(lz - 0.16f, 0.0f, 0.065f) * w;
            cur_p.head_rot.x     -= 0.18f * w;
            if (av % 2 == 0) {
                cur_p.larm_rot = v3_lerp(cur_p.larm_rot, {aim_rx, -0.18f + lx * 1.4f,  0.12f}, w);
                cur_p.rarm_rot = v3_lerp(cur_p.rarm_rot, {aim_rx,  0.18f + lx * 1.4f, -0.12f}, w);
            } else if (lx >= 0.0f) {
                cur_p.larm_rot = v3_lerp(cur_p.larm_rot, {aim_rx - 0.08f, clampf((lx - 0.06f) * 2.0f, -0.45f, 0.45f), 0.15f}, w);
            } else {
                cur_p.rarm_rot = v3_lerp(cur_p.rarm_rot, {aim_rx - 0.08f, clampf((lx + 0.06f) * 2.0f, -0.45f, 0.45f),-0.15f}, w);
            }
            for (int k = 0; k < 3; ++k) cur_p.tail_rot[k].y += sinf(t * 12.0f) * 0.28f * w;
            cur_p.eye_tile   = EYE_HAPPY;
            cur_p.mouth_tile = MOUTH_BIG_LAUGH;
            break;
        }

        case AFF_FINGER_SUMO_PUSH: {
            // Smooth, grounded Sumo Push (ZERO high-frequency jitter so model never looks twitchy!)
            if (g_state.sumo_victory_tmr > 0.01f) {
                float hop = fabsf(sinf(t * 8.0f)) * 0.032f;
                cur_p.waist_offset.y += (0.016f + hop) * w;
                cur_p.spine1_rot.x   -= 0.18f * w;
                cur_p.head_rot.x     -= 0.20f * w;
                cur_p.larm_rot  = v3_lerp(cur_p.larm_rot,  {-0.92f, -0.15f,  0.34f}, w);
                cur_p.rarm_rot  = v3_lerp(cur_p.rarm_rot,  {-0.92f,  0.15f, -0.34f}, w);
                cur_p.lfore_rot = v3_lerp(cur_p.lfore_rot, {-0.52f, -0.25f,  0.0f},  w);
                cur_p.rfore_rot = v3_lerp(cur_p.rfore_rot, {-0.52f,  0.25f,  0.0f},  w);
                for (int k = 0; k < 3; ++k) cur_p.tail_rot[k].y += sinf(t * 13.0f - k * 0.4f) * 0.30f * w;
                cur_p.eye_tile   = EYE_HAPPY;
                cur_p.mouth_tile = MOUTH_BIG_LAUGH;
                cur_p.cheek_tile = CHEEK_WARM_BLUSH;
                cur_p.cheek_glow = fmaxf(cur_p.cheek_glow, 0.50f * w);
            } else {
                float strain = g_state.sumo_strain;
                float shove  = (g_state.sumo_burst_tmr > 0.0f)
                               ? sinf(clampf(g_state.sumo_burst_tmr / 0.55f, 0.0f, 1.0f) * PI_F)
                               : 0.0f;
                float effort_sway = sinf(t * 5.8f) * (0.008f + 0.012f * strain);
                float aim_rx = clampf(0.10f - (ly - 0.22f) * 2.8f, -0.88f, 0.50f);
                float fwd_shift = clampf(lz - 0.145f, -0.045f, 0.055f) + 0.038f * shove;

                cur_p.waist_offset.y += (-0.032f - 0.012f * strain + 0.010f * shove) * w;
                cur_p.waist_offset.z += fwd_shift * w;
                cur_p.waist_offset.x += clampf(lx * 0.40f, -0.040f, 0.040f) * w;
                cur_p.spine1_rot.x   += (0.30f + 0.08f * strain + 0.10f * shove) * w;
                cur_p.spine2_rot.x   += (0.14f + 0.05f * strain) * w;
                cur_p.head_rot.x     += (-0.22f + 0.10f * strain + effort_sway) * w;
                cur_p.head_rot.y     += clampf(lx * 1.4f, -0.32f, 0.32f) * w;

                cur_p.lthigh_rot.x   -= (0.42f + 0.08f * strain) * w;
                cur_p.lshin_rot.x    += (0.58f + 0.10f * strain) * w;
                cur_p.rthigh_rot.x   += (0.34f + 0.14f * shove) * w;
                cur_p.rshin_rot.x    += 0.20f * w;

                cur_p.lsho_rot  = v3_lerp(cur_p.lsho_rot,  {-0.20f * shove, 0.0f,  0.10f}, w);
                cur_p.rsho_rot  = v3_lerp(cur_p.rsho_rot,  {-0.20f * shove, 0.0f, -0.10f}, w);
                cur_p.larm_rot  = v3_lerp(cur_p.larm_rot,  {aim_rx - 0.14f * shove, clampf(-0.42f + lx * 1.5f, -0.72f, 0.20f),  0.15f}, w);
                cur_p.rarm_rot  = v3_lerp(cur_p.rarm_rot,  {aim_rx - 0.14f * shove, clampf( 0.42f + lx * 1.5f, -0.20f, 0.72f), -0.15f}, w);
                cur_p.lfore_rot = v3_lerp(cur_p.lfore_rot, {(0.24f - 0.20f * shove) + 0.15f * strain, -0.30f, 0.0f}, w);
                cur_p.rfore_rot = v3_lerp(cur_p.rfore_rot, {(0.24f - 0.20f * shove) + 0.15f * strain,  0.30f, 0.0f}, w);

                for (int k = 0; k < 3; ++k) {
                    cur_p.lear_rot[k].x += (0.22f + 0.12f * strain) * w;
                    cur_p.rear_rot[k].x += (0.22f + 0.12f * strain) * w;
                    cur_p.tail_rot[k].x -= 0.14f * w;
                    cur_p.tail_rot[k].y += sinf(t * 11.0f - k * 0.45f) * 0.18f * w;
                }
                cur_p.eye_tile   = (strain > 0.65f) ? EYE_WINCE : EYE_ANGRY;
                cur_p.mouth_tile = (shove > 0.45f) ? MOUTH_BIG_LAUGH : MOUTH_GRIMACE;
                cur_p.cheek_glow = fmaxf(cur_p.cheek_glow, (0.45f + 0.45f * strain + 0.30f * shove) * w);
            }
            break;
        }

        case AFF_DOG_SHAKE_PAW: {
            // 🐾 训犬握手 / 换手: Obediently sits on hind legs & rests left or right front paw right into your open palm!
            float pat      = sinf(t * 6.2f) * 0.06f;
            bool  use_left = (lx >= 0.015f); // Automatically switches paw ("换手!") when you offer hand on left vs right!
            float aim_rx   = clampf(0.18f - (ly - 0.16f) * 2.7f, -0.88f, 0.52f);

            cur_p.waist_offset.y += -0.044f * w;
            cur_p.waist_offset.z += clampf(lz - 0.14f, -0.02f, 0.055f) * w;
            cur_p.spine1_rot.x   += -0.04f * w;
            cur_p.head_rot.x     += -0.22f * w;
            cur_p.head_rot.z     += (use_left ? -0.14f : 0.14f) * w;

            // Neat obedient puppy sit on hind haunches!
            cur_p.lthigh_rot = v3_lerp(cur_p.lthigh_rot, {-0.78f, 0.0f,  0.12f}, w);
            cur_p.rthigh_rot = v3_lerp(cur_p.rthigh_rot, {-0.78f, 0.0f, -0.12f}, w);
            cur_p.lshin_rot  = v3_lerp(cur_p.lshin_rot,  { 0.90f, 0.0f,  0.0f},  w);
            cur_p.rshin_rot  = v3_lerp(cur_p.rshin_rot,  { 0.90f, 0.0f,  0.0f},  w);

            if (use_left) {
                cur_p.larm_rot  = v3_lerp(cur_p.larm_rot,  {aim_rx + pat, clampf((lx - 0.05f) * 1.9f, -0.52f, 0.45f),  0.12f}, w);
                cur_p.lfore_rot = v3_lerp(cur_p.lfore_rot, {0.16f, -0.22f, 0.0f}, w);
                cur_p.rarm_rot  = v3_lerp(cur_p.rarm_rot,  {0.34f,  0.26f, -0.08f}, w);
            } else {
                cur_p.rarm_rot  = v3_lerp(cur_p.rarm_rot,  {aim_rx + pat, clampf((lx + 0.05f) * 1.9f, -0.45f, 0.52f), -0.12f}, w);
                cur_p.rfore_rot = v3_lerp(cur_p.rfore_rot, {0.16f,  0.22f, 0.0f}, w);
                cur_p.larm_rot  = v3_lerp(cur_p.larm_rot,  {0.34f, -0.26f,  0.08f}, w);
            }
            for (int k = 0; k < 3; ++k) {
                cur_p.lear_rot[k].z -= 0.08f * w;
                cur_p.rear_rot[k].z += 0.08f * w;
                cur_p.tail_rot[k].y += sinf(t * 11.5f - k * 0.4f) * 0.28f * w;
            }
            cur_p.eye_tile   = EYE_HAPPY;
            cur_p.mouth_tile = (pat > 0.01f) ? MOUTH_OPEN_SMILE : MOUTH_CAT_SMILE;
            cur_p.cheek_tile = CHEEK_WARM_BLUSH;
            cur_p.cheek_glow = fmaxf(cur_p.cheek_glow, 0.38f * w);
            break;
        }

        default: break;
    }
}

static CharPose eval_dog_trick_pose(int trick_kind, float t, bool is_spirit_beast) {
    CharPose p = eval_action_pose(0, t, is_spirit_beast);
    switch (trick_kind) {
        case DTRICK_ATTENTIVE_LOCK: {
            // ☝️ Attentive Border-Collie Focus while watching your raised 2s command finger!
            float wag = sinf(t * 13.0f);
            float br  = sinf(t * 5.0f);
            p.waist_offset = {0.0f, -0.024f + fabsf(br) * 0.005f, 0.014f};
            p.spine1_rot   = {0.15f, 0.0f, 0.0f};
            p.head_rot     = {-0.22f, 0.0f, sinf(t * 2.4f) * 0.06f};
            p.larm_rot     = {0.16f, -0.34f,  0.08f};
            p.rarm_rot     = {0.16f,  0.34f, -0.08f};
            p.lthigh_rot   = {-0.28f, 0.0f,  0.06f};
            p.rthigh_rot   = {-0.28f, 0.0f, -0.06f};
            p.lshin_rot    = { 0.42f, 0.0f,  0.0f};
            p.rshin_rot    = { 0.42f, 0.0f,  0.0f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {-0.08f, 0.0f, -0.10f};
                p.rear_rot[k] = {-0.08f, 0.0f,  0.10f};
                p.tail_rot[k] = {-0.12f, sinf(t * 13.0f - k * 0.4f) * 0.30f, 0.0f};
            }
            p.eye_tile   = EYE_NORMAL;
            p.mouth_tile = (wag > 0.3f) ? MOUTH_OPEN_SMILE : MOUTH_CAT_SMILE;
            break;
        }
        case DTRICK_BACKFLIP: {
            // 🤸 Commanded Single Clean 360° Backflip + Elastic Landing + Proud Hero Tail-Wag!
            if (t < 0.36f) {
                float u = sinf((t / 0.36f) * PI_F * 0.5f);
                p.waist_offset = {0.0f, -0.056f * u, 0.0f};
                p.spine1_rot   = {0.34f * u, 0.0f, 0.0f};
                p.head_rot     = {-0.24f * u, 0.0f, 0.0f};
                p.larm_rot     = {0.72f * u, -0.22f,  0.15f};
                p.rarm_rot     = {0.72f * u,  0.22f, -0.15f};
                p.lthigh_rot   = {-0.68f * u, 0.0f, 0.0f};
                p.rthigh_rot   = {-0.68f * u, 0.0f, 0.0f};
                p.lshin_rot    = { 0.94f * u, 0.0f, 0.0f};
                p.rshin_rot    = { 0.94f * u, 0.0f, 0.0f};
                p.eye_tile     = EYE_NORMAL;
                p.mouth_tile   = MOUTH_CAT_SMILE;
            } else if (t < 1.24f) {
                float u   = (t - 0.36f) / 0.88f;
                float air = sinf(u * PI_F);
                p.waist_offset = {0.0f, 0.23f * air, -0.025f * air};
                // Smooth 360° backward flip; wraps to 0 at u=1 so post-landing blend never unwinds!
                p.waist_rot    = {(u < 0.998f) ? (-u * 2.0f * PI_F) : 0.0f, 0.0f, 0.0f};
                p.larm_rot     = {-0.62f, -0.32f,  0.10f};
                p.rarm_rot     = {-0.62f,  0.32f, -0.10f};
                p.lthigh_rot   = {-0.78f * air, 0.0f, 0.0f};
                p.rthigh_rot   = {-0.78f * air, 0.0f, 0.0f};
                p.lshin_rot    = { 0.88f * air, 0.0f, 0.0f};
                p.rshin_rot    = { 0.88f * air, 0.0f, 0.0f};
                for (int k = 0; k < 3; ++k) {
                    p.lear_rot[k] = {0.26f * air, 0.0f, 0.0f};
                    p.rear_rot[k] = {0.26f * air, 0.0f, 0.0f};
                }
                p.eye_tile   = EYE_HAPPY;
                p.mouth_tile = MOUTH_BIG_LAUGH;
            } else if (t < 1.62f) {
                float u = (t - 1.24f) / 0.38f;
                float b = sinf(u * PI_F);
                p.waist_offset = {0.0f, -0.038f * b, 0.0f};
                p.waist_rot    = {0.0f, 0.0f, 0.0f};
                p.lthigh_rot   = {-0.40f * b, 0.0f, 0.0f};
                p.rthigh_rot   = {-0.40f * b, 0.0f, 0.0f};
                p.lshin_rot    = { 0.56f * b, 0.0f, 0.0f};
                p.rshin_rot    = { 0.56f * b, 0.0f, 0.0f};
                p.larm_rot     = {-0.95f * (1.0f - u * 0.4f),  0.28f,  0.28f};
                p.rarm_rot     = {-0.95f * (1.0f - u * 0.4f), -0.28f, -0.28f};
                p.eye_tile     = EYE_HAPPY;
                p.mouth_tile   = MOUTH_OPEN_SMILE;
            } else {
                // Proud "Ta-da!" landing pose wagging tail for your praise!
                float ch = sinf((t - 1.62f) * 9.0f);
                p.waist_offset = {0.0f, fabsf(ch) * 0.012f, 0.010f};
                p.spine1_rot   = {-0.12f, 0.0f, 0.0f};
                p.head_rot     = {-0.18f, 0.0f, ch * 0.10f};
                p.larm_rot     = {-0.78f + ch * 0.10f,  0.22f,  0.26f};
                p.rarm_rot     = {-0.78f - ch * 0.10f, -0.22f, -0.26f};
                for (int k = 0; k < 3; ++k) {
                    p.tail_rot[k] = {-0.08f, sinf(t * 14.0f - k * 0.4f) * 0.34f, 0.0f};
                }
                p.eye_tile   = EYE_HAPPY;
                p.mouth_tile = MOUTH_BIG_LAUGH;
                p.cheek_tile = CHEEK_WARM_BLUSH;
            }
            break;
        }
        case DTRICK_SIT_STAY: {
            // ✊ Obedient K9 Sit & Stay: upright posture, neat front paws together, perked ears & happy tail sweep!
            float pant = sinf(t * 5.2f);
            float wag  = sinf(t * 9.5f);
            p.waist_offset = {0.0f, -0.048f + fabsf(pant) * 0.004f, 0.012f};
            p.spine1_rot   = {-0.06f, 0.0f, 0.0f};
            p.head_rot     = {-0.20f, 0.0f, sinf(t * 2.2f) * 0.08f};
            p.lthigh_rot   = {-0.82f, 0.0f,  0.13f};
            p.rthigh_rot   = {-0.82f, 0.0f, -0.13f};
            p.lshin_rot    = { 0.92f, 0.0f,  0.0f};
            p.rshin_rot    = { 0.92f, 0.0f,  0.0f};
            p.larm_rot     = { 0.28f, -0.30f,  0.08f};
            p.rarm_rot     = { 0.28f,  0.30f, -0.08f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {-0.06f, 0.0f, -0.08f};
                p.rear_rot[k] = {-0.06f, 0.0f,  0.08f};
                p.tail_rot[k] = {0.04f, wag * (0.24f + 0.04f * k), 0.0f};
            }
            p.eye_tile   = EYE_NORMAL;
            p.mouth_tile = (pant > 0.15f) ? MOUTH_OPEN_SMILE : MOUTH_CAT_SMILE;
            break;
        }
        case DTRICK_LIE_DOWN: {
            // 🖐⬇️ Obedient Puppy Sphinx Lie-Down: tummy flat on floor, front paws stretched ahead, gazing warmly up!
            float br  = sinf(t * 3.4f);
            float wag = sinf(t * 7.8f);
            p.waist_offset = {0.0f, -0.064f + br * 0.003f, 0.016f};
            p.waist_rot    = {0.68f, 0.0f, 0.0f};
            p.spine1_rot   = {-0.10f, 0.0f, 0.0f};
            p.head_rot     = {-0.54f + br * 0.02f, 0.0f, sinf(t * 2.0f) * 0.10f};
            p.larm_rot     = {-0.72f, -0.16f, 0.0f};
            p.rarm_rot     = {-0.72f,  0.16f, 0.0f};
            p.lthigh_rot   = {-0.38f, 0.0f,  0.12f};
            p.rthigh_rot   = {-0.38f, 0.0f, -0.12f};
            p.lshin_rot    = { 0.68f, 0.0f,  0.0f};
            p.rshin_rot    = { 0.68f, 0.0f,  0.0f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {0.18f, 0.0f, -0.08f};
                p.rear_rot[k] = {0.18f, 0.0f,  0.08f};
                p.tail_rot[k] = {-0.38f + k * 0.10f, wag * 0.24f, 0.0f};
            }
            p.eye_tile   = EYE_HAPPY;
            p.mouth_tile = MOUTH_CAT_SMILE;
            break;
        }
        case DTRICK_ROLL_OVER:
        default: {
            // 🔄 Playful 360° Floor Barrel Roll ("打滚!") -> Happy Sit-Up Cheer!
            if (t < 0.30f) {
                float u = smoothstepf(0.0f, 1.0f, t / 0.30f);
                p.waist_offset = {0.0f, -0.064f * u, 0.012f * u};
                p.waist_rot    = {0.68f * u, 0.0f, 0.0f};
                p.head_rot     = {-0.45f * u, 0.0f, 0.0f};
                p.larm_rot     = {-0.55f * u, -0.25f, 0.0f};
                p.rarm_rot     = {-0.55f * u,  0.25f, 0.0f};
            } else if (t < 1.62f) {
                float u   = smoothstepf(0.0f, 1.0f, (t - 0.30f) / 1.32f);
                float pad = sinf(t * 18.0f) * 0.22f * sinf(u * PI_F);
                p.waist_offset = {sinf(u * PI_F) * 0.065f, -0.056f + sinf(u * PI_F * 2.0f) * 0.014f, 0.010f};
                // 360° barrel roll around body Z axis, wrapping cleanly to 0 at u=1!
                p.waist_rot    = {0.62f * (1.0f - 0.35f * sinf(u * PI_F)), 0.0f, (u < 0.998f) ? (u * 2.0f * PI_F) : 0.0f};
                p.head_rot     = {-0.32f, 0.0f, 0.18f * sinf(u * PI_F)};
                p.larm_rot     = {-0.28f + pad, -0.48f,  0.12f};
                p.rarm_rot     = {-0.28f - pad,  0.48f, -0.12f};
                p.lthigh_rot   = {-0.52f - pad, 0.0f,  0.10f};
                p.rthigh_rot   = {-0.52f + pad, 0.0f, -0.10f};
                p.lshin_rot    = { 0.78f, 0.0f, 0.0f};
                p.rshin_rot    = { 0.78f, 0.0f, 0.0f};
                p.eye_tile     = EYE_HAPPY;
                p.mouth_tile   = MOUTH_BIG_LAUGH;
            } else {
                float u = clampf((t - 1.62f) / 0.83f, 0.0f, 1.0f);
                float stand = smoothstepf(0.0f, 0.45f, u);
                float hop   = fabsf(sinf(t * 9.0f)) * 0.014f * stand;
                p.waist_offset = {0.0f, -0.056f * (1.0f - stand) + hop, 0.0f};
                p.waist_rot    = {0.62f * (1.0f - stand), 0.0f, 0.0f};
                p.head_rot     = {-0.18f, 0.0f, sinf(t * 8.0f) * 0.12f};
                p.larm_rot     = {-0.75f * stand,  0.22f,  0.22f * stand};
                p.rarm_rot     = {-0.75f * stand, -0.22f, -0.22f * stand};
                for (int k = 0; k < 3; ++k) {
                    p.tail_rot[k] = {-0.08f, sinf(t * 14.0f - k * 0.4f) * 0.32f, 0.0f};
                }
                p.eye_tile   = EYE_HAPPY;
                p.mouth_tile = MOUTH_BIG_LAUGH;
                p.cheek_tile = CHEEK_WARM_BLUSH;
            }
            break;
        }
    }
    return p;
}

static void start_dog_trick_locked(int trick_kind, float dur) {
    if (g_state.has_dog_pose && g_state.dog_trick_blend > 0.05f) {
        g_state.blend_from_dog_pose = g_state.base_dog_pose;
        g_state.use_dog_snapshot    = true;
        g_state.dog_trick_crossfade = 0.0f;
    } else {
        g_state.use_dog_snapshot    = false;
        g_state.dog_trick_crossfade = 1.0f;
    }
    g_state.dog_trick_kind    = trick_kind;
    g_state.dog_trick_timer   = 0.0f;
    g_state.dog_trick_dur     = dur;
    g_state.dog_trick_land_fx = false;
}

// Orientation-invariant 3D Circle Winding Detector (works for vertical, horizontal, or tilted circles, CW or CCW!)
static float compute_3d_circle_sweep_rad(const HandData& hd, float now_t, float min_diam) {
    Vec3 valid_pts[36];
    int n = 0;
    for (int i = 0; i < hd.circle_pt_count && n < 36; ++i) {
        if ((now_t - hd.circle_pt_times[i]) <= 1.75f) {
            valid_pts[n++] = hd.circle_pts[i];
        }
    }
    if (n < 8) return 0.0f;

    Vec3 c = {0.0f, 0.0f, 0.0f};
    for (int i = 0; i < n; ++i) c = v3_add(c, valid_pts[i]);
    c = v3_scale(c, 1.0f / (float)n);

    float r_sum = 0.0f, r_max = 0.0f;
    for (int i = 0; i < n; ++i) {
        float r = v3_dist(valid_pts[i], c);
        r_sum += r;
        if (r > r_max) r_max = r;
    }
    float r_mean = r_sum / (float)n;
    if (r_max * 2.0f < min_diam || r_mean < min_diam * 0.28f) return 0.0f;

    Vec3 omega_sum = {0.0f, 0.0f, 0.0f};
    Vec3 area_sum  = {0.0f, 0.0f, 0.0f};
    for (int i = 1; i < n; ++i) {
        Vec3 r0 = v3_sub(valid_pts[i - 1], c);
        Vec3 r1 = v3_sub(valid_pts[i],     c);
        float l0 = v3_len(r0), l1 = v3_len(r1);
        if (l0 < 0.006f || l1 < 0.006f) continue;
        Vec3 cr = v3_cross(r0, r1);
        area_sum = v3_add(area_sum, v3_scale(cr, 0.5f));
        Vec3 u0 = v3_scale(r0, 1.0f / l0);
        Vec3 u1 = v3_scale(r1, 1.0f / l1);
        Vec3 ucr = v3_cross(u0, u1);
        float sin_a = v3_len(ucr);
        float cos_a = clampf(v3_dot(u0, u1), -1.0f, 1.0f);
        float dtheta = atan2f(sin_a, cos_a);
        if (sin_a > 1e-4f) {
            omega_sum = v3_add(omega_sum, v3_scale(ucr, dtheta / sin_a));
        }
    }
    float net_rad = v3_len(omega_sum);
    float net_area = v3_len(area_sum);
    // Reject back-and-forth linear waving (require genuine enclosed 2D loop area!)
    if (net_area < 0.26f * r_mean * r_mean * net_rad) return 0.0f;
    return net_rad;
}
static CharPose eval_idle_habit_pose(int habit_id, int sub_var, float t, bool on_palm, bool walking_now, bool is_spirit_beast) {
    CharPose p = eval_action_pose(0, t, is_spirit_beast);
    const float base_arm_rx = is_spirit_beast ? 0.0f : 0.42f;

    switch (habit_id) {
        case HABIT_GENTLE_GAZE_YOU: {
            // 0. 温柔对视休息：67% 像松鼠一样四肢着地乖巧趴伏仰视你，33% 软萌半蹲对视!
            float sway = sinf(t * 1.5f);
            float br   = sinf(t * 2.7f);
            if ((sub_var % 3) != 0) {
                // Cozy Squirrel All-Fours Rest: all four paws planted, arched tail gently swaying, looking warmly up!
                float flick = powf(fmaxf(0.0f, sinf(t * 2.3f)), 6.0f);
                p.waist_offset = {sway * 0.006f, -0.055f + br * 0.004f, on_palm ? 0.012f : 0.010f};
                p.waist_rot    = {0.58f, sway * 0.07f, 0.0f};
                p.spine1_rot   = {-0.08f, sway * 0.05f, 0.0f};
                p.head_rot     = {-0.48f + br * 0.03f, 0.0f, sway * 0.18f};
                p.larm_rot     = {-0.46f, -0.18f, 0.0f};
                p.rarm_rot     = {-0.46f,  0.18f, 0.0f};
                p.lthigh_rot   = {-0.42f, 0.0f,  0.10f};
                p.rthigh_rot   = {-0.42f, 0.0f, -0.10f};
                p.lshin_rot    = { 0.66f, 0.0f,  0.0f};
                p.rshin_rot    = { 0.66f, 0.0f,  0.0f};
                for (int k = 0; k < 3; ++k) {
                    p.lear_rot[k] = {0.14f, 0.0f, -0.06f + 0.05f * sway};
                    p.rear_rot[k] = {0.14f, 0.0f,  0.06f + 0.05f * sway};
                    p.tail_rot[k] = {-0.34f + k * 0.10f - flick * 0.12f, sinf(t * 3.8f - k * 0.45f) * 0.18f, 0.0f};
                }
            } else {
                p.waist_offset = {sway * 0.008f, -0.016f + br * 0.005f, on_palm ? 0.020f : 0.014f};
                p.spine1_rot   = {0.12f, sway * 0.06f, 0.0f};
                p.head_rot     = {-0.14f + br * 0.03f, 0.0f, sway * 0.19f};
                p.larm_rot     = {0.14f, -0.46f, 0.06f};
                p.lfore_rot    = {0.22f, -0.25f, 0.0f};
                p.rarm_rot     = {0.14f,  0.46f,-0.06f};
                p.rfore_rot    = {0.22f,  0.25f, 0.0f};
                p.lear_rot[0]  = {-0.06f, 0.0f, -0.08f + 0.06f * sway};
                p.rear_rot[0]  = {-0.06f, 0.0f,  0.08f + 0.06f * sway};
                for (int k = 0; k < 3; ++k) {
                    p.tail_rot[k] = {-0.08f, sinf(t * 4.2f - k * 0.45f) * 0.22f, 0.0f};
                }
            }
            p.eye_tile   = (fmodf(t, 3.8f) > 2.4f) ? EYE_HAPPY : EYE_NORMAL;
            p.mouth_tile = (fmodf(t, 3.8f) > 2.2f) ? MOUTH_OPEN_SMILE : MOUTH_CAT_SMILE;
            break;
        }

        case HABIT_PALM_STROLL_PEEK: {
            // 1. 四肢着地爬到掌心指尖边缘 + 四足趴在边缘低头往下好奇张望!
            if (walking_now || !on_palm) {
                float w  = t * (on_palm ? 9.5f : 7.8f);
                float s1 = sinf(w);
                float c1 = cosf(w);
                p.waist_offset = {s1 * 0.008f, -0.054f + fabsf(c1) * 0.016f, (!on_palm ? sinf(t * 1.4f) * 0.035f : 0.0f)};
                p.waist_rot    = {0.64f, -s1 * 0.10f, s1 * 0.06f};
                p.spine1_rot   = {-0.06f * c1, 0.0f, 0.0f};
                p.head_rot     = {-0.48f, sinf(t * 2.4f) * 0.18f, -s1 * 0.08f};
                p.larm_rot     = {-0.46f + s1 * 0.42f, -0.14f, 0.0f};
                p.rarm_rot     = {-0.46f - s1 * 0.42f,  0.14f, 0.0f};
                p.lthigh_rot   = {-0.32f - s1 * 0.44f, 0.0f, 0.0f};
                p.rthigh_rot   = {-0.32f + s1 * 0.44f, 0.0f, 0.0f};
                p.lshin_rot    = {0.56f + fmaxf(0.0f, -s1) * 0.34f, 0.0f, 0.0f};
                p.rshin_rot    = {0.56f + fmaxf(0.0f,  s1) * 0.34f, 0.0f, 0.0f};
                for (int k = 0; k < 3; ++k) {
                    p.lear_rot[k] = {0.20f, 0.0f, 0.0f};
                    p.rear_rot[k] = {0.20f, 0.0f, 0.0f};
                    p.tail_rot[k] = {-0.35f + k * 0.10f, s1 * 0.22f, 0.0f};
                }
                p.eye_tile   = EYE_NORMAL;
                p.mouth_tile = MOUTH_OPEN_SMILE;
            } else {
                // Reached edge of your palm on all fours -> stretches neck forward & peers DOWN over fingertips!
                float peek_lr = sinf(t * 2.3f);
                p.waist_offset = {0.0f, -0.052f, 0.026f};
                p.waist_rot    = {0.68f, peek_lr * 0.08f, 0.0f};
                p.spine1_rot   = {0.08f, peek_lr * 0.10f, 0.0f};
                p.head_rot     = {-0.12f, peek_lr * 0.28f, peek_lr * 0.12f};
                p.larm_rot     = {-0.52f, -0.22f, 0.10f};
                p.rarm_rot     = {-0.52f,  0.22f,-0.10f};
                p.lthigh_rot   = {-0.36f, 0.0f, 0.08f};
                p.rthigh_rot   = {-0.36f, 0.0f,-0.08f};
                p.lshin_rot    = { 0.62f, 0.0f, 0.0f};
                p.rshin_rot    = { 0.62f, 0.0f, 0.0f};
                for (int k = 0; k < 3; ++k) {
                    p.lear_rot[k] = {0.10f, 0.0f, -0.08f};
                    p.rear_rot[k] = {0.10f, 0.0f,  0.08f};
                    p.tail_rot[k] = {-0.38f + k * 0.10f, sinf(t * 6.5f - k * 0.4f) * 0.20f, 0.0f};
                }
                p.eye_tile   = EYE_NORMAL;
                p.mouth_tile = (fabsf(peek_lr) > 0.7f) ? MOUTH_SURPRISE_O : MOUTH_CAT_SMILE;
            }
            break;
        }

        case HABIT_DROWSY_YAWN_NAP: {
            // 2. 伸懒腰打大哈欠 -> 坐下点头打瞌睡 -> 蜷在暖暖的手心里熟睡!
            if (t < 1.85f) {
                // Phase A: Big adorable stretch & wide yawn!
                float u = t / 1.85f;
                float yw = sinf(u * PI_F);
                p.waist_offset = {0.0f, 0.014f * yw, 0.0f};
                p.spine1_rot   = {-0.20f * yw, 0.0f, 0.0f};
                p.head_rot     = {-0.28f * yw, 0.0f, 0.08f * sinf(t * 3.0f)};
                p.larm_rot     = {base_arm_rx - 1.25f * yw, 0.18f * yw,  0.28f * yw};
                p.rarm_rot     = {base_arm_rx - 1.25f * yw,-0.18f * yw, -0.28f * yw};
                for (int k = 0; k < 3; ++k) {
                    p.lear_rot[k] = {0.18f * yw, 0.0f,  0.22f * yw};
                    p.rear_rot[k] = {0.18f * yw, 0.0f, -0.22f * yw};
                }
                p.eye_tile   = (yw > 0.45f) ? EYE_WINCE : EYE_HALF_LID;
                p.mouth_tile = (yw > 0.35f) ? MOUTH_BIG_LAUGH : MOUTH_SURPRISE_O;
            } else if (t < 4.35f) {
                // Phase B: Sitting cozily, heavy eyelids nodding off twice!
                float dt_nod = t - 1.85f;
                float sit = clampf(dt_nod / 0.5f, 0.0f, 1.0f);
                float nod = powf(fmaxf(0.0f, sinf(dt_nod * 2.55f)), 2.2f);
                p.waist_offset = {0.0f, -0.044f * sit, 0.0f};
                p.spine1_rot   = {0.12f * sit + 0.18f * nod, 0.0f, 0.0f};
                p.head_rot     = {0.38f * nod, 0.0f, 0.08f * sinf(dt_nod * 1.6f)};
                p.lthigh_rot   = {-0.74f * sit, 0.0f, 0.10f};
                p.rthigh_rot   = {-0.74f * sit, 0.0f,-0.10f};
                p.lshin_rot    = { 0.88f * sit, 0.0f, 0.0f};
                p.rshin_rot    = { 0.88f * sit, 0.0f, 0.0f};
                p.larm_rot     = {0.26f, -0.42f, 0.0f};
                p.rarm_rot     = {0.26f,  0.42f, 0.0f};
                for (int k = 0; k < 3; ++k) {
                    p.lear_rot[k] = {0.10f, 0.0f,  0.24f};
                    p.rear_rot[k] = {0.10f, 0.0f, -0.24f};
                }
                p.eye_tile   = (nod > 0.42f) ? EYE_CLOSED : EYE_HALF_LID;
                p.mouth_tile = (nod > 0.65f) ? MOUTH_SURPRISE_O : MOUTH_CAT_SMILE;
            } else {
                // Phase C: Curled snugly asleep on your warm palm with slow breathing!
                float u = clampf((t - 4.35f) / 0.65f, 0.0f, 1.0f);
                float slp_br = sinf(t * 1.65f);
                p.waist_offset = {0.0f, -0.044f - 0.028f * u + slp_br * 0.004f, 0.0f};
                p.waist_rot    = {0.40f * u, 0.0f, 0.13f * u};
                p.spine1_rot   = {0.12f + 0.12f * u + slp_br * 0.04f, 0.15f * u, 0.0f};
                p.head_rot     = {0.16f * u, 0.26f * u, -0.18f * u};
                p.larm_rot     = {0.18f, -0.58f, 0.0f};
                p.rarm_rot     = {0.18f,  0.58f, 0.0f};
                p.lthigh_rot   = {-0.84f, 0.0f, 0.0f};
                p.rthigh_rot   = {-0.84f, 0.0f, 0.0f};
                p.lshin_rot    = { 1.06f, 0.0f, 0.0f};
                p.rshin_rot    = { 1.06f, 0.0f, 0.0f};
                for (int k = 0; k < 3; ++k) {
                    p.lear_rot[k] = {0.14f * u, 0.0f,  0.28f};
                    p.rear_rot[k] = {0.14f * u, 0.0f, -0.28f};
                    p.tail_rot[k] = {(-0.24f + k * 0.07f) * u, 0.34f * u, 0.0f};
                }
                p.eye_tile   = EYE_CLOSED;
                p.mouth_tile = (slp_br > 0.62f) ? MOUTH_SURPRISE_O : MOUTH_CAT_SMILE;
            }
            break;
        }

        case HABIT_MICRO_EXPRESSIONS: {
            // 3. 做丰富小表情秀 (4 sub-variants: 甜笑捧脸 / 鼓腮哼哼->破功笑 / 捂嘴害羞 / 惊喜歪头!)
            int sv = sub_var % 4;
            if (sv == 0) {
                // Cupping own rosy cheeks + happy squint bounce!
                float b = sinf(t * 5.2f);
                p.waist_offset = {b * 0.008f, fabsf(b) * 0.012f, 0.012f};
                p.head_rot     = {-0.12f, b * 0.08f, b * 0.20f};
                p.larm_rot     = {-0.62f, -0.52f,  0.14f};
                p.lfore_rot    = {-0.32f, -0.32f,  0.0f};
                p.rarm_rot     = {-0.62f,  0.52f, -0.14f};
                p.rfore_rot    = {-0.32f,  0.32f,  0.0f};
                p.lear_rot[0]  = {0.0f, 0.0f, -0.14f + 0.10f * b};
                p.rear_rot[0]  = {0.0f, 0.0f,  0.14f + 0.10f * b};
                p.eye_tile     = EYE_HAPPY;
                p.mouth_tile   = (fabsf(b) > 0.55f) ? MOUTH_BIG_LAUGH : MOUTH_OPEN_SMILE;
                p.cheek_glow   = 0.35f;
            } else if (sv == 1) {
                // Pouty puffed-cheek "Hmph!" folding arms -> melts into a giggle!
                bool hmph = (fmodf(t, 3.6f) < 1.85f);
                if (hmph) {
                    float st = sinf(t * 10.0f) * 0.04f;
                    p.waist_rot  = {0.0f, 0.18f, 0.0f};
                    p.head_rot   = {0.06f, -0.16f, 0.12f + st};
                    p.larm_rot   = {-0.05f, -0.62f, 0.0f};
                    p.rarm_rot   = {-0.05f,  0.62f, 0.0f};
                    p.eye_tile   = EYE_ANGRY;
                    p.mouth_tile = MOUTH_GRIMACE;
                    p.cheek_glow = 0.55f;
                } else {
                    float gig = sinf(t * 9.0f);
                    p.head_rot   = {-0.10f, 0.0f, gig * 0.16f};
                    p.larm_rot   = {-0.32f, -0.42f, 0.0f};
                    p.rarm_rot   = {-0.32f,  0.42f, 0.0f};
                    p.eye_tile   = EYE_HAPPY;
                    p.mouth_tile = MOUTH_CAT_SMILE;
                }
            } else if (sv == 2) {
                // Bashful shy peek hiding mouth behind both tiny paws!
                float shy = sinf(t * 3.2f);
                p.waist_offset = {shy * 0.010f, -0.012f, -0.008f};
                p.spine1_rot   = {0.14f, shy * 0.12f, 0.0f};
                p.head_rot     = {0.12f, -shy * 0.10f, shy * 0.18f};
                p.larm_rot     = {-0.55f, -0.60f,  0.10f};
                p.rarm_rot     = {-0.55f,  0.60f, -0.10f};
                for (int k = 0; k < 3; ++k) {
                    p.lear_rot[k] = {0.16f, 0.0f,  0.26f};
                    p.rear_rot[k] = {0.16f, 0.0f, -0.26f};
                }
                p.eye_tile   = (fabsf(shy) > 0.45f) ? EYE_HAPPY : EYE_HALF_LID;
                p.mouth_tile = MOUTH_CAT_SMILE;
                p.cheek_tile = CHEEK_WARM_BLUSH;
                p.cheek_glow = 0.42f;
            } else {
                // Wide-eyed "Ooh!!" spark of realization + asymmetrical ear pop!
                float pop = fmaxf(0.0f, sinf(t * 4.0f));
                p.waist_offset = {0.0f, pop * 0.020f, 0.015f};
                p.head_rot     = {-0.18f * pop, sinf(t * 2.0f) * 0.16f, -0.20f};
                p.larm_rot     = {-0.48f * pop, -0.28f,  0.20f};
                p.rarm_rot     = { 0.25f,        0.42f,  0.0f};
                p.lear_rot[0]  = {-0.20f * pop, 0.0f, -0.16f};
                p.rear_rot[0]  = { 0.0f,        0.0f,  0.18f};
                p.eye_tile     = EYE_NORMAL;
                p.mouth_tile   = (pop > 0.35f) ? MOUTH_SURPRISE_O : MOUTH_OPEN_SMILE;
            }
            break;
        }

        case HABIT_LOOK_AROUND_SCAN: {
            // 4. 警觉踮脚看周围环境 + 双耳像雷达一样独立转动听声!
            float cyc = fmodf(t, 4.5f);
            float scan_y = 0.0f, scan_x = -0.14f;
            if (cyc < 1.45f) {
                scan_y =  0.58f * sinf(clampf(cyc / 0.55f, 0.0f, 1.0f) * PI_F * 0.5f);
                scan_x = -0.20f;
            } else if (cyc < 3.05f) {
                float u = clampf((cyc - 1.45f) / 0.65f, 0.0f, 1.0f);
                scan_y = 0.58f - 1.18f * smoothstepf(0.0f, 1.0f, u);
                scan_x = -0.12f;
            } else {
                float u = clampf((cyc - 3.05f) / 0.55f, 0.0f, 1.0f);
                scan_y = -0.60f * (1.0f - smoothstepf(0.0f, 1.0f, u));
                scan_x = -0.44f * sinf(clampf((cyc - 3.05f) / 1.45f, 0.0f, 1.0f) * PI_F);
            }
            p.waist_offset = {scan_y * 0.015f, 0.016f, 0.010f};
            p.waist_rot    = {0.0f, scan_y * 0.28f, 0.0f};
            p.spine1_rot   = {-0.08f, scan_y * 0.22f, 0.0f};
            p.head_rot     = {scan_x, scan_y * 0.55f, -scan_y * 0.14f};
            // Radar ear swiveling!
            float ear_tw = sinf(t * 14.0f) * 0.09f;
            p.lear_rot[0]  = {-0.12f,  0.22f, (scan_y > 0.1f) ? (-0.18f + ear_tw) : 0.08f};
            p.rear_rot[0]  = {-0.12f, -0.22f, (scan_y < -0.1f) ? (0.18f + ear_tw) : -0.08f};
            p.larm_rot     = {0.16f, -0.35f, 0.10f};
            p.rarm_rot     = {0.16f,  0.35f,-0.10f};
            for (int k = 0; k < 3; ++k) p.tail_rot[k] = {-0.12f, sinf(t * 5.0f - k * 0.4f) * 0.18f, 0.0f};
            p.eye_tile   = EYE_NORMAL;
            p.mouth_tile = (scan_x < -0.30f) ? MOUTH_SURPRISE_O : MOUTH_CAT_SMILE;
            break;
        }

        case HABIT_GUIDE_LOOK_AHEAD: {
            // 5. 指引你看前方！转身面向你的前方 + 右爪直指前方 + 频频扭头回看你催你看前面！
            float point_pump = fmaxf(0.0f, sinf(t * 7.8f));
            float phase = fmodf(t, 2.5f);
            float look_back = 0.0f;
            if (phase > 1.05f && phase < 2.15f) {
                float u = (phase - 1.05f) / 1.10f;
                look_back = sinf(u * PI_F); // Smoothly glances back over shoulder right at YOU!
            }
            p.waist_offset = {0.0f, 0.012f + point_pump * 0.014f, 0.024f};
            p.spine1_rot   = {0.14f * (1.0f - 0.5f * look_back), 0.28f * look_back, 0.0f};
            p.spine2_rot   = {0.0f, 0.36f * look_back, 0.0f};
            p.head_rot     = {-0.14f - 0.10f * look_back, 0.92f * look_back, -0.12f * look_back};
            // Right paw extended bravely straight ahead pointing into the room!
            p.rsho_rot     = {-0.22f, 0.0f, -0.10f};
            p.rarm_rot     = {-0.54f - 0.14f * point_pump, 0.18f, -0.06f};
            p.rfore_rot    = {-0.08f, 0.10f, 0.0f};
            // Left paw braced heroically on hip!
            p.larm_rot     = {0.36f, -0.32f, 0.20f};
            p.lthigh_rot   = {-0.24f, 0.0f, 0.0f};
            p.rthigh_rot   = { 0.20f, 0.0f, 0.0f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {-0.14f, 0.0f, -0.08f};
                p.rear_rot[k] = {-0.14f, 0.0f,  0.08f};
                p.tail_rot[k] = {-0.10f, sinf(t * 11.0f - k * 0.4f) * 0.26f, 0.0f};
            }
            p.eye_tile   = (look_back > 0.45f) ? EYE_HAPPY : EYE_NORMAL;
            p.mouth_tile = (look_back > 0.35f || point_pump > 0.6f) ? MOUTH_OPEN_SMILE : MOUTH_CAT_SMILE;
            break;
        }

        case HABIT_CURIOUS_SNIFF: {
            // 6. 好奇低头嗅闻你的手心纹路 + 小爪轻拍试探 / 经典大角度歪头杀!
            if ((sub_var & 1) == 0) {
                // Sniffing palm lines & tapping palm with right paw!
                float sniff = sinf(t * 18.0f);
                float tap   = fmaxf(0.0f, sinf(t * 6.8f));
                p.waist_offset = {0.0f, -0.022f, 0.018f};
                p.spine1_rot   = {0.32f, sinf(t * 2.2f) * 0.15f, 0.0f};
                p.head_rot     = {0.38f + sniff * 0.03f, sinf(t * 2.2f) * 0.24f, 0.16f};
                p.rarm_rot     = {0.18f + tap * 0.34f, 0.28f, 0.0f};
                p.larm_rot     = {0.32f, -0.34f, 0.0f};
                p.lear_rot[0]  = {-0.12f, 0.0f, -0.10f};
                p.rear_rot[0]  = {-0.12f, 0.0f,  0.18f};
                p.eye_tile     = EYE_NORMAL;
                p.mouth_tile   = (sniff > 0.35f) ? MOUTH_SURPRISE_O : MOUTH_CAT_SMILE;
            } else {
                p = eval_action_pose(13, t, is_spirit_beast);
            }
            break;
        }

        case HABIT_GROOM_FACE_EARS: {
            // 7. 整理身体1: 乖巧坐下双爪洗脸揉脸颊 -> 拉下长耳朵顺毛 -> 物理弹簧Q弹回弹!
            float sit = clampf(t / 0.35f, 0.0f, 1.0f);
            p.waist_offset = {0.0f, -0.044f * sit, 0.0f};
            p.lthigh_rot   = {-0.75f * sit, 0.0f, 0.12f};
            p.rthigh_rot   = {-0.75f * sit, 0.0f,-0.12f};
            p.lshin_rot    = { 0.88f * sit, 0.0f, 0.0f};
            p.rshin_rot    = { 0.88f * sit, 0.0f, 0.0f};

            if (t < 2.15f) {
                // Circular face & cheek washing with both tiny yellow paws!
                float wash = sinf(t * 11.5f);
                p.spine1_rot = {0.16f, 0.0f, 0.0f};
                p.head_rot   = {0.16f + fabsf(wash) * 0.08f, 0.0f, wash * 0.09f};
                p.larm_rot   = {-0.76f + wash * 0.18f, -0.58f,  0.12f};
                p.lfore_rot  = {-0.36f, -0.35f, 0.0f};
                p.rarm_rot   = {-0.76f - wash * 0.18f,  0.58f, -0.12f};
                p.rfore_rot  = {-0.36f,  0.35f, 0.0f};
                p.eye_tile   = EYE_HAPPY;
                p.mouth_tile = MOUTH_CAT_SMILE;
            } else if (t < 4.15f) {
                // Pulls one long ear DOWN into both paws and brushes it from base to black tip!
                float side = (sub_var & 1) ? 1.0f : -1.0f; // +1 = Left ear, -1 = Right ear
                float u = (t - 2.15f) / 2.0f;
                float pull = sinf(clampf(u * 4.0f, 0.0f, 1.0f) * PI_F * 0.5f);
                float stroke = sinf(t * 9.5f);
                p.spine1_rot = {0.18f, side * 0.12f, 0.0f};
                p.head_rot   = {0.20f, side * 0.16f, -side * 0.34f * pull};
                p.larm_rot   = {-0.72f + stroke * 0.20f, -0.46f + side * 0.24f,  0.14f};
                p.rarm_rot   = {-0.72f + stroke * 0.20f,  0.46f + side * 0.24f, -0.14f};
                for (int k = 0; k < 3; ++k) {
                    if (side > 0.0f) {
                        p.lear_rot[k] = {0.42f * pull, 0.0f,  0.48f * pull};
                    } else {
                        p.rear_rot[k] = {0.42f * pull, 0.0f, -0.48f * pull};
                    }
                }
                p.eye_tile   = EYE_HAPPY;
                p.mouth_tile = (stroke > 0.3f) ? MOUTH_OPEN_SMILE : MOUTH_CAT_SMILE;
            } else {
                // Satisfied post-groom smile while released ear boings via 3D spring physics!
                p.head_rot   = {-0.08f, 0.0f, 0.14f};
                p.larm_rot   = {0.22f, -0.40f, 0.0f};
                p.rarm_rot   = {0.22f,  0.40f, 0.0f};
                p.eye_tile   = EYE_HAPPY;
                p.mouth_tile = MOUTH_OPEN_SMILE;
            }
            break;
        }

        case HABIT_GROOM_BELLY_TAIL: {
            // 8. 整理身体2: 转身抱住闪电尾巴顺毛 -> 拍拍圆肚皮 -> 全身蓬松激灵抖毛!
            if (t < 2.25f) {
                float side = (sub_var & 1) ? 1.0f : -1.0f;
                float brush = sinf(t * 10.0f);
                p.waist_offset = {0.0f, -0.032f, 0.0f};
                p.spine1_rot   = {0.20f, side * 0.38f, 0.0f};
                p.head_rot     = {0.24f, side * 0.48f, -side * 0.16f};
                p.larm_rot     = {-0.18f + brush * 0.16f, -0.42f + side * 0.30f, 0.0f};
                p.rarm_rot     = {-0.18f - brush * 0.16f,  0.42f + side * 0.30f, 0.0f};
                for (int k = 0; k < 3; ++k) {
                    p.tail_rot[k] = {0.10f, side * 0.54f, 0.0f};
                }
                p.eye_tile   = EYE_HAPPY;
                p.mouth_tile = MOUTH_CAT_SMILE;
            } else if (t < 3.35f) {
                // Happy alternating belly-drum pats!
                float pat = sinf(t * 15.0f);
                p.waist_offset = {0.0f, -0.012f, 0.012f};
                p.spine1_rot   = {-0.10f, 0.0f, 0.0f};
                p.head_rot     = {-0.12f, 0.0f, pat * 0.10f};
                p.larm_rot     = {0.24f + pat * 0.22f, -0.56f, 0.0f};
                p.rarm_rot     = {0.24f - pat * 0.22f,  0.56f, 0.0f};
                p.eye_tile     = EYE_HAPPY;
                p.mouth_tile   = MOUTH_OPEN_SMILE;
            } else {
                // Crisp head-to-tail fluffy fur shake!
                float u = clampf((t - 3.35f) / 1.15f, 0.0f, 1.0f);
                float env = sinf(u * PI_F);
                float w = t * 36.0f;
                p.head_rot   = {0.06f, sinf(w) * 0.28f * env, cosf(w) * 0.34f * env};
                p.spine2_rot = {0.0f,  sinf(w - 0.7f) * 0.22f * env, cosf(w - 0.7f) * 0.22f * env};
                p.hips_rot   = {0.0f,  sinf(w - 1.8f) * 0.24f * env, 0.0f};
                for (int k = 0; k < 3; ++k) {
                    p.lear_rot[k] = {0.0f, 0.0f, cosf(w - k * 0.4f) * 0.25f * env};
                    p.rear_rot[k] = {0.0f, 0.0f, cosf(w - k * 0.4f) * 0.25f * env};
                    p.tail_rot[k] = {0.0f, sinf(w - 2.4f - k * 0.5f) * 0.34f * env, 0.0f};
                }
                p.eye_tile   = (env > 0.35f) ? EYE_WINCE : EYE_HAPPY;
                p.mouth_tile = MOUTH_OPEN_SMILE;
            }
            break;
        }

        case HABIT_SQUIRREL_QUAD_PERCH: {
            // 10. 松鼠式四肢趴伏翘尾观察 -> 警觉半立双爪抱胸嗅闻 -> 轻巧落回四足趴姿!
            float cyc = fmodf(t, 6.2f);
            float sit_up = 0.0f;
            if (cyc > 2.4f && cyc < 4.7f) {
                sit_up = smoothstepf(2.4f, 2.85f, cyc) * (1.0f - smoothstepf(4.25f, 4.7f, cyc));
            }
            float nose_tw = sinf(t * 17.0f) * 0.024f;
            float look_lr = sinf(t * 2.1f) * 0.26f;
            float tail_fl = powf(fmaxf(0.0f, sinf(t * 3.1f)), 5.0f);

            p.waist_offset = {look_lr * 0.010f, -0.056f + 0.010f * sit_up, 0.010f};
            p.waist_rot    = {0.62f * (1.0f - sit_up) + 0.22f * sit_up, look_lr * 0.14f, 0.0f};
            p.spine1_rot   = {-0.08f * (1.0f - sit_up) + 0.10f * sit_up, look_lr * 0.12f, 0.0f};
            p.head_rot     = {-0.50f * (1.0f - sit_up) - 0.18f * sit_up + nose_tw, look_lr * 0.36f, -look_lr * 0.22f};

            // Front paws: planted neatly on all fours -> tucked tightly to chest like a squirrel holding a nut!
            p.larm_rot     = v3_lerp({-0.48f, -0.18f, 0.0f}, {-0.42f, -0.58f,  0.12f}, sit_up);
            p.rarm_rot     = v3_lerp({-0.48f,  0.18f, 0.0f}, {-0.42f,  0.58f, -0.12f}, sit_up);
            p.lfore_rot    = {-0.26f * sit_up, -0.28f * sit_up, 0.0f};
            p.rfore_rot    = {-0.26f * sit_up,  0.28f * sit_up, 0.0f};

            // Hind haunches folded like a springy squirrel!
            p.lthigh_rot   = {-0.42f - 0.36f * sit_up, 0.0f,  0.11f};
            p.rthigh_rot   = {-0.42f - 0.36f * sit_up, 0.0f, -0.11f};
            p.lshin_rot    = { 0.68f + 0.28f * sit_up, 0.0f,  0.0f};
            p.rshin_rot    = { 0.68f + 0.28f * sit_up, 0.0f,  0.0f};

            for (int k = 0; k < 3; ++k) {
                float ear_p = (k == 0) ? (sinf(t * 13.0f) * 0.07f) : 0.0f;
                p.lear_rot[k] = {0.16f * (1.0f - sit_up), 0.0f, -0.08f + ear_p};
                p.rear_rot[k] = {0.16f * (1.0f - sit_up), 0.0f,  0.08f - ear_p};
                p.tail_rot[k] = {(-0.35f + k * 0.10f) * (1.0f - 0.5f * sit_up) - tail_fl * 0.14f,
                                 sinf(t * 5.0f - k * 0.4f) * 0.18f, 0.0f};
            }
            p.eye_tile   = EYE_NORMAL;
            p.mouth_tile = (sit_up > 0.5f && nose_tw > 0.01f) ? MOUTH_SURPRISE_O : MOUTH_CAT_SMILE;
            break;
        }

        case HABIT_QUAD_SCAMPER_SNIFF: {
            // 11. 松鼠式四肢爬行走走停停：快爬几小步 -> 四足趴停低头嗅闻抖尾 -> 再快爬几步!
            float burst = smoothstepf(-0.10f, 0.30f, sinf(t * 2.5f));
            float g     = t * 11.5f;
            float s1    = sinf(g) * burst;
            float c1    = cosf(g) * burst;
            float sniff = sinf(t * 18.0f) * (1.0f - burst);
            float scan  = sinf(t * 3.4f) * (1.0f - burst);

            p.waist_offset = {s1 * 0.006f, -0.056f + fabsf(c1) * 0.018f, (!on_palm ? sinf(t * 1.6f) * 0.040f : 0.0f)};
            p.waist_rot    = {0.66f, -s1 * 0.10f + scan * 0.12f, 0.0f};
            p.spine1_rot   = {0.06f * (1.0f - burst), scan * 0.14f, 0.0f};
            p.head_rot     = {-0.46f * burst - 0.24f * (1.0f - burst) + sniff * 0.03f, scan * 0.32f, scan * 0.14f};

            // Diagonal squirrel crawl gait when moving, neat 4-paw stance when pausing to sniff!
            p.larm_rot     = {-0.48f + s1 * 0.48f, -0.15f, 0.0f};
            p.rarm_rot     = {-0.48f - s1 * 0.48f,  0.15f, 0.0f};
            p.lthigh_rot   = {-0.36f - s1 * 0.48f, 0.0f,  0.08f};
            p.rthigh_rot   = {-0.36f + s1 * 0.48f, 0.0f, -0.08f};
            p.lshin_rot    = { 0.62f + fmaxf(0.0f, -s1) * 0.36f, 0.0f, 0.0f};
            p.rshin_rot    = { 0.62f + fmaxf(0.0f,  s1) * 0.36f, 0.0f, 0.0f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {0.22f, 0.0f, -0.06f};
                p.rear_rot[k] = {0.22f, 0.0f,  0.06f};
                p.tail_rot[k] = {-0.36f + k * 0.10f - fabsf(sniff) * 0.12f, sinf(t * 7.0f - k * 0.4f) * 0.22f, 0.0f};
            }
            p.eye_tile   = EYE_NORMAL;
            p.mouth_tile = (burst > 0.5f) ? MOUTH_OPEN_SMILE : MOUTH_CAT_SMILE;
            break;
        }

        case HABIT_SIT_DANGLE_HUM:
        default: {
            // 9. 乖巧盘坐在掌心前后晃动两只小短腿 + 歪头哼歌摇尾巴!
            float kick = sinf(t * 5.6f);
            float sway = sinf(t * 2.8f);
            p.waist_offset = {sway * 0.008f, -0.048f, 0.010f};
            p.spine1_rot   = {-0.06f, sway * 0.08f, sway * 0.08f};
            p.head_rot     = {-0.14f, sway * 0.10f, -sway * 0.22f};
            // Sitting down with both little feet sticking out & kicking alternately!
            p.lthigh_rot   = {-0.82f + kick * 0.22f, 0.0f,  0.14f};
            p.rthigh_rot   = {-0.82f - kick * 0.22f, 0.0f, -0.14f};
            p.lshin_rot    = { 0.38f - kick * 0.18f, 0.0f,  0.0f};
            p.rshin_rot    = { 0.38f + kick * 0.18f, 0.0f,  0.0f};
            // Hands propped cozily beside hips on your palm!
            p.larm_rot     = {0.48f,  0.12f,  0.22f};
            p.rarm_rot     = {0.48f, -0.12f, -0.22f};
            for (int k = 0; k < 3; ++k) {
                p.lear_rot[k] = {0.0f, 0.0f, -sway * 0.10f};
                p.rear_rot[k] = {0.0f, 0.0f, -sway * 0.10f};
                p.tail_rot[k] = {0.08f, sinf(t * 5.6f - k * 0.45f) * 0.26f, 0.0f};
            }
            p.eye_tile   = EYE_HAPPY;
            p.mouth_tile = (fabsf(sway) > 0.65f) ? MOUTH_OPEN_SMILE : MOUTH_CAT_SMILE;
            p.cheek_tile = CHEEK_WARM_BLUSH;
            break;
        }
    }
    return p;
}

static CharPose blend_char_pose(const CharPose& a, const CharPose& b, float t) {
    if (t <= 0.001f) return a;
    if (t >= 0.999f) return b;
    CharPose o = b;
    if (t < 0.45f) {
        o.eye_tile   = a.eye_tile;
        o.mouth_tile = a.mouth_tile;
        o.cheek_tile = a.cheek_tile;
    }
    o.waist_offset = v3_lerp(a.waist_offset, b.waist_offset, t);
    o.waist_rot    = v3_lerp(a.waist_rot,    b.waist_rot,    t);
    o.hips_rot     = v3_lerp(a.hips_rot,     b.hips_rot,     t);
    o.belly_rot    = v3_lerp(a.belly_rot,    b.belly_rot,    t);
    o.spine1_rot   = v3_lerp(a.spine1_rot,   b.spine1_rot,   t);
    o.spine2_rot   = v3_lerp(a.spine2_rot,   b.spine2_rot,   t);
    o.head_rot     = v3_lerp(a.head_rot,     b.head_rot,     t);
    for (int k = 0; k < 3; ++k) {
        o.lear_rot[k] = v3_lerp(a.lear_rot[k], b.lear_rot[k], t);
        o.rear_rot[k] = v3_lerp(a.rear_rot[k], b.rear_rot[k], t);
        o.tail_rot[k] = v3_lerp(a.tail_rot[k], b.tail_rot[k], t);
    }
    o.lsho_rot   = v3_lerp(a.lsho_rot,   b.lsho_rot,   t);
    o.larm_rot   = v3_lerp(a.larm_rot,   b.larm_rot,   t);
    o.lfore_rot  = v3_lerp(a.lfore_rot,  b.lfore_rot,  t);
    o.lhand_rot  = v3_lerp(a.lhand_rot,  b.lhand_rot,  t);
    o.rsho_rot   = v3_lerp(a.rsho_rot,   b.rsho_rot,   t);
    o.rarm_rot   = v3_lerp(a.rarm_rot,   b.rarm_rot,   t);
    o.rfore_rot  = v3_lerp(a.rfore_rot,  b.rfore_rot,  t);
    o.rhand_rot  = v3_lerp(a.rhand_rot,  b.rhand_rot,  t);
    o.lthigh_rot = v3_lerp(a.lthigh_rot, b.lthigh_rot, t);
    o.lshin_rot  = v3_lerp(a.lshin_rot,  b.lshin_rot,  t);
    o.lfoot_rot  = v3_lerp(a.lfoot_rot,  b.lfoot_rot,  t);
    o.rthigh_rot = v3_lerp(a.rthigh_rot, b.rthigh_rot, t);
    o.rshin_rot  = v3_lerp(a.rshin_rot,  b.rshin_rot,  t);
    o.rfoot_rot  = v3_lerp(a.rfoot_rot,  b.rfoot_rot,  t);

    o.cheek_glow     = a.cheek_glow     + (b.cheek_glow     - a.cheek_glow)     * t;
    o.iron_tail_glow = a.iron_tail_glow + (b.iron_tail_glow - a.iron_tail_glow) * t;
    o.summon_scale   = a.summon_scale   + (b.summon_scale   - a.summon_scale)   * t;
    o.summon_flash   = a.summon_flash   + (b.summon_flash   - a.summon_flash)   * t;
    return o;
}

static void step_spring_2d(SpringChain2D& s, float impulse_x, float impulse_z, float dt) {
    const float k = g_feel.ear_tail_spring_stiffness;
    const float damp = g_feel.ear_tail_spring_damping;
    s.vx += (impulse_x - k * s.x - damp * s.vx) * dt;
    s.vz += (impulse_z - k * s.z - damp * s.vz) * dt;
    s.x = clampf(s.x + s.vx * dt, -0.45f, 0.45f);
    s.z = clampf(s.z + s.vz * dt, -0.45f, 0.45f);
}

static int get_active_model_slot() {
    if (g_state.current_form == 1 && g_models[1].ready) return 1; // Female Pikachu
    if (g_state.current_form == 3 && g_models[2].ready) return 2; // Auto-Rigged Spirit Beast
    return 0; // Male / Shiny Pikachu
}

static void build_char_world_matrix(float* out, float extra_scale = 1.0f) {
    float sc = g_state.char_scale * extra_scale;
    if (g_state.spatial_pet_mode || g_state.battle_active) {
        Vec3 up_v = get_char_up_world();
        Vec3 z_raw = {sinf(g_state.char_yaw), 0.0f, cosf(g_state.char_yaw)};
        if (fabsf(v3_dot(up_v, z_raw)) > 0.95f) z_raw = {0.0f, 0.0f, 1.0f};
        Vec3 x_right = v3_norm(v3_cross(up_v, z_raw));
        Vec3 z_front = v3_norm(v3_cross(x_right, up_v));

        float m_basis[16], m_pitch[16], m_sc[16], m_r1[16];
        mat4_identity(m_basis);
        m_basis[0] = x_right.x; m_basis[4] = up_v.x; m_basis[8]  = z_front.x; m_basis[12] = g_state.char_pos.x;
        m_basis[1] = x_right.y; m_basis[5] = up_v.y; m_basis[9]  = z_front.y; m_basis[13] = g_state.char_pos.y;
        m_basis[2] = x_right.z; m_basis[6] = up_v.z; m_basis[10] = z_front.z; m_basis[14] = g_state.char_pos.z;
        mat4_rotate_x(m_pitch, g_state.char_pitch);
        mat4_scale(m_sc, sc, sc, sc);
        mat4_mul(m_r1, m_basis, m_pitch);
        mat4_mul(out, m_r1, m_sc);
        return;
    }

    float m_basis[16], m_yaw[16], m_pitch[16], m_sc[16], m_r1[16], m_r2[16];
    mat4_identity(m_basis);
    Vec3 z_front = v3_scale(g_state.anchor_fwd, -1.0f); // Faces directly toward player!
    m_basis[0] = g_state.anchor_right.x; m_basis[4] = g_state.anchor_up.x; m_basis[8]  = z_front.x; m_basis[12] = g_state.char_pos.x;
    m_basis[1] = g_state.anchor_right.y; m_basis[5] = g_state.anchor_up.y; m_basis[9]  = z_front.y; m_basis[13] = g_state.char_pos.y;
    m_basis[2] = g_state.anchor_right.z; m_basis[6] = g_state.anchor_up.z; m_basis[10] = z_front.z; m_basis[14] = g_state.char_pos.z;
    mat4_rotate_y(m_yaw, g_state.char_yaw);
    mat4_rotate_x(m_pitch, g_state.char_pitch);
    mat4_scale(m_sc, sc, sc, sc);
    mat4_mul(m_r1, m_basis, m_yaw);
    mat4_mul(m_r2, m_r1, m_pitch);
    mat4_mul(out, m_r2, m_sc);
}

static void solve_skeleton_and_zones_locked(float dt, Vec3 gaze_target_world) {
    int mslot = get_active_model_slot();
    const SkinnedModel& mdl = g_models[mslot];
    if (!mdl.ready) return;

    bool is_spirit = (mslot == 2);
    CharPose cur_p = eval_action_pose(g_state.current_anim, g_state.anim_time, is_spirit);
    if (g_state.anim_blend < 1.0f) {
        CharPose prv_p = g_state.use_pose_snapshot
                       ? g_state.blend_from_pose
                       : eval_action_pose(g_state.prev_anim, g_state.prev_anim_time, is_spirit);
        cur_p = blend_char_pose(prv_p, cur_p, smoothstepf(0.0f, 1.0f, g_state.anim_blend));
    } else {
        g_state.use_pose_snapshot = false;
    }
    g_state.base_action_pose = cur_p;
    g_state.has_base_pose    = true;

    // 0. Room-Scale Spatial Pet Locomotion Overlays (PokéBall Materialize & Ballistic Leaps!)
    if (g_state.spatial_pet_mode) {
        if (g_state.pet_loco_state == PET_POKEBALL_DROP) {
            if (g_state.loco_timer < 1.12f) {
                cur_p.summon_scale = 0.001f;
                cur_p.summon_flash = 1.0f;
            } else {
                float u = clampf((g_state.loco_timer - 1.12f) / 0.36f, 0.0f, 1.0f);
                cur_p.summon_scale = fmaxf(0.05f, smoothstepf(0.0f, 1.0f, u));
                cur_p.summon_flash = 1.0f - u;
            }
        } else if (g_state.pet_loco_state == PET_JUMP_PREP) {
            float cr = sinf(clampf(g_state.loco_timer / 0.25f, 0.0f, 1.0f) * PI_F * 0.5f);
            cur_p.waist_offset.y -= 0.055f * cr;
            cur_p.spine1_rot.x   += 0.26f * cr;
            cur_p.head_rot.x     -= 0.30f * cr;
            cur_p.lthigh_rot.x   -= 0.46f * cr;
            cur_p.rthigh_rot.x   -= 0.46f * cr;
            cur_p.lshin_rot.x    += 0.68f * cr;
            cur_p.rshin_rot.x    += 0.68f * cr;
        } else if (g_state.pet_loco_state == PET_JUMP_ARC) {
            float u = clampf(g_state.loco_timer / fmaxf(0.20f, g_state.loco_duration), 0.0f, 1.0f);
            float air = sinf(u * PI_F);
            cur_p.spine1_rot.x = -0.18f * air;
            cur_p.head_rot.x   = -0.22f * air;
            cur_p.larm_rot     = {-0.95f * air,  0.22f,  0.32f * air};
            cur_p.rarm_rot     = {-0.95f * air, -0.22f, -0.32f * air};
            cur_p.lthigh_rot.x = (u < 0.55f) ? (0.42f * air) : (-0.38f * air);
            cur_p.rthigh_rot.x = (u < 0.55f) ? (0.42f * air) : (-0.38f * air);
            cur_p.lshin_rot.x  = 0.40f * air;
            cur_p.rshin_rot.x  = 0.40f * air;
            for (int k = 0; k < 3; ++k) {
                cur_p.lear_rot[k].x += 0.28f * air;
                cur_p.rear_rot[k].x += 0.28f * air;
                cur_p.tail_rot[k].x += 0.20f * air;
            }
            cur_p.eye_tile   = EYE_HAPPY;
            cur_p.mouth_tile = MOUTH_OPEN_SMILE;
        } else if (g_state.pet_loco_state == PET_JUMP_LAND) {
            float ld = sinf(clampf(g_state.loco_timer / 0.34f, 0.0f, 1.0f) * PI_F);
            cur_p.waist_offset.y -= 0.042f * ld;
            cur_p.lthigh_rot.x   -= 0.34f * ld;
            cur_p.rthigh_rot.x   -= 0.34f * ld;
            cur_p.lshin_rot.x    += 0.52f * ld;
            cur_p.rshin_rot.x    += 0.52f * ld;
        }
    }

    // 0B. Autonomous Living Idle & Palm-Perch Micro-Habits Layer!
    if (g_state.habit_layer_weight > 0.01f) {
        bool on_palm = (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_ON_HAND);
        CharPose hab_cur = eval_idle_habit_pose(g_state.idle_habit, g_state.habit_subvariant,
                                                g_state.habit_time, on_palm, g_state.palm_walking_now, is_spirit);
        if (g_state.habit_crossfade < 1.0f) {
            CharPose hab_prv = g_state.use_habit_snapshot
                             ? g_state.blend_from_habit_pose
                             : eval_idle_habit_pose(g_state.prev_idle_habit, g_state.habit_subvariant,
                                                    g_state.prev_habit_time, on_palm, false, is_spirit);
            hab_cur = blend_char_pose(hab_prv, hab_cur, smoothstepf(0.0f, 1.0f, g_state.habit_crossfade));
        } else {
            g_state.use_habit_snapshot = false;
        }
        g_state.base_habit_pose = hab_cur;
        g_state.has_habit_pose  = true;
        cur_p = blend_char_pose(cur_p, hab_cur, smoothstepf(0.0f, 1.0f, g_state.habit_layer_weight));
    }

    // 0C. Trained-Dog Obedience & Commanded Backflip Trick Layer!
    if (g_state.dog_trick_blend > 0.01f && g_state.dog_trick_kind != DTRICK_NONE) {
        CharPose dog_cur = eval_dog_trick_pose(g_state.dog_trick_kind, g_state.dog_trick_timer, is_spirit);
        if (g_state.use_dog_snapshot && g_state.dog_trick_crossfade < 1.0f) {
            dog_cur = blend_char_pose(g_state.blend_from_dog_pose, dog_cur, smoothstepf(0.0f, 1.0f, g_state.dog_trick_crossfade));
        } else {
            g_state.use_dog_snapshot = false;
        }
        g_state.base_dog_pose = dog_cur;
        g_state.has_dog_pose  = true;
        cur_p = blend_char_pose(cur_p, dog_cur, smoothstepf(0.0f, 1.0f, g_state.dog_trick_blend));
    }

    // 1. Additive 6DoF Eye / Approaching-Hand Gaze IK (looks up naturally from floor/desk/palm!)
    bool dog_blocks_ik = (g_state.dog_trick_blend > 0.35f) &&
                         (g_state.dog_trick_kind == DTRICK_BACKFLIP || g_state.dog_trick_kind == DTRICK_ROLL_OVER);
    bool habit_owns_head = !dog_blocks_ik && (g_state.dog_trick_blend < 0.35f) &&
                           (g_state.habit_layer_weight > 0.35f) &&
                           (g_state.idle_habit == HABIT_DROWSY_YAWN_NAP ||
                            g_state.idle_habit == HABIT_LOOK_AROUND_SCAN ||
                            g_state.idle_habit == HABIT_GUIDE_LOOK_AHEAD ||
                            g_state.idle_habit == HABIT_GROOM_FACE_EARS ||
                            g_state.idle_habit == HABIT_GROOM_BELLY_TAIL ||
                            g_state.idle_habit == HABIT_QUAD_SCAMPER_SNIFF ||
                            (g_state.idle_habit == HABIT_PALM_STROLL_PEEK && !g_state.palm_walking_now) ||
                            (g_state.idle_habit == HABIT_CURIOUS_SNIFF && (g_state.habit_subvariant & 1) == 0));
    bool allow_ik = !dog_blocks_ik && !habit_owns_head &&
                    ((g_state.dog_trick_blend > 0.25f) ||
                     g_state.current_anim == 0 || g_state.current_anim == 1 ||
                     g_state.current_anim == 3 || g_state.current_anim == 13 ||
                     g_state.current_anim == 16 || g_state.current_anim == 22) &&
                    (!g_state.spatial_pet_mode || g_state.pet_loco_state != PET_JUMP_ARC);
    Vec3 target_ik = {0, 0, 0};
    if (allow_ik) {
        float m_cw[16];
        build_char_world_matrix(m_cw, 1.0f);
        Vec3 head_approx = mat4_transform_point(m_cw, {0.0f, 0.32f, 0.04f});
        Vec3 to_t = v3_norm(v3_sub(gaze_target_world, head_approx));
        Vec3 c_right = v3_norm({m_cw[0], m_cw[1], m_cw[2]});
        Vec3 c_up    = v3_norm({m_cw[4], m_cw[5], m_cw[6]});
        Vec3 c_fwd   = v3_norm({m_cw[8], m_cw[9], m_cw[10]});
        float lx = v3_dot(to_t, c_right);
        float ly = v3_dot(to_t, c_up);
        float lz = v3_dot(to_t, c_fwd);
        if (lz > 0.10f) {
            float max_up_pitch = g_state.spatial_pet_mode ? -0.68f : -0.34f;
            target_ik.y = clampf(atan2f(lx, lz), -0.52f, 0.52f);
            target_ik.x = clampf(-atan2f(ly, lz), max_up_pitch, 0.30f);
        }
    }
    g_state.gaze_rot_smooth = v3_lerp(g_state.gaze_rot_smooth, target_ik, fminf(1.0f, dt * g_feel.gaze_ik_speed));
    if (g_state.spatial_pet_mode) {
        float ik_scale = (cur_p.waist_rot.x > 0.35f) ? 0.42f : 1.0f;
        cur_p.spine1_rot.x += g_state.gaze_rot_smooth.x * 0.20f * ik_scale;
        cur_p.spine2_rot.x += g_state.gaze_rot_smooth.x * 0.28f * ik_scale;
        cur_p.spine2_rot.y += g_state.gaze_rot_smooth.y * 0.35f;
        cur_p.head_rot.x    = clampf(cur_p.head_rot.x + g_state.gaze_rot_smooth.x * 0.60f * ik_scale, -0.88f, 0.55f);
        cur_p.head_rot.y   += g_state.gaze_rot_smooth.y * 0.65f;
    } else {
        float ik_scale = (cur_p.waist_rot.x > 0.35f) ? 0.50f : 1.0f;
        cur_p.spine2_rot.x += g_state.gaze_rot_smooth.x * 0.32f * ik_scale;
        cur_p.spine2_rot.y += g_state.gaze_rot_smooth.y * 0.35f;
        cur_p.head_rot.x    = clampf(cur_p.head_rot.x + g_state.gaze_rot_smooth.x * 0.68f * ik_scale, -0.88f, 0.55f);
        cur_p.head_rot.y   += g_state.gaze_rot_smooth.y * 0.65f;
    }

    // 2. Additive Live Touch & Randomized Hand-Affection IK Reactions!
    if (g_state.pet_head_amount > 0.02f) {
        float pa = g_state.pet_head_amount;
        float t = g_state.real_time;
        int hv = g_state.head_pet_variant % 3;
        if (hv == 0) {
            // Variant 0: Eagerly pushes crown UP into your stroking palm + happy tail wag!
            cur_p.waist_offset.y += 0.018f * pa;
            cur_p.spine1_rot.x   -= 0.12f * pa;
            cur_p.head_rot.x     -= (0.28f + 0.06f * sinf(t * 7.0f)) * pa;
            cur_p.head_rot.z     += clampf(g_state.pet_hand_offset.x * -3.2f, -0.32f, 0.32f) * pa;
            for (int k = 0; k < 3; ++k) {
                cur_p.lear_rot[k].z += 0.20f * pa;
                cur_p.rear_rot[k].z -= 0.20f * pa;
                cur_p.tail_rot[k].y += sinf(t * 14.0f - k * 0.4f) * 0.28f * pa;
            }
            cur_p.mouth_tile = MOUTH_OPEN_SMILE;
        } else if (hv == 1) {
            // Variant 1: Melts with "airplane ears" folded softly back + gentle side-to-side nuzzle!
            float nuz = sinf(t * 5.2f);
            cur_p.waist_offset.y -= 0.014f * pa;
            cur_p.head_rot.x     -= 0.16f * pa;
            cur_p.head_rot.y     += nuz * 0.14f * pa;
            cur_p.head_rot.z     += (nuz * 0.16f + clampf(g_state.pet_hand_offset.x * -2.6f, -0.26f, 0.26f)) * pa;
            for (int k = 0; k < 3; ++k) {
                cur_p.lear_rot[k].x += 0.24f * pa;
                cur_p.lear_rot[k].z += 0.34f * pa;
                cur_p.rear_rot[k].x += 0.24f * pa;
                cur_p.rear_rot[k].z -= 0.34f * pa;
            }
            cur_p.mouth_tile = MOUTH_CAT_SMILE;
        } else {
            // Variant 2: Blissful puppy hind-foot thump + paws curled cutely at chest!
            float thump = fmaxf(0.0f, sinf(t * 16.0f));
            cur_p.head_rot.x   -= 0.22f * pa;
            cur_p.head_rot.z   += (0.14f + clampf(g_state.pet_hand_offset.x * -2.8f, -0.28f, 0.28f)) * pa;
            cur_p.larm_rot     = v3_lerp(cur_p.larm_rot, {-0.15f, -0.42f, 0.0f}, pa * 0.85f);
            cur_p.rarm_rot     = v3_lerp(cur_p.rarm_rot, {-0.15f,  0.42f, 0.0f}, pa * 0.85f);
            cur_p.rthigh_rot.x -= thump * 0.36f * pa;
            cur_p.rshin_rot.x  += thump * 0.45f * pa;
            for (int k = 0; k < 3; ++k) cur_p.tail_rot[k].y += sinf(t * 12.0f) * 0.24f * pa;
            cur_p.mouth_tile   = MOUTH_BIG_LAUGH;
        }
        cur_p.eye_tile   = EYE_HAPPY;
        cur_p.cheek_glow = fmaxf(cur_p.cheek_glow, 0.45f * pa);
    } else if (g_state.pet_afterglow_tmr > 0.01f) {
        // Cute lingering afterglow when your hand lifts off: little ear-shake & paw cheek-rub!
        float u = clampf(g_state.pet_afterglow_tmr / 0.85f, 0.0f, 1.0f);
        float env = sinf(u * PI_F);
        float sh = sinf(g_state.real_time * 24.0f);
        cur_p.head_rot.z += sh * 0.14f * env;
        cur_p.rarm_rot   = v3_lerp(cur_p.rarm_rot, {-0.85f, 0.38f, -0.15f}, env * 0.75f);
        for (int k = 0; k < 3; ++k) {
            cur_p.lear_rot[k].z += sh * 0.16f * env;
            cur_p.rear_rot[k].z += sh * 0.16f * env;
        }
        cur_p.eye_tile   = EYE_HAPPY;
        cur_p.mouth_tile = MOUTH_CAT_SMILE;
    }

    // 2B. Smoothly Crossfaded Bare-Hand & Fingertip Affection Modes (Zero Bone Popping!)
    if (g_state.aff_blend > 0.02f && g_state.aff_active_mode != AFF_NONE && g_state.pet_head_amount < 0.45f) {
        float w = smoothstepf(0.0f, 1.0f, g_state.aff_blend) * (1.0f - clampf(g_state.pet_head_amount * 1.4f, 0.0f, 1.0f));
        float t = g_state.real_time;
        int av = g_state.aff_variant;

        float m_cw[16];
        build_char_world_matrix(m_cw, 1.0f);
        Vec3 c_right = v3_norm({m_cw[0], m_cw[1], m_cw[2]});
        Vec3 c_up    = v3_norm({m_cw[4], m_cw[5], m_cw[6]});
        Vec3 c_fwd   = v3_norm({m_cw[8], m_cw[9], m_cw[10]});

        Vec3 rel = v3_scale(v3_sub(g_state.aff_target_world, g_state.char_pos),
                            1.0f / fmaxf(0.14f, g_state.char_scale));
        float lx = v3_dot(rel, c_right);
        float ly = v3_dot(rel, c_up);
        float lz = v3_dot(rel, c_fwd);

        if (g_state.aff_switch_blend < 0.99f && g_state.aff_prev_mode != AFF_NONE &&
            g_state.aff_prev_mode != g_state.aff_active_mode) {
            CharPose pose_prev = cur_p;
            CharPose pose_curr = cur_p;
            apply_single_aff_pose(pose_prev, g_state.aff_prev_mode,   av, t, lx, ly, lz, w);
            apply_single_aff_pose(pose_curr, g_state.aff_active_mode, av, t, lx, ly, lz, w);
            cur_p = blend_char_pose(pose_prev, pose_curr, smoothstepf(0.0f, 1.0f, g_state.aff_switch_blend));
        } else {
            apply_single_aff_pose(cur_p, g_state.aff_active_mode, av, t, lx, ly, lz, w);
        }
    }

    // 2C. Hand-Feeding Anticipation & 3D Fetch-Ball Poses (Scoop / Carry-Trot / Proud Offer!)
    if (g_state.berry_active && g_state.berry_in_hand_idx >= 0) {
        // Eagerly begs with clasped paws & wagging tail while watching the delicious berry in your fingers!
        float beg = sinf(g_state.real_time * 12.0f);
        cur_p.spine1_rot.x += 0.14f;
        cur_p.larm_rot      = v3_lerp(cur_p.larm_rot, {-0.26f + beg * 0.08f, -0.48f, 0.0f}, 0.85f);
        cur_p.rarm_rot      = v3_lerp(cur_p.rarm_rot, {-0.26f - beg * 0.08f,  0.48f, 0.0f}, 0.85f);
        for (int k = 0; k < 3; ++k) cur_p.tail_rot[k].y += sinf(g_state.real_time * 15.0f - k * 0.4f) * 0.30f;
        cur_p.eye_tile   = EYE_NORMAL;
        cur_p.mouth_tile = (beg > 0.0f) ? MOUTH_OPEN_SMILE : MOUTH_SURPRISE_O;
    } else if (g_state.fetch_state == FETCH_IN_USER_HAND) {
        // Excited All-Fours Play-Bow Crouch wagging tail rapidly while watching the ball in your hand!
        float ex = sinf(g_state.real_time * 15.0f);
        cur_p.waist_offset = {0.0f, -0.056f + fabsf(ex) * 0.008f, 0.010f};
        cur_p.waist_rot    = {0.64f, 0.0f, 0.0f};
        cur_p.spine1_rot   = {-0.08f, 0.0f, 0.0f};
        cur_p.head_rot     = {-0.52f, 0.0f, ex * 0.08f};
        cur_p.larm_rot     = {-0.52f, -0.20f, 0.0f};
        cur_p.rarm_rot     = {-0.52f,  0.20f, 0.0f};
        cur_p.lthigh_rot   = {-0.38f, 0.0f,  0.10f};
        cur_p.rthigh_rot   = {-0.38f, 0.0f, -0.10f};
        cur_p.lshin_rot    = { 0.65f, 0.0f,  0.0f};
        cur_p.rshin_rot    = { 0.65f, 0.0f,  0.0f};
        for (int k = 0; k < 3; ++k) {
            cur_p.tail_rot[k] = {-0.36f + k * 0.10f, sinf(g_state.real_time * 16.0f - k * 0.4f) * 0.34f, 0.0f};
        }
        cur_p.eye_tile   = EYE_NORMAL;
        cur_p.mouth_tile = (ex > 0.0f) ? MOUTH_OPEN_SMILE : MOUTH_CAT_SMILE;
    } else if (g_state.fetch_state == FETCH_PIKA_SCOOP) {
        // Scoops the ball up from the ground with both little yellow paws!
        float u = clampf(g_state.fetch_timer / 0.52f, 0.0f, 1.0f);
        float dip = sinf(u * PI_F);
        cur_p.waist_offset.y -= 0.052f * dip;
        cur_p.spine1_rot.x   += 0.44f * dip;
        cur_p.head_rot.x     += 0.25f * dip;
        cur_p.larm_rot        = {-0.15f + 0.35f * dip, -0.58f,  0.12f};
        cur_p.rarm_rot        = {-0.15f + 0.35f * dip,  0.58f, -0.12f};
        cur_p.eye_tile        = EYE_HAPPY;
        cur_p.mouth_tile      = MOUTH_OPEN_SMILE;
    } else if (g_state.fetch_state == FETCH_PIKA_RETURN) {
        // Trots happily back toward you hugging the fetched ball snugly against its chest!
        cur_p.spine1_rot.x  = 0.10f;
        cur_p.head_rot.x    = -0.10f;
        cur_p.larm_rot      = {-0.26f, -0.60f,  0.12f};
        cur_p.lfore_rot     = {-0.20f, -0.38f,  0.0f};
        cur_p.rarm_rot      = {-0.26f,  0.60f, -0.12f};
        cur_p.rfore_rot     = {-0.20f,  0.38f,  0.0f};
        cur_p.eye_tile      = EYE_HAPPY;
        cur_p.mouth_tile    = MOUTH_OPEN_SMILE;
    } else if (g_state.fetch_state == FETCH_PIKA_OFFER) {
        // Proudly stretches up holding the ball forward & upward with both paws for you to take!
        float bob = sinf(g_state.real_time * 5.2f);
        cur_p.waist_offset.y += 0.012f + fabsf(bob) * 0.010f;
        cur_p.spine1_rot.x   -= 0.10f;
        cur_p.head_rot        = {-0.22f, 0.0f, 0.16f + bob * 0.05f};
        cur_p.larm_rot        = {-0.56f, -0.48f,  0.14f};
        cur_p.lfore_rot       = {-0.18f, -0.28f,  0.0f};
        cur_p.rarm_rot        = {-0.56f,  0.48f, -0.14f};
        cur_p.rfore_rot       = {-0.18f,  0.28f,  0.0f};
        for (int k = 0; k < 3; ++k) cur_p.tail_rot[k].y += sinf(g_state.real_time * 13.0f - k * 0.4f) * 0.30f;
        cur_p.eye_tile   = EYE_HAPPY;
        cur_p.mouth_tile = MOUTH_BIG_LAUGH;
        cur_p.cheek_tile = CHEEK_WARM_BLUSH;
    }

    // 2D. Two-Hand Side-Palm Cuddle ("一只手托举 + 另一只手手心正面向上在旁边 -> 贴近手心撒娇!")
    if (g_state.side_cuddle_blend > 0.02f) {
        float cw  = smoothstepf(0.0f, 1.0f, g_state.side_cuddle_blend);
        float t   = g_state.real_time;
        float nuz = sinf(t * 3.2f);
        float purr = sinf(t * 5.6f);
        int   sv  = g_state.side_cuddle_variant % 3;

        CharPose cud = cur_p;
        cud.waist_offset = {0.0f, -0.050f + 0.004f * purr, 0.028f};
        cud.waist_rot    = {0.50f, nuz * 0.08f, 0.0f};
        cud.spine1_rot   = {0.06f, nuz * 0.10f, 0.0f};
        if (sv == 0) {
            // Softly rests left/right rosy cheek down onto your warm upward palm & rubs gently!
            cud.head_rot = {-0.26f + 0.05f * purr, nuz * 0.16f, 0.30f + nuz * 0.10f};
            cud.larm_rot = {-0.58f, -0.24f,  0.08f};
            cud.rarm_rot = {-0.58f,  0.24f, -0.08f};
        } else if (sv == 1) {
            // Reaches both little yellow paws onto the rim of your second palm & rests chin cozily!
            cud.head_rot = {-0.22f + 0.06f * purr, nuz * 0.12f, nuz * 0.16f};
            cud.larm_rot = {-0.66f + 0.06f * purr, -0.32f,  0.10f};
            cud.rarm_rot = {-0.66f - 0.06f * purr,  0.32f, -0.10f};
        } else {
            // Tilts head deep into your upward palm with happy hind-leg cuddle wiggle!
            cud.head_rot = {-0.28f, -0.14f + nuz * 0.12f, -0.32f - nuz * 0.08f};
            cud.larm_rot = {-0.54f, -0.28f,  0.08f};
            cud.rarm_rot = {-0.54f,  0.28f, -0.08f};
        }
        cud.lthigh_rot = {-0.40f, 0.0f,  0.10f};
        cud.rthigh_rot = {-0.40f, 0.0f, -0.10f};
        cud.lshin_rot  = { 0.66f, 0.0f,  0.0f};
        cud.rshin_rot  = { 0.66f, 0.0f,  0.0f};
        for (int k = 0; k < 3; ++k) {
            cud.lear_rot[k] = {0.22f, 0.0f,  0.28f};
            cud.rear_rot[k] = {0.22f, 0.0f, -0.28f};
            cud.tail_rot[k] = {-0.34f + k * 0.09f, sinf(t * 8.5f - k * 0.4f) * 0.24f, 0.0f};
        }
        cud.eye_tile   = EYE_HAPPY;
        cud.mouth_tile = (purr > 0.35f) ? MOUTH_OPEN_SMILE : MOUTH_CAT_SMILE;
        cud.cheek_glow = 0.45f;
        cur_p = blend_char_pose(cur_p, cud, cw);
    }

    // 2E. 6DoF Head-Tilt Mirroring ("歪头模仿你") & Mutual Eye-Contact Warmth ("温柔注视回应")
    if (g_state.mirror_tilt_blend > 0.02f) {
        float mw   = smoothstepf(0.0f, 1.0f, g_state.mirror_tilt_blend);
        float roll = g_state.mirror_tilt_angle * mw;
        float tw   = sinf(g_state.real_time * 9.0f) * 0.045f * mw;
        cur_p.spine2_rot.z += roll * 0.24f;
        cur_p.head_rot.z    = clampf(cur_p.head_rot.z + roll, -0.58f, 0.58f);
        cur_p.head_rot.x   -= 0.06f * mw;
        // Asymmetric curious ear perk!
        for (int k = 0; k < 3; ++k) {
            if (roll < 0.0f) {
                cur_p.lear_rot[k].z -= (0.16f + tw) * mw;
                cur_p.rear_rot[k].z -= 0.06f * mw;
            } else {
                cur_p.rear_rot[k].z += (0.16f + tw) * mw;
                cur_p.lear_rot[k].z += 0.06f * mw;
            }
        }
        if (mw > 0.45f) {
            cur_p.eye_tile   = EYE_NORMAL;
            cur_p.mouth_tile = (fabsf(roll) > 0.28f) ? MOUTH_SURPRISE_O : MOUTH_CAT_SMILE;
        }
    } else if (g_state.mutual_gaze_blend > 0.02f) {
        float gw  = smoothstepf(0.0f, 1.0f, g_state.mutual_gaze_blend);
        float sw  = sinf(g_state.real_time * 4.6f);
        cur_p.head_rot.z += sw * 0.09f * gw;
        cur_p.rarm_rot    = v3_lerp(cur_p.rarm_rot, {-0.48f, 0.36f, -0.10f + sw * 0.08f}, gw * 0.65f);
        for (int k = 0; k < 3; ++k) {
            cur_p.lear_rot[k].z += fmaxf(0.0f, sw) * 0.14f * gw;
            cur_p.tail_rot[k].y += sinf(g_state.real_time * 7.5f - k * 0.4f) * 0.20f * gw;
        }
        if (gw > 0.40f) {
            cur_p.eye_tile   = EYE_HAPPY;
            cur_p.mouth_tile = MOUTH_CAT_SMILE;
            cur_p.cheek_tile = CHEEK_WARM_BLUSH;
            cur_p.cheek_glow = fmaxf(cur_p.cheek_glow, 0.36f * gw);
        }
    }

    if (g_state.cheek_zap_timer > 0.0f) {
        cur_p.eye_tile   = EYE_WINCE;
        cur_p.mouth_tile = MOUTH_OPEN_SMILE;
        cur_p.cheek_tile = CHEEK_WHITE_BOLT;
        cur_p.cheek_glow = 1.25f;
    }
    if (g_state.belly_laugh_blend > 0.02f) {
        float bw = smoothstepf(0.0f, 1.0f, g_state.belly_laugh_blend);
        float wig = sinf(g_state.real_time * 12.0f) * bw;
        cur_p.waist_offset.y -= 0.018f * bw;
        cur_p.spine1_rot.x   -= 0.14f * bw;
        cur_p.head_rot.z     += wig * 0.14f;
        cur_p.larm_rot        = v3_lerp(cur_p.larm_rot, {0.18f + wig * 0.18f, -0.52f, 0.0f}, bw);
        cur_p.rarm_rot        = v3_lerp(cur_p.rarm_rot, {0.18f - wig * 0.18f,  0.52f, 0.0f}, bw);
        cur_p.eye_tile        = EYE_HAPPY;
        cur_p.mouth_tile      = MOUTH_BIG_LAUGH;
    }

    // 3. Natural Automatic Eye Blinking (when eyes are normal open)
    if (cur_p.eye_tile == EYE_NORMAL && g_state.blink_dur > 0.0f) {
        cur_p.eye_tile = (g_state.blink_dur > 0.045f && g_state.blink_dur < 0.115f) ? EYE_CLOSED : EYE_HALF_LID;
    }

    // 4. Manual Facial Expression Override (from Phone Test Console)
    if (g_state.expr_override >= 0) {
        switch (g_state.expr_override) {
            case 0: cur_p.eye_tile = EYE_NORMAL; cur_p.mouth_tile = MOUTH_CAT_SMILE;  cur_p.cheek_tile = CHEEK_RED_NORMAL; break;
            case 1: cur_p.eye_tile = EYE_HAPPY;  cur_p.mouth_tile = MOUTH_BIG_LAUGH;  cur_p.cheek_tile = CHEEK_WARM_BLUSH; cur_p.cheek_glow = 0.5f; break;
            case 2: cur_p.eye_tile = EYE_ANGRY;  cur_p.mouth_tile = MOUTH_GRIMACE;    cur_p.cheek_tile = CHEEK_YELLOW_ZAP; cur_p.cheek_glow = 0.9f; break;
            case 3: cur_p.eye_tile = EYE_SAD;    cur_p.mouth_tile = MOUTH_SAD_FROWN;  cur_p.cheek_tile = CHEEK_RED_NORMAL; break;
            case 4: cur_p.eye_tile = EYE_WINCE;  cur_p.mouth_tile = MOUTH_SURPRISE_O; cur_p.cheek_tile = CHEEK_WHITE_BOLT; cur_p.cheek_glow = 1.2f; break;
        }
    }

    // 5. Layer 3D Spring-Damper Physics onto Ears & Tail
    for (int k = 0; k < 3; ++k) {
        float w = 0.45f + 0.30f * (float)k;
        cur_p.lear_rot[k].x += g_state.spring_lear.x * w;
        cur_p.lear_rot[k].z += g_state.spring_lear.z * w;
        cur_p.rear_rot[k].x += g_state.spring_rear.x * w;
        cur_p.rear_rot[k].z += g_state.spring_rear.z * w;
        cur_p.tail_rot[k].x += g_state.spring_tail.x * w;
        cur_p.tail_rot[k].y += g_state.spring_tail.z * w;
    }

    // 5B. Universal Physical Anti-Clipping Tail Guard:
    //     Whenever Pikachu pitches forward (四足小跑, 伏特冲锋, 电光一闪, 俯身捡球, 松鼠四足趴姿),
    //     counter-pitch the tail backward (-X) so the lightning tail NEVER clips into back or head!
    float body_fwd_pitch = fmaxf(0.0f, cur_p.waist_rot.x + cur_p.hips_rot.x + fmaxf(0.0f, cur_p.spine1_rot.x) * 0.65f);
    if (body_fwd_pitch > 0.04f) {
        float tg = g_feel.tail_anti_clip_gain;
        cur_p.tail_rot[0].x = fminf(cur_p.tail_rot[0].x, 0.02f - body_fwd_pitch * tg);
        cur_p.tail_rot[1].x = fminf(cur_p.tail_rot[1].x, 0.02f - body_fwd_pitch * (tg * 0.607f));
        cur_p.tail_rot[2].x = fminf(cur_p.tail_rot[2].x, 0.04f - body_fwd_pitch * (tg * 0.321f));
    }

    g_state.eval_pose = cur_p;

    // 6. Hierarchical Bone Transform Evaluation using Universal Similarity Transform:
    //    R_local_delta = R_w0^T * R_char_delta * R_w0
    float char_world_mats[MAX_BONES][16];
    for (int bi = 0; bi < mdl.num_bones; ++bi) {
        const BoneInfo& b = mdl.bones[bi];
        Vec3 c_rot = {0, 0, 0};
        Vec3 c_off = {0, 0, 0};
        int ci = (b.chain_idx < 0) ? 0 : ((b.chain_idx > 2) ? 2 : b.chain_idx);

        switch (b.role) {
            case ROLE_WAIST:     c_rot = cur_p.waist_rot;  c_off = cur_p.waist_offset; break;
            case ROLE_HIPS:      c_rot = cur_p.hips_rot;   break;
            case ROLE_BELLY:     c_rot = cur_p.belly_rot;  break;
            case ROLE_SPINE1:    c_rot = cur_p.spine1_rot; break;
            case ROLE_SPINE2:    c_rot = cur_p.spine2_rot; break;
            case ROLE_HEAD:      c_rot = cur_p.head_rot;   break;
            case ROLE_EAR:       c_rot = (b.side >= 0) ? cur_p.lear_rot[ci] : cur_p.rear_rot[ci]; break;
            case ROLE_SHOULDER:  c_rot = (b.side >= 0) ? cur_p.lsho_rot     : cur_p.rsho_rot;     break;
            case ROLE_UPPER_ARM: c_rot = (b.side >= 0) ? cur_p.larm_rot     : cur_p.rarm_rot;     break;
            case ROLE_FORE_ARM:  c_rot = (b.side >= 0) ? cur_p.lfore_rot    : cur_p.rfore_rot;    break;
            case ROLE_HAND:      c_rot = (b.side >= 0) ? cur_p.lhand_rot    : cur_p.rhand_rot;    break;
            case ROLE_THIGH:     c_rot = (b.side >= 0) ? cur_p.lthigh_rot   : cur_p.rthigh_rot;   break;
            case ROLE_SHIN:      c_rot = (b.side >= 0) ? cur_p.lshin_rot    : cur_p.rshin_rot;    break;
            case ROLE_FOOT:      c_rot = (b.side >= 0) ? cur_p.lfoot_rot    : cur_p.rfoot_rot;    break;
            case ROLE_TAIL:      c_rot = cur_p.tail_rot[ci]; break;
            default: break;
        }

        float r_char[9], rw0_t[9], tmp3[9], r_loc_delta[9], r_bind_loc[9], r_final_loc[9];
        euler_yxz_to_mat3_col(r_char, c_rot);
        mat3_transpose(rw0_t, b.world_rot);
        mat3_mul(tmp3, rw0_t, r_char);
        mat3_mul(r_loc_delta, tmp3, b.world_rot);

        quat_to_mat3_col(r_bind_loc, b.local_quat);
        mat3_mul(r_final_loc, r_bind_loc, r_loc_delta);

        Vec3 t_loc = b.local_pos;
        if (b.parent >= 0 && (fabsf(c_off.x) > 1e-6f || fabsf(c_off.y) > 1e-6f || fabsf(c_off.z) > 1e-6f)) {
            float prw_t[9];
            mat3_transpose(prw_t, mdl.bones[b.parent].world_rot);
            t_loc = v3_add(t_loc, mat3_mul_vec(prw_t, c_off));
        } else if (b.parent < 0) {
            t_loc = v3_add(t_loc, c_off);
        }

        float L[16];
        mat4_identity(L);
        L[0] = r_final_loc[0]; L[4] = r_final_loc[3]; L[8]  = r_final_loc[6]; L[12] = t_loc.x;
        L[1] = r_final_loc[1]; L[5] = r_final_loc[4]; L[9]  = r_final_loc[7]; L[13] = t_loc.y;
        L[2] = r_final_loc[2]; L[6] = r_final_loc[5]; L[10] = r_final_loc[8]; L[14] = t_loc.z;

        if (b.parent >= 0 && b.parent < bi) {
            mat4_mul(char_world_mats[bi], char_world_mats[b.parent], L);
        } else {
            memcpy(char_world_mats[bi], L, 16 * sizeof(float));
        }

        mat4_mul(&g_state.gpu_bone_mats[bi * 16], char_world_mats[bi], b.inv_bind_mat);
    }

    // 7. Compute Exact World-Space Anatomical Touch Zones & Feed Inertia into Ear/Tail Springs!
    float m_cw[16];
    build_char_world_matrix(m_cw, cur_p.summon_scale);
    auto bone_world_pt = [&](int idx, Vec3 local_fallback) -> Vec3 {
        if (idx >= 0 && idx < mdl.num_bones) {
            Vec3 cp = {char_world_mats[idx][12], char_world_mats[idx][13], char_world_mats[idx][14]};
            return mat4_transform_point(m_cw, cp);
        }
        return mat4_transform_point(m_cw, local_fallback);
    };

    Vec3 head_w = bone_world_pt(mdl.idx_head, {0.0f, 0.30f, 0.03f});
    g_state.zone_head_crown = bone_world_pt(mdl.idx_end_head, {0.0f, 0.42f, 0.00f});
    g_state.zone_lear       = bone_world_pt(mdl.idx_lear_tip, { 0.14f, 0.46f, -0.02f});
    g_state.zone_rear       = bone_world_pt(mdl.idx_rear_tip, {-0.14f, 0.46f, -0.02f});
    g_state.zone_belly      = bone_world_pt(mdl.idx_spine1,   {0.0f, 0.16f, 0.08f});
    g_state.zone_tail       = bone_world_pt(mdl.idx_tail_tip, {0.0f, 0.28f, -0.20f});

    Vec3 lh_w = bone_world_pt(mdl.idx_lhand_tip, { 0.08f, 0.26f, 0.14f});
    Vec3 rh_w = bone_world_pt(mdl.idx_rhand_tip, {-0.08f, 0.26f, 0.14f});
    g_state.paws_midpoint = v3_lerp(lh_w, rh_w, 0.5f);

    // Cheek world positions relative to animated Head!
    if (mdl.idx_head >= 0) {
        Vec3 hc = {char_world_mats[mdl.idx_head][12], char_world_mats[mdl.idx_head][13], char_world_mats[mdl.idx_head][14]};
        g_state.zone_lcheek = mat4_transform_point(m_cw, {hc.x + 0.075f, hc.y + 0.045f, hc.z + 0.085f});
        g_state.zone_rcheek = mat4_transform_point(m_cw, {hc.x - 0.075f, hc.y + 0.045f, hc.z + 0.085f});
    }

    // Inject head/hips motion inertia into ear & tail springs
    if (g_state.spring_init) {
        Vec3 h_vel = v3_scale(v3_sub(head_w, g_state.prev_head_world), 1.0f / fmaxf(0.004f, dt));
        Vec3 b_vel = v3_scale(v3_sub(g_state.zone_belly, g_state.prev_hips_world), 1.0f / fmaxf(0.004f, dt));
        float imp_y = clampf(-h_vel.y * 2.2f, -4.5f, 4.5f);
        float imp_x = clampf(-h_vel.x * 2.0f, -4.5f, 4.5f);
        step_spring_2d(g_state.spring_lear, imp_y,  imp_x, dt);
        step_spring_2d(g_state.spring_rear, imp_y,  imp_x, dt);
        step_spring_2d(g_state.spring_tail, clampf(-b_vel.y * 2.0f, -4.0f, 4.0f), clampf(-b_vel.x * 2.5f, -4.5f, 4.5f), dt);
    } else {
        g_state.spring_init = true;
    }
    g_state.prev_head_world = head_w;
    g_state.prev_hips_world = g_state.zone_belly;
}

// ============================================================================
// 6B. Next-Gen Symmetric 5-Pokémon Turn-Based AR Battle & 6-Ultimate VFX Engine
// ============================================================================
struct SpeciesMeta {
    int   model_slot;      // PKMR model slot (0=PikachuM, 4..7=Official 3DS PKMR+PKMA)
    int   tex_norm_slot;   // g_char_textures index (Normal)
    int   tex_shiny_slot;  // g_char_textures index (Shiny)
    int   type1;
    int   type2;
    float base_hp;
    float base_speed;
    float target_ar_height_m; // ModelAdapter automatic AR combat height normalization!
    int   default_moves[4];
};

static const SpeciesMeta kSpeciesTable[NUM_BATTLE_SPECIES] = {
    // 0: ⚡ 皮卡丘 (Pikachu)
    {0, 0,  5,  PTYPE_ELECTRIC, PTYPE_NONE,   220.0f, 112.0f, 0.44f,
     {UMOVE_THUNDERBOLT, UMOVE_QUICK_ATTACK, UMOVE_IRON_TAIL, UMOVE_PSYCHIC}},
    // 1: 🔥 喷火龙 (Charizard)
    {4, 16, 17, PTYPE_FIRE,     PTYPE_FLYING, 265.0f, 100.0f, 0.76f,
     {UMOVE_FIRE_BLAST, UMOVE_DRACO_METEOR, UMOVE_FLAMETHROWER, UMOVE_DRAGON_CLAW}},
    // 2: 🌊 水箭龟 (Blastoise)
    {5, 18, 19, PTYPE_WATER,    PTYPE_NONE,   280.0f,  78.0f, 0.68f,
     {UMOVE_HYDRO_PUMP, UMOVE_ICE_BEAM, UMOVE_DRACO_METEOR, UMOVE_IRON_TAIL}},
    // 3: 🍃 妙蛙花 (Venusaur)
    {6, 20, 21, PTYPE_GRASS,    PTYPE_POISON, 275.0f,  80.0f, 0.66f,
     {UMOVE_LEAF_STORM, UMOVE_SLUDGE_BOMB, UMOVE_PSYCHIC, UMOVE_THUNDERBOLT}},
    // 4: 🔮 超梦 (Mewtwo)
    {7, 22, 23, PTYPE_PSYCHIC,  PTYPE_NONE,   295.0f, 130.0f, 0.80f,
     {UMOVE_PSYCHIC, UMOVE_FIRE_BLAST, UMOVE_THUNDERBOLT, UMOVE_HYDRO_PUMP}}
};

struct MoveMeta {
    int   type;
    float power;
    bool  is_physical;
    int   priority;
    int   ailment;       // BattleStatusId
    float ailment_prob;
    float duration_sec;
    int   sfx_arg;       // PokemonAudioEngine Dual-Layer Synth ID (type = 10)
    int   pika_anim;     // Pikachu 24-action index when Pikachu casts this move
};

static const MoveMeta kMoveTable[NUM_UNIFIED_MOVES] = {
    // 0: UMOVE_THUNDERBOLT (十万伏特)
    {PTYPE_ELECTRIC,  95.0f, false, 0, BSTATUS_PAR,  0.25f, 1.62f, 0,  5},
    // 1: UMOVE_FIRE_BLAST (大字爆炎)
    {PTYPE_FIRE,     110.0f, false, 0, BSTATUS_BRN,  0.25f, 1.58f, 1, 19},
    // 2: UMOVE_HYDRO_PUMP (高压水炮)
    {PTYPE_WATER,    110.0f, false, 0, BSTATUS_NONE, 0.00f, 1.65f, 2,  7},
    // 3: UMOVE_LEAF_STORM (飞叶风暴)
    {PTYPE_GRASS,    115.0f, false, 0, BSTATUS_NONE, 0.00f, 1.70f, 3, 17},
    // 4: UMOVE_DRACO_METEOR (流星群)
    {PTYPE_DRAGON,   120.0f, false, 0, BSTATUS_NONE, 0.00f, 1.95f, 4,  5},
    // 5: UMOVE_PSYCHIC (精神强念)
    {PTYPE_PSYCHIC,   95.0f, false, 0, BSTATUS_NONE, 0.00f, 1.65f, 5, 14},
    // 6: UMOVE_QUICK_ATTACK (电光一闪)
    {PTYPE_NORMAL,    65.0f, true,  1, BSTATUS_NONE, 0.00f, 1.55f, 8,  8},
    // 7: UMOVE_IRON_TAIL (铁尾)
    {PTYPE_STEEL,    100.0f, true,  0, BSTATUS_NONE, 0.00f, 1.68f, 8,  6},
    // 8: UMOVE_FLAMETHROWER (喷射火焰)
    {PTYPE_FIRE,      90.0f, false, 0, BSTATUS_BRN,  0.20f, 1.65f, 9, 19},
    // 9: UMOVE_DRAGON_CLAW (龙之爪)
    {PTYPE_DRAGON,    85.0f, true,  0, BSTATUS_NONE, 0.00f, 1.62f, 8,  8},
    // 10: UMOVE_ICE_BEAM (冰冻光束)
    {PTYPE_ICE,       90.0f, false, 0, BSTATUS_FRZ,  0.30f, 1.60f, 6,  7},
    // 11: UMOVE_SLUDGE_BOMB (污泥炸弹)
    {PTYPE_POISON,    90.0f, false, 0, BSTATUS_PSN,  0.35f, 1.60f, 7,  7},
    // 12: UMOVE_VOLT_TACKLE (伏特攻击)
    {PTYPE_ELECTRIC, 120.0f, true,  0, BSTATUS_PAR,  0.20f, 1.75f, 10, 9}
};

// Full Canonical 18x18 Pokémon Type Effectiveness Chart (x2 encoded: 0=0x, 1=0.5x, 2=1x, 4=2x)
static const uint8_t kTypeChartX2[18][18] = {
    // Nor Fir Wat Ele Gra Ice Fig Poi Gro Fly Psy Bug Roc Gho Dra Dar Ste Fai
    {  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  1,  0,  2,  2,  1,  2 }, // Normal
    {  2,  1,  1,  2,  4,  4,  2,  2,  2,  2,  2,  4,  1,  2,  1,  2,  4,  2 }, // Fire
    {  2,  4,  1,  2,  1,  2,  2,  2,  4,  2,  2,  2,  4,  2,  1,  2,  2,  2 }, // Water
    {  2,  2,  4,  1,  1,  2,  2,  2,  0,  4,  2,  2,  2,  2,  1,  2,  2,  2 }, // Electric
    {  2,  1,  4,  2,  1,  2,  2,  1,  4,  1,  2,  1,  4,  2,  1,  2,  1,  2 }, // Grass
    {  2,  1,  1,  2,  4,  1,  2,  2,  4,  4,  2,  2,  2,  2,  4,  2,  1,  2 }, // Ice
    {  4,  2,  2,  2,  2,  4,  2,  1,  2,  1,  1,  1,  4,  0,  2,  4,  4,  1 }, // Fighting
    {  2,  2,  2,  2,  4,  2,  2,  1,  1,  2,  2,  2,  1,  1,  2,  2,  0,  4 }, // Poison
    {  2,  4,  2,  4,  1,  2,  2,  4,  2,  0,  2,  1,  4,  2,  2,  2,  4,  2 }, // Ground
    {  2,  2,  2,  1,  4,  2,  4,  2,  2,  2,  2,  4,  1,  2,  2,  2,  1,  2 }, // Flying
    {  2,  2,  2,  2,  2,  2,  4,  4,  2,  2,  1,  2,  2,  2,  2,  0,  1,  2 }, // Psychic
    {  2,  1,  2,  2,  4,  2,  1,  1,  2,  1,  4,  2,  2,  1,  2,  4,  1,  1 }, // Bug
    {  2,  4,  2,  2,  2,  4,  1,  2,  1,  4,  2,  4,  2,  2,  2,  2,  1,  2 }, // Rock
    {  0,  2,  2,  2,  2,  2,  2,  2,  2,  2,  4,  2,  2,  4,  2,  1,  2,  2 }, // Ghost
    {  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  2,  4,  2,  1,  0 }, // Dragon
    {  2,  2,  2,  2,  2,  2,  1,  2,  2,  2,  4,  2,  2,  4,  2,  1,  2,  1 }, // Dark
    {  2,  1,  1,  1,  2,  4,  2,  2,  2,  2,  2,  2,  4,  2,  2,  2,  1,  4 }, // Steel
    {  2,  1,  2,  2,  2,  2,  4,  1,  2,  2,  2,  2,  2,  2,  4,  4,  1,  2 }  // Fairy
};

static float compute_type_effectiveness(int atk_type, int def_t1, int def_t2) {
    if (atk_type < 0 || atk_type >= 18) return 1.0f;
    float mult = 1.0f;
    if (def_t1 >= 0 && def_t1 < 18) mult *= (float)kTypeChartX2[atk_type][def_t1] * 0.5f;
    if (def_t2 >= 0 && def_t2 < 18 && def_t2 != def_t1) mult *= (float)kTypeChartX2[atk_type][def_t2] * 0.5f;
    return mult;
}

static inline Quat quat_slerp_fast(Quat a, Quat b, float t) {
    float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (dot < 0.0f) {
        dot = -dot;
        b = {-b.x, -b.y, -b.z, -b.w};
    }
    Quat out;
    if (dot > 0.9995f) {
        out = {a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t};
    } else {
        float th0 = acosf(clampf(dot, -1.0f, 1.0f));
        float th  = th0 * t;
        float sin_th0 = sinf(th0);
        float s0 = cosf(th) - dot * sinf(th) / sin_th0;
        float s1 = sinf(th) / sin_th0;
        out = {a.x * s0 + b.x * s1, a.y * s0 + b.y * s1, a.z * s0 + b.z * s1, a.w * s0 + b.w * s1};
    }
    float len = sqrtf(out.x * out.x + out.y * out.y + out.z * out.z + out.w * out.w);
    if (len > 1e-6f) { out.x /= len; out.y /= len; out.z /= len; out.w /= len; }
    else out = {0, 0, 0, 1};
    return out;
}

static int get_combatant_model_slot(const AppState::BattleCombatant& c) {
    if (c.species == BSPEC_PIKACHU) {
        return (g_state.current_form == 1) ? 1 : 0; // Respect Male/Female heart-tail preference!
    }
    int ms = kSpeciesTable[c.species].model_slot;
    if (!g_models[ms].ready && c.species == BSPEC_CHARIZARD && g_models[3].ready) return 3;
    return ms;
}

static float compute_combatant_normalized_scale(int side, int species, bool mono_phone) {
    const SpeciesMeta& sm = kSpeciesTable[species];
    int mslot = (species == BSPEC_PIKACHU) ? 0 : sm.model_slot;
    float raw_h = (species == BSPEC_PIKACHU) ? 0.80f
                : ((g_models[mslot].ready && g_models[mslot].pkma_height_m > 0.2f)
                   ? g_models[mslot].pkma_height_m : 1.70f);
    // Player near-side is closer to camera (1.15m), Enemy far-side is 2.15m -> subtle hero boost on far side!
    float side_mul = (side == 1) ? 1.08f : 0.94f;
    if (mono_phone) side_mul *= 0.80f;
    return (sm.target_ar_height_m * side_mul) / fmaxf(0.25f, raw_h);
}

static void spawn_battle_vfx_ex_locked(int kind, Vec3 pos, Vec3 vel, Vec3 col, float size, float max_life,
                                       float gravity = 0.0f, float bounce = 0.0f, float spin = 0.0f) {
    int slot = 0;
    float best_rem = 999.0f;
    for (int i = 0; i < MAX_BATTLE_VFX; ++i) {
        if (!g_state.battle_vfx[i].active) { slot = i; break; }
        float rem = g_state.battle_vfx[i].max_life - g_state.battle_vfx[i].life;
        if (rem < best_rem) { best_rem = rem; slot = i; }
    }
    BattleVfxOrb& fx = g_state.battle_vfx[slot];
    fx.active   = true;
    fx.kind     = kind;
    fx.pos      = pos;
    fx.vel      = vel;
    fx.color    = col;
    fx.size     = size;
    fx.gravity  = gravity;
    fx.bounce   = bounce;
    fx.spin     = spin;
    fx.life     = 0.0f;
    fx.max_life = max_life;
}

static void spawn_ground_decal_locked(int kind, Vec3 pos, float radius, float yaw, float max_life = 3.0f) {
    int slot = 0;
    float best_rem = 999.0f;
    for (int i = 0; i < MAX_DECALS; ++i) {
        if (!g_state.battle_decals[i].active) { slot = i; break; }
        float rem = g_state.battle_decals[i].max_life - g_state.battle_decals[i].life;
        if (rem < best_rem) { best_rem = rem; slot = i; }
    }
    BattleGroundDecal& dc = g_state.battle_decals[slot];
    dc.active   = true;
    dc.kind     = kind;
    dc.pos      = {pos.x, g_state.battle_ground_y + 0.005f, pos.z};
    dc.radius   = radius;
    dc.yaw      = yaw;
    dc.life     = 0.0f;
    dc.max_life = max_life;
}

// 5-Level Recursive Binary 3D Midpoint Displacement (`33` vertices) for Thunderbolt!
static void generate_midpoint_arc_3d_locked(MidpointArc3D& arc, Vec3 p0, Vec3 p1, float jitter_amp, float width) {
    arc.active = true;
    arc.width  = width;
    arc.count  = DYN_BOLT_SEGS + 1;
    arc.pts[0] = p0;
    arc.pts[DYN_BOLT_SEGS] = p1;

    Vec3 chord = v3_sub(p1, p0);
    Vec3 dir   = v3_norm(chord);
    Vec3 ref_u = (fabsf(dir.y) < 0.90f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
    Vec3 perp1 = v3_norm(v3_cross(dir, ref_u));
    Vec3 perp2 = v3_norm(v3_cross(dir, perp1));

    int step = DYN_BOLT_SEGS;
    float cur_amp = jitter_amp;
    while (step >= 2) {
        int half = step / 2;
        for (int i = 0; i < DYN_BOLT_SEGS; i += step) {
            Vec3 mid = v3_lerp(arc.pts[i], arc.pts[i + step], 0.5f);
            float r1 = (next_rand01_locked() * 2.0f - 1.0f) * cur_amp;
            float r2 = (next_rand01_locked() * 2.0f - 1.0f) * cur_amp;
            arc.pts[i + half] = v3_add(mid, v3_add(v3_scale(perp1, r1), v3_scale(perp2, r2)));
        }
        cur_amp *= 0.52f;
        step = half;
    }
}

static void refresh_thunderbolt_arcs_locked(Vec3 start_p, Vec3 end_p) {
    float span = fmaxf(0.25f, v3_dist(start_p, end_p));
    generate_midpoint_arc_3d_locked(g_state.thunder_arcs[0], start_p, end_p, span * 0.14f, 0.024f);
    // 4 Forked Secondary Sub-Arcs branching organically off the main bolt!
    for (int f = 1; f <= 4; ++f) {
        int branch_idx = 5 + f * 5;
        Vec3 bp = g_state.thunder_arcs[0].pts[branch_idx];
        Vec3 fork_end = v3_add(v3_lerp(bp, end_p, 0.58f),
                               {(next_rand01_locked() - 0.5f) * span * 0.42f,
                                (next_rand01_locked() - 0.35f) * span * 0.36f,
                                (next_rand01_locked() - 0.5f) * span * 0.42f});
        generate_midpoint_arc_3d_locked(g_state.thunder_arcs[f], bp, fork_end, span * 0.085f, 0.011f);
    }
}

static void play_combatant_anim_locked(int side, int anim_id) {
    AppState::BattleCombatant& c = g_state.combatants[side];
    if (c.anim_id != anim_id) {
        c.prev_anim_id   = c.anim_id;
        c.prev_anim_time = c.anim_time;
        c.anim_id        = anim_id;
        c.anim_time      = 0.0f;
        c.anim_blend     = 0.0f;
    } else {
        c.anim_time  = 0.0f;
        c.anim_blend = 0.0f;
    }
    if (side == 0 && c.species == BSPEC_PIKACHU) {
        play_anim_locked(anim_id);
    }
}

static void build_combatant_world_matrix(int side, float* out) {
    const AppState::BattleCombatant& c = g_state.combatants[side];
    float sc = c.scale * c.summon_scale;
    Vec3 up_v    = {0.0f, 1.0f, 0.0f};
    Vec3 z_front = {sinf(c.yaw), 0.0f, cosf(c.yaw)};
    Vec3 x_right = v3_norm(v3_cross(up_v, z_front));

    // Apply damped battlefield shake + procedural lunge + knockback + psychic levitation!
    float shk = g_state.battle_shake_amp * sinf(g_state.battle_shake_phase * 58.0f + side * 1.7f);
    Vec3 wp = v3_add(c.pos, v3_add(c.lunge_off, c.knockback_off));
    wp.y += c.levitate_y + c.levitate_jit.y;
    wp.x += c.levitate_jit.x + shk * 0.55f;
    wp.z += c.levitate_jit.z + shk * 0.35f;

    float m_basis[16], m_pitch[16], m_rot[16], m_sc[16];
    mat4_identity(m_basis);
    m_basis[0] = x_right.x; m_basis[4] = up_v.x; m_basis[8]  = z_front.x; m_basis[12] = wp.x;
    m_basis[1] = x_right.y; m_basis[5] = up_v.y; m_basis[9]  = z_front.y; m_basis[13] = wp.y;
    m_basis[2] = x_right.z; m_basis[6] = up_v.z; m_basis[10] = z_front.z; m_basis[14] = wp.z;

    mat4_rotate_x(m_pitch, c.knockback_pitch);
    mat4_mul(m_rot, m_basis, m_pitch);
    mat4_scale(m_sc, sc, sc, sc);
    mat4_mul(out, m_rot, m_sc);
}

static void sample_pkma_clip_trs(const SkinnedModel& mdl, int clip_idx, float t_sec,
                                 Vec3* out_t, Quat* out_q, Vec3* out_s) {
    int ci = (clip_idx >= 0 && clip_idx < NUM_PKMA_CLIPS && mdl.pkma_clips[clip_idx].valid) ? clip_idx : 0;
    const PkmaClip& cl = mdl.pkma_clips[ci];
    if (!cl.valid || !cl.trs_data || cl.num_samples <= 0) {
        for (int b = 0; b < mdl.num_bones; ++b) {
            out_t[b] = mdl.bones[b].local_pos;
            out_q[b] = mdl.bones[b].local_quat;
            out_s[b] = {1.0f, 1.0f, 1.0f};
        }
        return;
    }
    float f = fmaxf(0.0f, t_sec) * cl.fps;
    float max_f = (float)(cl.num_samples - 1);
    if (cl.loop && max_f > 0.0f) {
        f = fmodf(f, max_f);
    } else if (f > max_f) {
        f = max_f;
    }
    int f0 = (int)floorf(f);
    int f1 = (f0 + 1 < cl.num_samples) ? (f0 + 1) : (cl.loop ? 0 : f0);
    float frac = f - (float)f0;
    int nb = mdl.num_bones;
    const float* s0 = cl.trs_data + (size_t)f0 * (size_t)nb * 10u;
    const float* s1 = cl.trs_data + (size_t)f1 * (size_t)nb * 10u;

    for (int b = 0; b < nb; ++b) {
        const float* a = s0 + b * 10;
        const float* d = s1 + b * 10;
        out_t[b] = v3_lerp({a[0], a[1], a[2]}, {d[0], d[1], d[2]}, frac);
        out_q[b] = quat_slerp_fast({a[3], a[4], a[5], a[6]}, {d[3], d[4], d[5], d[6]}, frac);
        out_s[b] = v3_lerp({a[7], a[8], a[9]}, {d[7], d[8], d[9]}, frac);
    }
}

// Evaluates GPU Skinning Palette + 3 Live Dynamic World Anchors for ANY of the 5 Species!
static void solve_battle_combatant_locked(int side, float sim_dt) {
    AppState::BattleCombatant& c = g_state.combatants[side];
    int mslot = get_combatant_model_slot(c);
    const SkinnedModel& mdl = g_models[mslot];
    if (!mdl.ready) return;

    // Freeze skeletal animation playback when encased in 3D Ice Crystal (STATUS_FRZ)!
    float anim_dt = (c.status == BSTATUS_FRZ) ? 0.0f : sim_dt;
    c.anim_time      += anim_dt;
    c.prev_anim_time += anim_dt;
    if (c.anim_blend < 1.0f) {
        c.anim_blend = fminf(1.0f, c.anim_blend + anim_dt * 6.0f);
    }
    if (c.hit_flash_rem > 0.0f) {
        c.hit_flash_rem = fmaxf(0.0f, c.hit_flash_rem - sim_dt);
    }

    // Spring-damped knockback recovery
    c.knockback_vel   = v3_sub(c.knockback_vel, v3_scale(c.knockback_off, 85.0f * sim_dt));
    c.knockback_vel   = v3_scale(c.knockback_vel, powf(0.0018f, sim_dt));
    c.knockback_off   = v3_add(c.knockback_off, v3_scale(c.knockback_vel, sim_dt));
    c.knockback_pitch *= powf(0.002f, sim_dt);

    // Automatic natural eye blinking
    if (c.status != BSTATUS_FRZ) {
        c.blink_tmr -= sim_dt;
        if (c.blink_tmr <= 0.0f) {
            c.blink_dur = 0.14f;
            c.blink_tmr = 2.8f + next_rand01_locked() * 2.6f;
        }
        if (c.blink_dur > 0.0f) c.blink_dur = fmaxf(0.0f, c.blink_dur - sim_dt);
    }

    float m_world[16];
    build_combatant_world_matrix(side, m_world);
    c.ground_world = {m_world[12], g_state.battle_ground_y + 0.004f, m_world[14]};

    // Case A: Official 3DS PKMA Rigged Pokémon (Charizard, Blastoise, Venusaur, Mewtwo)
    if (mdl.has_pkma) {
        Vec3 cur_t[MAX_BONES], prv_t[MAX_BONES];
        Quat cur_q[MAX_BONES], prv_q[MAX_BONES];
        Vec3 cur_s[MAX_BONES], prv_s[MAX_BONES];

        sample_pkma_clip_trs(mdl, c.anim_id, c.anim_time, cur_t, cur_q, cur_s);
        if (c.anim_blend < 1.0f) {
            sample_pkma_clip_trs(mdl, c.prev_anim_id, c.prev_anim_time, prv_t, prv_q, prv_s);
            float w = smoothstepf(0.0f, 1.0f, c.anim_blend);
            for (int b = 0; b < mdl.num_bones; ++b) {
                cur_t[b] = v3_lerp(prv_t[b], cur_t[b], w);
                cur_q[b] = quat_slerp_fast(prv_q[b], cur_q[b], w);
                cur_s[b] = v3_lerp(prv_s[b], cur_s[b], w);
            }
        }

        // Subtle procedural idle breathing layered onto root/waist!
        float breathe = (c.status == BSTATUS_FRZ) ? 0.0f : (0.012f * sinf(g_state.battle_sim_time * 2.6f + side * 1.4f));

        // Facial Eye Row: 0=Open, 1=Fierce Attack, 2=Blink, 3=Pain/KO (>_<)
        if (c.anim_id == PKMA_HIT_FLINCH || c.anim_id == PKMA_FAINT_KO || c.hit_flash_rem > 0.01f) {
            c.eye_row = 3;
        } else if (c.anim_id == PKMA_ATK_PHYS || c.anim_id == PKMA_ATK_SPEC || c.anim_id == PKMA_APPEAR) {
            c.eye_row = 1;
        } else if (c.blink_dur > 0.0f) {
            c.eye_row = 2;
        } else {
            c.eye_row = 0;
        }

        if (c.anim_id == PKMA_FAINT_KO && c.anim_time > 1.35f) {
            float ret = clampf((c.anim_time - 1.35f) / 0.65f, 0.0f, 1.0f);
            c.summon_scale = fmaxf(0.02f, 1.0f - smoothstepf(0.10f, 1.0f, ret));
        }

        float char_world_mats[MAX_BONES][16];
        for (int bi = 0; bi < mdl.num_bones; ++bi) {
            const BoneInfo& b = mdl.bones[bi];
            float r_mat[9];
            quat_to_mat3_col(r_mat, cur_q[bi]);
            Vec3 sc = cur_s[bi];
            Vec3 tr = cur_t[bi];
            if (b.role == ROLE_WAIST) tr.y += breathe;

            float L[16];
            mat4_identity(L);
            L[0] = r_mat[0] * sc.x; L[4] = r_mat[3] * sc.y; L[8]  = r_mat[6] * sc.z; L[12] = tr.x;
            L[1] = r_mat[1] * sc.x; L[5] = r_mat[4] * sc.y; L[9]  = r_mat[7] * sc.z; L[13] = tr.y;
            L[2] = r_mat[2] * sc.x; L[6] = r_mat[5] * sc.y; L[10] = r_mat[8] * sc.z; L[14] = tr.z;

            if (b.parent >= 0 && b.parent < bi) {
                mat4_mul(char_world_mats[bi], char_world_mats[b.parent], L);
            } else {
                memcpy(char_world_mats[bi], L, 16 * sizeof(float));
            }
            mat4_mul(&c.gpu_bone_mats[bi * 16], char_world_mats[bi], b.inv_bind_mat);
        }

        build_combatant_world_matrix(side, m_world);
        if (mdl.pkma_mouth_bone >= 0 && mdl.pkma_mouth_bone < mdl.num_bones) {
            Vec3 cm = mat4_transform_point(char_world_mats[mdl.pkma_mouth_bone], mdl.pkma_mouth_local);
            c.mouth_world = mat4_transform_point(m_world, cm);
            Vec3 ch = {char_world_mats[mdl.pkma_mouth_bone][12],
                       char_world_mats[mdl.pkma_mouth_bone][13],
                       char_world_mats[mdl.pkma_mouth_bone][14]};
            c.head_world = mat4_transform_point(m_world, ch);
        } else {
            c.mouth_world = mat4_transform_point(m_world, {0.0f, mdl.pkma_height_m * 0.72f, 0.35f});
            c.head_world  = c.mouth_world;
        }
        if (mdl.pkma_hit_bone >= 0 && mdl.pkma_hit_bone < mdl.num_bones) {
            Vec3 chit = mat4_transform_point(char_world_mats[mdl.pkma_hit_bone], mdl.pkma_hit_local);
            c.hit_world = mat4_transform_point(m_world, chit);
        } else {
            c.hit_world = mat4_transform_point(m_world, {0.0f, mdl.pkma_height_m * 0.52f, 0.0f});
        }
        if (mdl.pkma_flame_bone >= 0 && mdl.pkma_flame_bone < mdl.num_bones) {
            Vec3 tf = {char_world_mats[mdl.pkma_flame_bone][12],
                       char_world_mats[mdl.pkma_flame_bone][13],
                       char_world_mats[mdl.pkma_flame_bone][14]};
            c.tail_tip_world = mat4_transform_point(m_world, tf);
        }
        return;
    }

    // Case B: Pikachu (48-Bone Procedural Rig — works on BOTH Player AND Opponent side!)
    if (side == 0) {
        float shk = g_state.battle_shake_amp * sinf(g_state.battle_shake_phase * 58.0f);
        g_state.char_pos   = v3_add(c.pos, v3_add(c.lunge_off, c.knockback_off));
        g_state.char_pos.y += c.levitate_y + c.levitate_jit.y;
        g_state.char_pos.x += c.levitate_jit.x + shk * 0.55f;
        g_state.char_pos.z += c.levitate_jit.z + shk * 0.35f;
        g_state.char_yaw   = c.yaw;
        g_state.char_scale = c.scale * c.summon_scale;
        g_state.char_pitch = c.knockback_pitch;

        c.mouth_world    = mat4_transform_point(m_world, {0.0f, 0.50f, 0.24f});
        c.hit_world      = mat4_transform_point(m_world, {0.0f, 0.38f, 0.04f});
        c.head_world     = mat4_transform_point(m_world, {0.0f, 0.56f, 0.08f});
        c.tail_tip_world = g_state.zone_tail;
    } else {
        CharPose cur_p = eval_action_pose(c.anim_id, c.anim_time, false);
        if (c.anim_blend < 1.0f) {
            CharPose prv_p = eval_action_pose(c.prev_anim_id, c.prev_anim_time, false);
            cur_p = blend_char_pose(prv_p, cur_p, smoothstepf(0.0f, 1.0f, c.anim_blend));
        }
        c.eye_row = (c.hit_flash_rem > 0.01f) ? EYE_WINCE : ((c.blink_dur > 0.0f) ? EYE_CLOSED : cur_p.eye_tile);
        float char_world_mats[MAX_BONES][16];
        for (int bi = 0; bi < mdl.num_bones; ++bi) {
            const BoneInfo& b = mdl.bones[bi];
            Vec3 c_rot = {0, 0, 0}, c_off = {0, 0, 0};
            int ci = (b.chain_idx < 0) ? 0 : ((b.chain_idx > 2) ? 2 : b.chain_idx);
            switch (b.role) {
                case ROLE_WAIST:     c_rot = cur_p.waist_rot;  c_off = cur_p.waist_offset; break;
                case ROLE_HIPS:      c_rot = cur_p.hips_rot;   break;
                case ROLE_SPINE1:    c_rot = cur_p.spine1_rot; break;
                case ROLE_SPINE2:    c_rot = cur_p.spine2_rot; break;
                case ROLE_HEAD:      c_rot = cur_p.head_rot;   break;
                case ROLE_EAR:       c_rot = (b.side >= 0) ? cur_p.lear_rot[ci] : cur_p.rear_rot[ci]; break;
                case ROLE_SHOULDER:  c_rot = (b.side >= 0) ? cur_p.lsho_rot     : cur_p.rsho_rot;     break;
                case ROLE_UPPER_ARM: c_rot = (b.side >= 0) ? cur_p.larm_rot     : cur_p.rarm_rot;     break;
                case ROLE_FORE_ARM:  c_rot = (b.side >= 0) ? cur_p.lfore_rot    : cur_p.rfore_rot;    break;
                case ROLE_HAND:      c_rot = (b.side >= 0) ? cur_p.lhand_rot    : cur_p.rhand_rot;    break;
                case ROLE_THIGH:     c_rot = (b.side >= 0) ? cur_p.lthigh_rot   : cur_p.rthigh_rot;   break;
                case ROLE_SHIN:      c_rot = (b.side >= 0) ? cur_p.lshin_rot    : cur_p.rshin_rot;    break;
                case ROLE_FOOT:      c_rot = (b.side >= 0) ? cur_p.lfoot_rot    : cur_p.rfoot_rot;    break;
                case ROLE_TAIL:      c_rot = cur_p.tail_rot[ci]; break;
                default: break;
            }
            float r_char[9], rw0_t[9], tmp3[9], r_loc_delta[9], r_bind_loc[9], r_final_loc[9];
            euler_yxz_to_mat3_col(r_char, c_rot);
            mat3_transpose(rw0_t, b.world_rot);
            mat3_mul(tmp3, rw0_t, r_char);
            mat3_mul(r_loc_delta, tmp3, b.world_rot);
            quat_to_mat3_col(r_bind_loc, b.local_quat);
            mat3_mul(r_final_loc, r_bind_loc, r_loc_delta);

            Vec3 t_loc = b.local_pos;
            if (b.parent >= 0 && (fabsf(c_off.x) > 1e-6f || fabsf(c_off.y) > 1e-6f || fabsf(c_off.z) > 1e-6f)) {
                float prw_t[9];
                mat3_transpose(prw_t, mdl.bones[b.parent].world_rot);
                t_loc = v3_add(t_loc, mat3_mul_vec(prw_t, c_off));
            }
            float L[16];
            mat4_identity(L);
            L[0] = r_final_loc[0]; L[4] = r_final_loc[3]; L[8]  = r_final_loc[6]; L[12] = t_loc.x;
            L[1] = r_final_loc[1]; L[5] = r_final_loc[4]; L[9]  = r_final_loc[7]; L[13] = t_loc.y;
            L[2] = r_final_loc[2]; L[6] = r_final_loc[5]; L[10] = r_final_loc[8]; L[14] = t_loc.z;
            if (b.parent >= 0 && b.parent < bi) mat4_mul(char_world_mats[bi], char_world_mats[b.parent], L);
            else memcpy(char_world_mats[bi], L, 16 * sizeof(float));
            mat4_mul(&c.gpu_bone_mats[bi * 16], char_world_mats[bi], b.inv_bind_mat);
        }
        c.mouth_world = mat4_transform_point(m_world, {0.0f, 0.50f, 0.24f});
        c.hit_world   = mat4_transform_point(m_world, {0.0f, 0.38f, 0.04f});
        c.head_world  = mat4_transform_point(m_world, {0.0f, 0.56f, 0.08f});
    }
}

static void configure_combatant_species_locked(int side, int species, bool shiny, bool mono_phone) {
    species = (species % NUM_BATTLE_SPECIES + NUM_BATTLE_SPECIES) % NUM_BATTLE_SPECIES;
    AppState::BattleCombatant& c = g_state.combatants[side];
    const SpeciesMeta& sm = kSpeciesTable[species];

    c.species        = species;
    c.is_shiny       = shiny;
    c.max_hp         = sm.base_hp * (shiny && side == 1 ? 1.15f : 1.0f);
    c.hp             = c.max_hp;
    c.hp_vis         = c.max_hp;
    c.status         = BSTATUS_NONE;
    for (int k = 0; k < 4; ++k) c.moves[k] = sm.default_moves[k];

    c.home_pos       = (side == 0) ? g_state.battle_pika_home : g_state.battle_enemy_home;
    c.pos            = c.home_pos;
    c.lunge_off      = {0, 0, 0};
    c.knockback_off  = {0, 0, 0};
    c.knockback_vel  = {0, 0, 0};
    c.knockback_pitch= 0.0f;
    c.levitate_y     = 0.0f;
    c.levitate_jit   = {0, 0, 0};
    c.scale          = compute_combatant_normalized_scale(side, species, mono_phone);
    c.summon_scale   = 1.0f;
    c.hit_flash_rem  = 0.0f;
    c.aura_rim_str   = 0.0f;

    Vec3 to_opp = v3_sub((side == 0) ? g_state.battle_enemy_home : g_state.battle_pika_home, c.home_pos);
    c.yaw = atan2f(to_opp.x, to_opp.z);

    for (int b = 0; b < MAX_BONES; ++b) mat4_identity(&c.gpu_bone_mats[b * 16]);
    play_combatant_anim_locked(side, (species == BSPEC_PIKACHU) ? 19 : PKMA_APPEAR);
}

static bool g_battle_roster_inited = false;

static void set_battle_species_locked(int side, int species_or_cycle) {
    if (side < 0 || side > 1) return;
    if (!g_battle_roster_inited) {
        g_battle_roster_inited = true;
        g_state.combatants[0].species = BSPEC_PIKACHU;
        g_state.combatants[1].species = BSPEC_CHARIZARD;
    }
    int cur = g_state.combatants[side].species;
    int next_sp = (species_or_cycle < 0) ? ((cur + 1) % NUM_BATTLE_SPECIES)
                                         : (species_or_cycle % NUM_BATTLE_SPECIES);
    bool mono = (!g_state.has_6dof_pose && !g_state.spatial_pet_mode);
    bool keep_shiny = (side == 1) ? g_state.combatants[1].is_shiny : (g_state.current_form == 2);
    configure_combatant_species_locked(side, next_sp, keep_shiny, mono);

    if (g_state.battle_active) {
        g_state.battle_phase            = BPHASE_INTRO;
        g_state.battle_timer            = 0.45f;
        g_state.battle_queued_move      = -1;
        g_state.battle_voice_fire_delay = 0.0f;
        g_state.leaf_inst_count         = 0;
        g_state.draco_rift_scale        = 0.0f;
        for (int a = 0; a < 5; ++a) g_state.thunder_arcs[a].active = false;
        g_state.combatants[1 - side].lunge_off     = {0, 0, 0};
        g_state.combatants[1 - side].levitate_y    = 0.0f;
        g_state.combatants[1 - side].summon_scale  = 1.0f;
        play_combatant_anim_locked(1 - side, (g_state.combatants[1 - side].species == BSPEC_PIKACHU) ? 0 : PKMA_IDLE);
        g_state.pending_event_type = 7;
        g_state.pending_event_arg  = 6;
        set_banner_locked(56 + next_sp, 2.6f);
    }
}

static void start_pokemon_battle_locked(Vec3 head_p, Vec3 gaze_fwd, bool shiny_rematch, bool mono_phone = false) {
    Vec3 h_fwd = mono_phone ? Vec3{0.0f, 0.0f, -1.0f} : extract_stable_horiz_fwd(g_state.head_pose.m, gaze_fwd);
    Vec3 h_right = v3_norm(v3_cross(h_fwd, {0.0f, 1.0f, 0.0f}));

    g_state.auto_cycle           = false;
    g_state.berry_active         = false;
    g_state.berry_in_hand_idx    = -1;
    g_state.fetch_state          = FETCH_NONE;
    g_state.pokeball_active      = false;
    g_state.eball_active         = false;
    g_state.shockwave_prog       = -1.0f;
    g_state.vel_yaw              = 0.0f;
    g_state.perch_hand_idx       = -1;
    g_state.jump_to_hand         = false;
    g_state.side_cuddle_active   = false;
    g_state.side_cuddle_blend    = 0.0f;
    g_state.touch_lock_kind      = TSESS_NONE;
    g_state.aff_mode             = AFF_NONE;
    g_state.aff_blend            = 0.0f;
    g_state.dog_trick_kind       = DTRICK_NONE;
    g_state.dog_trick_blend      = 0.0f;
    g_state.dog_come_sit_pending = false;
    g_state.spatial_ui_expanded  = false;
    if (g_state.current_form == 3) g_state.current_form = 0;

    if (mono_phone) {
        g_state.battle_fwd        = {0.0f, 0.0f, -1.0f};
        g_state.battle_right      = {1.0f, 0.0f,  0.0f};
        g_state.battle_ground_y   = -0.34f;
        g_state.battle_pika_home  = {-0.18f, -0.34f, -1.28f};
        g_state.battle_enemy_home = { 0.18f, -0.32f, -2.38f};
    } else {
        g_state.battle_fwd        = h_fwd;
        g_state.battle_right      = h_right;
        g_state.battle_ground_y   = head_p.y - 0.72f;
        g_state.battle_pika_home  = v3_add(head_p, v3_add(v3_scale(h_fwd, 1.18f),
                                           v3_add(v3_scale(h_right, -0.30f), {0.0f, -0.72f, 0.0f})));
        g_state.battle_enemy_home = v3_add(head_p, v3_add(v3_scale(h_fwd, 2.22f),
                                           v3_add(v3_scale(h_right,  0.34f), {0.0f, -0.72f, 0.0f})));
    }

    if (!g_battle_roster_inited) {
        g_battle_roster_inited = true;
        g_state.combatants[0].species = BSPEC_PIKACHU;
        g_state.combatants[1].species = BSPEC_CHARIZARD;
    }
    int p_spec = g_state.combatants[0].species;
    int e_spec = g_state.combatants[1].species;

    g_state.battle_active           = true;
    g_state.battle_phase            = BPHASE_INTRO;
    g_state.battle_timer            = 0.0f;
    g_state.battle_sim_time         = 0.0f;
    g_state.battle_turn_num         = 1;
    g_state.battle_queued_move      = -1;
    g_state.battle_voice_fire_delay = 0.0f;
    g_state.battle_hit_applied      = false;
    g_state.battle_stage2_fired     = false;
    g_state.battle_hovered_card     = -1;
    g_state.battle_hitstop_rem      = 0.0f;
    g_state.battle_impact_frames    = 0;
    g_state.battle_shake_amp        = 0.0f;
    g_state.battle_dyn_light_str    = 0.0f;
    g_state.leaf_inst_count         = 0;
    g_state.draco_rift_scale        = 0.0f;
    g_state.enemy_is_shiny          = shiny_rematch;

    configure_combatant_species_locked(0, p_spec, (g_state.current_form == 2), mono_phone);
    configure_combatant_species_locked(1, e_spec, shiny_rematch, mono_phone);

    g_state.battle_ui_fwd    = h_fwd;
    g_state.battle_ui_up     = {0.0f, 1.0f, 0.0f};
    g_state.battle_ui_right  = h_right;
    g_state.battle_ui_center = v3_add(head_p, v3_scale(h_fwd, g_feel.battle_ui_dist_m));

    for (int i = 0; i < MAX_BATTLE_VFX; ++i) g_state.battle_vfx[i].active = false;
    for (int i = 0; i < MAX_DECALS; ++i)     g_state.battle_decals[i].active = false;
    for (int i = 0; i < 5; ++i)              g_state.thunder_arcs[i].active = false;

    set_banner_locked(36, 3.6f);
    g_state.pending_event_type = 9;
    g_state.pending_event_arg  = 0;
}

static void stop_pokemon_battle_locked(Vec3 head_p, Vec3 /*gaze_fwd*/) {
    if (!g_state.battle_active) return;
    g_state.battle_active           = false;
    g_state.battle_phase            = BPHASE_NONE;
    g_state.battle_queued_move      = -1;
    g_state.battle_voice_fire_delay = 0.0f;
    g_state.spatial_ui_expanded     = false;
    g_state.eball_active            = false;
    g_state.shockwave_prog          = -1.0f;
    g_state.vel_yaw                 = 0.0f;
    g_state.char_pitch              = 0.0f;
    g_state.battle_hitstop_rem      = 0.0f;
    g_state.battle_impact_frames    = 0;
    g_state.battle_shake_amp        = 0.0f;
    g_state.battle_dyn_light_str    = 0.0f;
    g_state.leaf_inst_count         = 0;
    for (int i = 0; i < MAX_BATTLE_VFX; ++i) g_state.battle_vfx[i].active = false;
    for (int i = 0; i < MAX_DECALS; ++i)     g_state.battle_decals[i].active = false;
    for (int i = 0; i < 5; ++i)              g_state.thunder_arcs[i].active = false;

    if (g_state.spatial_pet_mode) {
        g_state.pet_loco_state = PET_SURFACE_IDLE;
        g_state.cur_platform   = 0;
        if (!g_state.platforms[0].active) {
            g_state.floor_y = head_p.y - g_feel.default_floor_drop_m;
            g_state.platforms[0].active = true;
            g_state.platforms[0].center = {head_p.x, g_state.floor_y, head_p.z - g_feel.default_floor_fwd_m};
        }
        g_state.char_pos   = g_state.platforms[0].center;
        g_state.char_scale = g_state.surface_base_scale;
        g_state.char_yaw   = atan2f(head_p.x - g_state.char_pos.x, head_p.z - g_state.char_pos.z);
    } else {
        g_state.needs_reanchor = true;
    }
    play_anim_locked(1);
    g_state.pending_event_type = 1;
    g_state.pending_event_arg  = 1;
}

static int choose_ai_move_locked(int ai_side, int opp_side) {
    const AppState::BattleCombatant& ai  = g_state.combatants[ai_side];
    const AppState::BattleCombatant& opp = g_state.combatants[opp_side];
    const SpeciesMeta& opp_meta = kSpeciesTable[opp.species];

    int best_m = ai.moves[0];
    float best_score = -1.0f;
    for (int k = 0; k < 4; ++k) {
        int mid = ai.moves[k];
        const MoveMeta& mm = kMoveTable[mid];
        float eff = compute_type_effectiveness(mm.type, opp_meta.type1, opp_meta.type2);
        float stab = (mm.type == kSpeciesTable[ai.species].type1 || mm.type == kSpeciesTable[ai.species].type2) ? 1.35f : 1.0f;
        float jitter = 0.72f + next_rand01_locked() * 0.56f;
        float sc = mm.power * eff * stab * jitter;
        if (sc > best_score) {
            best_score = sc;
            best_m = mid;
        }
    }
    return best_m;
}

static void begin_single_cast_locked(int attacker_side, int move_id) {
    move_id = (move_id < 0 || move_id >= NUM_UNIFIED_MOVES) ? UMOVE_THUNDERBOLT : move_id;
    g_state.cur_attacker_side   = attacker_side;
    g_state.cur_defender_side   = 1 - attacker_side;
    g_state.cur_cast_move       = move_id;
    g_state.battle_timer        = 0.0f;
    g_state.battle_stage2_fired = false;
    g_state.battle_hit_applied  = false;
    g_state.battle_vfx_emit_acc = 0.0f;
    g_state.bolt_regen_timer    = 0.0f;
    g_state.leaf_inst_count     = 0;
    g_state.draco_rift_scale    = 0.0f;
    for (int i = 0; i < 5; ++i) g_state.thunder_arcs[i].active = false;
    for (int m = 0; m < MAX_METEORS; ++m) g_state.draco_meteors[m] = {};

    AppState::BattleCombatant& atk = g_state.combatants[attacker_side];
    AppState::BattleCombatant& def = g_state.combatants[1 - attacker_side];
    atk.lunge_off    = {0, 0, 0};
    atk.aura_rim_str = 0.0f;
    def.levitate_y   = 0.0f;
    def.levitate_jit = {0, 0, 0};

    const MoveMeta& mm = kMoveTable[move_id];

    if (atk.status == BSTATUS_FRZ) {
        if (mm.type == PTYPE_FIRE || next_rand01_locked() < 0.24f) {
            atk.status = BSTATUS_NONE;
            for (int k = 0; k < 18; ++k) {
                float a = next_rand01_locked() * 2.0f * PI_F;
                spawn_battle_vfx_ex_locked(4, atk.hit_world, {cosf(a)*0.8f, 0.5f + next_rand01_locked()*0.5f, sinf(a)*0.8f},
                                           {0.65f, 0.95f, 1.0f}, 0.026f, 0.55f, 3.2f, 0.3f);
            }
        } else {
            g_state.battle_hit_applied = true;
            g_state.battle_timer = mm.duration_sec - 0.55f;
            set_banner_locked(62, 2.0f);
            g_state.pending_event_type = 7;
            g_state.pending_event_arg  = 2;
            return;
        }
    }
    if (atk.status == BSTATUS_PAR && next_rand01_locked() < 0.25f) {
        g_state.battle_hit_applied = true;
        g_state.battle_timer = mm.duration_sec - 0.55f;
        for (int k = 0; k < 12; ++k) {
            float a = next_rand01_locked() * 2.0f * PI_F;
            spawn_battle_vfx_ex_locked(2, atk.hit_world, {cosf(a)*0.6f, 0.4f, sinf(a)*0.6f},
                                       {1.0f, 0.88f, 0.2f}, 0.022f, 0.45f, 2.5f, 0.4f);
        }
        set_banner_locked(63, 2.0f);
        g_state.pending_event_type = 3;
        g_state.pending_event_arg  = 102;
        return;
    }

    if (atk.species == BSPEC_PIKACHU) {
        play_combatant_anim_locked(attacker_side, mm.pika_anim);
    } else {
        play_combatant_anim_locked(attacker_side, mm.is_physical ? PKMA_ATK_PHYS : PKMA_ATK_SPEC);
    }

    int banner_id = 37;
    switch (move_id) {
        case UMOVE_THUNDERBOLT:  banner_id = 37; break;
        case UMOVE_FIRE_BLAST:   banner_id = 43; break;
        case UMOVE_HYDRO_PUMP:   banner_id = 64; break;
        case UMOVE_LEAF_STORM:   banner_id = 65; break;
        case UMOVE_DRACO_METEOR: banner_id = 66; break;
        case UMOVE_PSYCHIC:      banner_id = 67; break;
        case UMOVE_QUICK_ATTACK: banner_id = 38; break;
        case UMOVE_IRON_TAIL:    banner_id = 39; break;
        case UMOVE_FLAMETHROWER: banner_id = 42; break;
        case UMOVE_DRAGON_CLAW:  banner_id = 44; break;
        case UMOVE_ICE_BEAM:     banner_id = 61; break;
        case UMOVE_SLUDGE_BOMB:  banner_id = 61; break;
        case UMOVE_VOLT_TACKLE:  banner_id = 41; break;
        default: break;
    }
    set_banner_locked(banner_id, 2.6f);

    int audio_arg = mm.sfx_arg & 0x1F;
    if (atk.species == BSPEC_PIKACHU) audio_arg |= 0x40;
    g_state.pending_event_type = 10;
    g_state.pending_event_arg  = audio_arg;
}

static void launch_turn_round_locked(int player_move_id) {
    AppState::BattleCombatant& p = g_state.combatants[0];
    AppState::BattleCombatant& e = g_state.combatants[1];

    int e_move_id = choose_ai_move_locked(1, 0);
    const MoveMeta& pm = kMoveTable[player_move_id];
    const MoveMeta& em = kMoveTable[e_move_id];

    float p_spd = kSpeciesTable[p.species].base_speed * (p.status == BSTATUS_PAR ? 0.5f : 1.0f);
    float e_spd = kSpeciesTable[e.species].base_speed * (e.status == BSTATUS_PAR ? 0.5f : 1.0f);

    bool player_first = true;
    if (pm.priority != em.priority) {
        player_first = (pm.priority > em.priority);
    } else if (fabsf(p_spd - e_spd) > 0.5f) {
        player_first = (p_spd > e_spd);
    } else {
        player_first = (next_rand01_locked() < 0.5f);
    }

    if (player_first) {
        g_state.turn_first_actor  = 0; g_state.turn_first_move  = player_move_id;
        g_state.turn_second_actor = 1; g_state.turn_second_move = e_move_id;
    } else {
        g_state.turn_first_actor  = 1; g_state.turn_first_move  = e_move_id;
        g_state.turn_second_actor = 0; g_state.turn_second_move = player_move_id;
    }

    g_state.battle_phase            = BPHASE_FIRST_ATTACK;
    g_state.battle_voice_fire_delay = 0.0f;
    begin_single_cast_locked(g_state.turn_first_actor, g_state.turn_first_move);
}

static void apply_move_hit_damage_and_ailment_locked(int atk_side, int def_side, int move_id,
                                                     float hitstop_sec, int impact_frames, float shake_str) {
    AppState::BattleCombatant& atk = g_state.combatants[atk_side];
    AppState::BattleCombatant& def = g_state.combatants[def_side];
    const SpeciesMeta& atk_sp = kSpeciesTable[atk.species];
    const SpeciesMeta& def_sp = kSpeciesTable[def.species];
    const MoveMeta& mm = kMoveTable[move_id];

    if (def.status == BSTATUS_FRZ && mm.type == PTYPE_FIRE) {
        def.status = BSTATUS_NONE;
    }

    float eff  = compute_type_effectiveness(mm.type, def_sp.type1, def_sp.type2);
    float stab = (mm.type == atk_sp.type1 || mm.type == atk_sp.type2) ? 1.5f : 1.0f;
    bool  crit = (next_rand01_locked() < 0.085f);
    float brn_mod = (mm.is_physical && atk.status == BSTATUS_BRN) ? 0.5f : 1.0f;
    float side_scale = (atk_side == 0) ? g_feel.battle_pika_damage_scale : g_feel.battle_enemy_damage_scale;
    float rand_var = 0.90f + next_rand01_locked() * 0.16f;

    float dmg = mm.power * 0.46f * stab * eff * (crit ? 1.5f : 1.0f) * brn_mod * side_scale * rand_var;
    if (eff > 0.01f && dmg < 6.0f) dmg = 6.0f;
    def.hp = fmaxf(0.0f, def.hp - dmg);

    def.hit_flash_rem = 0.15f;
    Vec3 push_dir = v3_norm(v3_sub(def.home_pos, atk.home_pos));
    def.knockback_vel   = v3_scale(push_dir, 1.85f);
    def.knockback_pitch = -0.26f;

    play_combatant_anim_locked(def_side, (def.species == BSPEC_PIKACHU) ? 21 : PKMA_HIT_FLINCH);

    if (def.hp > 0.01f && def.status == BSTATUS_NONE && mm.ailment != BSTATUS_NONE && eff > 0.0f) {
        bool immune = (mm.ailment == BSTATUS_BRN && (def_sp.type1 == PTYPE_FIRE || def_sp.type2 == PTYPE_FIRE)) ||
                      (mm.ailment == BSTATUS_FRZ && (def_sp.type1 == PTYPE_ICE  || def_sp.type2 == PTYPE_ICE))  ||
                      (mm.ailment == BSTATUS_PAR && (def_sp.type1 == PTYPE_ELECTRIC || def_sp.type2 == PTYPE_ELECTRIC)) ||
                      (mm.ailment == BSTATUS_PSN && (def_sp.type1 == PTYPE_POISON || def_sp.type2 == PTYPE_POISON ||
                                                     def_sp.type1 == PTYPE_STEEL  || def_sp.type2 == PTYPE_STEEL));
        if (!immune && next_rand01_locked() < mm.ailment_prob) {
            def.status = mm.ailment;
        }
    }

    g_state.battle_hitstop_rem   = fmaxf(g_state.battle_hitstop_rem, hitstop_sec);
    g_state.battle_impact_frames = (impact_frames > g_state.battle_impact_frames) ? impact_frames : g_state.battle_impact_frames;
    g_state.battle_shake_amp     = fmaxf(g_state.battle_shake_amp, shake_str);
}

static void queue_or_cast_battle_move_locked(int cmd_id, bool from_voice) {
    if (!g_state.battle_active) return;

    if (cmd_id == 98) {
        Vec3 head_p   = {g_state.head_pose.m[12], g_state.head_pose.m[13], g_state.head_pose.m[14]};
        Vec3 gaze_fwd = v3_norm({-g_state.head_pose.m[8], -g_state.head_pose.m[9], -g_state.head_pose.m[10]});
        stop_pokemon_battle_locked(head_p, gaze_fwd);
        return;
    }
    if (cmd_id == 97) {
        g_state.pending_event_type = 1;
        g_state.pending_event_arg  = 100;
        return;
    }
    if (cmd_id == 99) {
        if (g_state.battle_phase == BPHASE_VICTORY || g_state.battle_phase == BPHASE_DEFEAT) {
            Vec3 head_p   = {g_state.head_pose.m[12], g_state.head_pose.m[13], g_state.head_pose.m[14]};
            Vec3 gaze_fwd = v3_norm({-g_state.head_pose.m[8], -g_state.head_pose.m[9], -g_state.head_pose.m[10]});
            bool next_shiny = (g_state.battle_phase == BPHASE_VICTORY) ? (!g_state.combatants[1].is_shiny) : g_state.combatants[1].is_shiny;
            start_pokemon_battle_locked(head_p, gaze_fwd, next_shiny, (!g_state.has_6dof_pose && !g_state.spatial_pet_mode));
        }
        return;
    }
    if (cmd_id >= 200 && cmd_id < 200 + NUM_BATTLE_SPECIES) {
        set_battle_species_locked(0, cmd_id - 200);
        return;
    }
    if (cmd_id >= 210 && cmd_id < 210 + NUM_BATTLE_SPECIES) {
        set_battle_species_locked(1, cmd_id - 210);
        return;
    }

    int move_id = -1;
    int flash_slot = -1;
    if (cmd_id >= 0 && cmd_id < 4) {
        flash_slot = cmd_id;
        move_id    = g_state.combatants[0].moves[cmd_id];
    } else if (cmd_id >= 100 && cmd_id < 100 + NUM_UNIFIED_MOVES) {
        move_id = cmd_id - 100;
        for (int s = 0; s < 4; ++s) {
            if (g_state.combatants[0].moves[s] == move_id) { flash_slot = s; break; }
        }
    } else if (cmd_id == 4) {
        move_id = UMOVE_VOLT_TACKLE;
    }
    if (move_id < 0 || move_id >= NUM_UNIFIED_MOVES) return;

    int encoded_queue = 100 + move_id;
    if (g_state.battle_phase == BPHASE_PLAYER_TURN && g_state.battle_voice_fire_delay <= 0.0f) {
        if (flash_slot >= 0) {
            g_state.battle_flash_card     = flash_slot;
            g_state.battle_card_flash_tmr = 0.55f;
        }
        if (from_voice) {
            g_state.battle_queued_move      = encoded_queue;
            g_state.battle_voice_fire_delay = 0.32f;
            g_state.pending_event_type      = 7;
            g_state.pending_event_arg       = 7;
        } else {
            g_state.battle_queued_move = -1;
            launch_turn_round_locked(move_id);
        }
    } else if (from_voice && (g_state.battle_phase == BPHASE_INTRO ||
               g_state.battle_phase == BPHASE_FIRST_ATTACK ||
               g_state.battle_phase == BPHASE_SECOND_ATTACK ||
               g_state.battle_phase == BPHASE_TURN_END)) {
        g_state.battle_queued_move = encoded_queue;
        if (flash_slot >= 0) {
            g_state.battle_flash_card     = flash_slot;
            g_state.battle_card_flash_tmr = 0.65f;
        }
        if (g_state.pending_event_type == 0) {
            g_state.pending_event_type = 7;
            g_state.pending_event_arg  = 7;
        }
    }
}

static Vec3 battle_ui_offset_world(float rx, float uy, float fz) {
    return v3_add(g_state.battle_ui_center,
           v3_add(v3_scale(g_state.battle_ui_right, rx),
           v3_add(v3_scale(g_state.battle_ui_up, uy),
                  v3_scale(g_state.battle_ui_fwd, fz))));
}

static Vec3 get_battle_card_world_pos(int card_id) {
    if (card_id >= 0 && card_id < 4) {
        float rx = (card_id % 2 == 0) ? -0.090f : 0.090f;
        float uy = (card_id < 2)      ?  0.052f : 0.010f;
        return battle_ui_offset_world(rx, uy, 0.0f);
    }
    if (card_id == 4) {
        return battle_ui_offset_world(-0.088f, 0.036f, 0.0f);
    }
    if (card_id == 6) {
        return battle_ui_offset_world(-0.104f, 0.090f, 0.0f);
    }
    if (card_id == 7) {
        return battle_ui_offset_world( 0.044f, 0.090f, 0.0f);
    }
    if (g_state.battle_phase == BPHASE_VICTORY || g_state.battle_phase == BPHASE_DEFEAT) {
        return battle_ui_offset_world(0.088f, 0.036f, 0.0f);
    }
    return battle_ui_offset_world(0.184f, 0.090f, 0.0f);
}

static void step_active_cast_locked(float sim_dt) {
    int   atk_s = g_state.cur_attacker_side;
    int   def_s = g_state.cur_defender_side;
    int   mv    = g_state.cur_cast_move;
    float t     = g_state.battle_timer;

    AppState::BattleCombatant& atk = g_state.combatants[atk_s];
    AppState::BattleCombatant& def = g_state.combatants[def_s];

    Vec3 atk_mouth  = atk.mouth_world;
    Vec3 atk_ground = atk.ground_world;
    Vec3 def_hit    = def.hit_world;
    Vec3 def_ground = def.ground_world;
    Vec3 beam_vec   = v3_sub(def_hit, atk_mouth);
    float beam_len  = fmaxf(0.25f, v3_len(beam_vec));
    Vec3 beam_dir   = v3_scale(beam_vec, 1.0f / beam_len);
    Vec3 flat_dir   = v3_norm({def.home_pos.x - atk.home_pos.x, 0.0f, def.home_pos.z - atk.home_pos.z});
    Vec3 flat_side  = {-flat_dir.z, 0.0f, flat_dir.x};

    g_state.battle_dyn_light_str = 0.0f;

    switch (mv) {
        case UMOVE_FIRE_BLAST: {
            Vec3 burst_pt = v3_sub(def_hit, v3_scale(flat_dir, beam_len * 0.36f));
            if (t < 0.35f) {
                float u = t / 0.35f;
                Vec3 fb = v3_lerp(atk_mouth, burst_pt, smoothstepf(0.15f, 1.0f, u));
                g_state.battle_dyn_light_pos = fb;
                g_state.battle_dyn_light_col = {1.0f, 0.48f, 0.08f};
                g_state.battle_dyn_light_str = 1.15f;
            } else if (t < 0.95f) {
                float u = (t - 0.35f) / 0.60f;
                Vec3 wall_p = v3_lerp(burst_pt, def_hit, u);
                float flk = 1.25f + 0.45f * sinf(t * 78.0f);
                g_state.battle_dyn_light_pos = wall_p;
                g_state.battle_dyn_light_col = {1.0f, 0.36f, 0.05f};
                g_state.battle_dyn_light_str = flk;
                if (next_rand01_locked() < sim_dt * 45.0f) {
                    spawn_battle_vfx_ex_locked(0, wall_p,
                        {(next_rand01_locked()-0.5f)*0.8f, 0.35f + next_rand01_locked()*0.5f, (next_rand01_locked()-0.5f)*0.8f},
                        {1.0f, 0.65f, 0.12f}, 0.018f, 0.42f, 2.4f, 0.45f);
                }
            } else {
                if (!g_state.battle_hit_applied) {
                    g_state.battle_hit_applied = true;
                    apply_move_hit_damage_and_ailment_locked(atk_s, def_s, mv, 0.100f, 2, 0.036f);
                    float yaw_dai = atan2f(flat_dir.x, flat_dir.z);
                    spawn_ground_decal_locked(10, def_ground, 0.38f, yaw_dai, 3.0f);
                    for (int i = 0; i < 150; ++i) {
                        float a = next_rand01_locked() * 2.0f * PI_F;
                        float spd = 0.45f + next_rand01_locked() * 1.95f;
                        Vec3 vel = {cosf(a) * spd, 0.55f + next_rand01_locked() * 1.65f, sinf(a) * spd};
                        spawn_battle_vfx_ex_locked(0, def_hit, vel, {1.0f, 0.55f + next_rand01_locked()*0.4f, 0.10f},
                                                   0.011f + next_rand01_locked()*0.012f, 0.65f + next_rand01_locked()*0.55f,
                                                   4.8f, 0.52f);
                    }
                }
                float fade = 1.0f - clampf((t - 0.95f) / 0.55f, 0.0f, 1.0f);
                g_state.battle_dyn_light_pos = def_hit;
                g_state.battle_dyn_light_col = {1.0f, 0.42f, 0.08f};
                g_state.battle_dyn_light_str = fade * 1.4f;
            }
            break;
        }

        case UMOVE_HYDRO_PUMP: {
            if (t < 0.30f) {
                atk.aura_rim_col = {0.20f, 0.86f, 1.00f};
                atk.aura_rim_str = sinf((t / 0.30f) * PI_F) * 0.95f;
                if (next_rand01_locked() < sim_dt * 65.0f) {
                    float a = next_rand01_locked() * 2.0f * PI_F;
                    Vec3 off = {cosf(a) * 0.18f, sinf(a) * 0.18f, 0.0f};
                    spawn_battle_vfx_ex_locked(1, v3_add(atk_mouth, off), v3_scale(off, -4.2f),
                                               {0.45f, 0.94f, 1.0f}, 0.014f, 0.22f, 0.0f, 0.0f);
                }
            } else if (t < 1.10f) {
                atk.aura_rim_str = 0.35f;
                float u = clampf((t - 0.30f) / 0.16f, 0.0f, 1.0f);
                Vec3 tip = v3_lerp(atk_mouth, def_hit, u);
                g_state.battle_dyn_light_pos = tip;
                g_state.battle_dyn_light_col = {0.22f, 0.88f, 1.00f};
                g_state.battle_dyn_light_str = 1.20f;
                if (u >= 0.98f && next_rand01_locked() < sim_dt * 60.0f) {
                    float a = next_rand01_locked() * 2.0f * PI_F;
                    spawn_battle_vfx_ex_locked(1, def_hit, {cosf(a)*1.1f, 0.4f + next_rand01_locked()*0.9f, sinf(a)*1.1f},
                                               {0.55f, 0.95f, 1.0f}, 0.014f, 0.45f, 4.5f, 0.35f);
                }
            } else {
                atk.aura_rim_str = 0.0f;
                if (!g_state.battle_hit_applied) {
                    g_state.battle_hit_applied = true;
                    apply_move_hit_damage_and_ailment_locked(atk_s, def_s, mv, 0.090f, 0, 0.030f);
                    spawn_ground_decal_locked(11, def_ground, 0.40f, 0.0f, 3.0f);
                    for (int i = 0; i < 160; ++i) {
                        float a = next_rand01_locked() * 2.0f * PI_F;
                        float spd = 0.40f + next_rand01_locked() * 1.85f;
                        Vec3 vel = {cosf(a) * spd, 0.65f + next_rand01_locked() * 1.75f, sinf(a) * spd};
                        spawn_battle_vfx_ex_locked(1, def_hit, vel, {0.42f, 0.92f, 1.0f},
                                                   0.010f + next_rand01_locked()*0.011f, 0.65f + next_rand01_locked()*0.50f,
                                                   5.2f, 0.32f);
                    }
                }
            }
            break;
        }

        case UMOVE_THUNDERBOLT: {
            if (t < 0.35f) {
                float flk = 0.65f + 0.55f * fabsf(sinf(t * 68.0f));
                atk.aura_rim_col = {1.00f, 0.86f, 0.18f};
                atk.aura_rim_str = flk * 1.35f;
                if (!g_state.battle_stage2_fired) {
                    g_state.battle_stage2_fired = true;
                    for (int i = 0; i < 30; ++i) {
                        float a = next_rand01_locked() * 2.0f * PI_F;
                        float el = (next_rand01_locked() - 0.3f) * 1.4f;
                        Vec3 off = {cosf(a) * cosf(el) * 0.28f, sinf(el) * 0.28f, sinf(a) * cosf(el) * 0.28f};
                        spawn_battle_vfx_ex_locked(2, v3_add(atk.hit_world, off), v3_scale(off, -3.1f),
                                                   {1.0f, 0.92f, 0.28f}, 0.015f, 0.32f, 0.0f, 0.0f);
                    }
                }
            } else if (t < 1.10f) {
                atk.aura_rim_col = {1.00f, 0.90f, 0.24f};
                atk.aura_rim_str = 0.85f + 0.40f * sinf(t * 85.0f);
                g_state.bolt_regen_timer -= sim_dt;
                if (g_state.bolt_regen_timer <= 0.0f) {
                    g_state.bolt_regen_timer = 0.030f;
                    Vec3 orig = (atk.species == BSPEC_PIKACHU) ? atk.head_world : atk_mouth;
                    refresh_thunderbolt_arcs_locked(orig, def_hit);
                }
                g_state.battle_dyn_light_pos = def_hit;
                g_state.battle_dyn_light_col = {1.0f, 0.90f, 0.28f};
                g_state.battle_dyn_light_str = 1.55f * (0.7f + 0.3f * sinf(t * 95.0f));
            } else {
                atk.aura_rim_str = 0.0f;
                for (int i = 0; i < 5; ++i) g_state.thunder_arcs[i].active = false;
                if (!g_state.battle_hit_applied) {
                    g_state.battle_hit_applied = true;
                    apply_move_hit_damage_and_ailment_locked(atk_s, def_s, mv, 0.095f, 1, 0.034f);
                    spawn_ground_decal_locked(12, def_ground, 0.38f, next_rand01_locked() * 6.28f, 3.0f);
                    for (int i = 0; i < 100; ++i) {
                        float a = next_rand01_locked() * 2.0f * PI_F;
                        float spd = 0.55f + next_rand01_locked() * 2.10f;
                        spawn_battle_vfx_ex_locked(2, def_hit,
                            {cosf(a)*spd, 0.50f + next_rand01_locked()*1.65f, sinf(a)*spd},
                            {1.0f, 0.92f, 0.25f}, 0.011f + next_rand01_locked()*0.010f,
                            0.55f + next_rand01_locked()*0.45f, 5.4f, 0.66f);
                    }
                }
            }
            break;
        }

        case UMOVE_LEAF_STORM: {
            if (t < 0.35f) {
                atk.aura_rim_col = {0.22f, 0.96f, 0.48f};
                atk.aura_rim_str = sinf((t / 0.35f) * PI_F) * 0.95f;
                g_state.leaf_inst_count = 0;
            } else if (t < 1.15f) {
                float u = (t - 0.35f) / 0.80f;
                Vec3 storm_orig = v3_lerp(atk_ground, def_ground, smoothstepf(0.0f, 0.88f, u));
                g_state.leaf_inst_count = MAX_LEAF_INST;

                for (int i = 0; i < MAX_LEAF_INST; ++i) {
                    float fi = (float)i / (float)MAX_LEAF_INST;
                    float h_frac = fmodf(fi * 3.7f + u * 1.4f, 1.0f);
                    float rad = (0.13f + 0.31f * h_frac) * smoothstepf(0.0f, 0.15f, u);
                    float ang = fi * 42.0f + t * 16.5f + h_frac * 5.2f;
                    Vec3 lp = {
                        storm_orig.x + cosf(ang) * rad,
                        storm_orig.y + 0.05f + h_frac * 0.72f,
                        storm_orig.z + sinf(ang) * rad
                    };
                    Vec3 tang = v3_norm({-sinf(ang), 0.28f, cosf(ang)});
                    Vec3 out_r = {cosf(ang), 0.0f, sinf(ang)};
                    Vec3 norm_v = v3_norm(v3_cross(out_r, tang));
                    Vec3 side_v = v3_cross(tang, norm_v);
                    float lsc = 0.038f + 0.016f * (i % 3) * 0.5f;
                    float* m = &g_state.leaf_inst_mats[i * 16];
                    m[0] = side_v.x * lsc; m[4] = tang.x * lsc * 1.5f; m[8]  = norm_v.x * lsc; m[12] = lp.x;
                    m[1] = side_v.y * lsc; m[5] = tang.y * lsc * 1.5f; m[9]  = norm_v.y * lsc; m[13] = lp.y;
                    m[2] = side_v.z * lsc; m[6] = tang.z * lsc * 1.5f; m[10] = norm_v.z * lsc; m[14] = lp.z;
                    m[3] = 0.0f;           m[7] = 0.0f;                m[11] = 0.0f;           m[15] = 1.0f;
                }
                g_state.battle_dyn_light_pos = v3_add(storm_orig, {0.0f, 0.35f, 0.0f});
                g_state.battle_dyn_light_col = {0.25f, 0.98f, 0.48f};
                g_state.battle_dyn_light_str = 1.15f;
            } else {
                atk.aura_rim_str = 0.0f;
                if (!g_state.battle_hit_applied) {
                    g_state.battle_hit_applied = true;
                    apply_move_hit_damage_and_ailment_locked(atk_s, def_s, mv, 0.085f, 0, 0.028f);
                    spawn_ground_decal_locked(13, def_ground, 0.42f, 0.0f, 3.0f);
                }
                float st = (t - 1.15f) / 0.50f;
                g_state.leaf_inst_count = MAX_LEAF_INST;
                for (int i = 0; i < MAX_LEAF_INST; ++i) {
                    float fi = (float)i / (float)MAX_LEAF_INST;
                    float ang = fi * 38.0f + sinf(st * 5.0f + fi * 12.0f) * 0.45f;
                    float rad = 0.22f + st * (0.45f + 0.35f * sinf(fi * 19.0f));
                    float y_h = fmaxf(0.02f, (0.15f + 0.65f * fmodf(fi * 5.3f, 1.0f)) - st * 0.42f + 0.05f * sinf(t * 9.0f + i));
                    Vec3 lp = {def_ground.x + cosf(ang) * rad, def_ground.y + y_h, def_ground.z + sinf(ang) * rad};
                    float spin = t * 8.0f + i * 1.3f;
                    float lsc = 0.038f * (1.0f - 0.55f * clampf(st, 0.0f, 1.0f));
                    float cs = cosf(spin) * lsc, ss = sinf(spin) * lsc;
                    float* m = &g_state.leaf_inst_mats[i * 16];
                    mat4_identity(m);
                    m[0] = cs; m[4] = -ss * 1.4f; m[8]  = 0.0f;  m[12] = lp.x;
                    m[1] = ss; m[5] =  cs * 1.4f; m[9]  = 0.0f;  m[13] = lp.y;
                    m[2] = 0.0f; m[6] = 0.0f;     m[10] = lsc;   m[14] = lp.z;
                }
            }
            break;
        }

        case UMOVE_DRACO_METEOR: {
            Vec3 rift_center = v3_add(def_ground, v3_add(v3_scale(flat_dir, -0.30f), {0.0f, 1.38f, 0.0f}));
            g_state.draco_rift_pos = rift_center;
            if (t < 0.45f) {
                float u = t / 0.45f;
                g_state.draco_rift_scale = smoothstepf(0.45f, 1.0f, u) * 0.62f;
                atk.aura_rim_col = {0.88f, 0.16f, 0.92f};
                atk.aura_rim_str = sinf(u * PI_F) * 1.2f;
            } else {
                atk.aura_rim_str = 0.0f;
                float fade_rift = 1.0f - smoothstepf(1.45f, 1.90f, t);
                g_state.draco_rift_scale = 0.62f * fade_rift;

                for (int m = 0; m < MAX_METEORS; ++m) {
                    float spawn_t = 0.45f + m * 0.090f;
                    DracoMeteorUnit& mu = g_state.draco_meteors[m];
                    if (t >= spawn_t && !mu.spawned) {
                        mu.spawned = true;
                        float a = m * 2.39996f;
                        float r = (m == 0) ? 0.0f : (0.10f + (m / 8.0f) * 0.24f);
                        mu.start_p  = v3_add(rift_center, {cosf(a) * 0.22f, -0.04f, sinf(a) * 0.22f});
                        mu.target_p = {def_ground.x + cosf(a) * r, def_ground.y + 0.02f, def_ground.z + sinf(a) * r};
                        mu.cur_p    = mu.start_p;
                    }
                    if (mu.spawned && !mu.impacted) {
                        mu.prog = clampf((t - spawn_t) / 0.34f, 0.0f, 1.0f);
                        mu.cur_p = v3_lerp(mu.start_p, mu.target_p, mu.prog);
                        if (mu.prog >= 1.0f) {
                            mu.impacted = true;
                            g_state.battle_shake_amp = fmaxf(g_state.battle_shake_amp, 0.024f);
                            spawn_ground_decal_locked(14, mu.target_p, 0.16f + (m == 0 ? 0.06f : 0.0f), m * 1.1f, 3.0f);
                            for (int k = 0; k < 14; ++k) {
                                float ka = next_rand01_locked() * 2.0f * PI_F;
                                float sp = 0.45f + next_rand01_locked() * 1.35f;
                                spawn_battle_vfx_ex_locked(3, mu.target_p,
                                    {cosf(ka)*sp, 0.55f + next_rand01_locked()*1.15f, sinf(ka)*sp},
                                    {1.0f, 0.38f, 0.08f}, 0.016f, 0.52f, 5.2f, 0.42f);
                            }
                            if (m == 3 && !g_state.battle_hit_applied) {
                                g_state.battle_hit_applied = true;
                                apply_move_hit_damage_and_ailment_locked(atk_s, def_s, mv, 0.090f, 1, 0.036f);
                            }
                        }
                    }
                }
                g_state.battle_dyn_light_pos = v3_add(def_ground, {0.0f, 0.35f, 0.0f});
                g_state.battle_dyn_light_col = {1.0f, 0.32f, 0.18f};
                g_state.battle_dyn_light_str = fade_rift * 1.30f;
            }
            break;
        }

        case UMOVE_PSYCHIC: {
            if (t < 0.35f) {
                atk.aura_rim_col = {1.00f, 0.22f, 0.88f};
                atk.aura_rim_str = sinf((t / 0.35f) * PI_F) * 1.45f;
            } else if (t < 1.15f) {
                float u = (t - 0.35f) / 0.80f;
                atk.aura_rim_col = {1.00f, 0.22f, 0.88f};
                atk.aura_rim_str = 0.85f;
                def.aura_rim_col = {0.96f, 0.28f, 1.00f};
                def.aura_rim_str = 1.20f;
                def.levitate_y   = smoothstepf(0.0f, 0.28f, u) * 0.28f;
                def.levitate_jit = {sinf(t * 54.0f) * 0.016f, cosf(t * 47.0f) * 0.012f, sinf(t * 61.0f) * 0.016f};
                g_state.battle_dyn_light_pos = def.hit_world;
                g_state.battle_dyn_light_col = {0.98f, 0.28f, 0.96f};
                g_state.battle_dyn_light_str = 1.25f;
            } else {
                atk.aura_rim_str = 0.0f;
                def.aura_rim_str = 0.0f;
                def.levitate_jit = {0, 0, 0};
                float st = clampf((t - 1.15f) / 0.14f, 0.0f, 1.0f);
                def.levitate_y = 0.28f * (1.0f - st * st);
                if (!g_state.battle_hit_applied && st >= 0.65f) {
                    g_state.battle_hit_applied = true;
                    def.levitate_y = 0.0f;
                    apply_move_hit_damage_and_ailment_locked(atk_s, def_s, mv, 0.100f, 2, 0.038f);
                    for (int k = 0; k < 42; ++k) {
                        float a = next_rand01_locked() * 2.0f * PI_F;
                        float spd = 0.85f + next_rand01_locked() * 1.75f;
                        spawn_battle_vfx_ex_locked(6, def_ground, {cosf(a)*spd, 0.18f + next_rand01_locked()*0.5f, sinf(a)*spd},
                                                   {1.0f, 0.35f, 0.95f}, 0.022f, 0.45f, 1.2f, 0.0f);
                    }
                }
            }
            break;
        }

        case UMOVE_QUICK_ATTACK:
        case UMOVE_IRON_TAIL:
        case UMOVE_DRAGON_CLAW:
        case UMOVE_VOLT_TACKLE: {
            Vec3 lunge_goal = v3_scale(flat_dir, beam_len * 0.72f);
            if (t < 0.72f) {
                float u = t / 0.72f;
                float zig = (mv == UMOVE_QUICK_ATTACK) ? (sinf(u * PI_F * 3.0f) * 0.24f * sinf(u * PI_F)) : 0.0f;
                float hop = (mv == UMOVE_IRON_TAIL) ? (sinf(u * PI_F) * 0.34f) : 0.0f;
                atk.lunge_off = v3_add(v3_scale(lunge_goal, smoothstepf(0.0f, 1.0f, u)),
                                       v3_add(v3_scale(flat_side, zig), {0.0f, hop, 0.0f}));
                if (mv == UMOVE_VOLT_TACKLE) {
                    atk.aura_rim_col = {1.0f, 0.88f, 0.20f};
                    atk.aura_rim_str = 1.4f;
                }
                if (next_rand01_locked() < sim_dt * 42.0f) {
                    Vec3 ccol = (mv == UMOVE_DRAGON_CLAW) ? Vec3{0.15f, 1.0f, 0.62f}
                              : ((mv == UMOVE_VOLT_TACKLE) ? Vec3{1.0f, 0.88f, 0.2f} : Vec3{0.92f, 0.96f, 1.0f});
                    spawn_battle_vfx_ex_locked(6, atk.hit_world, v3_scale(flat_dir, -0.4f), ccol, 0.036f, 0.30f);
                }
            } else {
                atk.aura_rim_str = 0.0f;
                if (!g_state.battle_hit_applied) {
                    g_state.battle_hit_applied = true;
                    apply_move_hit_damage_and_ailment_locked(atk_s, def_s, mv, 0.090f, (mv == UMOVE_VOLT_TACKLE ? 1 : 0), 0.032f);
                    Vec3 bcol = (mv == UMOVE_DRAGON_CLAW) ? Vec3{0.12f, 1.0f, 0.58f} : Vec3{1.0f, 0.94f, 0.55f};
                    for (int k = 0; k < 36; ++k) {
                        float a = next_rand01_locked() * 2.0f * PI_F;
                        spawn_battle_vfx_ex_locked(2, def_hit, {cosf(a)*1.3f, 0.4f + next_rand01_locked()*1.1f, sinf(a)*1.3f},
                                                   bcol, 0.020f, 0.48f, 4.2f, 0.4f);
                    }
                }
                float ru = clampf((t - 0.78f) / 0.65f, 0.0f, 1.0f);
                atk.lunge_off = v3_scale(lunge_goal, 1.0f - smoothstepf(0.0f, 1.0f, ru));
                atk.lunge_off.y += sinf(ru * PI_F) * 0.20f;
            }
            break;
        }

        case UMOVE_FLAMETHROWER:
        case UMOVE_ICE_BEAM:
        case UMOVE_SLUDGE_BOMB:
        default: {
            Vec3 pcol = (mv == UMOVE_ICE_BEAM) ? Vec3{0.48f, 0.94f, 1.0f}
                      : ((mv == UMOVE_SLUDGE_BOMB) ? Vec3{0.72f, 0.22f, 1.0f} : Vec3{1.0f, 0.45f, 0.08f});
            if (t > 0.28f && t < 1.15f) {
                g_state.battle_vfx_emit_acc += sim_dt * 52.0f;
                while (g_state.battle_vfx_emit_acc >= 1.0f) {
                    g_state.battle_vfx_emit_acc -= 1.0f;
                    Vec3 jit = {(next_rand01_locked()-0.5f)*0.18f, (next_rand01_locked()-0.5f)*0.16f, (next_rand01_locked()-0.5f)*0.18f};
                    Vec3 vel = v3_add(v3_scale(beam_dir, 2.95f), jit);
                    if (mv == UMOVE_SLUDGE_BOMB) vel.y += 0.65f;
                    spawn_battle_vfx_ex_locked((mv == UMOVE_ICE_BEAM ? 4 : (mv == UMOVE_SLUDGE_BOMB ? 5 : 0)),
                                               atk_mouth, vel, pcol, 0.032f, 0.48f,
                                               (mv == UMOVE_SLUDGE_BOMB ? 2.8f : 0.0f), 0.3f);
                }
                g_state.battle_dyn_light_pos = v3_lerp(atk_mouth, def_hit, clampf((t - 0.28f) / 0.5f, 0.0f, 1.0f));
                g_state.battle_dyn_light_col = pcol;
                g_state.battle_dyn_light_str = 1.05f;
            }
            if (!g_state.battle_hit_applied && t >= 0.92f) {
                g_state.battle_hit_applied = true;
                apply_move_hit_damage_and_ailment_locked(atk_s, def_s, mv, 0.085f, 0, 0.026f);
                for (int k = 0; k < 35; ++k) {
                    float a = next_rand01_locked() * 2.0f * PI_F;
                    spawn_battle_vfx_ex_locked((mv == UMOVE_ICE_BEAM ? 4 : 0), def_hit,
                        {cosf(a)*1.1f, 0.4f + next_rand01_locked()*0.9f, sinf(a)*1.1f},
                        pcol, 0.020f, 0.52f, 4.0f, 0.35f);
                }
            }
            break;
        }
    }
}

static void step_pokemon_battle_locked(float dt, bool is_mono_phone, Vec3 head_p, Vec3 gaze_fwd, Vec3 head_up) {
    if (g_state.battle_card_flash_tmr > 0.0f) {
        g_state.battle_card_flash_tmr = fmaxf(0.0f, g_state.battle_card_flash_tmr - dt);
    }
    if (g_state.battle_impact_frames > 0) {
        g_state.battle_impact_frames--;
    }

    float sim_dt = dt;
    if (g_state.battle_hitstop_rem > 0.0f) {
        g_state.battle_hitstop_rem = fmaxf(0.0f, g_state.battle_hitstop_rem - dt);
        sim_dt = 0.0f;
    } else if ((g_state.battle_phase == BPHASE_VICTORY || g_state.battle_phase == BPHASE_DEFEAT) &&
               g_state.battle_timer < 1.05f) {
        sim_dt = dt * 0.30f;
    }

    g_state.battle_sim_time    += sim_dt;
    g_state.battle_shake_phase += dt;
    g_state.battle_shake_amp   *= powf(0.0008f, dt);

    for (int s = 0; s < 2; ++s) {
        AppState::BattleCombatant& cb = g_state.combatants[s];
        cb.hp_vis += (cb.hp - cb.hp_vis) * fminf(1.0f, dt * 5.6f);
    }

    if (!is_mono_phone) {
        bool hand_near_deck = false;
        for (int hh = 0; hh < 2; ++hh) {
            const HandData& hd = g_state.hands[hh];
            if (!hd.tracked || hd.in_rest_zone) continue;
            if (v3_dist(hd.index_tip, g_state.battle_ui_center) < 0.25f || g_state.battle_hovered_card >= 0) {
                hand_near_deck = true;
            }
        }
        float ui_rate = hand_near_deck ? 1.0f : 9.0f;
        g_state.battle_ui_fwd    = v3_norm(v3_lerp(g_state.battle_ui_fwd, gaze_fwd, fminf(1.0f, dt * ui_rate)));
        g_state.battle_ui_up     = v3_norm(v3_lerp(g_state.battle_ui_up,  head_up,  fminf(1.0f, dt * ui_rate)));
        g_state.battle_ui_right  = v3_norm(v3_cross(g_state.battle_ui_fwd, g_state.battle_ui_up));
        g_state.battle_ui_up     = v3_norm(v3_cross(g_state.battle_ui_right, g_state.battle_ui_fwd));
        g_state.battle_ui_center = v3_lerp(g_state.battle_ui_center,
                                           v3_add(head_p, v3_scale(g_state.battle_ui_fwd, g_feel.battle_ui_dist_m)),
                                           fminf(1.0f, dt * (hand_near_deck ? 1.2f : 11.0f)));
    }

    g_state.battle_timer += sim_dt;
    AppState::BattleCombatant& p0 = g_state.combatants[0];
    AppState::BattleCombatant& p1 = g_state.combatants[1];
    Vec3 p_to_e = v3_sub(p1.home_pos, p0.home_pos);
    float base_p_yaw = atan2f(p_to_e.x, p_to_e.z);
    float base_e_yaw = atan2f(-p_to_e.x, -p_to_e.z);

    if (g_state.battle_phase == BPHASE_INTRO) {
        p0.pos = v3_lerp(p0.pos, p0.home_pos, fminf(1.0f, sim_dt * 10.0f));
        p1.pos = v3_lerp(p1.pos, p1.home_pos, fminf(1.0f, sim_dt * 10.0f));
        p0.yaw = base_p_yaw;
        p1.yaw = base_e_yaw;
        if (g_state.battle_timer >= 2.15f) {
            g_state.battle_phase = BPHASE_PLAYER_TURN;
            g_state.battle_timer = 0.0f;
            play_combatant_anim_locked(0, (p0.species == BSPEC_PIKACHU) ? 0 : PKMA_IDLE);
            play_combatant_anim_locked(1, (p1.species == BSPEC_PIKACHU) ? 0 : PKMA_IDLE);
            if (g_state.battle_queued_move >= 0) {
                g_state.battle_voice_fire_delay = 0.35f;
            }
        }
    } else if (g_state.battle_phase == BPHASE_PLAYER_TURN) {
        p0.pos = v3_lerp(p0.pos, p0.home_pos, fminf(1.0f, sim_dt * 10.0f));
        p1.pos = v3_lerp(p1.pos, p1.home_pos, fminf(1.0f, sim_dt * 10.0f));
        p0.yaw = base_p_yaw;
        p1.yaw = base_e_yaw;

        if (g_state.battle_queued_move >= 0) {
            if (g_state.battle_voice_fire_delay <= 0.0f) g_state.battle_voice_fire_delay = 0.35f;
            g_state.battle_voice_fire_delay -= dt;
            if (g_state.battle_voice_fire_delay <= 0.0f) {
                int enc = g_state.battle_queued_move;
                g_state.battle_queued_move = -1;
                int mid = (enc >= 100) ? (enc - 100) : p0.moves[enc & 3];
                launch_turn_round_locked(mid);
            }
        }
    } else if (g_state.battle_phase == BPHASE_FIRST_ATTACK || g_state.battle_phase == BPHASE_SECOND_ATTACK) {
        if (sim_dt > 0.0f) {
            step_active_cast_locked(sim_dt);
        }
        float cast_dur = kMoveTable[g_state.cur_cast_move].duration_sec;
        if (g_state.battle_timer >= cast_dur) {
            p0.lunge_off = {0, 0, 0}; p1.lunge_off = {0, 0, 0};
            p0.levitate_y = 0.0f;     p1.levitate_y = 0.0f;
            p0.aura_rim_str = 0.0f;   p1.aura_rim_str = 0.0f;
            g_state.leaf_inst_count  = 0;
            g_state.draco_rift_scale = 0.0f;
            g_state.battle_dyn_light_str = 0.0f;
            for (int i = 0; i < 5; ++i) g_state.thunder_arcs[i].active = false;

            if (p1.hp <= 0.01f) {
                g_state.battle_phase       = BPHASE_VICTORY;
                g_state.battle_timer       = 0.0f;
                g_state.battle_queued_move = -1;
                play_combatant_anim_locked(1, (p1.species == BSPEC_PIKACHU) ? 21 : PKMA_FAINT_KO);
                play_combatant_anim_locked(0, (p0.species == BSPEC_PIKACHU) ? 2  : PKMA_HAPPY_WIN);
                set_banner_locked(46, 5.5f);
                g_state.pending_event_type = 5;
                g_state.pending_event_arg  = 17;
            } else if (p0.hp <= 0.01f) {
                g_state.battle_phase       = BPHASE_DEFEAT;
                g_state.battle_timer       = 0.0f;
                g_state.battle_queued_move = -1;
                play_combatant_anim_locked(0, (p0.species == BSPEC_PIKACHU) ? 21 : PKMA_FAINT_KO);
                play_combatant_anim_locked(1, (p1.species == BSPEC_PIKACHU) ? 2  : PKMA_HAPPY_WIN);
                set_banner_locked(47, 5.5f);
                g_state.pending_event_type = 1;
                g_state.pending_event_arg  = 21;
            } else if (g_state.battle_phase == BPHASE_FIRST_ATTACK) {
                play_combatant_anim_locked(0, (p0.species == BSPEC_PIKACHU) ? 0 : PKMA_IDLE);
                play_combatant_anim_locked(1, (p1.species == BSPEC_PIKACHU) ? 0 : PKMA_IDLE);
                g_state.battle_phase = BPHASE_SECOND_ATTACK;
                begin_single_cast_locked(g_state.turn_second_actor, g_state.turn_second_move);
            } else {
                play_combatant_anim_locked(0, (p0.species == BSPEC_PIKACHU) ? 0 : PKMA_IDLE);
                play_combatant_anim_locked(1, (p1.species == BSPEC_PIKACHU) ? 0 : PKMA_IDLE);
                g_state.battle_phase = BPHASE_TURN_END;
                g_state.battle_timer = 0.0f;
                g_state.turn_end_step = 0;
            }
        }
    } else if (g_state.battle_phase == BPHASE_TURN_END) {
        if (g_state.turn_end_step == 0) {
            g_state.turn_end_step = 1;
            bool any_dot = false;
            for (int s = 0; s < 2; ++s) {
                AppState::BattleCombatant& cb = g_state.combatants[s];
                if (cb.hp <= 0.01f) continue;
                if (cb.status == BSTATUS_BRN) {
                    cb.hp = fmaxf(0.0f, cb.hp - cb.max_hp * (1.0f / 16.0f));
                    cb.hit_flash_rem = 0.12f;
                    any_dot = true;
                    for (int k = 0; k < 16; ++k) {
                        float a = next_rand01_locked() * 2.0f * PI_F;
                        spawn_battle_vfx_ex_locked(0, cb.hit_world, {cosf(a)*0.45f, 0.55f, sinf(a)*0.45f},
                                                   {1.0f, 0.42f, 0.08f}, 0.022f, 0.48f, 1.5f, 0.0f);
                    }
                } else if (cb.status == BSTATUS_PSN) {
                    cb.hp = fmaxf(0.0f, cb.hp - cb.max_hp * (1.0f / 8.0f));
                    cb.hit_flash_rem = 0.12f;
                    any_dot = true;
                    for (int k = 0; k < 16; ++k) {
                        float a = next_rand01_locked() * 2.0f * PI_F;
                        spawn_battle_vfx_ex_locked(5, cb.hit_world, {cosf(a)*0.35f, 0.48f, sinf(a)*0.35f},
                                                   {0.78f, 0.22f, 1.0f}, 0.024f, 0.52f, -0.4f, 0.0f);
                    }
                }
            }
            if (!any_dot) g_state.battle_timer = 0.60f;
        }
        if (g_state.battle_timer >= 0.55f) {
            if (p1.hp <= 0.01f) {
                g_state.battle_phase = BPHASE_VICTORY;
                g_state.battle_timer = 0.0f;
                play_combatant_anim_locked(1, (p1.species == BSPEC_PIKACHU) ? 21 : PKMA_FAINT_KO);
                play_combatant_anim_locked(0, (p0.species == BSPEC_PIKACHU) ? 2  : PKMA_HAPPY_WIN);
                set_banner_locked(46, 5.5f);
            } else if (p0.hp <= 0.01f) {
                g_state.battle_phase = BPHASE_DEFEAT;
                g_state.battle_timer = 0.0f;
                play_combatant_anim_locked(0, (p0.species == BSPEC_PIKACHU) ? 21 : PKMA_FAINT_KO);
                set_banner_locked(47, 5.5f);
            } else {
                g_state.battle_turn_num++;
                g_state.battle_phase = BPHASE_PLAYER_TURN;
                g_state.battle_timer = 0.0f;
                if (g_state.battle_queued_move >= 0) {
                    g_state.battle_voice_fire_delay = 0.35f;
                }
            }
        }
    } else if (g_state.battle_phase == BPHASE_VICTORY) {
        Vec3 to_player = v3_sub(head_p, p0.pos);
        if (hypotf(to_player.x, to_player.z) > 0.05f) {
            float want_y = atan2f(to_player.x, to_player.z);
            p0.yaw = wrap_angle_pi(p0.yaw + wrap_angle_pi(want_y - p0.yaw) * fminf(1.0f, dt * 5.0f));
        }
    }

    solve_battle_combatant_locked(0, sim_dt);
    solve_battle_combatant_locked(1, sim_dt);

    g_state.pika_hp          = p0.hp;
    g_state.pika_max_hp      = p0.max_hp;
    g_state.pika_hp_vis      = p0.hp_vis;
    g_state.enemy_hp         = p1.hp;
    g_state.enemy_max_hp     = p1.max_hp;
    g_state.enemy_hp_vis     = p1.hp_vis;
    g_state.enemy_is_shiny   = p1.is_shiny;
    g_state.enemy_head_world = p1.head_world;

    if (sim_dt > 0.0f) {
        for (int i = 0; i < MAX_BATTLE_VFX; ++i) {
            BattleVfxOrb& fx = g_state.battle_vfx[i];
            if (!fx.active) continue;
            fx.life += sim_dt;
            if (fx.life >= fx.max_life) { fx.active = false; continue; }
            fx.vel.y -= fx.gravity * sim_dt;
            fx.pos    = v3_add(fx.pos, v3_scale(fx.vel, sim_dt));
            fx.spin  += sim_dt * 12.0f;
            float floor_y = g_state.battle_ground_y + fx.size * 0.5f;
            if (fx.bounce > 0.01f && fx.pos.y < floor_y && fx.vel.y < 0.0f) {
                fx.pos.y  = floor_y;
                fx.vel.y  = -fx.vel.y * fx.bounce;
                fx.vel.x *= 0.78f;
                fx.vel.z *= 0.78f;
            }
        }
        for (int i = 0; i < MAX_DECALS; ++i) {
            BattleGroundDecal& dc = g_state.battle_decals[i];
            if (!dc.active) continue;
            dc.life += sim_dt;
            if (dc.life >= dc.max_life) dc.active = false;
        }
        for (int s = 0; s < 2; ++s) {
            const AppState::BattleCombatant& cb = g_state.combatants[s];
            if (cb.species == BSPEC_CHARIZARD && cb.summon_scale > 0.1f && next_rand01_locked() < sim_dt * 16.0f) {
                spawn_particle_locked(0, cb.tail_tip_world,
                    {(next_rand01_locked()-0.5f)*0.12f, 0.24f + next_rand01_locked()*0.18f, (next_rand01_locked()-0.5f)*0.12f},
                    0.015f, 0.52f);
            }
        }
    }
}

// ============================================================================
// 7. Top Spatial UI Layout, Multi-Zone Hand Touch & Gesture Interaction Loop
// ============================================================================
static Vec3 ui_offset_world(float rx, float uy, float fz) {
    return v3_add(g_state.hud_center,
           v3_add(v3_scale(g_state.hud_right, rx),
           v3_add(v3_scale(g_state.hud_up, uy),
                  v3_scale(g_state.hud_fwd, -fz))));
}

static Vec3 get_toggle_tri_world_pos() {
    return ui_offset_world(0.0f, 0.098f, 0.0f);
}

// Compact 3-Button Drawer Inside the Fixed Top Small Triangle (0 = 🍓 喂食物, 1 = ⚔️ 宝可梦对战, 2 = 🎾 丢球捡回)
static Vec3 get_play_button_world_pos(int slot) {
    float rx = ((float)slot - 1.0f) * 0.132f;
    float uy = 0.048f;
    float fz = 0.008f;
    return ui_offset_world(rx, uy, fz);
}

static void mat4_billboard_facing(float* out, Vec3 pos, Vec3 target_eye, Vec3 up_ref, float sx, float sy) {
    Vec3 z_axis = v3_norm(v3_sub(target_eye, pos));
    if (fabsf(v3_dot(z_axis, up_ref)) > 0.96f) {
        up_ref = g_state.anchor_up;
        if (fabsf(v3_dot(z_axis, up_ref)) > 0.96f) up_ref = {1.0f, 0.0f, 0.0f};
    }
    Vec3 x_axis = v3_norm(v3_cross(up_ref, z_axis));
    Vec3 y_axis = v3_cross(z_axis, x_axis);
    out[0] = x_axis.x * sx; out[4] = y_axis.x * sy; out[8]  = z_axis.x; out[12] = pos.x;
    out[1] = x_axis.y * sx; out[5] = y_axis.y * sy; out[9]  = z_axis.y; out[13] = pos.y;
    out[2] = x_axis.z * sx; out[6] = y_axis.z * sy; out[10] = z_axis.z; out[14] = pos.z;
    out[3] = 0.0f;          out[7] = 0.0f;          out[11] = 0.0f;     out[15] = 1.0f;
}

static int find_best_landing_platform_locked(Vec3 from_pos) {
    int best_p = 0;
    float best_score = 1e9f;
    for (int i = 0; i < MAX_PLATFORMS; ++i) {
        if (!g_state.platforms[i].active) continue;
        const EnvPlatform& pl = g_state.platforms[i];
        if (pl.center.y > from_pos.y + 0.15f) continue; // Prefer surfaces below hand
        float dh = hypotf(pl.center.x - from_pos.x, pl.center.z - from_pos.z);
        float score = dh - (i > 0 ? 0.35f : 0.0f); // Prefer desk/chair right underneath hand!
        if (score < best_score) {
            best_score = score;
            best_p = i;
        }
    }
    return best_p;
}

static void trigger_ui_button_locked(int btn_id) {
    if (btn_id == 100) {
        g_state.spatial_ui_expanded = !g_state.spatial_ui_expanded;
        g_state.toggle_flash_timer = 0.40f;
        return;
    }
    if (btn_id >= 0 && btn_id < NUM_BUTTONS) {
        g_state.active_button_flash = btn_id;
        g_state.button_flash_timer = 0.45f;
    }

    Vec3 head_p   = {g_state.head_pose.m[12], g_state.head_pose.m[13], g_state.head_pose.m[14]};
    Vec3 gaze_fwd = v3_norm({-g_state.head_pose.m[8], -g_state.head_pose.m[9], -g_state.head_pose.m[10]});

    switch (btn_id) {
        case 0: // ◀ 上一动作
            g_state.manual_action_hold_timer = 5.5f;
            if (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_WALK) g_state.pet_loco_state = PET_SURFACE_IDLE;
            play_anim_locked(g_state.current_anim - 1);
            g_state.pending_event_type = 1;
            g_state.pending_event_arg = g_state.current_anim;
            break;
        case 1: // 下一动作 ▶
            g_state.manual_action_hold_timer = 5.5f;
            if (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_WALK) g_state.pet_loco_state = PET_SURFACE_IDLE;
            play_anim_locked(g_state.current_anim + 1);
            g_state.pending_event_type = 1;
            g_state.pending_event_arg = g_state.current_anim;
            break;
        case 2: // 🔄 自动轮播
            g_state.auto_cycle = !g_state.auto_cycle;
            g_state.auto_cycle_timer = 0.0f;
            if (g_state.auto_cycle) set_banner_locked(14, 2.2f);
            g_state.pending_event_type = 7;
            g_state.pending_event_arg = 2;
            break;
        case 3: // 🏠空间宠物 <-> 🎯眼前测试 一键切换!
            if (!g_state.spatial_pet_mode) {
                start_pokeball_floor_drop_locked(head_p, gaze_fwd);
            } else {
                g_state.spatial_pet_mode = false;
                g_state.perch_hand_idx = -1;
                g_state.pokeball_active = false;
                g_state.needs_reanchor = true;
                set_banner_locked(11, 2.0f);
            }
            g_state.pending_event_type = 1;
            g_state.pending_event_arg = 1;
            break;
        case 4: // ⚡ 十万伏特
            g_state.manual_action_hold_timer = 4.8f;
            if (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_WALK) g_state.pet_loco_state = PET_SURFACE_IDLE;
            play_anim_locked(5);
            set_banner_locked(6, 2.2f);
            g_state.pending_event_type = 6;
            g_state.pending_event_arg = 5;
            break;
        case 5: { // 🍓 喂食物 (收起顶部小三角；若在对战中先退出对战)
            g_state.spatial_ui_expanded = false;
            if (g_state.battle_active) stop_pokemon_battle_locked(head_p, gaze_fwd);
            int food_h = -1;
            if (g_state.berry_in_hand_idx < 0) {
                int perch_h = (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_ON_HAND) ? g_state.perch_hand_idx : -1;
                if (g_state.hands[1].tracked && perch_h != 1) food_h = 1;
                else if (g_state.hands[0].tracked && perch_h != 0) food_h = 0;
            }
            if (food_h >= 0) {
                spawn_food_in_hand_locked(food_h);
            } else {
                g_state.manual_action_hold_timer = 4.2f;
                if (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_WALK) g_state.pet_loco_state = PET_SURFACE_IDLE;
                Vec3 toss_from = (g_state.berry_active && g_state.berry_in_hand_idx >= 0)
                               ? g_state.berry_pos
                               : v3_add(head_p, v3_add(v3_scale(gaze_fwd, 0.24f), {0.0f, -0.10f, 0.0f}));
                trigger_berry_feed_locked(toss_from, true);
                g_state.pending_event_type = 5;
                g_state.pending_event_arg  = 10;
            }
            break;
        }
        case 6: { // 🤲 唤上掌心 / 跳回台面!
            if (!g_state.bare_hand_cv_enabled) {
                g_state.bare_hand_cv_enabled = true;
                g_state.hand_cv_rearm_requested = true;
                g_state.hand_cv_retry_count = 0;
            }
            g_state.fetch_state = FETCH_NONE;
            if (!g_state.spatial_pet_mode) {
                g_state.spatial_pet_mode = true;
                if (!g_state.platforms[0].active) {
                    g_state.floor_y = head_p.y - g_feel.default_floor_drop_m;
                    g_state.platforms[0].active = true;
                    g_state.platforms[0].kind = PLAT_FLOOR;
                    g_state.platforms[0].center = {head_p.x, g_state.floor_y, head_p.z - g_feel.default_floor_fwd_m};
                    g_state.platforms[0].half_x = 1.25f;
                    g_state.platforms[0].half_z = 1.25f;
                }
            }
            if (g_state.pet_loco_state == PET_ON_HAND) {
                int bp = find_best_landing_platform_locked(g_state.char_pos);
                trigger_jump_to_platform_locked(bp, {}, false);
                set_banner_locked(19, 2.2f);
            } else {
                int best_h = -1;
                if (g_state.hands[0].tracked && g_state.hands[1].tracked) {
                    best_h = (g_state.hands[1].palm_normal.y >= g_state.hands[0].palm_normal.y) ? 1 : 0;
                } else if (g_state.hands[1].tracked) {
                    best_h = 1;
                } else if (g_state.hands[0].tracked) {
                    best_h = 0;
                }
                if (best_h >= 0) {
                    trigger_jump_to_hand_locked(best_h);
                } else {
                    g_state.palm_summon_armed = true;
                    g_state.palm_summon_arm_timer = 8.0f;
                    set_banner_locked(17, 3.4f);
                }
            }
            g_state.pending_event_type = 1;
            g_state.pending_event_arg = 106;
            break;
        }
        case 7:   // 🎾 丢球捡回 (顶部小三角展开按钮)
        case 203: { // 🎾 丢球捡回 (手机面板小三角展开按钮)
            g_state.spatial_ui_expanded = false;
            if (g_state.battle_active) stop_pokemon_battle_locked(head_p, gaze_fwd);
            Vec3 throw_orig = v3_add(head_p, v3_add(v3_scale(gaze_fwd, 0.25f), {0.06f, -0.10f, 0.0f}));
            Vec3 throw_vel  = v3_add(v3_scale(gaze_fwd, 1.05f), {0.0f, 0.35f, 0.0f});
            if (g_state.fetch_state == FETCH_IN_USER_HAND && g_state.fetch_hand_idx >= 0 &&
                g_state.hands[g_state.fetch_hand_idx].tracked) {
                const HandData& thd = g_state.hands[g_state.fetch_hand_idx];
                throw_orig = g_state.fetch_ball_pos;
                if (v3_len(thd.palm_vel) > 0.22f) throw_vel = thd.palm_vel;
            } else {
                int perch_h = (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_ON_HAND) ? g_state.perch_hand_idx : -1;
                int bh = (g_state.hands[1].tracked && perch_h != 1) ? 1 :
                         ((g_state.hands[0].tracked && perch_h != 0) ? 0 : -1);
                if (bh >= 0) {
                    throw_orig = v3_add(g_state.hands[bh].palm_center, {0.0f, 0.03f, 0.0f});
                    if (v3_len(g_state.hands[bh].palm_vel) > 0.25f) throw_vel = g_state.hands[bh].palm_vel;
                }
            }
            launch_fetch_ball_throw_locked(throw_orig, throw_vel, head_p, gaze_fwd);
            set_banner_locked(32, 2.5f);
            break;
        }
        case 204: { // 🦘 跳换桌椅台面 (若仅有地面则自动生成周围桌椅床并跳上去!)
            g_state.fetch_state = FETCH_NONE;
            if (!g_state.spatial_pet_mode) {
                g_state.spatial_pet_mode = true;
            }
            int active_cnt = 0;
            for (int i = 0; i < MAX_PLATFORMS; ++i) if (g_state.platforms[i].active) active_cnt++;
            if (active_cnt <= 1) {
                spawn_demo_furniture_platforms_locked(head_p, gaze_fwd);
            } else {
                int next_p = g_state.cur_platform;
                for (int step = 1; step <= MAX_PLATFORMS; ++step) {
                    int cand = (g_state.cur_platform + step) % MAX_PLATFORMS;
                    if (g_state.platforms[cand].active && cand != g_state.cur_platform) {
                        next_p = cand;
                        break;
                    }
                }
                trigger_jump_to_platform_locked(next_p, {}, false);
                set_banner_locked(19, 2.2f);
            }
            g_state.pending_event_type = 1;
            g_state.pending_event_arg = 107;
            break;
        }
        case 8: // ♂/♀ 切换尾巴
            g_state.current_form = (g_state.current_form == 1) ? 0 : 1;
            g_state.pending_event_type = 1;
            g_state.pending_event_arg = g_state.current_form;
            break;
        case 9: // ✨ 闪光异色
            g_state.current_form = (g_state.current_form == 2) ? 0 : 2;
            g_state.pending_event_type = 1;
            g_state.pending_event_arg = 2;
            break;
        case 10: // 🐉 非人形自动绑骨兽
            g_state.current_form = (g_state.current_form == 3) ? 0 : 3;
            if (g_state.current_form == 3) set_banner_locked(15, 2.8f);
            g_state.pending_event_type = 1;
            g_state.pending_event_arg = 3;
            break;
        case 11: // 🚪 返回AR
            g_state.pending_event_type = 4;
            g_state.pending_event_arg = 1;
            break;
        case 201: { // 🛋️ 布置周围桌椅床 + 地面校准
            for (int h = 0; h < 2; ++h) {
                if (g_state.hands[h].tracked && g_state.hands[h].palm_center.y < head_p.y - 0.85f) {
                    g_state.floor_y = g_state.hands[h].palm_center.y;
                    g_state.platforms[0].center.y = g_state.floor_y;
                }
            }
            g_state.spatial_pet_mode = true;
            spawn_demo_furniture_platforms_locked(head_p, gaze_fwd);
            g_state.pending_event_type = 7;
            g_state.pending_event_arg = 4;
            break;
        }
        case 202: { // Recenter Pokeball drop & top HUD in front of current gaze
            g_state.fetch_state = FETCH_NONE;
            if (g_state.battle_active) stop_pokemon_battle_locked(head_p, gaze_fwd);
            if (g_state.spatial_pet_mode) {
                g_state.hud_fwd    = gaze_fwd;
                g_state.hud_center = v3_add(head_p, v3_scale(gaze_fwd, g_feel.ui_top_hud_dist_m));
                start_pokeball_floor_drop_locked(head_p, gaze_fwd);
            } else {
                g_state.needs_reanchor = true;
                set_banner_locked(11, 1.8f);
            }
            g_state.pending_event_type = 1;
            g_state.pending_event_arg = 1;
            break;
        }
        case 12:  // ⚔️ 顶部小三角【宝可梦对战】开关
        case 210: { // ⚔️ 开启/关闭 宝可梦回合制对战 (XREAL 空间模式)
            g_state.spatial_ui_expanded = false;
            if (g_state.battle_active) {
                stop_pokemon_battle_locked(head_p, gaze_fwd);
            } else {
                start_pokemon_battle_locked(head_p, gaze_fwd, false, false);
            }
            break;
        }
        case 213: { // ⚔️ 单手机模式开启/关闭 宝可梦回合制对战
            g_state.spatial_ui_expanded = false;
            if (g_state.battle_active) {
                stop_pokemon_battle_locked(head_p, gaze_fwd);
            } else {
                start_pokemon_battle_locked({0.0f, 0.02f, 0.06f}, {0.0f, 0.0f, -1.0f}, false, true);
            }
            break;
        }
        case 211: { // 🏳️ 退出宝可梦对战
            stop_pokemon_battle_locked(head_p, gaze_fwd);
            break;
        }
        case 212: { // 🔄 再战一场 (若刚获胜则解锁/切换 ✨异色对手宝可梦，否则满血重开!)
            bool next_shiny = (g_state.battle_phase == BPHASE_VICTORY) ? (!g_state.combatants[1].is_shiny) : g_state.combatants[1].is_shiny;
            bool is_mono    = (!g_state.has_6dof_pose && !g_state.spatial_pet_mode);
            start_pokemon_battle_locked(is_mono ? Vec3{0.0f, 0.02f, 0.06f} : head_p,
                                        is_mono ? Vec3{0.0f, 0.0f, -1.0f} : gaze_fwd,
                                        next_shiny, is_mono);
            break;
        }
        case 214: { // 🔄 切换我方出战宝可梦 (皮卡丘 / 喷火龙 / 水箭龟 / 妙蛙花 / 超梦)
            set_battle_species_locked(0, -1);
            break;
        }
        case 215: { // 🔄 切换对手宝可梦 (皮卡丘 / 喷火龙 / 水箭龟 / 妙蛙花 / 超梦)
            set_battle_species_locked(1, -1);
            break;
        }
        case 220: { // ✋ 手势开关 (移植自《东京夜空激战XR》：点击后唤醒双目手势神经网络，不用时休眠省电!)
            g_state.bare_hand_cv_enabled = !g_state.bare_hand_cv_enabled;
            g_state.hand_cv_rearm_requested = true;
            g_state.hand_cv_retry_timer = 0.0f;
            g_state.hand_cv_retry_count = 0;
            if (!g_state.bare_hand_cv_enabled) {
                reset_single_hand_tracking_locked(g_state.hands[0]);
                reset_single_hand_tracking_locked(g_state.hands[1]);
            }
            g_state.pending_event_type = 7;
            g_state.pending_event_arg  = g_state.bare_hand_cv_enabled ? 6 : 3;
            break;
        }
        case 300:
        case 301:
        case 302:
        case 303:
        case 304: { // 直接点击/手势触发当前出战宝可梦技能槽 0..3!
            queue_or_cast_battle_move_locked(btn_id - 300, false);
            break;
        }
        default:
            break;
    }
}

// Picks the next rich non-repeating Autonomous Idle / Palm-Perch Micro-Habit with calm breathing intervals!
static void advance_next_idle_habit_locked(bool on_palm, bool hand_very_steady) {
    int prev_h = g_state.idle_habit;
    if (g_state.has_habit_pose) {
        g_state.blend_from_habit_pose = g_state.base_habit_pose;
        g_state.use_habit_snapshot    = true;
    }
    g_state.prev_idle_habit = prev_h;
    g_state.prev_habit_time = g_state.habit_time;
    g_state.habit_time      = 0.0f;
    g_state.habit_crossfade = 0.0f;
    g_state.habit_subvariant    = ((int)(next_rand01_locked() * 16.0f)) & 7;
    g_state.habit_ear_boinged   = false;
    g_state.habit_sleep_voiced  = false;
    g_state.habit_fx_timer      = 0.6f;

    // Natural Squirrel/Mouse Pet Rhythm + 3-Slot Anti-Ping-Pong History Ring!
    int next_h = prev_h;
    if (prev_h != HABIT_GENTLE_GAZE_YOU && prev_h != HABIT_SQUIRREL_QUAD_PERCH &&
        next_rand01_locked() < (on_palm ? 0.52f : 0.58f)) {
        next_h = (next_rand01_locked() < 0.55f) ? HABIT_SQUIRREL_QUAD_PERCH : HABIT_GENTLE_GAZE_YOU;
    } else {
        for (int tries = 0; tries < 14; ++tries) {
            float r = next_rand01_locked();
            int cand = prev_h;
            if (on_palm) {
                if      (r < 0.20f) cand = HABIT_SQUIRREL_QUAD_PERCH;
                else if (r < 0.38f) cand = HABIT_QUAD_SCAMPER_SNIFF;
                else if (r < 0.51f) cand = HABIT_PALM_STROLL_PEEK;
                else if (r < 0.63f) cand = hand_very_steady ? HABIT_DROWSY_YAWN_NAP : HABIT_MICRO_EXPRESSIONS;
                else if (r < 0.72f) cand = HABIT_MICRO_EXPRESSIONS;
                else if (r < 0.80f) cand = HABIT_GUIDE_LOOK_AHEAD;
                else if (r < 0.87f) cand = HABIT_GROOM_FACE_EARS;
                else if (r < 0.94f) cand = HABIT_GROOM_BELLY_TAIL;
                else                cand = HABIT_SIT_DANGLE_HUM;
            } else {
                if      (r < 0.22f) cand = HABIT_SQUIRREL_QUAD_PERCH;
                else if (r < 0.42f) cand = HABIT_QUAD_SCAMPER_SNIFF;
                else if (r < 0.55f) cand = HABIT_MICRO_EXPRESSIONS;
                else if (r < 0.67f) cand = HABIT_LOOK_AROUND_SCAN;
                else if (r < 0.77f) cand = HABIT_GUIDE_LOOK_AHEAD;
                else if (r < 0.86f) cand = HABIT_GROOM_FACE_EARS;
                else if (r < 0.93f) cand = HABIT_GROOM_BELLY_TAIL;
                else                cand = HABIT_DROWSY_YAWN_NAP;
            }
            bool in_recent = (cand == prev_h) ||
                             (tries < 10 && cand != HABIT_SQUIRREL_QUAD_PERCH &&
                              (cand == g_state.recent_habits[0] ||
                               cand == g_state.recent_habits[1] ||
                               cand == g_state.recent_habits[2]));
            next_h = cand;
            if (!in_recent) break;
        }
    }
    if (next_h != HABIT_SQUIRREL_QUAD_PERCH && next_h != HABIT_GENTLE_GAZE_YOU) {
        g_state.recent_habits[2] = g_state.recent_habits[1];
        g_state.recent_habits[1] = g_state.recent_habits[0];
        g_state.recent_habits[0] = next_h;
    }
    g_state.idle_habit = next_h;

    switch (next_h) {
        case HABIT_SQUIRREL_QUAD_PERCH:
            g_state.habit_duration = 7.2f + next_rand01_locked() * 3.5f;
            g_state.palm_walk_goal = {(next_rand01_locked() - 0.5f) * 0.022f, 0.0f, 0.008f};
            if (on_palm) set_banner_locked(34, 2.4f);
            break;
        case HABIT_QUAD_SCAMPER_SNIFF:
            g_state.habit_duration = 6.5f + next_rand01_locked() * 2.2f;
            g_state.palm_walk_goal = {
                (next_rand01_locked() - 0.5f) * 0.048f,
                0.0f,
                (next_rand01_locked() - 0.3f) * 0.036f
            };
            if (on_palm) set_banner_locked(34, 2.4f);
            break;
        case HABIT_GENTLE_GAZE_YOU:
            g_state.habit_duration = 6.8f + next_rand01_locked() * 4.5f;
            g_state.palm_walk_goal = {(next_rand01_locked() - 0.5f) * 0.014f, 0.0f, 0.005f};
            break;
        case HABIT_DROWSY_YAWN_NAP:
            g_state.habit_duration = on_palm ? (12.5f + next_rand01_locked() * 4.5f) : (10.5f + next_rand01_locked() * 3.5f);
            g_state.palm_walk_goal = {0.0f, 0.0f, 0.004f};
            if (on_palm) set_banner_locked(24, 2.6f);
            break;
        case HABIT_PALM_STROLL_PEEK:
            g_state.habit_duration = 6.4f + next_rand01_locked() * 2.0f;
            g_state.palm_walk_goal = {
                (next_rand01_locked() - 0.5f) * 0.046f,
                0.0f,
                0.018f + next_rand01_locked() * 0.020f
            };
            if (on_palm) set_banner_locked(25, 2.4f);
            break;
        case HABIT_GUIDE_LOOK_AHEAD:
            g_state.habit_duration = 6.2f + next_rand01_locked() * 1.6f;
            g_state.palm_walk_goal = {0.0f, 0.0f, 0.020f};
            set_banner_locked(26, 2.6f);
            // Only chirp softly once if Pikachu has been quiet for a while!
            if (g_state.pending_event_type == 0 && g_state.touch_sfx_cooldown <= 0.0f &&
                g_state.ambient_pika_timer < 12.0f && next_rand01_locked() < 0.45f) {
                g_state.pending_event_type = 8;
                g_state.pending_event_arg  = 100;
                g_state.ambient_pika_timer = 28.0f + next_rand01_locked() * 10.0f;
            }
            break;
        case HABIT_GROOM_FACE_EARS:
            g_state.habit_duration = 5.8f + next_rand01_locked() * 1.0f;
            g_state.palm_walk_goal = {(next_rand01_locked() - 0.5f) * 0.016f, 0.0f, 0.0f};
            if (on_palm) set_banner_locked(27, 2.4f);
            break;
        case HABIT_GROOM_BELLY_TAIL:
            g_state.habit_duration = 5.6f + next_rand01_locked() * 1.0f;
            g_state.palm_walk_goal = {0.0f, 0.0f, 0.0f};
            if (on_palm) set_banner_locked(27, 2.4f);
            break;
        case HABIT_CURIOUS_SNIFF:
            g_state.habit_duration = 5.6f + next_rand01_locked() * 1.8f;
            g_state.palm_walk_goal = {(next_rand01_locked() - 0.5f) * 0.026f, 0.0f, 0.012f};
            if (g_state.pending_event_type == 0 && g_state.touch_sfx_cooldown <= 0.0f &&
                g_state.ambient_pika_timer < 10.0f && next_rand01_locked() < 0.30f) {
                g_state.pending_event_type = 1;
                g_state.pending_event_arg  = 13;
                g_state.ambient_pika_timer = 26.0f + next_rand01_locked() * 10.0f;
            }
            break;
        default:
            g_state.habit_duration = 5.8f + next_rand01_locked() * 2.2f;
            g_state.palm_walk_goal = {(next_rand01_locked() - 0.5f) * 0.018f, 0.0f, 0.006f};
            break;
    }
}

static void update_scene_and_interactions(float dt, bool is_mono_phone) {
    pthread_mutex_lock(&g_state.lock);
    ensure_defaults_locked();
    if (!is_mono_phone) {
        poll_nrsdk_tracking_locked(dt);
        poll_nrsdk_planes_locked(dt);
    } else {
        // Keep Pikachu centered in Phone Mono 3D Preview Studio!
        g_state.spatial_pet_mode = false;
    }

    g_state.real_time += dt;
    g_state.anim_time += dt;
    g_state.prev_anim_time += dt;
    if (g_state.anim_blend < 1.0f) {
        g_state.anim_blend = fminf(1.0f, g_state.anim_blend + dt * g_feel.anim_crossfade_speed);
    }

    if (g_state.auto_cycle) {
        g_state.auto_cycle_timer += dt;
        if (g_state.auto_cycle_timer >= 6.2f) {
            g_state.auto_cycle_timer = 0.0f;
            play_anim_locked(g_state.current_anim + 1);
            g_state.pending_event_type = 1;
            g_state.pending_event_arg = g_state.current_anim;
        }
    }

    // Natural Auto-Blink Timer
    if (g_state.blink_dur > 0.0f) {
        g_state.blink_dur += dt;
        if (g_state.blink_dur >= 0.16f) g_state.blink_dur = 0.0f;
    } else {
        g_state.blink_timer -= dt;
        if (g_state.blink_timer <= 0.0f) {
            g_state.blink_dur = 0.001f;
            g_state.blink_timer = 2.8f + next_rand01_locked() * 2.4f;
        }
    }

    if (g_state.button_cooldown > 0.0f)          g_state.button_cooldown -= dt;
    if (g_state.gesture_cooldown > 0.0f)         g_state.gesture_cooldown -= dt;
    if (g_state.touch_sfx_cooldown > 0.0f)       g_state.touch_sfx_cooldown -= dt;
    if (g_state.button_flash_timer > 0.0f)       g_state.button_flash_timer -= dt;
    if (g_state.toggle_flash_timer > 0.0f)       g_state.toggle_flash_timer -= dt;
    if (g_state.cheek_zap_timer > 0.0f)          g_state.cheek_zap_timer -= dt;
    if (g_state.belly_laugh_tmr > 0.0f)          g_state.belly_laugh_tmr -= dt;
    if (g_state.jump_cooldown > 0.0f)            g_state.jump_cooldown -= dt;
    if (g_state.manual_action_hold_timer > 0.0f) g_state.manual_action_hold_timer -= dt;
    if (g_state.hand_greet_cooldown > 0.0f)      g_state.hand_greet_cooldown -= dt;
    if (g_state.walk_to_hand_cd > 0.0f)          g_state.walk_to_hand_cd -= dt;
    if (g_state.pet_afterglow_tmr > 0.0f)        g_state.pet_afterglow_tmr -= dt;
    if (g_state.palm_landing_greet > 0.0f)       g_state.palm_landing_greet -= dt;
    if (g_state.sumo_burst_tmr > 0.0f)           g_state.sumo_burst_tmr -= dt;
    if (g_state.sumo_victory_tmr > 0.0f)         g_state.sumo_victory_tmr -= dt;
    if (g_state.touch_lock_timer > 0.0f)         g_state.touch_lock_timer -= dt;
    if (g_state.touch_rearm_cd > 0.0f)           g_state.touch_rearm_cd -= dt;
    if (g_state.fetch_handoff_cd > 0.0f)         g_state.fetch_handoff_cd -= dt;
    if (g_state.perch_switch_cd > 0.0f)          g_state.perch_switch_cd -= dt;
    if (g_state.side_cuddle_cooldown > 0.0f)     g_state.side_cuddle_cooldown -= dt;
    if (g_state.mirror_tilt_voice_cd > 0.0f)     g_state.mirror_tilt_voice_cd -= dt;
    if (g_state.mutual_gaze_cd > 0.0f)           g_state.mutual_gaze_cd -= dt;
    if (g_state.mutual_gaze_active_tmr > 0.0f)   g_state.mutual_gaze_active_tmr -= dt;
    if (g_state.aff_switch_blend < 1.0f)         g_state.aff_switch_blend = fminf(1.0f, g_state.aff_switch_blend + dt * 2.8f);
    g_state.belly_laugh_blend += (((g_state.belly_laugh_tmr > 0.0f) ? 1.0f : 0.0f) - g_state.belly_laugh_blend) * fminf(1.0f, dt * 5.2f);
    if (g_state.palm_summon_armed) {
        g_state.palm_summon_arm_timer -= dt;
        if (g_state.palm_summon_arm_timer <= 0.0f) g_state.palm_summon_armed = false;
    }

    bool sleeping_in_habit = (g_state.habit_layer_weight > 0.45f &&
                              g_state.idle_habit == HABIT_DROWSY_YAWN_NAP &&
                              g_state.habit_time > 1.8f);

    // Occasional Peaceful Ambient "Pika-Pika!" Vocalization (~every 26-40s when idle & quiet, never noisy!)
    if (g_state.current_anim != 11 && !sleeping_in_habit && g_state.touch_sfx_cooldown <= 0.0f) {
        g_state.ambient_pika_timer -= dt;
        if (g_state.ambient_pika_timer <= 0.0f) {
            g_state.ambient_pika_timer = g_feel.ambient_pika_interval_min_sec + next_rand01_locked() * g_feel.ambient_pika_interval_rand_sec;
            if (g_state.pending_event_type == 0) {
                g_state.pending_event_type = 8; // Soft voice-only (no pocket vibration) "Pika-Pika!"
                g_state.pending_event_arg  = 100;
            }
        }
    }
    g_state.touch_glow_str *= powf(0.06f, dt);

    for (int i = 0; i < MAX_PLATFORMS; ++i) {
        if (g_state.platforms[i].active && g_state.platforms[i].reveal_glow > 0.0f) {
            g_state.platforms[i].reveal_glow = fmaxf(0.0f, g_state.platforms[i].reveal_glow - dt * 0.75f);
        }
    }

    if (g_state.banner_hold_timer > 0.0f) {
        g_state.banner_hold_timer -= dt;
    } else {
        g_state.active_banner_idx = 0;
    }

    if (!g_state.has_6dof_pose) {
        if (!is_mono_phone && !g_state.ext_glasses_connected && g_state.has_sensor_quat) {
            quat_to_mat4(g_state.head_pose.m, g_state.sensor_quat);
        } else {
            mat4_identity(g_state.head_pose.m);
        }
    }

    Vec3 head_p    = {g_state.head_pose.m[12], g_state.head_pose.m[13], g_state.head_pose.m[14]};
    if (!v3_finite(head_p)) head_p = {0.0f, 0.0f, 0.0f};
    Vec3 raw_right = v3_norm({g_state.head_pose.m[0], g_state.head_pose.m[1], g_state.head_pose.m[2]});
    Vec3 gaze_fwd  = v3_norm({-g_state.head_pose.m[8], -g_state.head_pose.m[9], -g_state.head_pose.m[10]});
    if (v3_len(raw_right) < 0.5f) raw_right = {1.0f, 0.0f, 0.0f};
    if (v3_len(gaze_fwd)  < 0.5f) gaze_fwd  = {0.0f, 0.0f, -1.0f};
    Vec3 head_up = v3_cross(raw_right, gaze_fwd);
    if (v3_len(head_up) < 0.15f) {
        head_up = v3_norm({g_state.head_pose.m[4], g_state.head_pose.m[5], g_state.head_pose.m[6]});
        if (v3_len(head_up) < 0.5f) head_up = {0.0f, 1.0f, 0.0f};
    } else {
        head_up = v3_norm(head_up);
    }
    Vec3 head_right = v3_cross(gaze_fwd, head_up);
    head_right = (v3_len(head_right) > 0.15f) ? v3_norm(head_right) : raw_right;

    // Automatically enter Room-Scale Spatial Pet Mode with 3D Pokeball Gravity Drop once 6DoF locks on AR Glasses!
    if (!is_mono_phone && g_state.has_6dof_pose && !g_state.spatial_auto_started) {
        g_state.spatial_auto_started = true;
        g_state.needs_reanchor = false;
        Vec3 h_fwd = extract_stable_horiz_fwd(g_state.head_pose.m, gaze_fwd);
        g_state.anchor_up    = {0.0f, 1.0f, 0.0f};
        g_state.anchor_fwd   = h_fwd;
        g_state.anchor_right = v3_norm(v3_cross(h_fwd, g_state.anchor_up));
        g_state.hud_right    = head_right;
        g_state.hud_up       = head_up;
        g_state.hud_fwd      = gaze_fwd;
        g_state.hud_center   = v3_add(head_p, v3_scale(gaze_fwd, 0.52f));
        start_pokeball_floor_drop_locked(head_p, gaze_fwd);
    }

    if (g_state.needs_reanchor) {
        g_state.anchor_right = head_right;
        g_state.anchor_up    = head_up;
        g_state.anchor_fwd   = gaze_fwd;
        g_state.hud_right    = head_right;
        g_state.hud_up       = head_up;
        g_state.hud_fwd      = gaze_fwd;
        g_state.hud_center   = v3_add(head_p, v3_scale(gaze_fwd, 0.52f));
        if (!g_state.spatial_pet_mode) {
            // Eye-Level Studio Mode: 62cm forward, feet at -14.5cm
            g_state.char_pos   = v3_add(head_p, v3_sub(v3_scale(gaze_fwd, 0.62f), v3_scale(head_up, 0.145f)));
            g_state.char_scale = 0.54f;
            g_state.char_yaw   = 0.0f;
            g_state.char_pitch = 0.0f;
            g_state.vel_yaw    = 0.0f;
        }
        g_state.needs_reanchor = false;
    }

    // Keep the fixed small top triangle pinned at the top-center of your XREAL view when collapsed
    // (even when looking straight down at your hand or floor!), and hold it rock-steady in 3D when expanded!
    if (!is_mono_phone) {
        if (g_state.spatial_pet_mode) {
            Vec3 h_fwd = extract_stable_horiz_fwd(g_state.head_pose.m, g_state.anchor_fwd);
            g_state.anchor_up = {0.0f, 1.0f, 0.0f};
            if (v3_dot(g_state.anchor_fwd, h_fwd) < -0.75f) {
                g_state.anchor_fwd = h_fwd;
            } else {
                Vec3 mix_f = v3_lerp(g_state.anchor_fwd, h_fwd, fminf(1.0f, dt * 4.5f));
                g_state.anchor_fwd = (v3_len(mix_f) > 0.10f) ? v3_norm(mix_f) : h_fwd;
            }
            g_state.anchor_right = v3_norm(v3_cross(g_state.anchor_fwd, g_state.anchor_up));
        }
        Vec3 tri_cur = get_toggle_tri_world_pos();
        bool aiming_tri = false;
        for (int hh = 0; hh < 2; ++hh) {
            const HandData& thd = g_state.hands[hh];
            if (thd.tracked && !thd.in_rest_zone &&
                (thd.ray_hover_toggle || v3_dist(thd.index_tip, tri_cur) < 0.11f)) {
                aiming_tri = true;
            }
        }
        auto update_hud_basis_safe = [&](float rate, float pos_rate) {
            Vec3 nf = v3_lerp(g_state.hud_fwd, gaze_fwd, fminf(1.0f, dt * rate));
            g_state.hud_fwd = (v3_len(nf) > 0.15f) ? v3_norm(nf) : gaze_fwd;
            Vec3 nu = v3_lerp(g_state.hud_up, head_up, fminf(1.0f, dt * rate));
            g_state.hud_up  = (v3_len(nu) > 0.15f) ? v3_norm(nu) : head_up;
            Vec3 nr = v3_cross(g_state.hud_fwd, g_state.hud_up);
            g_state.hud_right = (v3_len(nr) > 0.08f) ? v3_norm(nr) : head_right;
            Vec3 u2 = v3_cross(g_state.hud_right, g_state.hud_fwd);
            g_state.hud_up    = (v3_len(u2) > 0.08f) ? v3_norm(u2) : head_up;
            Vec3 desired_hud  = v3_add(head_p, v3_scale(g_state.hud_fwd, g_feel.ui_top_hud_dist_m));
            g_state.hud_center = v3_lerp(g_state.hud_center, desired_hud, fminf(1.0f, dt * pos_rate));
        };
        if (!aiming_tri && v3_dot(g_state.hud_fwd, gaze_fwd) < (g_state.spatial_ui_expanded ? 0.78f : 0.86f)) {
            update_hud_basis_safe(4.2f, 4.8f);
        }
    }

    g_state.ui_open_blend += ((g_state.spatial_ui_expanded ? 1.0f : 0.0f) - g_state.ui_open_blend) * fminf(1.0f, dt * 10.0f);

    if (!g_state.ray_dragging && !g_state.grab_two_hands) {
        g_state.char_yaw += (g_state.vel_yaw + g_state.gamepad_yaw_rate * 2.4f) * dt;
        g_state.vel_yaw *= powf(0.14f, dt);
        if (fabsf(g_state.gamepad_pitch_rate) > 0.01f) {
            g_state.char_pitch = clampf(g_state.char_pitch + g_state.gamepad_pitch_rate * 1.1f * dt, -0.45f, 0.45f);
        }
    }

    // Decoupled Gamepad Left-Stick Locomotion (moves Pikachu in world space, 100% independent of 6DoF head camera!)
    if (!g_state.battle_active && !g_state.grab_one_hand && !g_state.grab_two_hands) {
        float gmag = hypotf(g_state.gamepad_walk_input.x, g_state.gamepad_walk_input.z);
        if (gmag > 0.08f) {
            Vec3 hf = extract_stable_horiz_fwd(g_state.head_pose.m, gaze_fwd);
            Vec3 hr = {-hf.z, 0.0f, hf.x};
            Vec3 mdir = v3_add(v3_scale(hr, g_state.gamepad_walk_input.x),
                               v3_scale(hf, -g_state.gamepad_walk_input.z));
            float mlen = v3_len(mdir);
            if (mlen > 0.01f) {
                Vec3 udir = v3_scale(mdir, 1.0f / mlen);
                float spd = (gmag > 0.58f ? 0.62f : 0.34f) * fminf(1.0f, gmag);
                if (g_state.spatial_pet_mode && g_state.pet_loco_state != PET_ON_HAND && g_state.pet_loco_state != PET_POKEBALL_DROP) {
                    g_state.pet_loco_state = PET_SURFACE_IDLE;
                    g_state.char_pos.x += udir.x * spd * dt;
                    g_state.char_pos.z += udir.z * spd * dt;
                    int cp = g_state.cur_platform;
                    if (cp >= 0 && cp < MAX_PLATFORMS && g_state.platforms[cp].active) {
                        g_state.platforms[cp].center.x = v3_lerp(g_state.platforms[cp].center, g_state.char_pos, fminf(1.0f, dt * 1.5f)).x;
                        g_state.platforms[cp].center.z = v3_lerp(g_state.platforms[cp].center, g_state.char_pos, fminf(1.0f, dt * 1.5f)).z;
                        g_state.char_pos.y = g_state.platforms[cp].center.y;
                    }
                    float want_yaw = atan2f(udir.x, udir.z);
                    float dyaw = wrap_angle_pi(want_yaw - g_state.char_yaw);
                    g_state.char_yaw = wrap_angle_pi(g_state.char_yaw + dyaw * fminf(1.0f, dt * 10.0f));
                } else if (!g_state.spatial_pet_mode) {
                    g_state.char_pos.x = clampf(g_state.char_pos.x + udir.x * spd * 0.55f * dt, head_p.x - 1.2f, head_p.x + 1.2f);
                    g_state.char_pos.z = clampf(g_state.char_pos.z + udir.z * spd * 0.55f * dt, head_p.z - 2.2f, head_p.z - 0.32f);
                }
                int walk_anim = (gmag > 0.58f) ? 15 : 16;
                if (g_state.current_anim != walk_anim) {
                    play_anim_locked(walk_anim);
                }
                g_state.manual_action_hold_timer = 0.45f;
            }
        }
    }

    // ========================================================================
    // 00. Step Symmetric 5-Pokémon Turn-Based AR Battle & 6-Ultimate Timeline!
    // ========================================================================
    g_state.battle_hovered_card = -1;
    if (g_state.battle_active) {
        step_pokemon_battle_locked(dt, is_mono_phone, head_p, gaze_fwd, head_up);
    }

    // ========================================================================
    // 0. Step Room-Scale Spatial Pet AI (PokéBall Drop, Floor/Furniture Jump, Hand-Perch!)
    // ========================================================================
    if (!g_state.battle_active && g_state.spatial_pet_mode &&
        (g_state.fetch_state < FETCH_BALL_FLYING || g_state.fetch_state == FETCH_PIKA_OFFER) &&
        !g_state.grab_one_hand && !g_state.grab_two_hands) {
        g_state.loco_timer += dt;

        if (g_state.pet_loco_state == PET_POKEBALL_DROP) {
            float t = g_state.loco_timer;
            g_state.pokeball_active = true;
            if (t < 0.72f) {
                // First gravity arc from in front of eyes down onto the floor!
                float u = t / 0.72f;
                Vec3 p = v3_lerp(g_state.ball_drop_start, g_state.ball_drop_target, u);
                p.y += sinf(u * PI_F) * 0.16f + 0.038f;
                g_state.pokeball_pos = p;
                g_state.pokeball_wobble = t * 14.0f;
                g_state.pokeball_open = 0.0f;
            } else if (t < 1.12f) {
                // First floor impact + second smaller bounce!
                if (!g_state.drop_b1_sfx) {
                    g_state.drop_b1_sfx = true;
                    g_state.platforms[0].reveal_glow = 1.0f;
                    g_state.pending_event_type = 7;
                    g_state.pending_event_arg = 1;
                }
                float u = (t - 0.72f) / 0.40f;
                Vec3 p = g_state.ball_drop_target;
                p.y += sinf(u * PI_F) * 0.18f + 0.038f;
                g_state.pokeball_pos = p;
                g_state.pokeball_wobble = sinf(u * PI_F * 2.0f) * 0.45f;
                g_state.pokeball_open = 0.0f;
            } else if (t < g_state.loco_duration) {
                // Second bounce settles -> PokéBall bursts open with golden sparks!
                if (!g_state.drop_open_sfx) {
                    g_state.drop_open_sfx = true;
                    g_state.shockwave_prog = 0.0f;
                    play_anim_locked(1); // Happy Wave Hello!
                    g_state.pending_event_type = 1;
                    g_state.pending_event_arg = 1;
                    for (int k = 0; k < 10; ++k) {
                        float a = next_rand01_locked() * 2.0f * PI_F;
                        spawn_particle_locked(0, v3_add(g_state.ball_drop_target, {0, 0.10f, 0}),
                            {cosf(a) * 0.25f, 0.22f + next_rand01_locked() * 0.22f, sinf(a) * 0.25f}, 0.012f, 0.9f);
                    }
                }
                float u = clampf((t - 1.12f) / 0.36f, 0.0f, 1.0f);
                g_state.pokeball_pos = v3_add(g_state.ball_drop_target, {0.0f, 0.038f, 0.0f});
                g_state.pokeball_open = u;
                g_state.pokeball_wobble = 0.0f;
                g_state.char_pos = g_state.ball_drop_target;
                g_state.char_scale = 0.06f + (g_state.surface_base_scale - 0.06f) * smoothstepf(0.0f, 1.0f, u);
                g_state.char_yaw = atan2f(head_p.x - g_state.char_pos.x, head_p.z - g_state.char_pos.z);
            } else {
                g_state.pokeball_active = false;
                g_state.char_pos = g_state.ball_drop_target;
                g_state.char_scale = g_state.surface_base_scale;
                g_state.pet_loco_state = PET_SURFACE_IDLE;
                g_state.loco_timer = 0.0f;
                g_state.loco_duration = 3.2f;
            }
        } else if (g_state.pet_loco_state == PET_SURFACE_IDLE) {
            if (g_state.platforms[g_state.cur_platform].active) {
                g_state.char_pos.y += (g_state.platforms[g_state.cur_platform].center.y - g_state.char_pos.y) * fminf(1.0f, dt * 8.0f);
            }
            g_state.char_scale += (g_state.surface_base_scale - g_state.char_scale) * fminf(1.0f, dt * 6.0f);

            // Smoothly face toward player horizontally (or turn 180° forward when guiding you to look ahead!)
            if (!g_state.ray_dragging && g_state.aff_blend < 0.08f) {
                bool guiding_ahead = (g_state.habit_layer_weight > 0.35f && g_state.idle_habit == HABIT_GUIDE_LOOK_AHEAD);
                float desired_yaw = guiding_ahead
                                    ? atan2f(gaze_fwd.x, gaze_fwd.z)
                                    : atan2f(head_p.x - g_state.char_pos.x, head_p.z - g_state.char_pos.z);
                float dyaw = wrap_angle_pi(desired_yaw - g_state.char_yaw);
                if (fabsf(dyaw) > 0.08f) {
                    g_state.char_yaw = wrap_angle_pi(g_state.char_yaw + clampf(dyaw * 4.2f, -3.8f, 3.8f) * dt);
                }
            }

            // Never interrupt Pikachu mid-habit (grooming, pointing ahead, napping, micro-expression)!
            bool busy_with_habit = (g_state.habit_layer_weight > 0.25f &&
                                    g_state.idle_habit != HABIT_GENTLE_GAZE_YOU &&
                                    g_state.habit_time < g_state.habit_duration - 0.35f);

            // If user holds food in their fingers OR a steady inviting open palm nearby, Pikachu trots right over!
            bool walked_to_hand = false;
            if (g_state.berry_active && g_state.berry_in_hand_idx >= 0 &&
                g_state.hands[g_state.berry_in_hand_idx].tracked &&
                g_state.pet_head_amount < 0.08f && g_state.aff_blend < 0.15f) {
                const HandData& fh = g_state.hands[g_state.berry_in_hand_idx];
                float dy_f = fh.pinch_pos.y - g_state.char_pos.y;
                float dh_f = hypotf(fh.pinch_pos.x - g_state.char_pos.x, fh.pinch_pos.z - g_state.char_pos.z);
                if (dy_f > -0.10f && dy_f < 0.52f && dh_f > 0.14f && dh_f < 0.95f) {
                    Vec3 dir_from_f = v3_norm({g_state.char_pos.x - fh.pinch_pos.x, 0.0f, g_state.char_pos.z - fh.pinch_pos.z});
                    g_state.walk_target   = {fh.pinch_pos.x + dir_from_f.x * 0.085f, g_state.char_pos.y, fh.pinch_pos.z + dir_from_f.z * 0.085f};
                    g_state.walk_speed    = 0.44f;
                    play_anim_locked(15); // 16 四足欢快小跑 straight toward the yummy food!
                    g_state.pet_loco_state = PET_SURFACE_WALK;
                    g_state.loco_timer     = 0.0f;
                    g_state.loco_duration  = clampf((dh_f - 0.08f) / 0.44f + 0.3f, 0.5f, 2.4f);
                    walked_to_hand = true;
                }
            }
            if (!walked_to_hand && !busy_with_habit && g_state.walk_to_hand_cd <= 0.0f && g_state.manual_action_hold_timer <= 0.0f &&
                !g_state.auto_cycle && g_state.pet_head_amount < 0.08f && g_state.aff_blend < 0.15f) {
                for (int hh = 0; hh < 2; ++hh) {
                    const HandData& wh = g_state.hands[hh];
                    if (!wh.tracked || wh.pinching || wh.pose != GEST_OPEN_PALM || v3_len(wh.palm_vel) > 0.10f) continue;
                    float dy_h = wh.palm_center.y - g_state.char_pos.y;
                    float dh_h = hypotf(wh.palm_center.x - g_state.char_pos.x, wh.palm_center.z - g_state.char_pos.z);
                    if (dy_h > -0.06f && dy_h < 0.34f && dh_h > 0.18f && dh_h < 0.54f) {
                        Vec3 dir_from_h = v3_norm({g_state.char_pos.x - wh.palm_center.x, 0.0f, g_state.char_pos.z - wh.palm_center.z});
                        Vec3 wt = {
                            wh.palm_center.x + dir_from_h.x * 0.105f,
                            g_state.char_pos.y,
                            wh.palm_center.z + dir_from_h.z * 0.105f
                        };
                        g_state.walk_target   = wt;
                        g_state.walk_speed    = 0.36f;
                        play_anim_locked(15); // 16 四足欢快小跑 straight to your hand!
                        g_state.pet_loco_state = PET_SURFACE_WALK;
                        g_state.loco_timer     = 0.0f;
                        g_state.loco_duration  = clampf((dh_h - 0.10f) / 0.36f + 0.3f, 0.6f, 2.4f);
                        g_state.walk_to_hand_cd = 18.0f;
                        if (g_state.ambient_pika_timer < 12.0f) {
                            g_state.pending_event_type = 8;
                            g_state.pending_event_arg  = 100;
                            g_state.ambient_pika_timer = 28.0f;
                        }
                        walked_to_hand = true;
                        break;
                    }
                }
            }

            if (!walked_to_hand && !busy_with_habit && g_state.dog_trick_blend < 0.10f &&
                g_state.manual_action_hold_timer <= 0.0f && !g_state.auto_cycle &&
                g_state.pet_head_amount < 0.08f && g_state.aff_blend < 0.15f && g_state.loco_timer >= g_state.loco_duration) {
                // Decide next leisurely life behavior: occasional Cross-Furniture Jump OR gentle Surface Stroll!
                int jump_cand = -1;
                if (g_state.jump_cooldown <= 0.0f) {
                    int cands[MAX_PLATFORMS];
                    int ncand = 0;
                    for (int i = 0; i < MAX_PLATFORMS; ++i) {
                        if (!g_state.platforms[i].active || i == g_state.cur_platform) continue;
                        float dh = hypotf(g_state.platforms[i].center.x - g_state.char_pos.x,
                                          g_state.platforms[i].center.z - g_state.char_pos.z);
                        float dv = fabsf(g_state.platforms[i].center.y - g_state.char_pos.y);
                        if (dh < 1.95f && dv < 0.98f) {
                            cands[ncand++] = i;
                        }
                    }
                    if (ncand > 0 && next_rand01_locked() < 0.42f) {
                        jump_cand = cands[(int)(next_rand01_locked() * (ncand - 0.01f))];
                    }
                }

                if (jump_cand >= 0) {
                    trigger_jump_to_platform_locked(jump_cand, {}, false);
                    set_banner_locked(19, 2.0f);
                } else if (g_state.platforms[g_state.cur_platform].active) {
                    const EnvPlatform& pl = g_state.platforms[g_state.cur_platform];
                    float rx = (next_rand01_locked() - 0.5f) * 1.25f * fminf(pl.half_x, 0.80f);
                    float rz = (next_rand01_locked() - 0.5f) * 1.25f * fminf(pl.half_z, 0.80f);
                    float cy = cosf(pl.yaw), sy = sinf(pl.yaw);
                    Vec3 wt = {
                        pl.center.x + rx * cy + rz * sy,
                        pl.center.y,
                        pl.center.z - rx * sy + rz * cy
                    };
                    float dist_w = hypotf(wt.x - g_state.char_pos.x, wt.z - g_state.char_pos.z);
                    if (dist_w > 0.16f && next_rand01_locked() < 0.68f) {
                        g_state.walk_target = wt;
                        bool quad_run = (dist_w > 0.28f || next_rand01_locked() < 0.85f);
                        g_state.walk_speed = quad_run ? 0.38f : 0.22f;
                        play_anim_locked(quad_run ? 15 : 16); // 85% 16 四足松鼠式小跑爬行!
                        g_state.pet_loco_state = PET_SURFACE_WALK;
                        g_state.loco_timer = 0.0f;
                        g_state.loco_duration = clampf(dist_w / g_state.walk_speed + 0.5f, 1.0f, 3.8f);
                        // Walk quietly most of the time (~80%) so Pikachu isn't noisy!
                        if (g_state.pending_event_type == 0 && g_state.ambient_pika_timer < 8.0f && next_rand01_locked() < 0.25f) {
                            g_state.pending_event_type = 8;
                            g_state.pending_event_arg  = 100;
                            g_state.ambient_pika_timer = 28.0f + next_rand01_locked() * 12.0f;
                        }
                    } else {
                        play_anim_locked(0);
                        g_state.loco_timer = 0.0f;
                        g_state.loco_duration = 10.0f + next_rand01_locked() * 6.5f;
                    }
                }
            }
        } else if (g_state.pet_loco_state == PET_SURFACE_WALK) {
            if (g_state.manual_action_hold_timer > 0.0f || g_state.auto_cycle) {
                g_state.pet_loco_state = PET_SURFACE_IDLE;
                g_state.loco_timer = 0.0f;
                g_state.loco_duration = 9.0f;
            } else {
                Vec3 to_w = {g_state.walk_target.x - g_state.char_pos.x, 0.0f, g_state.walk_target.z - g_state.char_pos.z};
                float rem = v3_len(to_w);
                if (rem < 0.045f || g_state.loco_timer >= g_state.loco_duration) {
                    play_anim_locked(0); // Settle calmly into idle so habits & rest play without abrupt cuts!
                    g_state.pet_loco_state = PET_SURFACE_IDLE;
                    g_state.loco_timer = 0.0f;
                    g_state.loco_duration = 10.5f + next_rand01_locked() * 6.5f;
                    if (g_state.dog_come_sit_pending) {
                        g_state.dog_come_sit_pending = false;
                        start_dog_trick_locked(DTRICK_SIT_STAY, 5.8f);
                    }
                } else {
                    float target_yaw = atan2f(to_w.x, to_w.z);
                    float dyaw = wrap_angle_pi(target_yaw - g_state.char_yaw);
                    g_state.char_yaw = wrap_angle_pi(g_state.char_yaw + clampf(dyaw * 8.0f, -6.5f, 6.5f) * dt);
                    float step = fminf(rem, g_state.walk_speed * dt);
                    g_state.char_pos.x += (to_w.x / rem) * step;
                    g_state.char_pos.z += (to_w.z / rem) * step;
                    if (g_state.platforms[g_state.cur_platform].active) {
                        g_state.char_pos.y = g_state.platforms[g_state.cur_platform].center.y;
                    }
                }
            }
        } else if (g_state.pet_loco_state == PET_JUMP_PREP) {
            if (g_state.jump_to_hand && g_state.perch_hand_idx >= 0 && g_state.hands[g_state.perch_hand_idx].tracked) {
                g_state.jump_end_pos = v3_add(g_state.hands[g_state.perch_hand_idx].palm_center, {0.0f, 0.010f, 0.0f});
            }
            float tyaw = atan2f(g_state.jump_end_pos.x - g_state.char_pos.x, g_state.jump_end_pos.z - g_state.char_pos.z);
            float dyaw = wrap_angle_pi(tyaw - g_state.char_yaw);
            g_state.char_yaw = wrap_angle_pi(g_state.char_yaw + clampf(dyaw * 12.0f, -9.0f, 9.0f) * dt);
            if (g_state.loco_timer >= 0.25f) {
                g_state.jump_start_pos = g_state.char_pos;
                g_state.pet_loco_state = PET_JUMP_ARC;
                g_state.loco_timer = 0.0f;
                if (g_state.jump_to_hand || next_rand01_locked() < 0.45f) {
                    g_state.pending_event_type = 1;
                    g_state.pending_event_arg = 2; // Crisp single "Pika!" hop voice (no double-voice on land!)
                }
            }
        } else if (g_state.pet_loco_state == PET_JUMP_ARC) {
            // Live homing onto moving palm if jumping onto player's hand!
            if (g_state.jump_to_hand && g_state.perch_hand_idx >= 0 && g_state.hands[g_state.perch_hand_idx].tracked) {
                g_state.jump_end_pos = v3_add(g_state.hands[g_state.perch_hand_idx].palm_center, {0.0f, 0.010f, 0.0f});
            }
            float u = clampf(g_state.loco_timer / fmaxf(0.20f, g_state.loco_duration), 0.0f, 1.0f);
            Vec3 p = v3_lerp(g_state.jump_start_pos, g_state.jump_end_pos, u);
            p.y += 4.0f * g_state.jump_arc_height * u * (1.0f - u);
            g_state.char_pos = p;
            g_state.char_scale = g_state.jump_start_scale +
                                 (g_state.jump_target_scale - g_state.jump_start_scale) * smoothstepf(0.12f, 0.92f, u);

            float tyaw = atan2f(g_state.jump_end_pos.x - g_state.jump_start_pos.x,
                                g_state.jump_end_pos.z - g_state.jump_start_pos.z);
            g_state.char_yaw = wrap_angle_pi(g_state.char_yaw + wrap_angle_pi(tyaw - g_state.char_yaw) * fminf(1.0f, dt * 9.0f));

            if (next_rand01_locked() < dt * 18.0f) {
                spawn_particle_locked(0, g_state.char_pos, {0.0f, -0.04f, 0.0f}, 0.008f, 0.45f);
            }

            if (u >= 1.0f) {
                if (g_state.jump_to_hand && g_state.perch_hand_idx >= 0) {
                    g_state.pet_loco_state     = PET_ON_HAND;
                    g_state.loco_timer         = 0.0f;
                    g_state.char_scale         = g_feel.palm_pikachu_scale;
                    g_state.palm_landing_greet = 2.0f;
                    g_state.palm_local_pos     = {0.0f, 0.0f, 0.0f};
                    g_state.palm_walk_goal     = {0.0f, 0.0f, 0.010f};
                    g_state.palm_walking_now   = false;
                    play_anim_locked(1); // Full 2.0s Happy Wave Hello on landing in your palm, then calm palm life!
                    set_banner_locked(17, 3.2f);
                    g_state.pending_event_type = 2;
                    g_state.pending_event_arg  = 4;
                } else {
                    g_state.cur_platform = g_state.dst_platform;
                    g_state.pet_loco_state = PET_JUMP_LAND;
                    g_state.loco_timer = 0.0f;
                }
            }
        } else if (g_state.pet_loco_state == PET_JUMP_LAND) {
            if (g_state.loco_timer >= 0.34f) {
                play_anim_locked(0);
                g_state.pet_loco_state = PET_SURFACE_IDLE;
                g_state.loco_timer = 0.0f;
                g_state.loco_duration = 11.0f + next_rand01_locked() * 6.5f;
            }
        } else if (g_state.pet_loco_state == PET_ON_HAND) {
            int ph = g_state.perch_hand_idx;
            if (ph >= 0 && ph <= 1 && g_state.hands[ph].tracked) {
                const HandData& hd = g_state.hands[ph];
                g_state.perch_lost_timer = 0.0f;

                Vec3 pnorm_clamped = hd.palm_normal;
                if (pnorm_clamped.y < 0.25f) pnorm_clamped.y = 0.25f;
                g_state.perch_up_smooth = v3_norm(v3_lerp(g_state.perch_up_smooth, v3_norm(pnorm_clamped), fminf(1.0f, dt * 10.0f)));

                // Build 3D Palm Tangent Plane (palm_right across palm, palm_fwd toward fingers!)
                Vec3 raw_fdir = v3_sub(v3_lerp(hd.index_tip, hd.ring_tip, 0.5f), hd.wrist);
                Vec3 palm_fwd = v3_sub(raw_fdir, v3_scale(g_state.perch_up_smooth, v3_dot(raw_fdir, g_state.perch_up_smooth)));
                if (v3_len(palm_fwd) > 0.012f) {
                    palm_fwd = v3_norm(palm_fwd);
                } else {
                    palm_fwd = v3_norm({gaze_fwd.x, 0.0f, gaze_fwd.z});
                }
                Vec3 palm_right = v3_norm(v3_cross(g_state.perch_up_smooth, palm_fwd));

                // After initial 1.45s landing hello wave, switch base anim to 0 so Palm Micro-Habits run smoothly!
                if (g_state.palm_landing_greet <= 0.0f && g_state.current_anim == 1 &&
                    g_state.manual_action_hold_timer <= 0.0f && !g_state.auto_cycle) {
                    play_anim_locked(0);
                    advance_next_idle_habit_locked(true, v3_len(hd.palm_vel) < 0.10f);
                }

                // If Pikachu is sleeping on your palm and you briskly jiggle your hand, wake him up cutely!
                if (g_state.habit_layer_weight > 0.45f && g_state.idle_habit == HABIT_DROWSY_YAWN_NAP &&
                    g_state.habit_time > 2.2f && v3_len(hd.palm_vel) > 0.32f && hd.palm_vel.y > -0.45f) {
                    advance_next_idle_habit_locked(true, false);
                    if (g_state.idle_habit == HABIT_DROWSY_YAWN_NAP) g_state.idle_habit = HABIT_LOOK_AROUND_SCAN;
                    if (g_state.pending_event_type == 0) {
                        g_state.pending_event_type = 1;
                        g_state.pending_event_arg  = 12; // Cute startled "Pika?!" wake-up!
                    }
                }

                // Walk / scurry on all fours across your open palm toward palm_walk_goal (or scoot gently toward 2nd upward palm when cuddling)!
                Vec3 want_loc = (g_state.aff_blend > 0.15f || g_state.pet_head_amount > 0.15f)
                                ? Vec3{0.0f, 0.0f, 0.006f}
                                : g_state.palm_walk_goal;
                if (g_state.side_cuddle_blend > 0.05f) {
                    Vec3 to_sc_p = v3_sub(g_state.side_cuddle_target, hd.palm_center);
                    want_loc = {
                        clampf(v3_dot(to_sc_p, palm_right) * 0.26f, -0.026f, 0.026f),
                        0.0f,
                        clampf(v3_dot(to_sc_p, palm_fwd)   * 0.24f, -0.012f, 0.028f)
                    };
                }
                Vec3 dloc = v3_sub(want_loc, g_state.palm_local_pos);
                float dloc_len = hypotf(dloc.x, dloc.z);
                bool scamper_habit = (g_state.idle_habit == HABIT_PALM_STROLL_PEEK ||
                                      g_state.idle_habit == HABIT_QUAD_SCAMPER_SNIFF);
                if (g_state.side_cuddle_blend < 0.10f && g_state.habit_layer_weight > 0.35f && scamper_habit && dloc_len > 0.0045f) {
                    g_state.palm_walking_now = true;
                    float spd_mul = (g_state.idle_habit == HABIT_QUAD_SCAMPER_SNIFF)
                                  ? (0.042f * smoothstepf(-0.10f, 0.30f, sinf(g_state.habit_time * 2.5f)))
                                  : 0.030f;
                    float step_p = fminf(dloc_len, spd_mul * dt);
                    g_state.palm_local_pos.x += (dloc.x / dloc_len) * step_p;
                    g_state.palm_local_pos.z += (dloc.z / dloc_len) * step_p;
                } else {
                    g_state.palm_walking_now = false;
                    if (g_state.idle_habit == HABIT_QUAD_SCAMPER_SNIFF && dloc_len <= 0.005f) {
                        // Pick next squirrel scamper spot on your palm!
                        g_state.palm_walk_goal = {
                            (next_rand01_locked() - 0.5f) * 0.048f,
                            0.0f,
                            (next_rand01_locked() - 0.3f) * 0.038f
                        };
                    }
                    g_state.palm_local_pos = v3_lerp(g_state.palm_local_pos, want_loc, fminf(1.0f, dt * 3.5f));
                }
                g_state.palm_local_pos.x = clampf(g_state.palm_local_pos.x, -0.028f, 0.028f);
                g_state.palm_local_pos.z = clampf(g_state.palm_local_pos.z, -0.018f, 0.036f);

                // Ride 1:1 with user's moving 6DoF palm + local palm-stroll offset!
                Vec3 perch_pt = v3_add(hd.palm_center,
                                v3_add(v3_scale(g_state.perch_up_smooth, 0.008f),
                                v3_add(v3_scale(palm_right, g_state.palm_local_pos.x),
                                       v3_scale(palm_fwd,   g_state.palm_local_pos.z))));
                g_state.char_pos = v3_lerp(g_state.char_pos, perch_pt, fminf(1.0f, dt * 28.0f));
                g_state.char_scale += (g_feel.palm_pikachu_scale - g_state.char_scale) * fminf(1.0f, dt * 10.0f);

                // Smart Palm Orientation: face food/ball, OR 2nd upward cuddle palm, OR interacting finger, OR crawl direction, OR your eyes!
                float target_palm_yaw = atan2f(head_p.x - g_state.char_pos.x, head_p.z - g_state.char_pos.z);
                if (g_state.berry_active && g_state.berry_in_hand_idx >= 0) {
                    Vec3 to_fd = v3_sub(g_state.berry_pos, g_state.char_pos);
                    if (hypotf(to_fd.x, to_fd.z) > 0.020f) target_palm_yaw = atan2f(to_fd.x, to_fd.z);
                } else if (g_state.fetch_state == FETCH_IN_USER_HAND) {
                    Vec3 to_bl = v3_sub(g_state.fetch_ball_pos, g_state.char_pos);
                    if (hypotf(to_bl.x, to_bl.z) > 0.020f) target_palm_yaw = atan2f(to_bl.x, to_bl.z);
                } else if (g_state.side_cuddle_blend > 0.08f) {
                    Vec3 to_sc_c = v3_sub(g_state.side_cuddle_target, g_state.char_pos);
                    if (hypotf(to_sc_c.x, to_sc_c.z) > 0.020f) {
                        target_palm_yaw = atan2f(to_sc_c.x, to_sc_c.z);
                    }
                } else if (g_state.aff_blend > 0.14f) {
                    Vec3 to_aff = v3_sub(g_state.aff_target_world, g_state.char_pos);
                    if (hypotf(to_aff.x, to_aff.z) > 0.025f) {
                        target_palm_yaw = atan2f(to_aff.x, to_aff.z);
                    }
                } else if (g_state.habit_layer_weight > 0.35f && g_state.idle_habit == HABIT_GUIDE_LOOK_AHEAD) {
                    target_palm_yaw = atan2f(gaze_fwd.x, gaze_fwd.z);
                } else if (g_state.habit_layer_weight > 0.35f && scamper_habit) {
                    if (g_state.palm_walking_now && dloc_len > 0.004f) {
                        Vec3 wdir = v3_add(v3_scale(palm_right, dloc.x), v3_scale(palm_fwd, dloc.z));
                        if (hypotf(wdir.x, wdir.z) > 0.002f) target_palm_yaw = atan2f(wdir.x, wdir.z);
                    } else if (g_state.idle_habit == HABIT_PALM_STROLL_PEEK && hypotf(palm_fwd.x, palm_fwd.z) > 0.05f) {
                        target_palm_yaw = atan2f(palm_fwd.x, palm_fwd.z);
                    }
                }
                g_state.char_yaw = wrap_angle_pi(g_state.char_yaw + wrap_angle_pi(target_palm_yaw - g_state.char_yaw) * fminf(1.0f, dt * 6.5f));

                // Stay loyally on your cradling palm even if tilted comfortably!
                // ONLY hop off when you deliberately flip your palm upside-down (palm_normal.y < -0.28) or shake sharply down!
                if (hd.palm_normal.y < -0.28f) {
                    g_state.perch_flip_timer += dt;
                } else {
                    g_state.perch_flip_timer = fmaxf(0.0f, g_state.perch_flip_timer - dt * 2.5f);
                }
                if (g_state.perch_flip_timer > g_feel.palm_flip_jump_off_sec || hd.palm_vel.y < -0.92f) {
                    g_state.perch_switch_cd = 1.8f;
                    int bp = find_best_landing_platform_locked(g_state.char_pos);
                    trigger_jump_to_platform_locked(bp, {}, false);
                    set_banner_locked(19, 2.2f);
                }
            } else {
                g_state.perch_lost_timer += dt;
                if (g_state.perch_lost_timer > 1.15f) {
                    g_state.perch_switch_cd = 1.5f;
                    int bp = find_best_landing_platform_locked(g_state.char_pos);
                    trigger_jump_to_platform_locked(bp, {}, false);
                }
            }
        }
    }

    // ========================================================================
    // 0A. Two-Hand Side-Palm Cuddle ("一手托举 + 另一手手心向上靠近在旁边 -> 一定概率贴近手心撒娇，不稳或拿开即中止，不短时反复触发!")
    // ========================================================================
    bool on_palm_now = (!g_state.battle_active && g_state.spatial_pet_mode && g_state.pet_loco_state == PET_ON_HAND &&
                        g_state.perch_hand_idx >= 0 && g_state.perch_hand_idx <= 1);
    if (g_state.side_cuddle_active) {
        int ph = g_state.perch_hand_idx;
        int oh = g_state.side_cuddle_hand;
        bool valid_keep = false;
        if (on_palm_now && oh == (1 - ph) &&
            g_state.hands[ph].tracked && g_state.hands[oh].tracked &&
            g_state.fetch_state == FETCH_NONE && !g_state.berry_active &&
            g_state.touch_lock_kind == TSESS_NONE) {
            const HandData& phd = g_state.hands[ph];
            const HandData& ohd = g_state.hands[oh];
            float d_horiz = hypotf(ohd.palm_center.x - g_state.char_pos.x,
                                   ohd.palm_center.z - g_state.char_pos.z);
            float dy_side = ohd.palm_center.y - g_state.char_pos.y;
            float oh_spd  = v3_len(ohd.palm_vel);
            float ph_spd  = v3_len(phd.palm_vel);
            // Abort immediately if hand wobbles/shakes, tilts away from palm-up, moves away, or finishes cuddle!
            if (!ohd.pinching && ohd.pose != GEST_FIST &&
                ohd.palm_normal.y > 0.26f &&
                oh_spd < g_feel.side_cuddle_abort_hand_speed && ph_spd < 0.25f &&
                d_horiz > 0.040f && d_horiz < 0.255f &&
                dy_side > -0.075f && dy_side < 0.130f &&
                g_state.side_cuddle_timer < g_state.side_cuddle_max_dur) {
                valid_keep = true;
                g_state.side_cuddle_timer += dt;
                g_state.side_cuddle_target = v3_lerp(g_state.side_cuddle_target, ohd.palm_center, fminf(1.0f, dt * 14.0f));
                if (next_rand01_locked() < dt * 0.75f) {
                    Vec3 hp = v3_add(g_state.zone_head_crown, {(next_rand01_locked() - 0.5f) * 0.04f, 0.03f, 0.0f});
                    spawn_particle_locked(1, hp, {(next_rand01_locked() - 0.5f) * 0.04f, 0.07f, 0.0f}, 0.013f, 1.25f);
                }
            }
        }
        if (!valid_keep) {
            g_state.side_cuddle_active    = false;
            g_state.side_cuddle_hand      = -1;
            g_state.side_palm_steady_hold = 0.0f;
            g_state.side_palm_rolled_once = true;
            g_state.side_cuddle_cooldown  = g_feel.side_cuddle_cooldown_min_sec + next_rand01_locked() * 6.0f;
            g_state.palm_walk_goal        = {0.0f, 0.0f, 0.006f};
        }
    } else if (on_palm_now) {
        int ph = g_state.perch_hand_idx;
        int oh = 1 - ph;
        const HandData& phd = g_state.hands[ph];
        const HandData& ohd = g_state.hands[oh];
        float d_horiz = ohd.tracked ? hypotf(ohd.palm_center.x - g_state.char_pos.x,
                                             ohd.palm_center.z - g_state.char_pos.z) : 999.0f;
        float dy_side = ohd.tracked ? (ohd.palm_center.y - g_state.char_pos.y) : 999.0f;

        // Only allow a fresh probability check once cooldown has fully expired AND the 2nd hand moved away cleanly!
        if (g_state.side_palm_rolled_once && g_state.side_cuddle_cooldown <= 0.0f &&
            (!ohd.tracked || d_horiz > 0.28f || ohd.palm_normal.y < 0.16f)) {
            g_state.side_palm_rolled_once = false;
        }

        bool steady_side_palm_up = phd.tracked && ohd.tracked &&
                                   !ohd.pinching && ohd.pose != GEST_FIST && ohd.pose != GEST_POINTING &&
                                   g_state.fetch_state == FETCH_NONE && !g_state.berry_active &&
                                   g_state.touch_lock_kind == TSESS_NONE &&
                                   g_state.palm_landing_greet <= 0.0f &&
                                   ohd.palm_normal.y > 0.50f &&
                                   v3_len(ohd.palm_vel) < 0.135f &&
                                   v3_len(phd.palm_vel) < 0.175f &&
                                   d_horiz > 0.052f && d_horiz < 0.225f &&
                                   dy_side > -0.055f && dy_side < 0.105f;

        if (steady_side_palm_up && g_state.side_cuddle_cooldown <= 0.0f && !g_state.side_palm_rolled_once) {
            g_state.side_palm_steady_hold += dt;
            if (g_state.side_palm_steady_hold >= g_feel.side_cuddle_steady_hold_sec) {
                g_state.side_palm_steady_hold = 0.0f;
                g_state.side_palm_rolled_once = true; // Judge ONCE per presentation — never loop-judge!
                if (next_rand01_locked() < g_feel.side_cuddle_trigger_prob) {
                    // Pikachu scoots over & nuzzles its cheek sweetly into your 2nd upward palm!
                    g_state.side_cuddle_active   = true;
                    g_state.side_cuddle_hand     = oh;
                    int next_cv = ((int)(next_rand01_locked() * 3.0f)) % 3;
                    if (next_cv == g_state.last_cuddle_variant) next_cv = (next_cv + 1) % 3;
                    g_state.last_cuddle_variant  = next_cv;
                    g_state.side_cuddle_variant  = next_cv;
                    g_state.side_cuddle_timer    = 0.0f;
                    g_state.side_cuddle_max_dur  = 5.6f + next_rand01_locked() * 2.2f;
                    g_state.side_cuddle_target   = ohd.palm_center;
                    g_state.side_cuddle_cooldown = g_feel.side_cuddle_cooldown_min_sec + next_rand01_locked() * 6.0f;
                    set_banner_locked(35, 3.0f);
                    if (g_state.touch_sfx_cooldown <= 0.0f) {
                        g_state.touch_sfx_cooldown = 4.5f + next_rand01_locked() * 2.0f;
                        g_state.ambient_pika_timer = 28.0f;
                        g_state.pending_event_type = 2;
                        g_state.pending_event_arg  = 101;
                    }
                    Vec3 hp = v3_add(g_state.zone_head_crown, {0.0f, 0.032f, 0.0f});
                    spawn_particle_locked(1, hp, {(next_rand01_locked() - 0.5f) * 0.05f, 0.085f, 0.0f}, 0.015f, 1.35f);
                } else {
                    // 42% probability: Pikachu stays calmly on its perch; lock cooldown so it won't re-roll!
                    g_state.side_cuddle_cooldown = 13.0f + next_rand01_locked() * 5.0f;
                }
            }
        } else {
            g_state.side_palm_steady_hold = fmaxf(0.0f, g_state.side_palm_steady_hold - dt * 2.5f);
        }
    } else {
        g_state.side_cuddle_active    = false;
        g_state.side_cuddle_hand      = -1;
        g_state.side_palm_steady_hold = 0.0f;
    }
    float sc_blend_rate = g_state.side_cuddle_active ? 4.8f : 6.5f;
    g_state.side_cuddle_blend += ((g_state.side_cuddle_active ? 1.0f : 0.0f) - g_state.side_cuddle_blend) * fminf(1.0f, dt * sc_blend_rate);

    // Step Active Trained-Dog Obedience & Backflip Trick Timer!
    if (g_state.dog_trick_kind != DTRICK_NONE) {
        if (g_state.battle_active || g_state.fetch_state >= FETCH_BALL_FLYING ||
            g_state.berry_active || g_state.pet_head_amount > 0.25f || g_state.aff_blend > 0.25f) {
            g_state.dog_trick_kind = DTRICK_NONE;
        } else {
            g_state.dog_trick_timer += dt;
            if (g_state.dog_trick_crossfade < 1.0f) {
                g_state.dog_trick_crossfade = fminf(1.0f, g_state.dog_trick_crossfade + dt * 5.2f);
            }
            if (g_state.dog_trick_kind == DTRICK_BACKFLIP && !g_state.dog_trick_land_fx && g_state.dog_trick_timer >= 1.24f) {
                g_state.dog_trick_land_fx = true;
                g_state.spring_lear.vx += 3.6f;
                g_state.spring_rear.vx += 3.6f;
                g_state.spring_tail.vx += 3.2f;
                for (int k = 0; k < 6; ++k) {
                    float a = next_rand01_locked() * 2.0f * PI_F;
                    spawn_particle_locked(3, v3_add(g_state.zone_head_crown, {0, 0.03f, 0}),
                                          {cosf(a) * 0.14f, 0.15f, sinf(a) * 0.14f}, 0.015f, 1.0f);
                }
            }
            if (g_state.dog_trick_timer >= g_state.dog_trick_dur) {
                g_state.dog_trick_kind = DTRICK_NONE;
            }
        }
    }
    float dog_blend_spd = (g_state.dog_trick_kind != DTRICK_NONE) ? 6.2f : 4.6f;
    g_state.dog_trick_blend += (((g_state.dog_trick_kind != DTRICK_NONE) ? 1.0f : 0.0f) - g_state.dog_trick_blend) * fminf(1.0f, dt * dog_blend_spd);

    // ========================================================================
    // 0B. Step Autonomous Living Idle & Palm-Perch Micro-Behavior Director!
    // ========================================================================
    bool calm_for_habits = !g_state.battle_active &&
                           !g_state.auto_cycle &&
                           g_state.fetch_state == FETCH_NONE &&
                           g_state.dog_trick_blend < 0.08f &&
                           g_state.manual_action_hold_timer <= 0.0f &&
                           g_state.pet_head_amount < 0.08f &&
                           g_state.aff_blend < 0.10f &&
                           g_state.side_cuddle_blend < 0.10f &&
                           g_state.cheek_zap_timer <= 0.0f &&
                           g_state.belly_laugh_tmr <= 0.0f &&
                           !g_state.berry_active &&
                           !g_state.grab_one_hand && !g_state.grab_two_hands;
    bool want_habit_layer = calm_for_habits &&
                            ((on_palm_now && g_state.palm_landing_greet <= 0.0f) ||
                             (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_IDLE && g_state.current_anim == 0) ||
                             (!g_state.spatial_pet_mode && g_state.current_anim == 0));

    g_state.habit_layer_weight += ((want_habit_layer ? 1.0f : 0.0f) - g_state.habit_layer_weight) * fminf(1.0f, dt * 4.8f);
    if (!g_state.spatial_pet_mode && g_state.habit_layer_weight > 0.35f && !g_state.ray_dragging && g_state.aff_blend < 0.08f) {
        // In Eye-Level Studio Mode, turn around 180° when guiding player ahead, and smoothly return to 0° after!
        float want_st_yaw = (g_state.idle_habit == HABIT_GUIDE_LOOK_AHEAD) ? PI_F : 0.0f;
        g_state.char_yaw = wrap_angle_pi(g_state.char_yaw + wrap_angle_pi(want_st_yaw - g_state.char_yaw) * fminf(1.0f, dt * 5.0f));
    }

    if (g_state.habit_layer_weight > 0.05f) {
        g_state.habit_time      += dt;
        g_state.prev_habit_time += dt;
        if (g_state.habit_crossfade < 1.0f) {
            g_state.habit_crossfade = fminf(1.0f, g_state.habit_crossfade + dt * g_feel.habit_crossfade_speed);
        }

        // Physical spring ear-boing when Pikachu finishes pulling & brushing its long ear!
        if (g_state.idle_habit == HABIT_GROOM_FACE_EARS && g_state.habit_time >= 4.15f && !g_state.habit_ear_boinged) {
            g_state.habit_ear_boinged = true;
            if (g_state.habit_subvariant & 1) g_state.spring_lear.vz -= 4.4f;
            else                              g_state.spring_rear.vz += 4.4f;
        }

        // Floating Zzz bubbles + soft sleepy murmur while curled up napping!
        if (g_state.idle_habit == HABIT_DROWSY_YAWN_NAP && g_state.habit_time >= 4.4f) {
            if (!g_state.habit_sleep_voiced && g_state.pending_event_type == 0) {
                g_state.habit_sleep_voiced = true;
                g_state.pending_event_type = 1;
                g_state.pending_event_arg  = 11; // Soft sleepy "Pika... Pika..." (v10_sleepy_nap.wav)
            }
            g_state.habit_fx_timer -= dt;
            if (g_state.habit_fx_timer <= 0.0f) {
                g_state.habit_fx_timer = 1.15f;
                Vec3 zp = v3_add(g_state.zone_head_crown, {0.015f, 0.02f, 0.0f});
                spawn_particle_locked(2, zp, {0.015f, 0.055f, 0.0f}, 0.013f, 1.5f);
            }
        } else if (g_state.idle_habit == HABIT_GUIDE_LOOK_AHEAD) {
            // Subtle directional golden sparkles ahead of Pikachu's pointing paw!
            g_state.habit_fx_timer -= dt;
            if (g_state.habit_fx_timer <= 0.0f) {
                g_state.habit_fx_timer = 0.75f;
                Vec3 fwd_w = get_char_front_world();
                Vec3 sp = v3_add(g_state.zone_head_crown, v3_scale(fwd_w, 0.14f * (g_state.char_scale / 0.54f)));
                spawn_particle_locked(0, sp, v3_add(v3_scale(fwd_w, 0.10f), {0.0f, 0.04f, 0.0f}), 0.010f, 0.8f);
            }
        }

        if (want_habit_layer && g_state.habit_time >= g_state.habit_duration) {
            bool palm_steady = true;
            if (on_palm_now && g_state.perch_hand_idx >= 0 && g_state.hands[g_state.perch_hand_idx].tracked) {
                palm_steady = (v3_len(g_state.hands[g_state.perch_hand_idx].palm_vel) < 0.11f);
            }
            advance_next_idle_habit_locked(on_palm_now, palm_steady);
        }
    }

    // ========================================================================
    // 0C. Step 3D Throw-and-Fetch Ball State Machine ("丢球让他捡回来!")
    // ========================================================================
    auto yaw_for_world_dir = [&](Vec3 dir_w) -> float {
        if (g_state.spatial_pet_mode) {
            return atan2f(dir_w.x, dir_w.z);
        }
        float lx = v3_dot(dir_w, g_state.anchor_right);
        float lz = v3_dot(dir_w, v3_scale(g_state.anchor_fwd, -1.0f));
        return atan2f(lx, lz);
    };

    if (g_state.fetch_state != FETCH_NONE) {
        g_state.fetch_timer += dt;
        const float ball_r = 0.035f;

        if (g_state.fetch_state == FETCH_IN_USER_HAND) {
            int fh = g_state.fetch_hand_idx;
            if (fh >= 0 && fh <= 1 && g_state.hands[fh].tracked) {
                const HandData& fhd = g_state.hands[fh];
                g_state.fetch_ball_pos = v3_add(fhd.palm_center, v3_scale(fhd.palm_normal, 0.030f));
                if (v3_len(fhd.palm_vel) >= v3_len(g_state.fetch_throw_vel) * 0.82f) {
                    g_state.fetch_throw_vel = fhd.palm_vel;
                } else {
                    g_state.fetch_throw_vel = v3_scale(g_state.fetch_throw_vel, powf(0.18f, dt));
                }
                g_state.fetch_ball_spin += v3_len(fhd.palm_vel) * 10.0f * dt;

                // Throw when user opens their fist (✊ -> 🖐) OR swings their hand forward briskly!
                bool fist_released_throw = (fhd.fist_recent_timer > 0.02f && fhd.pose != GEST_FIST &&
                                            !fhd.pinching && g_state.fetch_timer > 0.20f);
                bool swing_toss_throw    = (g_state.fetch_timer > 0.22f && v3_len(fhd.palm_vel) > 0.52f &&
                                            v3_dot(fhd.palm_vel, gaze_fwd) > 0.18f);
                if (fist_released_throw || swing_toss_throw) {
                    Vec3 use_v = (v3_len(g_state.fetch_throw_vel) > v3_len(fhd.palm_vel))
                               ? g_state.fetch_throw_vel : fhd.palm_vel;
                    launch_fetch_ball_throw_locked(g_state.fetch_ball_pos, use_v, head_p, gaze_fwd);
                }
            } else if (g_state.fetch_timer > 0.85f) {
                g_state.fetch_state = FETCH_NONE;
            }
        } else if (g_state.fetch_state == FETCH_BALL_FLYING) {
            // 3D Ball Gravity + Floor Bounce + Rolling Spin
            g_state.fetch_ball_vel.y -= 4.6f * dt;
            g_state.fetch_ball_pos = v3_add(g_state.fetch_ball_pos, v3_scale(g_state.fetch_ball_vel, dt));

            Vec3 from_h = {g_state.fetch_ball_pos.x - head_p.x, 0.0f, g_state.fetch_ball_pos.z - head_p.z};
            float dh_b  = v3_len(from_h);
            if (dh_b > 2.45f) {
                Vec3 n = v3_scale(from_h, 1.0f / dh_b);
                g_state.fetch_ball_pos.x = head_p.x + n.x * 2.45f;
                g_state.fetch_ball_pos.z = head_p.z + n.z * 2.45f;
                g_state.fetch_ball_vel.x *= -0.35f;
                g_state.fetch_ball_vel.z *= -0.35f;
            }

            float floor_hit_y = g_state.fetch_ground_y + ball_r;
            if (g_state.fetch_ball_pos.y <= floor_hit_y) {
                g_state.fetch_ball_pos.y = floor_hit_y;
                if (g_state.fetch_ball_vel.y < -0.45f) {
                    g_state.fetch_ball_vel.y = -g_state.fetch_ball_vel.y * 0.54f;
                    g_state.fetch_ball_vel.x *= 0.78f;
                    g_state.fetch_ball_vel.z *= 0.78f;
                    spawn_particle_locked(0, g_state.fetch_ball_pos, {0.0f, 0.11f, 0.0f}, 0.011f, 0.55f);
                    if (g_state.pending_event_type == 0) {
                        g_state.pending_event_type = 7;
                        g_state.pending_event_arg  = 1;
                    }
                } else {
                    g_state.fetch_ball_vel.y = 0.0f;
                    float roll_damp = powf(0.22f, dt);
                    g_state.fetch_ball_vel.x *= roll_damp;
                    g_state.fetch_ball_vel.z *= roll_damp;
                }
            }
            g_state.fetch_ball_spin += hypotf(g_state.fetch_ball_vel.x, g_state.fetch_ball_vel.z) * 24.0f * dt;

            // Pikachu Sprints After the Ball in 16 四足欢快小跑!
            if (g_state.current_anim != 15) play_anim_locked(15);
            g_state.char_pos.y += (g_state.fetch_ground_y - g_state.char_pos.y) * fminf(1.0f, dt * 12.0f);
            Vec3 to_b = {g_state.fetch_ball_pos.x - g_state.char_pos.x, 0.0f, g_state.fetch_ball_pos.z - g_state.char_pos.z};
            float rem_b = v3_len(to_b);
            if (rem_b > 0.025f) {
                float tyaw = yaw_for_world_dir(to_b);
                g_state.char_yaw = wrap_angle_pi(g_state.char_yaw + clampf(wrap_angle_pi(tyaw - g_state.char_yaw) * 10.0f, -8.5f, 8.5f) * dt);
                if (g_state.fetch_timer > 0.12f) {
                    float chase_spd = g_state.spatial_pet_mode ? 0.94f : 0.72f;
                    float step_b = fminf(rem_b, chase_spd * dt);
                    g_state.char_pos.x += (to_b.x / rem_b) * step_b;
                    g_state.char_pos.z += (to_b.z / rem_b) * step_b;
                }
            }

            if ((rem_b < 0.115f && g_state.fetch_ball_pos.y < floor_hit_y + 0.14f && g_state.fetch_timer > 0.36f) ||
                g_state.fetch_timer > 4.2f) {
                g_state.fetch_state = FETCH_PIKA_SCOOP;
                g_state.fetch_timer = 0.0f;
                play_anim_locked(0);
            }
        } else if (g_state.fetch_state == FETCH_PIKA_SCOOP) {
            float u = clampf(g_state.fetch_timer / 0.52f, 0.0f, 1.0f);
            Vec3 ground_b = {g_state.char_pos.x, g_state.fetch_ground_y + ball_r, g_state.char_pos.z};
            Vec3 carry_b  = v3_add(g_state.paws_midpoint, v3_scale(get_char_front_world(), 0.024f * (g_state.char_scale / 0.54f)));
            g_state.fetch_ball_pos = v3_lerp(ground_b, carry_b, smoothstepf(0.0f, 1.0f, u));
            if (g_state.fetch_timer >= 0.52f) {
                g_state.fetch_state = FETCH_PIKA_RETURN;
                g_state.fetch_timer = 0.0f;
                play_anim_locked(16); // 17 双足小跑抱着球欢快跑回来!
            }
        } else if (g_state.fetch_state == FETCH_PIKA_RETURN) {
            Vec3 ret_goal = g_state.fetch_home_pos;
            if (g_state.spatial_pet_mode) {
                Vec3 h_fwd = {gaze_fwd.x, 0.0f, gaze_fwd.z};
                float hl = v3_len(h_fwd);
                h_fwd = (hl > 0.05f) ? v3_scale(h_fwd, 1.0f / hl) : Vec3{0.0f, 0.0f, -1.0f};
                ret_goal = {head_p.x + h_fwd.x * 0.76f, g_state.fetch_ground_y, head_p.z + h_fwd.z * 0.76f};
                for (int hh = 0; hh < 2; ++hh) {
                    const HandData& rhd = g_state.hands[hh];
                    if (rhd.tracked && !rhd.in_rest_zone && rhd.palm_center.y < head_p.y - 0.14f) {
                        ret_goal = {rhd.palm_center.x - h_fwd.x * 0.10f, g_state.fetch_ground_y, rhd.palm_center.z - h_fwd.z * 0.10f};
                        break;
                    }
                }
            }
            if (g_state.current_anim != 16) play_anim_locked(16);
            Vec3 to_ret = {ret_goal.x - g_state.char_pos.x, 0.0f, ret_goal.z - g_state.char_pos.z};
            float rem_r = v3_len(to_ret);
            if (rem_r > 0.025f) {
                float tyaw = yaw_for_world_dir(to_ret);
                g_state.char_yaw = wrap_angle_pi(g_state.char_yaw + clampf(wrap_angle_pi(tyaw - g_state.char_yaw) * 9.5f, -8.0f, 8.0f) * dt);
                float ret_spd = g_state.spatial_pet_mode ? 0.76f : 0.60f;
                float step_r = fminf(rem_r, ret_spd * dt);
                g_state.char_pos.x += (to_ret.x / rem_r) * step_r;
                g_state.char_pos.z += (to_ret.z / rem_r) * step_r;
            }
            g_state.fetch_ball_pos = v3_add(g_state.paws_midpoint, v3_scale(get_char_front_world(), 0.026f * (g_state.char_scale / 0.54f)));
            g_state.fetch_ball_spin += 5.0f * dt;

            if (rem_r < 0.115f || g_state.fetch_timer > 4.6f) {
                g_state.fetch_state = FETCH_PIKA_OFFER;
                g_state.fetch_timer = 0.0f;
                play_anim_locked(0);
                // If Pikachu leaped off your cradling palm to fetch, jump right back onto your waiting palm with the ball!
                int rh = g_state.fetch_return_hand;
                if (g_state.spatial_pet_mode && rh >= 0 && rh <= 1 &&
                    g_state.hands[rh].tracked && g_state.hands[rh].palm_normal.y > 0.20f) {
                    trigger_jump_to_hand_locked(rh);
                }
                set_banner_locked(33, 3.8f);
                g_state.pending_event_type = 2;
                g_state.pending_event_arg  = 101; // Happy "Pika-Pika!" offering the ball back to you!
                g_state.ambient_pika_timer = 28.0f;
                for (int k = 0; k < 4; ++k) {
                    spawn_particle_locked(1, v3_add(g_state.zone_head_crown, {0, 0.03f, 0}),
                        {(next_rand01_locked()-0.5f)*0.10f, 0.10f, (next_rand01_locked()-0.5f)*0.10f}, 0.014f, 1.2f);
                }
            }
        } else if (g_state.fetch_state == FETCH_PIKA_OFFER) {
            bool on_or_jumping_hand = g_state.spatial_pet_mode &&
                                      (g_state.pet_loco_state == PET_ON_HAND ||
                                       ((g_state.pet_loco_state == PET_JUMP_PREP || g_state.pet_loco_state == PET_JUMP_ARC) && g_state.jump_to_hand));
            if (!on_or_jumping_hand) {
                float want_offer_yaw = g_state.spatial_pet_mode
                                     ? atan2f(head_p.x - g_state.char_pos.x, head_p.z - g_state.char_pos.z)
                                     : 0.0f;
                g_state.char_yaw = wrap_angle_pi(g_state.char_yaw + wrap_angle_pi(want_offer_yaw - g_state.char_yaw) * fminf(1.0f, dt * 7.0f));
            }
            float b_sc = fmaxf(0.50f, g_state.char_scale / 0.54f);
            g_state.fetch_ball_pos = v3_add(g_state.paws_midpoint,
                                     v3_add(v3_scale(get_char_front_world(), 0.030f * b_sc),
                                            {0.0f, 0.016f * b_sc, 0.0f}));

            // Show off the fetched ball happily for ~3.0s, then set it away cleanly (bare hands never auto-grab props!)
            if (g_state.fetch_state == FETCH_PIKA_OFFER && g_state.fetch_timer > 3.0f) {
                g_state.fetch_state      = FETCH_NONE;
                g_state.fetch_handoff_cd = 1.0f;
                spawn_particle_locked(0, g_state.fetch_ball_pos, {0.0f, 0.08f, 0.0f}, 0.012f, 0.75f);
            }
        }
    }

    // Bottom 1/4 Vertical FOV Hand Rest Deadzone (Anti-Mistrigger, bypassed for open-palm summons & perch hand!)
    float top_tan = fabsf(g_state.eye_fov[0].top_tan);
    float bot_tan = -fabsf(g_state.eye_fov[0].bottom_tan);
    if (top_tan - bot_tan < 0.10f) { top_tan = 0.245f; bot_tan = -0.245f; }

    Vec3 gaze_ik_target = head_p;
    if (g_state.battle_active) {
        gaze_ik_target = (g_state.battle_phase == BPHASE_VICTORY) ? head_p : g_state.enemy_head_world;
    } else if (g_state.berry_active && g_state.berry_in_hand_idx >= 0) {
        gaze_ik_target = g_state.berry_pos;
    } else if (g_state.fetch_state == FETCH_IN_USER_HAND || g_state.fetch_state == FETCH_BALL_FLYING) {
        gaze_ik_target = g_state.fetch_ball_pos;
    } else if (g_state.side_cuddle_active) {
        gaze_ik_target = g_state.side_cuddle_target;
    }
    float closest_hand_dist = 999.0f;
    bool petting_this_frame = false;
    bool was_affectionate = (g_state.pet_head_amount > 0.35f) || (g_state.aff_blend > 0.45f);
    int  frame_aff_mode = AFF_NONE;
    Vec3 frame_aff_target = g_state.aff_target_world;

    // Pose-Invariant Rest-Space Anatomical Anchors (100% immune to bone tilt/lean oscillation!)
    float m_rest_cw[16];
    build_char_world_matrix(m_rest_cw, 1.0f);
    Vec3 s_right = v3_norm({m_rest_cw[0], m_rest_cw[1], m_rest_cw[2]});
    Vec3 s_up    = v3_norm({m_rest_cw[4], m_rest_cw[5], m_rest_cw[6]});
    Vec3 s_fwd   = v3_norm({m_rest_cw[8], m_rest_cw[9], m_rest_cw[10]});
    float sc_m   = g_state.char_scale;
    float sc_r   = fmaxf(0.52f, sc_m / 0.54f);
    Vec3 stable_crown  = v3_add(g_state.char_pos, v3_add(v3_scale(s_up, 0.43f * sc_m), v3_scale(s_fwd, 0.02f * sc_m)));
    Vec3 stable_head   = v3_add(g_state.char_pos, v3_add(v3_scale(s_up, 0.31f * sc_m), v3_scale(s_fwd, 0.04f * sc_m)));
    Vec3 stable_chin   = v3_add(g_state.char_pos, v3_add(v3_scale(s_up, 0.23f * sc_m), v3_scale(s_fwd, 0.07f * sc_m)));
    Vec3 stable_chest  = v3_add(g_state.char_pos, v3_add(v3_scale(s_up, 0.20f * sc_m), v3_scale(s_fwd, 0.06f * sc_m)));
    Vec3 stable_belly  = v3_add(g_state.char_pos, v3_add(v3_scale(s_up, 0.13f * sc_m), v3_scale(s_fwd, 0.05f * sc_m)));
    Vec3 stable_lcheek = v3_add(stable_head, v3_add(v3_scale(s_right, -0.085f * sc_m), v3_scale(s_fwd, 0.04f * sc_m)));
    Vec3 stable_rcheek = v3_add(stable_head, v3_add(v3_scale(s_right,  0.085f * sc_m), v3_scale(s_fwd, 0.04f * sc_m)));

    Vec3 c_up_world = s_up;
    Vec3 char_center = v3_add(g_state.char_pos, v3_scale(c_up_world, 0.26f * g_state.char_scale));
    float char_hit_rad = fmaxf(0.08f, 0.22f * g_state.char_scale);

    // ========================================================================
    // Anti-Twitch Committed Touch Session Keep-Alive (Hysteresis + Live 6DoF IK!)
    // ========================================================================
    if (g_state.touch_lock_kind != TSESS_NONE) {
        if (g_state.fetch_state >= FETCH_BALL_FLYING ||
            (g_state.berry_active && g_state.berry_in_hand_idx >= 0) ||
            g_state.grab_one_hand || g_state.grab_two_hands) {
            g_state.touch_lock_kind = TSESS_NONE;
            g_state.touch_lock_hand = -1;
        } else {
            int lh = g_state.touch_lock_hand;
            bool keep_session = false;
            if (lh >= 0 && lh <= 1 && g_state.hands[lh].tracked && !g_state.hands[lh].pinching) {
                const HandData& lhd = g_state.hands[lh];
                Vec3 l_touch = v3_lerp(lhd.index_tip, lhd.middle_tip, 0.4f);
                float d_cr = fminf(v3_dist(l_touch, stable_crown), v3_dist(lhd.palm_center, stable_crown));
                float d_ck = fminf(v3_dist(lhd.palm_center, stable_lcheek), v3_dist(lhd.palm_center, stable_rcheek));
                float d_fp = fminf(v3_dist(lhd.index_tip, stable_head), v3_dist(lhd.index_tip, stable_chest));

                // Smooth intentional upgrade if user clearly lifts palm all the way onto top of Pikachu's head
                if (g_state.touch_lock_kind != TSESS_PET_HEAD && g_state.touch_lock_timer < 1.4f &&
                    d_cr < 0.068f * sc_r && lhd.palm_center.y > stable_head.y + 0.045f * sc_r) {
                    g_state.touch_lock_kind  = TSESS_PET_HEAD;
                    g_state.touch_lock_timer = 2.5f;
                    g_state.head_pet_variant = ((int)(next_rand01_locked() * 3.0f)) % 3;
                    g_state.head_variant_tmr = 0.0f;
                    set_banner_locked(1, 2.2f);
                }

                switch (g_state.touch_lock_kind) {
                    case TSESS_PET_HEAD:
                        if (d_cr < 0.148f * sc_r && fmaxf(l_touch.y, lhd.palm_center.y) > stable_belly.y) {
                            keep_session = true;
                            petting_this_frame = true;
                            g_state.manual_action_hold_timer = fmaxf(g_state.manual_action_hold_timer, 2.2f);
                            g_state.pet_hand_offset = v3_sub(l_touch, stable_crown);
                            g_state.touch_glow_pos  = l_touch;
                            g_state.touch_glow_str  = 0.92f;
                        }
                        break;
                    case TSESS_PALM_CHEEK:
                        if (d_ck < 0.215f * sc_r && lhd.pose != GEST_FIST) {
                            keep_session     = true;
                            frame_aff_mode   = AFF_CHEEK_PALM_NUZZLE;
                            frame_aff_target = lhd.palm_center;
                            gaze_ik_target   = lhd.palm_center;
                            g_state.touch_glow_pos = (v3_dist(lhd.palm_center, stable_lcheek) < v3_dist(lhd.palm_center, stable_rcheek))
                                                   ? g_state.zone_lcheek : g_state.zone_rcheek;
                            g_state.touch_glow_str = 0.85f;
                        }
                        break;
                    case TSESS_FINGER_PLAY:
                        if (d_fp < 0.285f * sc_r && lhd.pose != GEST_FIST) {
                            keep_session     = true;
                            frame_aff_mode   = (g_state.aff_active_mode >= AFF_FINGER_SNIFF_BOOP &&
                                                g_state.aff_active_mode <= AFF_FINGER_PAW_TAP)
                                             ? g_state.aff_active_mode : AFF_FINGER_PAW_TAP;
                            frame_aff_target = lhd.index_tip;
                            gaze_ik_target   = lhd.index_tip;
                        }
                        break;
                    case TSESS_CHIN_TICKLE:
                        if (v3_dist(l_touch, stable_chin) < 0.128f * sc_r) {
                            keep_session     = true;
                            frame_aff_mode   = AFF_CHIN_SCRATCH;
                            frame_aff_target = l_touch;
                            gaze_ik_target   = l_touch;
                            g_state.touch_glow_pos = stable_chin;
                            g_state.touch_glow_str = 0.85f;
                        }
                        break;
                    case TSESS_BELLY_LAUGH:
                        if (v3_dist(lhd.index_tip, stable_belly) < 0.118f * sc_r) {
                            keep_session = true;
                            g_state.belly_laugh_tmr = 0.48f;
                            g_state.manual_action_hold_timer = fmaxf(g_state.manual_action_hold_timer, 2.2f);
                            gaze_ik_target = lhd.index_tip;
                            g_state.touch_glow_pos = stable_belly;
                            g_state.touch_glow_str = 0.90f;
                        }
                        break;
                    case TSESS_HIGH_FIVE:
                        if (v3_dist(lhd.palm_center, stable_head) < 0.290f * sc_r && lhd.pose == GEST_OPEN_PALM) {
                            keep_session     = true;
                            frame_aff_mode   = AFF_HIGH_FIVE;
                            frame_aff_target = lhd.palm_center;
                            gaze_ik_target   = lhd.palm_center;
                        }
                        break;
                    case TSESS_SUMO_PUSH:
                        if (v3_dist(lhd.index_tip, stable_chest) < 0.220f * sc_r && lhd.pose != GEST_FIST) {
                            keep_session     = true;
                            frame_aff_mode   = AFF_FINGER_SUMO_PUSH;
                            frame_aff_target = lhd.index_tip;
                            gaze_ik_target   = lhd.index_tip;
                        }
                        break;
                    case TSESS_SHAKE_PAW:
                        if (v3_dist(lhd.palm_center, stable_chest) < 0.255f * sc_r &&
                            lhd.palm_normal.y > 0.24f && lhd.pose != GEST_FIST) {
                            keep_session     = true;
                            frame_aff_mode   = AFF_DOG_SHAKE_PAW;
                            frame_aff_target = lhd.palm_center;
                            gaze_ik_target   = head_p;
                            g_state.touch_glow_pos = lhd.palm_center;
                            g_state.touch_glow_str = 0.78f;
                        }
                        break;
                    default:
                        break;
                }
            }

            if (keep_session) {
                g_state.touch_contact_grace = g_feel.touch_contact_grace_sec;
            } else {
                g_state.touch_contact_grace -= dt;
                if (g_state.touch_contact_grace > 0.0f) {
                    // Hold steady across momentary 1-5 frame hand-tracker flickers so Pikachu NEVER twitches!
                    if (g_state.touch_lock_kind == TSESS_PET_HEAD) {
                        petting_this_frame = true;
                    } else if (g_state.touch_lock_kind == TSESS_BELLY_LAUGH) {
                        g_state.belly_laugh_tmr = fmaxf(g_state.belly_laugh_tmr, 0.22f);
                    } else if (g_state.aff_active_mode != AFF_NONE) {
                        frame_aff_mode   = g_state.aff_active_mode;
                        frame_aff_target = g_state.aff_target_world;
                    }
                } else {
                    g_state.touch_lock_kind = TSESS_NONE;
                    g_state.touch_lock_hand = -1;
                    g_state.touch_rearm_cd  = g_feel.touch_rearm_cooldown_sec; // Brief natural settle pause before next distinct touch!
                }
            }
        }
    }

    bool any_hand_perched = g_state.spatial_pet_mode &&
                            (g_state.pet_loco_state == PET_ON_HAND ||
                             ((g_state.pet_loco_state == PET_JUMP_PREP || g_state.pet_loco_state == PET_JUMP_ARC) && g_state.jump_to_hand));

    for (int h = 0; h < 2; ++h) {
        HandData& hd = g_state.hands[h];
        if (!hd.tracked) {
            hd.in_rest_zone = false;
            hd.rest_fade = 0.0f;
            g_state.palm_up_invite_hold[h] = 0.0f;
            g_state.palm_down_scan_hold[h] = 0.0f;
            g_state.sumo_intent_hold[h]    = 0.0f;
            continue;
        }

        bool is_perch_hand = any_hand_perched && (g_state.perch_hand_idx == h);

        // If user clicked [🤲 唤上掌心] while hand wasn't visible yet, jump as soon as hand appears!
        if (g_state.palm_summon_armed && g_state.spatial_pet_mode && !any_hand_perched) {
            trigger_jump_to_hand_locked(h);
            any_hand_perched = true;
            is_perch_hand    = true;
        }

        // Spatial Palm-Up Summon (ONLY when NOT in Battle & NOT already perched/jumping on a hand!) & Palm-Down Surface Scan!
        float d_palm_to_pika = v3_dist(hd.palm_center, char_center);
        if (!g_state.battle_active && !is_perch_hand && g_state.fetch_state == FETCH_NONE &&
            (!g_state.berry_active || g_state.berry_in_hand_idx != h) &&
            hd.pose == GEST_OPEN_PALM && !hd.pinching &&
            !g_state.grab_one_hand && !g_state.grab_two_hands) {
            float p_spd = v3_len(hd.palm_vel);
            if (!any_hand_perched && g_state.perch_switch_cd <= 0.0f &&
                hd.palm_normal.y > 0.56f && p_spd < 0.16f &&
                d_palm_to_pika > fmaxf(0.21f, 0.38f * g_state.char_scale)) {
                g_state.palm_up_invite_hold[h] += dt;
                g_state.palm_down_scan_hold[h] = 0.0f;
                if (g_state.palm_up_invite_hold[h] >= g_feel.palm_summon_hold_sec) {
                    g_state.palm_up_invite_hold[h] = 0.0f;
                    if (!g_state.spatial_pet_mode) {
                        g_state.spatial_pet_mode = true;
                        if (!g_state.platforms[0].active) {
                            g_state.floor_y = head_p.y - g_feel.default_floor_drop_m;
                            g_state.platforms[0].active = true;
                            g_state.platforms[0].kind = PLAT_FLOOR;
                            g_state.platforms[0].center = {head_p.x, g_state.floor_y, head_p.z - g_feel.default_floor_fwd_m};
                            g_state.platforms[0].half_x = 1.25f;
                            g_state.platforms[0].half_z = 1.25f;
                        }
                    }
                    trigger_jump_to_hand_locked(h);
                    any_hand_perched = true;
                    is_perch_hand    = true;
                }
            } else if (!any_hand_perched && g_state.spatial_pet_mode && hd.palm_normal.y < -0.66f && p_spd < 0.12f &&
                       d_palm_to_pika > fmaxf(0.18f, 0.38f * g_state.char_scale) &&
                       hd.palm_center.y < head_p.y - 0.22f) {
                g_state.palm_down_scan_hold[h] += dt;
                g_state.palm_up_invite_hold[h] = 0.0f;
                if (g_state.palm_down_scan_hold[h] >= 0.48f) {
                    g_state.palm_down_scan_hold[h] = -0.80f;
                    Vec3 surf_pt = {hd.palm_center.x, hd.palm_center.y - 0.014f, hd.palm_center.z};
                    float pyaw = atan2f(gaze_fwd.x, gaze_fwd.z);
                    int pidx = register_or_update_platform_locked(0, 2, surf_pt, 0.34f, 0.28f, pyaw, true);
                    set_banner_locked(18, 2.8f);
                    g_state.pending_event_type = 1;
                    g_state.pending_event_arg = 108;
                    if (pidx > 0 && g_state.pet_loco_state != PET_ON_HAND && g_state.pet_loco_state != PET_JUMP_ARC) {
                        trigger_jump_to_platform_locked(pidx, surf_pt, true);
                    }
                }
            } else {
                g_state.palm_up_invite_hold[h] = fmaxf(0.0f, g_state.palm_up_invite_hold[h] - dt * 2.0f);
                if (g_state.palm_down_scan_hold[h] > 0.0f) {
                    g_state.palm_down_scan_hold[h] = fmaxf(0.0f, g_state.palm_down_scan_hold[h] - dt * 2.0f);
                } else if (g_state.palm_down_scan_hold[h] < 0.0f) {
                    g_state.palm_down_scan_hold[h] = fminf(0.0f, g_state.palm_down_scan_hold[h] + dt);
                }
            }
        } else {
            g_state.palm_up_invite_hold[h] = 0.0f;
            if (g_state.palm_down_scan_hold[h] > 0.0f) g_state.palm_down_scan_hold[h] = 0.0f;
            else if (g_state.palm_down_scan_hold[h] < 0.0f) g_state.palm_down_scan_hold[h] = fminf(0.0f, g_state.palm_down_scan_hold[h] + dt);
        }

        bool near_pikachu_body = (d_palm_to_pika < fmaxf(0.24f, 0.48f * g_state.char_scale)) ||
                                 (v3_dist(hd.index_tip, char_center) < fmaxf(0.22f, 0.44f * g_state.char_scale));
        bool active_manip = is_perch_hand || near_pikachu_body ||
                            hd.point_cmd_armed || (hd.point_cmd_hold > 0.25f) ||
                            (g_state.berry_active && g_state.berry_in_hand_idx == h) ||
                            (g_state.fetch_state == FETCH_IN_USER_HAND && g_state.fetch_hand_idx == h) ||
                            (hd.pose == GEST_OPEN_PALM && (g_state.palm_up_invite_hold[h] > 0.05f || g_state.palm_down_scan_hold[h] > 0.05f)) ||
                            g_state.grab_two_hands ||
                            (g_state.grab_one_hand && g_state.grab_hand_idx == h) ||
                            (g_state.ray_dragging && g_state.ray_drag_hand == h);
        Vec3 ctrl_pt = v3_lerp(hd.palm_center, hd.pinch_pos, 0.5f);
        Vec3 rel_h   = v3_sub(ctrl_pt, head_p);
        float hz_fwd = fmaxf(0.12f, v3_dot(rel_h, gaze_fwd));
        float hy_up  = v3_dot(rel_h, head_up);
        float v_norm = ((hy_up / hz_fwd) - bot_tan) / (top_tan - bot_tan);

        float rest_enter = (g_state.spatial_ui_expanded || g_state.battle_active) ? 0.05f : 0.09f;
        float rest_exit  = (g_state.spatial_ui_expanded || g_state.battle_active) ? 0.09f : 0.14f;
        if (active_manip) hd.in_rest_zone = false;
        else if (!hd.in_rest_zone && v_norm < rest_enter) hd.in_rest_zone = true;
        else if (hd.in_rest_zone && v_norm > rest_exit) hd.in_rest_zone = false;

        hd.rest_fade += ((hd.in_rest_zone ? 1.0f : 0.0f) - hd.rest_fade) * fminf(1.0f, dt * 8.0f);
        if (hd.in_rest_zone || is_perch_hand) {
            hd.point_cmd_hold  = 0.0f;
            hd.point_cmd_armed = false;
            hd.circle_pt_count = 0;
            continue;
        }

        // Pikachu follows your approaching fingertip silently with its eyes & head (unless watching food/ball!)
        if (!(g_state.berry_active && g_state.berry_in_hand_idx >= 0) &&
            g_state.fetch_state != FETCH_IN_USER_HAND && g_state.fetch_state != FETCH_BALL_FLYING) {
            float d_face = v3_dist(hd.index_tip, stable_head);
            if (d_face < 0.32f && d_face < closest_hand_dist) {
                closest_hand_dist = d_face;
                gaze_ik_target = hd.index_tip;
            }
        }

        // ====================================================================
        // A. Anti-Twitch Committed Touch Session (Petting + Finger Teasing Priority!)
        // ====================================================================
        bool in_air_drop = g_state.spatial_pet_mode &&
                           (g_state.pet_loco_state == PET_POKEBALL_DROP || g_state.pet_loco_state == PET_JUMP_ARC);
        bool holding_prop_in_this_hand = (g_state.berry_active && g_state.berry_in_hand_idx == h) ||
                                         (g_state.fetch_state == FETCH_IN_USER_HAND && g_state.fetch_hand_idx == h);
        bool is_side_cuddle_hand = (g_state.side_cuddle_active && g_state.side_cuddle_hand == h);
        // Reserve upward open palm beside a perched Pikachu exclusively for the probabilistic Side-Palm Cuddle!
        bool side_palm_up_pose   = any_hand_perched && hd.pose != GEST_POINTING && hd.pose != GEST_FIST &&
                                   hd.palm_normal.y > 0.36f && hd.palm_center.y < stable_crown.y + 0.015f * sc_r;
        if (!g_state.battle_active && !hd.pinching && !in_air_drop && !holding_prop_in_this_hand &&
            !is_side_cuddle_hand && !side_palm_up_pose && g_state.fetch_state < FETCH_BALL_FLYING) {
            Vec3 touch_pt = v3_lerp(hd.index_tip, hd.middle_tip, 0.4f);

            // Smooth dt-scaled physical spring brushes for Long Ears & Lightning Tail (zero 72Hz jitter!)
            if (g_state.touch_lock_kind != TSESS_PALM_CHEEK) {
                if (v3_dist(touch_pt, g_state.zone_lear) < 0.056f * sc_r) {
                    g_state.spring_lear.vx += clampf(hd.index_vel.y * 1.6f, -4.5f, 4.5f) * dt * 18.0f;
                    g_state.spring_lear.vz += clampf(-hd.index_vel.x * 2.0f + 1.2f, -4.5f, 4.5f) * dt * 18.0f;
                    if (g_state.touch_sfx_cooldown <= 0.0f && g_state.touch_lock_kind == TSESS_NONE) {
                        g_state.touch_sfx_cooldown = 3.0f + next_rand01_locked() * 1.2f;
                        g_state.ambient_pika_timer = 26.0f;
                        g_state.pending_event_type = 1;
                        g_state.pending_event_arg  = 103;
                        set_banner_locked(3, 1.6f);
                    }
                }
                if (v3_dist(touch_pt, g_state.zone_rear) < 0.056f * sc_r) {
                    g_state.spring_rear.vx += clampf(hd.index_vel.y * 1.6f, -4.5f, 4.5f) * dt * 18.0f;
                    g_state.spring_rear.vz += clampf(-hd.index_vel.x * 2.0f - 1.2f, -4.5f, 4.5f) * dt * 18.0f;
                    if (g_state.touch_sfx_cooldown <= 0.0f && g_state.touch_lock_kind == TSESS_NONE) {
                        g_state.touch_sfx_cooldown = 3.0f + next_rand01_locked() * 1.2f;
                        g_state.ambient_pika_timer = 26.0f;
                        g_state.pending_event_type = 1;
                        g_state.pending_event_arg  = 103;
                        set_banner_locked(3, 1.6f);
                    }
                }
            }
            if (v3_dist(touch_pt, g_state.zone_tail) < 0.064f * sc_r) {
                g_state.spring_tail.vz += clampf(-hd.index_vel.x * 2.4f + 1.4f, -4.5f, 4.5f) * dt * 18.0f;
                g_state.touch_glow_pos = g_state.zone_tail;
                g_state.touch_glow_str = 0.85f;
                if (g_state.touch_sfx_cooldown <= 0.0f && g_state.touch_lock_kind == TSESS_NONE) {
                    g_state.touch_sfx_cooldown = 3.0f + next_rand01_locked() * 1.2f;
                    g_state.ambient_pika_timer = 26.0f;
                    g_state.pending_event_type = 1;
                    g_state.pending_event_arg  = 104;
                    set_banner_locked(4, 1.6f);
                }
            }

            // Track intentional single-finger press on chest for Strength Contest (>= 0.38s steady hold required!)
            float d_idx_chest = v3_dist(hd.index_tip, stable_chest);
            if (hd.pose == GEST_POINTING && d_idx_chest < 0.072f * sc_r &&
                hd.index_tip.y < stable_chin.y && hd.index_tip.y > stable_belly.y - 0.02f * sc_r) {
                g_state.sumo_intent_hold[h] += dt;
            } else {
                g_state.sumo_intent_hold[h] = fmaxf(0.0f, g_state.sumo_intent_hold[h] - dt * 2.5f);
            }

            // Commit a NEW mutually-exclusive touch session ONLY when no session is currently locked!
            if (g_state.touch_lock_kind == TSESS_NONE && g_state.touch_rearm_cd <= 0.0f) {
                float d_crown      = fminf(v3_dist(touch_pt, stable_crown), v3_dist(hd.palm_center, stable_crown));
                float d_palm_lc    = v3_dist(hd.palm_center, stable_lcheek);
                float d_palm_rc    = v3_dist(hd.palm_center, stable_rcheek);
                float d_palm_cheek = fminf(d_palm_lc, d_palm_rc);
                Vec3  palm_to_head = v3_norm(v3_sub(stable_head, hd.palm_center));
                float d_chin       = v3_dist(touch_pt, stable_chin);
                float d_pm         = v3_dist(hd.palm_center, stable_head);
                float d_idx_head   = v3_dist(hd.index_tip, stable_head);
                float d_idx_play   = fminf(d_idx_head, d_idx_chest);
                bool  finger_ext   = (hd.pose == GEST_POINTING) ||
                                     (d_idx_head + 0.026f < d_pm && hd.pose != GEST_FIST);
                float d_lc_poke    = v3_dist(hd.index_tip, stable_lcheek);
                float d_rc_poke    = v3_dist(hd.index_tip, stable_rcheek);

                // Priority 1: Gentle Head Petting / Stroking ("抚摸")
                if (d_crown < 0.090f * sc_r && fmaxf(touch_pt.y, hd.palm_center.y) > stable_head.y - 0.010f * sc_r) {
                    g_state.touch_lock_kind     = TSESS_PET_HEAD;
                    g_state.touch_lock_hand     = h;
                    g_state.touch_lock_timer    = g_feel.touch_session_lock_sec;
                    g_state.touch_contact_grace = g_feel.touch_contact_grace_sec;
                    int next_pv = ((int)(next_rand01_locked() * 3.0f)) % 3;
                    if (next_pv == g_state.last_pet_variant) next_pv = (next_pv + 1) % 3;
                    g_state.last_pet_variant    = next_pv;
                    g_state.head_pet_variant    = next_pv;
                    g_state.head_variant_tmr    = 0.0f;
                    petting_this_frame          = true;
                    g_state.manual_action_hold_timer = fmaxf(g_state.manual_action_hold_timer, g_feel.touch_session_lock_sec);
                    g_state.pet_hand_offset     = v3_sub(touch_pt, stable_crown);
                    g_state.touch_glow_pos      = touch_pt;
                    g_state.touch_glow_str      = 1.0f;
                    if (g_state.touch_sfx_cooldown <= 0.0f) {
                        g_state.touch_sfx_cooldown = g_feel.touch_voice_cooldown_min_sec + next_rand01_locked() * 2.0f;
                        g_state.ambient_pika_timer = g_feel.ambient_pika_interval_min_sec;
                        g_state.pending_event_type = 2;
                        g_state.pending_event_arg  = 101;
                        set_banner_locked(1, 2.2f);
                        Vec3 hp = v3_add(g_state.zone_head_crown, {0.0f, 0.03f, 0.0f});
                        spawn_particle_locked(1, hp, {(next_rand01_locked()-0.5f)*0.06f, 0.09f, 0.0f}, 0.014f, 1.2f);
                    }
                }
                // Priority 2: Open Palm Cupping Cheek ("脸靠在手心里")
                else if (hd.pose != GEST_POINTING && hd.pose != GEST_FIST &&
                         v3_len(hd.palm_vel) < 0.25f && d_palm_cheek < 0.138f * sc_r &&
                         hd.palm_center.y < stable_crown.y + 0.03f * sc_r &&
                         v3_dot(hd.palm_normal, palm_to_head) > 0.20f) {
                    g_state.touch_lock_kind     = TSESS_PALM_CHEEK;
                    g_state.touch_lock_hand     = h;
                    g_state.touch_lock_timer    = g_feel.touch_session_lock_sec;
                    g_state.touch_contact_grace = g_feel.touch_contact_grace_sec;
                    frame_aff_mode              = AFF_CHEEK_PALM_NUZZLE;
                    frame_aff_target            = hd.palm_center;
                    gaze_ik_target              = hd.palm_center;
                    if (g_state.touch_sfx_cooldown <= 0.0f) {
                        g_state.touch_sfx_cooldown = g_feel.touch_voice_cooldown_min_sec + 0.3f + next_rand01_locked() * 2.2f;
                        g_state.ambient_pika_timer = g_feel.ambient_pika_interval_min_sec;
                        g_state.pending_event_type = 2;
                        g_state.pending_event_arg  = 101;
                        set_banner_locked(20, 2.4f);
                        Vec3 hp = v3_add(g_state.zone_head_crown, {(next_rand01_locked()-0.5f)*0.04f, 0.035f, 0.0f});
                        spawn_particle_locked(1, hp, {(next_rand01_locked()-0.5f)*0.05f, 0.085f, 0.0f}, 0.015f, 1.35f);
                    }
                }
                // Priority 3: Deliberate Steady Single-Finger Chest Press -> Strength Contest!
                else if (g_state.sumo_intent_hold[h] >= g_feel.sumo_intent_hold_sec) {
                    g_state.sumo_intent_hold[h] = 0.0f;
                    g_state.touch_lock_kind     = TSESS_SUMO_PUSH;
                    g_state.touch_lock_hand     = h;
                    g_state.touch_lock_timer    = g_feel.touch_session_lock_sec + 0.3f;
                    g_state.touch_contact_grace = g_feel.touch_contact_grace_sec;
                    frame_aff_mode              = AFF_FINGER_SUMO_PUSH;
                    frame_aff_target            = hd.index_tip;
                    gaze_ik_target              = hd.index_tip;
                    if (g_state.touch_sfx_cooldown <= 0.0f) {
                        g_state.touch_sfx_cooldown = g_feel.touch_voice_cooldown_min_sec + 0.3f + next_rand01_locked() * 2.0f;
                        g_state.ambient_pika_timer = 28.0f;
                        g_state.pending_event_type = 1;
                        g_state.pending_event_arg  = 109;
                        set_banner_locked(28, 2.4f);
                    }
                }
                // Priority 4: Quick Crisp Cheek Electric Poke
                else if ((d_lc_poke < 0.038f * sc_r || d_rc_poke < 0.038f * sc_r) &&
                         (hd.pose == GEST_POINTING && v3_len(hd.index_vel) > 0.22f)) {
                    Vec3 cpos = (d_lc_poke < d_rc_poke) ? g_state.zone_lcheek : g_state.zone_rcheek;
                    g_state.cheek_zap_timer = 0.45f;
                    g_state.touch_rearm_cd  = 0.65f;
                    g_state.manual_action_hold_timer = fmaxf(g_state.manual_action_hold_timer, 2.0f);
                    g_state.touch_glow_pos  = cpos;
                    g_state.touch_glow_str  = 1.0f;
                    if (g_state.touch_sfx_cooldown <= 0.0f) {
                        g_state.touch_sfx_cooldown = 2.4f;
                        g_state.ambient_pika_timer = 28.0f;
                        g_state.pending_event_type = 3;
                        g_state.pending_event_arg  = 102;
                        set_banner_locked(2, 1.8f);
                        spawn_lightning_bolt_locked(cpos, v3_add(hd.index_tip, {0, 0.03f, 0}), 0.025f, 0.22f);
                    }
                }
                // Priority 5: Playful Finger Teasing ("用手指挑逗他" — Paw Batting / Sniff Boop / Paw Hug!)
                else if (finger_ext && v3_len(hd.index_vel) < 0.45f &&
                         d_idx_play > 0.030f * sc_r && d_idx_play < 0.220f * sc_r) {
                    float r = next_rand01_locked();
                    int play_m = (r < 0.52f) ? AFF_FINGER_PAW_TAP :
                                 ((r < 0.78f) ? AFF_FINGER_SNIFF_BOOP : AFF_FINGER_PAW_HUG);
                    g_state.touch_lock_kind     = TSESS_FINGER_PLAY;
                    g_state.touch_lock_hand     = h;
                    g_state.touch_lock_timer    = 2.5f;
                    g_state.touch_contact_grace = 0.34f;
                    frame_aff_mode              = play_m;
                    frame_aff_target            = hd.index_tip;
                    gaze_ik_target              = hd.index_tip;
                    if (g_state.touch_sfx_cooldown <= 0.0f) {
                        g_state.touch_sfx_cooldown = 4.4f + next_rand01_locked() * 2.0f;
                        g_state.ambient_pika_timer = 28.0f;
                        g_state.pending_event_type = 2;
                        g_state.pending_event_arg  = 101;
                        set_banner_locked(21, 2.2f);
                    }
                }
                // Priority 5B: Trained-Dog "Give Paw / Switch Paw" (🐾 握手 / 换手 — Open Palm Up low in front of chest!)
                else if (!any_hand_perched && hd.pose == GEST_OPEN_PALM && hd.palm_normal.y > 0.46f &&
                         v3_len(hd.palm_vel) < 0.20f &&
                         v3_dist(hd.palm_center, stable_chest) < 0.225f * sc_r &&
                         hd.palm_center.y > g_state.char_pos.y - 0.035f &&
                         hd.palm_center.y < stable_head.y - 0.012f * sc_r) {
                    g_state.touch_lock_kind     = TSESS_SHAKE_PAW;
                    g_state.touch_lock_hand     = h;
                    g_state.touch_lock_timer    = g_feel.touch_session_lock_sec + 0.5f;
                    g_state.touch_contact_grace = g_feel.touch_contact_grace_sec;
                    g_state.dog_trick_kind      = DTRICK_NONE;
                    frame_aff_mode              = AFF_DOG_SHAKE_PAW;
                    frame_aff_target            = hd.palm_center;
                    gaze_ik_target              = head_p;
                    g_state.touch_glow_pos      = hd.palm_center;
                    g_state.touch_glow_str      = 0.88f;
                    if (g_state.touch_sfx_cooldown <= 0.0f) {
                        g_state.touch_sfx_cooldown = g_feel.touch_voice_cooldown_min_sec + next_rand01_locked() * 1.8f;
                        g_state.ambient_pika_timer = g_feel.ambient_pika_interval_min_sec;
                        g_state.pending_event_type = 2;
                        g_state.pending_event_arg  = 101;
                        set_banner_locked(51, 2.8f);
                        spawn_particle_locked(1, v3_add(hd.palm_center, {0, 0.025f, 0}),
                                              {(next_rand01_locked() - 0.5f) * 0.05f, 0.08f, 0.0f}, 0.014f, 1.15f);
                    }
                }
                // Priority 6: Vertical Open-Palm High-Five!
                else if (hd.pose == GEST_OPEN_PALM && fabsf(hd.palm_normal.y) < 0.46f &&
                         v3_len(hd.palm_vel) < 0.20f && d_pm > 0.098f * sc_r && d_pm < 0.235f * sc_r &&
                         v3_dot(hd.palm_normal, palm_to_head) > 0.45f) {
                    g_state.touch_lock_kind     = TSESS_HIGH_FIVE;
                    g_state.touch_lock_hand     = h;
                    g_state.touch_lock_timer    = 2.2f;
                    g_state.touch_contact_grace = 0.32f;
                    frame_aff_mode              = AFF_HIGH_FIVE;
                    frame_aff_target            = hd.palm_center;
                    gaze_ik_target              = hd.palm_center;
                    if (g_state.touch_sfx_cooldown <= 0.0f) {
                        g_state.touch_sfx_cooldown = 4.2f + next_rand01_locked() * 1.8f;
                        g_state.ambient_pika_timer = 28.0f;
                        g_state.pending_event_type = 2;
                        g_state.pending_event_arg  = 101;
                        set_banner_locked(22, 2.2f);
                        spawn_particle_locked(0, v3_lerp(stable_head, hd.palm_center, 0.55f),
                                              {(next_rand01_locked()-0.5f)*0.08f, 0.11f, (next_rand01_locked()-0.5f)*0.08f},
                                              0.014f, 0.95f);
                    }
                }
                // Priority 7: Under-Chin Scratch
                else if (d_chin < 0.062f * sc_r && touch_pt.y < stable_head.y &&
                         touch_pt.y > stable_belly.y + 0.02f * sc_r &&
                         hd.palm_normal.y > 0.10f && v3_len(hd.index_vel) < 0.32f) {
                    g_state.touch_lock_kind     = TSESS_CHIN_TICKLE;
                    g_state.touch_lock_hand     = h;
                    g_state.touch_lock_timer    = 2.4f;
                    g_state.touch_contact_grace = 0.34f;
                    frame_aff_mode              = AFF_CHIN_SCRATCH;
                    frame_aff_target            = touch_pt;
                    gaze_ik_target              = touch_pt;
                    if (g_state.touch_sfx_cooldown <= 0.0f) {
                        g_state.touch_sfx_cooldown = 4.4f + next_rand01_locked() * 2.0f;
                        g_state.ambient_pika_timer = 28.0f;
                        g_state.pending_event_type = 2;
                        g_state.pending_event_arg  = 101;
                        set_banner_locked(23, 2.2f);
                    }
                }
                // Priority 8: Low Belly Tickle!
                else if (v3_dist(hd.index_tip, stable_belly) < 0.048f * sc_r &&
                         hd.index_tip.y < stable_chest.y - 0.020f * sc_r) {
                    g_state.touch_lock_kind     = TSESS_BELLY_LAUGH;
                    g_state.touch_lock_hand     = h;
                    g_state.touch_lock_timer    = 2.3f;
                    g_state.touch_contact_grace = 0.34f;
                    g_state.belly_laugh_tmr     = 0.65f;
                    g_state.manual_action_hold_timer = fmaxf(g_state.manual_action_hold_timer, 2.8f);
                    g_state.touch_glow_pos      = stable_belly;
                    g_state.touch_glow_str      = 1.0f;
                    if (g_state.touch_sfx_cooldown <= 0.0f) {
                        g_state.touch_sfx_cooldown = 3.80f;
                        g_state.ambient_pika_timer = 28.0f;
                        g_state.pending_event_type = 1;
                        g_state.pending_event_arg  = 105;
                        set_banner_locked(5, 2.2f);
                    }
                }
            }
        }

        // ====================================================================
        // B. Far-Field Shoulder-Stabilized Raycast & Direct Button Tap
        // ====================================================================
        Vec3 sh_anchor = v3_add(head_p,
                         v3_add(v3_scale(head_right, (h == 0 ? -0.13f : 0.13f)),
                                v3_scale(head_up, -0.18f)));
        Vec3 raw_dir = v3_norm(v3_add(v3_scale(v3_norm(v3_sub(hd.pinch_pos, sh_anchor)), 0.72f),
                                      v3_scale(v3_norm(v3_sub(hd.cjoints[8], hd.wrist)), 0.28f)));
        float ray_sm = (hd.pinch_dist < 0.048f) ? 0.12f : 0.35f;
        hd.ray_origin = hd.pinch_pos;
        hd.ray_dir    = hd.ray_valid ? v3_norm(v3_lerp(hd.ray_dir, raw_dir, ray_sm)) : raw_dir;
        hd.ray_valid  = true;
        hd.ray_hover_toggle = false;
        hd.ray_hover_btn    = -1;
        hd.ray_hover_char   = false;

        float best_t = 999.0f;
        Vec3 tri_p = get_toggle_tri_world_pos();
        float min_poke_dist = v3_dist(hd.index_tip, tri_p);
        bool can_direct_poke = (!hd.pinching && hd.ui_poke_armed &&
                                hd.pose != GEST_FIST && v3_len(hd.index_vel) < 0.92f &&
                                g_state.button_cooldown <= 0.0f);

        float t_tri = intersect_ray_sphere(hd.ray_origin, hd.ray_dir, tri_p, 0.045f);
        if (t_tri > 0.0f && t_tri < best_t) {
            best_t = t_tri;
            hd.ray_hover_toggle = true;
            hd.ray_end = v3_add(hd.ray_origin, v3_scale(hd.ray_dir, t_tri));
        }

        const int kPlayBtns[3] = {5, 12, 7}; // 0: 🍓 喂食物, 1: ⚔️ 宝可梦对战, 2: 🎾 丢球捡回
        if (g_state.spatial_ui_expanded) {
            for (int slot = 0; slot < 3; ++slot) {
                int b = kPlayBtns[slot];
                Vec3 bp = get_play_button_world_pos(slot);
                float db = v3_dist(hd.index_tip, bp);
                if (db < min_poke_dist) min_poke_dist = db;
                float tb = intersect_ray_sphere(hd.ray_origin, hd.ray_dir, bp, 0.048f);
                if (tb > 0.0f && tb < best_t) {
                    best_t = tb;
                    hd.ray_hover_toggle = false;
                    hd.ray_hover_btn = b;
                    hd.ray_end = v3_add(hd.ray_origin, v3_scale(hd.ray_dir, tb));
                }
                // Direct physical finger poke on play button inside the expanded triangle!
                if (can_direct_poke && db < g_feel.ui_direct_poke_radius_m) {
                    g_state.button_cooldown = g_feel.ui_button_cooldown_sec;
                    hd.ui_poke_armed = false;
                    can_direct_poke  = false;
                    trigger_ui_button_locked(b);
                }
            }
        }
        if (can_direct_poke && v3_dist(hd.index_tip, tri_p) < g_feel.ui_direct_poke_radius_m) {
            g_state.button_cooldown = g_feel.ui_button_cooldown_sec;
            hd.ui_poke_armed = false;
            can_direct_poke  = false;
            trigger_ui_button_locked(100);
            g_state.pending_event_type = 7;
            g_state.pending_event_arg = 1;
        }

        // 3D Pokémon Battle Floating Skill Cards & Roster Switcher Pills (Direct Finger Tap OR Ray Pinch Click!)
        int hovered_bcard_local = -1;
        if (g_state.battle_active && !g_state.spatial_ui_expanded) {
            bool on_result = (g_state.battle_phase == BPHASE_VICTORY || g_state.battle_phase == BPHASE_DEFEAT);
            bool player_turn_ready = (g_state.battle_phase == BPHASE_PLAYER_TURN && g_state.battle_voice_fire_delay <= 0.0f);
            int first_c = on_result ? 4 : 0;
            int last_c  = on_result ? 5 : 7;
            for (int cid = first_c; cid <= last_c; ++cid) {
                if (cid == 4 && !on_result) continue;
                if (cid < 4 && !player_turn_ready) continue; // Move cards clickable during Player's Turn (Voice queues anytime!)
                Vec3 cp = get_battle_card_world_pos(cid);
                float dc = v3_dist(hd.index_tip, cp);
                if (dc < min_poke_dist) min_poke_dist = dc;
                float hit_r = (cid < 4) ? 0.052f : 0.042f;
                float tc = intersect_ray_sphere(hd.ray_origin, hd.ray_dir, cp, hit_r);
                if (tc > 0.0f && tc < best_t) {
                    best_t = tc;
                    hd.ray_hover_toggle = false;
                    hd.ray_hover_btn    = -1;
                    hovered_bcard_local = cid;
                    g_state.battle_hovered_card = cid;
                    hd.ray_end = v3_add(hd.ray_origin, v3_scale(hd.ray_dir, tc));
                }
                // Direct bare-finger tap right onto the 3D Battle Move Card / Switcher Pill!
                if (can_direct_poke && dc < g_feel.ui_direct_poke_radius_m) {
                    g_state.button_cooldown = g_feel.ui_button_cooldown_sec;
                    hd.ui_poke_armed = false;
                    can_direct_poke  = false;
                    if (cid < 4)       queue_or_cast_battle_move_locked(cid, false);
                    else if (cid == 4) trigger_ui_button_locked(212);
                    else if (cid == 5) trigger_ui_button_locked(211);
                    else if (cid == 6) trigger_ui_button_locked(214);
                    else if (cid == 7) trigger_ui_button_locked(215);
                }
            }
        }

        // Re-arm direct poke only once fingertip pulls cleanly outside all 3D UI cards!
        if (!hd.ui_poke_armed && min_poke_dist > g_feel.ui_poke_rearm_dist_m) {
            hd.ui_poke_armed = true;
        }

        float t_ch = intersect_ray_sphere(hd.ray_origin, hd.ray_dir, char_center, char_hit_rad);
        if (!g_state.battle_active && t_ch > 0.0f && t_ch < best_t) {
            best_t = t_ch;
            hd.ray_hover_char = true;
            hd.ray_end = v3_add(hd.ray_origin, v3_scale(hd.ray_dir, t_ch));
        }

        if (hd.just_pinched && g_state.button_cooldown <= 0.0f) {
            if (hd.ray_hover_toggle) {
                g_state.button_cooldown = 0.35f;
                trigger_ui_button_locked(100);
                g_state.pending_event_type = 7;
                g_state.pending_event_arg = 1;
            } else if (hd.ray_hover_btn >= 0) {
                g_state.button_cooldown = 0.38f;
                trigger_ui_button_locked(hd.ray_hover_btn);
            } else if (hovered_bcard_local >= 0) {
                g_state.button_cooldown = 0.42f;
                if (hovered_bcard_local < 4)       queue_or_cast_battle_move_locked(hovered_bcard_local, false);
                else if (hovered_bcard_local == 4) trigger_ui_button_locked(212);
                else if (hovered_bcard_local == 5) trigger_ui_button_locked(211);
                else if (hovered_bcard_local == 6) trigger_ui_button_locked(214);
                else if (hovered_bcard_local == 7) trigger_ui_button_locked(215);
            }
        }

        // ====================================================================
        // C. Trained-Dog Obedience Hand Commands & Symbolic Bare-Hand Poses!
        // ====================================================================
        bool touching_near = near_pikachu_body || petting_this_frame ||
                             (frame_aff_mode != AFF_NONE) || (g_state.aff_blend > 0.12f) ||
                             g_state.side_cuddle_active;
        bool holding_prop_h = (g_state.berry_active && g_state.berry_in_hand_idx == h) ||
                              (g_state.fetch_state == FETCH_IN_USER_HAND && g_state.fetch_hand_idx == h);
        bool clear_cmd_space = !g_state.battle_active && !holding_prop_h &&
                               !petting_this_frame && frame_aff_mode == AFF_NONE &&
                               g_state.aff_blend < 0.12f && !g_state.side_cuddle_active &&
                               !g_state.grab_one_hand && !g_state.grab_two_hands &&
                               g_state.fetch_state < FETCH_BALL_FLYING &&
                               (v3_dist(hd.index_tip, char_center) > fmaxf(0.15f, 0.34f * g_state.char_scale));

        // C1. Signature Command: Hold Single Finger 2.0s -> Draw a Circle -> Command 360° Backflip!
        if (clear_cmd_space) {
            if (!hd.point_cmd_armed) {
                if (hd.is_cmd_pointing && !hd.ray_hover_toggle && hd.ray_hover_btn < 0) {
                    if (v3_len(hd.index_vel) < 0.38f) {
                        hd.point_cmd_hold += dt;
                    } else {
                        hd.point_cmd_hold = fmaxf(0.0f, hd.point_cmd_hold - dt * 0.85f);
                    }
                    if (hd.point_cmd_hold >= 0.32f) {
                        gaze_ik_target = hd.index_tip;
                        if (!any_hand_perched && g_state.dog_trick_kind == DTRICK_NONE) {
                            if (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_WALK) {
                                g_state.pet_loco_state = PET_SURFACE_IDLE;
                                play_anim_locked(0);
                            }
                            start_dog_trick_locked(DTRICK_ATTENTIVE_LOCK, 3.8f);
                        } else if (g_state.dog_trick_kind == DTRICK_ATTENTIVE_LOCK) {
                            g_state.dog_trick_timer = fminf(g_state.dog_trick_timer, 1.5f);
                        }
                    }
                    if (hd.point_cmd_hold >= g_feel.dog_backflip_hold_sec) {
                        hd.point_cmd_armed    = true;
                        hd.point_cmd_arm_rem  = 5.0f;
                        hd.circle_pt_count    = 1;
                        hd.circle_pts[0]      = hd.index_tip;
                        hd.circle_pt_times[0] = g_state.real_time;
                        set_banner_locked(49, 3.4f);
                        g_state.pending_event_type = 7;
                        g_state.pending_event_arg  = 5;
                    }
                } else {
                    hd.point_cmd_hold = fmaxf(0.0f, hd.point_cmd_hold - dt * 2.4f);
                }
            } else {
                // Armed! Follow circling fingertip & integrate 3D circular sweep angle!
                gaze_ik_target = hd.index_tip;
                if (g_state.dog_trick_kind == DTRICK_ATTENTIVE_LOCK) {
                    g_state.dog_trick_timer = fminf(g_state.dog_trick_timer, 1.5f);
                }
                hd.point_cmd_arm_rem -= dt;
                if (hd.point_cmd_arm_rem <= 0.0f || hd.pinching || hd.pose == GEST_FIST ||
                    (hd.pose == GEST_OPEN_PALM && hd.open_palm_hold > 0.24f)) {
                    hd.point_cmd_armed   = false;
                    hd.point_cmd_hold    = 0.0f;
                    hd.circle_pt_count   = 0;
                    if (g_state.dog_trick_kind == DTRICK_ATTENTIVE_LOCK) {
                        g_state.dog_trick_kind = DTRICK_NONE;
                    }
                } else {
                    if (hd.circle_pt_count <= 0 ||
                        v3_dist(hd.index_tip, hd.circle_pts[hd.circle_pt_count - 1]) >= 0.007f) {
                        if (hd.circle_pt_count >= 36) {
                            for (int k = 1; k < 36; ++k) {
                                hd.circle_pts[k - 1]      = hd.circle_pts[k];
                                hd.circle_pt_times[k - 1] = hd.circle_pt_times[k];
                            }
                            hd.circle_pt_count = 35;
                        }
                        hd.circle_pts[hd.circle_pt_count]      = hd.index_tip;
                        hd.circle_pt_times[hd.circle_pt_count] = g_state.real_time;
                        hd.circle_pt_count++;
                    }
                    if (v3_len(hd.index_vel) > 0.14f && next_rand01_locked() < dt * 28.0f) {
                        spawn_particle_locked(0, hd.index_tip,
                                              {(next_rand01_locked() - 0.5f) * 0.04f, 0.04f, (next_rand01_locked() - 0.5f) * 0.04f},
                                              0.009f, 0.50f);
                    }
                    float sweep_rad = compute_3d_circle_sweep_rad(hd, g_state.real_time, g_feel.dog_backflip_min_diam_m);
                    if (sweep_rad >= g_feel.dog_backflip_circle_rad) {
                        hd.point_cmd_armed = false;
                        hd.point_cmd_hold  = 0.0f;
                        hd.circle_pt_count = 0;
                        if (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_WALK) {
                            g_state.pet_loco_state = PET_SURFACE_IDLE;
                        }
                        play_anim_locked(0);
                        start_dog_trick_locked(DTRICK_BACKFLIP, 2.65f);
                        g_state.gesture_cooldown         = 2.4f;
                        g_state.manual_action_hold_timer = 2.7f;
                        set_banner_locked(50, 3.0f);
                        g_state.pending_event_type = 1;
                        g_state.pending_event_arg  = 116;
                        for (int k = 0; k < 8; ++k) {
                            float a = next_rand01_locked() * 2.0f * PI_F;
                            spawn_particle_locked(3, hd.index_tip,
                                                  {cosf(a) * 0.14f, 0.10f + next_rand01_locked() * 0.08f, sinf(a) * 0.14f},
                                                  0.013f, 0.85f);
                        }
                    }
                }
            }
        } else {
            hd.point_cmd_hold    = 0.0f;
            hd.point_cmd_armed   = false;
            hd.circle_pt_count   = 0;
        }

        // C2. Dog Obedience Hand Signals (Sit / Lie Down / Roll Over / Come Here!) + Classic Symbolic Poses
        bool prev_move_busy = (g_state.manual_action_hold_timer > 0.6f) &&
                              (g_state.dog_trick_kind != DTRICK_SIT_STAY &&
                               g_state.dog_trick_kind != DTRICK_LIE_DOWN &&
                               g_state.dog_trick_kind != DTRICK_ATTENTIVE_LOCK);
        if (!g_state.battle_active && !touching_near && !holding_prop_h && !prev_move_busy &&
            !hd.point_cmd_armed && g_state.gesture_cooldown <= 0.0f &&
            !g_state.grab_one_hand && !g_state.grab_two_hands) {

            float palm_h_spd = hypotf(hd.palm_vel.x, hd.palm_vel.z);
            bool is_down_press = (hd.pose == GEST_OPEN_PALM && hd.open_palm_hold > 0.10f &&
                                  hd.palm_normal.y < -0.54f &&
                                  hd.palm_vel.y < -g_feel.dog_down_press_vel_mps &&
                                  fabsf(hd.palm_vel.y) > palm_h_spd * 1.15f &&
                                  hd.palm_center.y > head_p.y - 0.62f);
            bool is_beckon_come = (!any_hand_perched && g_state.spatial_pet_mode &&
                                   (g_state.pet_loco_state == PET_SURFACE_IDLE || g_state.pet_loco_state == PET_SURFACE_WALK) &&
                                   hd.pose == GEST_OPEN_PALM &&
                                   v3_dot(hd.palm_normal, gaze_fwd) < -0.28f &&
                                   v3_dot(hd.palm_vel, gaze_fwd) < -0.44f &&
                                   hypotf(g_state.char_pos.x - head_p.x, g_state.char_pos.z - head_p.z) > 0.48f);

            if (is_down_press) {
                // 🖐⬇️ Trainer Palm-Down Press: 1st press = Lie Down (趴下!), 2nd press while sitting/lying = Roll Over (打滚!)
                g_state.gesture_cooldown = 1.35f;
                if (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_WALK) {
                    g_state.pet_loco_state = PET_SURFACE_IDLE;
                }
                play_anim_locked(0);
                if (g_state.dog_trick_kind == DTRICK_LIE_DOWN || g_state.dog_trick_kind == DTRICK_SIT_STAY) {
                    start_dog_trick_locked(DTRICK_ROLL_OVER, 2.45f);
                    g_state.manual_action_hold_timer = 2.5f;
                    set_banner_locked(54, 2.8f);
                    g_state.pending_event_type = 1;
                    g_state.pending_event_arg  = 116;
                } else {
                    start_dog_trick_locked(DTRICK_LIE_DOWN, 6.5f);
                    g_state.manual_action_hold_timer = 1.2f;
                    set_banner_locked(53, 2.8f);
                    g_state.pending_event_type = 2;
                    g_state.pending_event_arg  = 101;
                }
            } else if (hd.pose == GEST_FIST && hd.fist_hold >= g_feel.dog_fist_sit_hold_sec &&
                       v3_len(hd.palm_vel) < 0.20f && !hd.fist_rearm_needed) {
                // ✊ Steady Trainer Fist -> Obedient "Sit & Stay!" (坐好等待!)
                hd.fist_hold         = 0.0f;
                hd.fist_rearm_needed = true;
                g_state.gesture_cooldown = 1.6f;
                if (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_WALK) {
                    g_state.pet_loco_state = PET_SURFACE_IDLE;
                }
                play_anim_locked(0);
                start_dog_trick_locked(DTRICK_SIT_STAY, 6.2f);
                g_state.manual_action_hold_timer = 1.2f;
                set_banner_locked(52, 2.6f);
                g_state.pending_event_type = 1;
                g_state.pending_event_arg  = 116;
            } else if (is_beckon_come) {
                // 👋⬅️ Inward Beckon Wave -> "Come Here!" Quadruped Sprint right to your feet + Auto-Sit!
                g_state.gesture_cooldown     = 2.6f;
                g_state.dog_trick_kind       = DTRICK_NONE;
                g_state.dog_come_sit_pending = true;
                g_state.manual_action_hold_timer = 0.0f;
                Vec3 h_fwd = {gaze_fwd.x, 0.0f, gaze_fwd.z};
                float hl = v3_len(h_fwd);
                h_fwd = (hl > 0.05f) ? v3_scale(h_fwd, 1.0f / hl) : Vec3{0.0f, 0.0f, -1.0f};
                Vec3 goal = {head_p.x + h_fwd.x * 0.56f, g_state.char_pos.y, head_p.z + h_fwd.z * 0.56f};
                if (g_state.cur_platform > 0 && g_state.platforms[g_state.cur_platform].active) {
                    // Clamp safely inside elevated desk/chair bounds so Pikachu never runs into thin air!
                    const EnvPlatform& pl = g_state.platforms[g_state.cur_platform];
                    float dx = goal.x - pl.center.x, dz = goal.z - pl.center.z;
                    float cy = cosf(pl.yaw), sy = sinf(pl.yaw);
                    float lx = clampf( dx * cy - dz * sy, -pl.half_x * 0.82f, pl.half_x * 0.82f);
                    float lz = clampf( dx * sy + dz * cy, -pl.half_z * 0.82f, pl.half_z * 0.82f);
                    goal.x = pl.center.x + lx * cy + lz * sy;
                    goal.z = pl.center.z - lx * sy + lz * cy;
                }
                float run_d = hypotf(goal.x - g_state.char_pos.x, goal.z - g_state.char_pos.z);
                g_state.walk_target    = goal;
                g_state.walk_speed     = 0.62f;
                play_anim_locked(15); // 16 四足欢快小跑!
                g_state.pet_loco_state = PET_SURFACE_WALK;
                g_state.loco_timer     = 0.0f;
                g_state.loco_duration  = clampf(run_d / 0.62f + 0.35f, 0.55f, 3.2f);
                set_banner_locked(55, 2.8f);
                g_state.pending_event_type = 1;
                g_state.pending_event_arg  = 116;
            } else if (hd.thumbs_up_hold > 0.65f) {
                // 👍 Thumbs Up -> Re-summon / Re-center Pikachu!
                hd.thumbs_up_hold = 0.0f;
                g_state.gesture_cooldown = 3.2f;
                g_state.fetch_state = FETCH_NONE;
                if (g_state.spatial_pet_mode) {
                    start_pokeball_floor_drop_locked(head_p, gaze_fwd);
                } else {
                    g_state.needs_reanchor = true;
                    play_anim_locked(1);
                    set_banner_locked(11, 2.0f);
                }
                g_state.pending_event_type = 1;
                g_state.pending_event_arg = 1;
            } else if (hd.victory_hold > 0.58f) {
                // ✌️ Victory V -> Cute Peace Pose & Wink!
                hd.victory_hold = 0.0f;
                g_state.gesture_cooldown = 3.2f;
                g_state.manual_action_hold_timer = 4.2f;
                play_anim_locked(14);
                set_banner_locked(8, 2.2f);
                g_state.pending_event_type = 1;
                g_state.pending_event_arg = 14;
            } else if (hd.open_palm_hold > 0.62f && v3_dot(hd.palm_vel, gaze_fwd) > 0.48f && fabsf(hd.palm_normal.y) < 0.48f) {
                // 🖐 Deliberate Forward Open-Palm Thrust -> 100,000V THUNDERBOLT!
                hd.open_palm_hold = 0.0f;
                g_state.gesture_cooldown = 3.8f;
                g_state.manual_action_hold_timer = 4.6f;
                play_anim_locked(5);
                set_banner_locked(6, 2.4f);
                g_state.pending_event_type = 6;
                g_state.pending_event_arg = 5;
            } else if (hd.pose == GEST_OPEN_PALM && fabsf(v3_dot(hd.palm_vel, head_right)) > 0.82f && fabsf(hd.palm_normal.y) < 0.45f) {
                // 👋 Clear Lateral Wave -> Pikachu Waves Hello back!
                g_state.gesture_cooldown = 3.2f;
                g_state.manual_action_hold_timer = 3.4f;
                play_anim_locked(1);
                set_banner_locked(13, 2.0f);
                g_state.pending_event_type = 1;
                g_state.pending_event_arg = 1;
            }
        }
    }

    if (petting_this_frame) {
        g_state.head_variant_tmr += dt;
        if (g_state.head_variant_tmr > 5.2f) {
            g_state.head_variant_tmr = -next_rand01_locked() * 1.6f;
            g_state.head_pet_variant = (g_state.head_pet_variant + 1 + (((int)(next_rand01_locked() * 2.0f)) & 1)) % 3;
        }
    }
    g_state.pet_head_amount += ((petting_this_frame ? 1.0f : 0.0f) - g_state.pet_head_amount) * fminf(1.0f, dt * 6.0f);

    // Smooth C1 Crossfaded Bare-Hand / Fingertip Affection & Sumo Wrestling Modes!
    g_state.aff_mode = frame_aff_mode;
    if (frame_aff_mode != AFF_NONE) {
        if (g_state.aff_blend < 0.08f || g_state.aff_active_mode != frame_aff_mode) {
            if (g_state.aff_active_mode != AFF_NONE && g_state.aff_blend > 0.08f &&
                g_state.aff_active_mode != frame_aff_mode) {
                g_state.aff_prev_mode    = g_state.aff_active_mode;
                g_state.aff_switch_blend = 0.0f;
            }
            g_state.aff_active_mode  = frame_aff_mode;
            g_state.aff_variant      = ((int)(next_rand01_locked() * 6.0f)) % 6;
            g_state.aff_variant_tmr  = 7.5f + next_rand01_locked() * 3.5f;
            g_state.aff_target_world = (g_state.aff_blend < 0.08f)
                                     ? frame_aff_target
                                     : v3_lerp(g_state.aff_target_world, frame_aff_target, fminf(1.0f, dt * 14.0f));
            if (frame_aff_mode == AFF_FINGER_SUMO_PUSH) {
                g_state.sumo_engage_time = 0.0f;
                g_state.sumo_next_burst  = 3.4f + next_rand01_locked() * 1.8f;
                g_state.sumo_prev_lz     = 0.16f;
                g_state.sumo_victory_tmr = 0.0f;
            }
        } else {
            g_state.aff_target_world = v3_lerp(g_state.aff_target_world, frame_aff_target, fminf(1.0f, dt * 14.0f));
            g_state.aff_variant_tmr -= dt;
            if (g_state.aff_variant_tmr <= 0.0f && g_state.sumo_victory_tmr <= 0.0f) {
                g_state.aff_variant_tmr = 7.5f + next_rand01_locked() * 3.5f;
                g_state.aff_variant     = (g_state.aff_variant + 1 + (((int)(next_rand01_locked() * 2.0f)) & 1)) % 6;
                if (g_state.aff_active_mode >= AFF_FINGER_SNIFF_BOOP && g_state.aff_active_mode <= AFF_FINGER_PAW_TAP) {
                    int step = 1 + (((int)(next_rand01_locked() * 2.0f)) & 1);
                    g_state.aff_prev_mode    = g_state.aff_active_mode;
                    g_state.aff_switch_blend = 0.0f;
                    g_state.aff_active_mode  = AFF_FINGER_SNIFF_BOOP +
                                               ((g_state.aff_active_mode - AFF_FINGER_SNIFF_BOOP + step) % 3);
                }
            }
        }
        g_state.aff_blend = fminf(1.0f, g_state.aff_blend + dt * 5.6f);
        g_state.manual_action_hold_timer = fmaxf(g_state.manual_action_hold_timer, 2.4f);

        // Live 6DoF Finger Sumo Tug-of-War Physics ("推你的手来比力气")!
        if (g_state.aff_active_mode == AFF_FINGER_SUMO_PUSH) {
            g_state.sumo_engage_time += dt;
            Vec3 c_fwd_w = get_char_front_world();
            Vec3 rel_s   = v3_scale(v3_sub(g_state.aff_target_world, g_state.char_pos),
                                    1.0f / fmaxf(0.14f, g_state.char_scale));
            float cur_lz = v3_dot(rel_s, c_fwd_w);
            float target_strain = clampf((0.185f - cur_lz) / 0.110f, 0.0f, 1.0f);
            g_state.sumo_strain += (target_strain - g_state.sumo_strain) * fminf(1.0f, dt * 10.0f);

            // Did the player let Pikachu push their finger back?! Trigger proud Victory Cheer!
            float dlz_rate = (cur_lz - g_state.sumo_prev_lz) / fmaxf(0.004f, dt);
            if (g_state.sumo_victory_tmr <= 0.0f && g_state.sumo_engage_time > 0.65f &&
                dlz_rate > 0.42f && cur_lz > 0.155f) {
                g_state.sumo_victory_tmr   = 1.65f;
                g_state.ambient_pika_timer = 28.0f;
                g_state.pending_event_type = 1;
                g_state.pending_event_arg  = 115; // Proud "Pika-Pika!" / "Piii-ka-chu~!" victory cheer!
                set_banner_locked(29, 2.5f);
                for (int k = 0; k < 5; ++k) {
                    float a = next_rand01_locked() * 2.0f * PI_F;
                    spawn_particle_locked(3, v3_add(g_state.zone_head_crown, {0, 0.03f, 0}),
                                          {cosf(a) * 0.12f, 0.14f, sinf(a) * 0.12f}, 0.015f, 1.1f);
                }
            }
            g_state.sumo_prev_lz = cur_lz;

            if (g_state.sumo_victory_tmr <= 0.0f) {
                // Unhurried periodic counter-shove heave by Pikachu (~every 4.2-6.2s)
                g_state.sumo_next_burst -= dt;
                if (g_state.sumo_next_burst <= 0.0f) {
                    g_state.sumo_next_burst    = 4.2f + next_rand01_locked() * 2.0f;
                    g_state.sumo_burst_tmr     = 0.55f;
                    g_state.ambient_pika_timer = 28.0f;
                    g_state.pending_event_type = 1;
                    g_state.pending_event_arg  = 109;
                    spawn_particle_locked(0, g_state.aff_target_world,
                                          {(next_rand01_locked()-0.5f)*0.12f, 0.10f, (next_rand01_locked()-0.5f)*0.12f},
                                          0.013f, 0.70f);
                }

                // If user pushes very deep against Pikachu on a surface/stage, Pikachu's braced feet skitter backward!
                bool can_slide_feet = !g_state.grab_one_hand && !g_state.grab_two_hands &&
                                      !(g_state.spatial_pet_mode && g_state.pet_loco_state == PET_ON_HAND);
                if (can_slide_feet && cur_lz < 0.088f) {
                    float push_back = clampf((0.088f - cur_lz) * g_state.char_scale * 5.5f, 0.0f, 0.18f) * dt;
                    g_state.char_pos.x -= c_fwd_w.x * push_back;
                    g_state.char_pos.z -= c_fwd_w.z * push_back;
                    if (next_rand01_locked() < dt * 16.0f) {
                        spawn_particle_locked(0, g_state.char_pos,
                                              {c_fwd_w.x * 0.06f, 0.05f, c_fwd_w.z * 0.06f}, 0.008f, 0.45f);
                    }
                }
            }
        } else {
            g_state.sumo_strain *= powf(0.05f, dt);
        }

        // Gently turn Pikachu on the surface toward your interacting hand/finger so poses align naturally!
        if (!g_state.grab_one_hand && !g_state.grab_two_hands && !g_state.ray_dragging &&
            (!g_state.spatial_pet_mode || g_state.pet_loco_state == PET_SURFACE_IDLE || g_state.pet_loco_state == PET_SURFACE_WALK)) {
            if (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_WALK) {
                g_state.pet_loco_state = PET_SURFACE_IDLE;
                g_state.loco_timer     = 0.0f;
                g_state.loco_duration  = 3.2f + next_rand01_locked() * 2.2f;
                play_anim_locked(0);
            }
            Vec3 to_tgt = v3_sub(g_state.aff_target_world, g_state.char_pos);
            float hlen = sqrtf(to_tgt.x * to_tgt.x + to_tgt.z * to_tgt.z);
            if (hlen > 0.035f) {
                float want_yaw = 0.0f;
                if (g_state.spatial_pet_mode) {
                    want_yaw = atan2f(to_tgt.x, to_tgt.z);
                } else {
                    float loc_x = v3_dot(to_tgt, g_state.anchor_right);
                    float loc_z = v3_dot(to_tgt, v3_scale(g_state.anchor_fwd, -1.0f));
                    want_yaw = atan2f(loc_x, fmaxf(0.02f, loc_z));
                }
                // Keep side offset when cheek-nuzzling so Pikachu's cheek (not nose) meets your palm!
                float max_turn_rate = (g_state.aff_active_mode == AFF_CHEEK_PALM_NUZZLE) ? 1.4f : 3.2f;
                float dyaw = wrap_angle_pi(want_yaw - g_state.char_yaw);
                if (fabsf(dyaw) < 2.2f) {
                    g_state.char_yaw = wrap_angle_pi(g_state.char_yaw + dyaw * fminf(1.0f, dt * max_turn_rate));
                }
            }
        }
    } else {
        // If user just yanked their finger back right out of an active sumo push, let Pikachu celebrate winning!
        if (g_state.aff_active_mode == AFF_FINGER_SUMO_PUSH && g_state.aff_blend > 0.55f &&
            g_state.sumo_engage_time > 0.75f && g_state.sumo_strain > 0.18f && g_state.sumo_victory_tmr <= 0.0f) {
            g_state.sumo_victory_tmr   = 1.25f;
            g_state.pending_event_type = 1;
            g_state.pending_event_arg  = 115;
            set_banner_locked(29, 2.4f);
        }
        if (g_state.sumo_victory_tmr > 0.0f) {
            g_state.aff_blend = fminf(1.0f, g_state.aff_blend);
        } else {
            g_state.aff_blend = fmaxf(0.0f, g_state.aff_blend - dt * 3.6f);
            g_state.sumo_strain *= powf(0.05f, dt);
            if (g_state.aff_blend <= 0.01f) {
                g_state.aff_active_mode = AFF_NONE;
            }
        }
    }

    // Trigger cute lingering ear-shake & paw cheek-rub afterglow when your hand lifts away!
    if (was_affectionate && !petting_this_frame && frame_aff_mode == AFF_NONE && g_state.pet_afterglow_tmr <= 0.05f) {
        g_state.pet_afterglow_tmr = 0.85f;
    }

    // ========================================================================
    // D. Direct Body Pinch-Move & Two-Hand Pinch Scale + 360° Twist
    // ========================================================================
    bool p0 = !g_state.battle_active && g_state.hands[0].tracked && !g_state.hands[0].in_rest_zone && g_state.hands[0].pinching &&
              !(any_hand_perched && g_state.perch_hand_idx == 0) &&
              !(g_state.berry_active && g_state.berry_in_hand_idx == 0);
    bool p1 = !g_state.battle_active && g_state.hands[1].tracked && !g_state.hands[1].in_rest_zone && g_state.hands[1].pinching &&
              !(any_hand_perched && g_state.perch_hand_idx == 1) &&
              !(g_state.berry_active && g_state.berry_in_hand_idx == 1);

    if (p0 && p1) {
        Vec3 a = g_state.hands[0].pinch_pos;
        Vec3 b = g_state.hands[1].pinch_pos;
        float dist = fmaxf(0.04f, v3_dist(a, b));
        Vec3 diff = v3_sub(b, a);
        float ang = atan2f(v3_dot(diff, g_state.anchor_fwd), v3_dot(diff, g_state.anchor_right));
        if (!g_state.grab_two_hands) {
            g_state.grab_two_hands = true;
            g_state.grab_one_hand = false;
            g_state.ray_dragging = false;
            g_state.two_hand_start_dist = dist;
            g_state.two_hand_start_scale = g_state.char_scale;
            g_state.two_hand_start_ang = ang;
            g_state.two_hand_start_yaw = g_state.char_yaw;
            set_banner_locked(12, 1.8f);
        } else {
            g_state.char_scale = clampf(g_state.two_hand_start_scale * (dist / g_state.two_hand_start_dist), 0.18f, 1.65f);
            if (g_state.spatial_pet_mode && g_state.pet_loco_state != PET_ON_HAND) {
                g_state.surface_base_scale = g_state.char_scale;
            }
            g_state.char_yaw = wrap_angle_pi(g_state.two_hand_start_yaw - wrap_angle_pi(ang - g_state.two_hand_start_ang) * 1.4f);
        }
    } else {
        g_state.grab_two_hands = false;
        int active_h = p0 ? 0 : (p1 ? 1 : -1);
        if (active_h >= 0 && !any_hand_perched) {
            const HandData& hd = g_state.hands[active_h];
            float grab_body_r = fmaxf(0.095f, char_hit_rad * 0.85f);
            if (hd.just_pinched && !hd.ray_hover_toggle && hd.ray_hover_btn < 0 &&
                v3_dist(hd.pinch_pos, char_center) <= grab_body_r) {
                g_state.grab_one_hand = true;
                g_state.grab_hand_idx = active_h;
                g_state.grab_offset = v3_sub(g_state.char_pos, hd.pinch_pos);
                set_banner_locked(12, 1.6f);
            } else if (g_state.grab_one_hand && g_state.grab_hand_idx == active_h) {
                g_state.char_pos = v3_lerp(g_state.char_pos, v3_add(hd.pinch_pos, g_state.grab_offset), fminf(1.0f, dt * 14.0f));
            }
        } else {
            if (g_state.grab_one_hand && g_state.spatial_pet_mode) {
                int bp = find_best_landing_platform_locked(g_state.char_pos);
                trigger_jump_to_platform_locked(bp, {}, false);
            }
            g_state.grab_one_hand = false;
            g_state.ray_dragging = false;
        }
    }

    // Keep palms 100% clean (Feed & Ball live exclusively inside the fixed top ▼ small triangle button!)
    g_state.wrist_menu_open = false;

    // Subtle 6DoF Companion Micro-Interactions (Head-Tilt Mirroring & Calm Mutual Eye-Contact Warmth)
    bool calm_companion_idle = !is_mono_phone && g_state.has_6dof_pose && !g_state.battle_active &&
                               !sleeping_in_habit && !petting_this_frame && frame_aff_mode == AFF_NONE &&
                               g_state.aff_blend < 0.05f && !g_state.side_cuddle_active &&
                               g_state.fetch_state == FETCH_NONE && !g_state.berry_active &&
                               !g_state.grab_one_hand && !g_state.grab_two_hands &&
                               (!g_state.spatial_pet_mode ||
                                g_state.pet_loco_state == PET_SURFACE_IDLE ||
                                g_state.pet_loco_state == PET_ON_HAND);
    bool want_mirror_tilt = false;
    if (calm_companion_idle) {
        Vec3 head_to_pika = v3_sub(char_center, head_p);
        float d_pika = v3_len(head_to_pika);
        Vec3 dir_to_pika = (d_pika > 0.05f) ? v3_scale(head_to_pika, 1.0f / d_pika) : gaze_fwd;
        float look_align = v3_dot(gaze_fwd, dir_to_pika);
        float pika_facing_you = v3_dot(get_char_front_world(), v3_scale(dir_to_pika, -1.0f));
        float user_roll = raw_right.y; // >0 = left head tilt, <0 = right head tilt

        if (look_align > 0.78f && pika_facing_you > 0.50f && fabsf(user_roll) > 0.24f) {
            g_state.mirror_tilt_hold += dt;
            if (g_state.mirror_tilt_hold >= g_feel.head_tilt_mirror_hold_sec) {
                want_mirror_tilt = true;
                float tgt_ang = clampf(user_roll * 1.15f, -0.46f, 0.46f);
                g_state.mirror_tilt_angle += (tgt_ang - g_state.mirror_tilt_angle) * fminf(1.0f, dt * 8.5f);
                if (!g_state.mirror_tilt_announced) {
                    g_state.mirror_tilt_announced = true;
                    if (user_roll < 0.0f) g_state.spring_lear.vz -= 2.4f;
                    else                  g_state.spring_rear.vz += 2.4f;
                    if (g_state.mirror_tilt_voice_cd <= 0.0f) {
                        g_state.mirror_tilt_voice_cd = g_feel.head_tilt_mirror_cooldown_sec;
                        set_banner_locked(48, 2.6f);
                        if (g_state.pending_event_type == 0 && g_state.touch_sfx_cooldown <= 0.0f) {
                            g_state.pending_event_type = 1;
                            g_state.pending_event_arg  = 13; // Curious "Pi... ka?"
                            g_state.ambient_pika_timer = g_feel.ambient_pika_interval_min_sec;
                        }
                    }
                }
            }
        } else if (fabsf(user_roll) < 0.16f || look_align < 0.68f) {
            g_state.mirror_tilt_hold = 0.0f;
            g_state.mirror_tilt_announced = false;
        }

        // Quiet Mutual Gaze Warmth: steady close eye contact -> warm happy squint & tiny heart!
        if (!want_mirror_tilt && look_align > 0.88f && pika_facing_you > 0.60f && d_pika < 1.05f &&
            fabsf(user_roll) < 0.18f && g_state.mutual_gaze_cd <= 0.0f) {
            g_state.mutual_gaze_hold += dt;
            if (g_state.mutual_gaze_hold >= g_feel.mutual_gaze_hold_sec) {
                g_state.mutual_gaze_hold       = 0.0f;
                g_state.mutual_gaze_active_tmr = 2.2f;
                g_state.mutual_gaze_cd         = g_feel.mutual_gaze_cooldown_sec + next_rand01_locked() * 8.0f;
                for (int k = 0; k < 2; ++k) {
                    Vec3 hp = v3_add(g_state.zone_head_crown, {(k == 0 ? -0.02f : 0.02f), 0.03f, 0.0f});
                    spawn_particle_locked(1, hp, {(next_rand01_locked() - 0.5f) * 0.03f, 0.065f, 0.0f}, 0.012f, 1.3f);
                }
            }
        } else {
            g_state.mutual_gaze_hold = fmaxf(0.0f, g_state.mutual_gaze_hold - dt * 1.5f);
        }
    } else {
        g_state.mirror_tilt_hold = 0.0f;
        g_state.mirror_tilt_announced = false;
        g_state.mutual_gaze_hold = 0.0f;
        g_state.mutual_gaze_active_tmr = 0.0f;
    }
    g_state.mirror_tilt_blend += ((want_mirror_tilt ? 1.0f : 0.0f) - g_state.mirror_tilt_blend) * fminf(1.0f, dt * 6.5f);
    g_state.mutual_gaze_blend += (((g_state.mutual_gaze_active_tmr > 0.0f) ? 1.0f : 0.0f) - g_state.mutual_gaze_blend) * fminf(1.0f, dt * 5.0f);

    // Solve Skeleton + Springs + IK + World Touch Anchors!
    float pika_solve_dt = dt;
    if (g_state.battle_active && g_state.combatants[0].species == BSPEC_PIKACHU) {
        if (g_state.battle_hitstop_rem > 0.0f || g_state.combatants[0].status == BSTATUS_FRZ) {
            pika_solve_dt = 0.0f;
        } else if ((g_state.battle_phase == BPHASE_VICTORY || g_state.battle_phase == BPHASE_DEFEAT) &&
                   g_state.battle_timer < 1.05f) {
            pika_solve_dt = dt * 0.30f;
        }
    }
    solve_skeleton_and_zones_locked(pika_solve_dt, gaze_ik_target);
    if (g_state.battle_active && g_state.combatants[0].species == BSPEC_PIKACHU) {
        g_state.combatants[0].tail_tip_world = g_state.zone_tail;
    }

    // ========================================================================
    // E. Update 3D Props, Lightning Bolts, Berry Parabola, PokéBall & Particles
    // ========================================================================
    Vec3 c_fwd_world = get_char_front_world();
    bool pika_companion_props = (!g_state.battle_active || g_state.combatants[0].species == BSPEC_PIKACHU);
    // 1. Thunderbolt / Volt Tackle / Angry Stomp procedural 3D lightning bolts!
    if (pika_companion_props &&
        ((g_state.current_anim == 5 && fmodf(g_state.anim_time, 2.8f) > 0.75f && fmodf(g_state.anim_time, 2.8f) < 2.2f) ||
         g_state.current_anim == 9 || g_state.current_anim == 19)) {
        if (next_rand01_locked() < dt * (g_state.current_anim == 5 ? 28.0f : 12.0f)) {
            Vec3 origin = (next_rand01_locked() > 0.35f)
                        ? ((next_rand01_locked() > 0.5f) ? g_state.zone_lcheek : g_state.zone_rcheek)
                        : g_state.zone_tail;
            float ang = next_rand01_locked() * 2.0f * PI_F;
            float rad = ((g_state.current_anim == 5) ? (0.16f + next_rand01_locked() * 0.16f) : 0.10f) * (g_state.char_scale / 0.54f);
            Vec3 dest = v3_add(origin, {cosf(ang) * rad, 0.04f + next_rand01_locked() * 0.16f, sinf(ang) * rad});
            spawn_lightning_bolt_locked(origin, dest, 0.030f * (g_state.char_scale / 0.54f), 0.16f);
        }
    }

    if (g_state.shockwave_prog >= 0.0f) {
        g_state.shockwave_prog += dt * 0.85f;
        if (g_state.shockwave_prog > 1.0f) g_state.shockwave_prog = -1.0f;
    }

    // 2. 3D Hand-Held & Tossable Food (Oran Berry / Pecha Berry / Sweet Apple) & Happy Munching!
    if (g_state.berry_active) {
        g_state.berry_timer += dt;
        if (g_state.berry_in_hand_idx >= 0) {
            int fh = g_state.berry_in_hand_idx;
            if (fh <= 1 && g_state.hands[fh].tracked) {
                const HandData& fhd = g_state.hands[fh];
                Vec3 finger_food_pt = v3_add(v3_lerp(fhd.thumb_tip, fhd.index_tip, 0.5f), {0.0f, 0.012f, 0.0f});
                g_state.berry_pos   = v3_lerp(g_state.berry_pos, finger_food_pt, fminf(1.0f, dt * 24.0f));
                g_state.berry_scale = 1.0f;

                Vec3 mouth_anchor = v3_lerp(g_state.paws_midpoint, g_state.zone_head_crown, 0.52f);
                float d_mouth = fminf(v3_dist(g_state.berry_pos, mouth_anchor),
                                      v3_dist(g_state.berry_pos, g_state.paws_midpoint));
                Vec3 to_pika_f = v3_norm(v3_sub(mouth_anchor, g_state.berry_pos));
                if (d_mouth < fmaxf(0.088f, 0.118f * sc_r)) {
                    // Direct hand-to-mouth feeding (works seamlessly both on your palm and on floor/table)!
                    g_state.berry_in_hand_idx = -1;
                    g_state.berry_held        = true;
                    g_state.berry_timer       = 0.56f;
                    g_state.manual_action_hold_timer = 2.6f;
                    if (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_WALK) {
                        g_state.pet_loco_state = PET_SURFACE_IDLE;
                    }
                    g_state.prev_anim      = g_state.current_anim;
                    g_state.prev_anim_time = g_state.anim_time;
                    g_state.current_anim   = 10; // Action 11: Eat Food happily!
                    g_state.anim_time      = 0.56f;
                    g_state.anim_blend     = 0.0f;
                    set_banner_locked(31, 2.8f);
                    g_state.pending_event_type = 5;
                    g_state.pending_event_arg  = 10;
                    g_state.ambient_pika_timer = 28.0f;
                    for (int k = 0; k < 4; ++k) {
                        spawn_particle_locked(1, v3_add(g_state.zone_head_crown, {0, 0.03f, 0}),
                            {(next_rand01_locked()-0.5f)*0.10f, 0.10f, (next_rand01_locked()-0.5f)*0.10f}, 0.014f, 1.2f);
                    }
                } else if (g_state.berry_timer > 0.35f && v3_len(fhd.palm_vel) > 0.48f &&
                           v3_dot(v3_norm(fhd.palm_vel), to_pika_f) > 0.25f) {
                    // User flicked their hand toward Pikachu -> Toss the food in a 3D arc into Pikachu's paws!
                    int saved_kind = g_state.berry_food_kind;
                    g_state.manual_action_hold_timer = 4.0f;
                    trigger_berry_feed_locked(g_state.berry_pos, true);
                    g_state.berry_food_kind    = saved_kind;
                    g_state.pending_event_type = 5;
                    g_state.pending_event_arg  = 10;
                }
            } else if (g_state.berry_timer > 1.2f) {
                g_state.berry_active      = false;
                g_state.berry_in_hand_idx = -1;
            }
        } else {
            float cyc = (g_state.current_anim == 10) ? fmodf(g_state.anim_time, 3.4f) : g_state.berry_timer;
            if (cyc < 0.55f && !g_state.berry_held) {
                g_state.berry_vel.y -= 1.8f * dt;
                g_state.berry_pos = v3_add(g_state.berry_pos, v3_scale(g_state.berry_vel, dt));
                if (v3_dist(g_state.berry_pos, g_state.paws_midpoint) < 0.055f || cyc > 0.50f) {
                    g_state.berry_held = true;
                }
            } else if (cyc < 2.45f) {
                g_state.berry_held = true;
                g_state.berry_pos = g_state.paws_midpoint;
                g_state.berry_scale = clampf(1.0f - (cyc - 0.55f) / 1.85f, 0.0f, 1.0f);
                if (next_rand01_locked() < dt * 8.0f) {
                    spawn_particle_locked(0, g_state.paws_midpoint,
                        {(next_rand01_locked()-0.5f)*0.08f, 0.06f, (next_rand01_locked()-0.5f)*0.08f}, 0.006f, 0.55f);
                }
            } else {
                g_state.berry_active = false;
                if (g_state.current_anim == 10 && !g_state.auto_cycle) {
                    play_anim_locked(0); // Smoothly return from munching into cozy squirrel/palm life!
                }
                for (int k = 0; k < 5; ++k) {
                    spawn_particle_locked(1, g_state.zone_head_crown,
                        {(next_rand01_locked()-0.5f)*0.12f, 0.08f + next_rand01_locked()*0.06f, (next_rand01_locked()-0.5f)*0.12f},
                        0.013f, 1.1f);
                }
            }
        }
    }

    // 3. 3D Electro Ball Charge & Launch
    if (g_state.current_anim == 7) {
        float cyc = fmodf(g_state.anim_time, 2.2f);
        g_state.eball_active = true;
        if (cyc < 1.25f) {
            float u = cyc / 1.25f;
            g_state.eball_pos = v3_add(g_state.paws_midpoint, v3_scale(c_fwd_world, 0.04f));
            g_state.eball_radius = (0.010f + 0.036f * u) * (g_state.char_scale / 0.54f);
            g_state.eball_vel = v3_add(v3_scale(c_fwd_world, 0.42f), v3_scale(c_up_world, 0.08f));
        } else {
            g_state.eball_pos = v3_add(g_state.eball_pos, v3_scale(g_state.eball_vel, dt));
        }
    } else if (g_state.eball_active) {
        g_state.eball_life += dt;
        g_state.eball_pos = v3_add(g_state.eball_pos, v3_scale(g_state.eball_vel, dt));
        if (g_state.eball_life > 1.5f) g_state.eball_active = false;
    }

    // 4. 3D PokéBall Summon Show (Action 24, when not in opening gravity drop)
    if (!g_state.spatial_pet_mode || g_state.pet_loco_state != PET_POKEBALL_DROP) {
        if (g_state.current_anim == 23) {
            float cyc = fmodf(g_state.anim_time, 3.6f);
            g_state.pokeball_active = (cyc < 2.2f);
            g_state.pokeball_pos = v3_add(g_state.char_pos, v3_scale(c_up_world, 0.038f));
            g_state.pokeball_wobble = (cyc < 1.15f) ? sinf(cyc * 16.0f) * 0.35f : 0.0f;
            g_state.pokeball_open = clampf((cyc - 1.05f) / 0.45f, 0.0f, 1.0f);
        } else {
            g_state.pokeball_active = false;
        }
    }

    // 5. Sleep Zzz / Happy / Shiny Ambient Particles
    if (g_state.current_anim == 11 && g_state.anim_time > 1.8f && next_rand01_locked() < dt * 2.2f) {
        spawn_particle_locked(2, v3_add(g_state.zone_head_crown, {0.02f, 0.02f, 0.02f}),
                              {0.02f, 0.055f, 0.0f}, 0.011f, 1.8f);
    }
    if ((g_state.current_form == 2 || g_state.current_anim == 14 || g_state.current_anim == 17) &&
        next_rand01_locked() < dt * 4.5f) {
        Vec3 sp = v3_add(char_center, {(next_rand01_locked()-0.5f)*0.22f, (next_rand01_locked()-0.3f)*0.22f, (next_rand01_locked()-0.5f)*0.22f});
        spawn_particle_locked(0, sp, {0.0f, 0.045f, 0.0f}, 0.007f, 0.95f);
    }

    for (int i = 0; i < MAX_PARTICLES; ++i) {
        if (!g_state.particles[i].active) continue;
        g_state.particles[i].life += dt;
        if (g_state.particles[i].life >= g_state.particles[i].max_life) {
            g_state.particles[i].active = false;
            continue;
        }
        g_state.particles[i].pos = v3_add(g_state.particles[i].pos, v3_scale(g_state.particles[i].vel, dt));
    }
    for (int i = 0; i < MAX_LIGHTNING; ++i) {
        if (!g_state.bolts[i].active) continue;
        g_state.bolts[i].life += dt;
        if (g_state.bolts[i].life >= g_state.bolts[i].max_life) g_state.bolts[i].active = false;
    }

    // Bulletproof Self-Healing Guard: if any NaN, underground plane spike, or >4.8m drift ever occurs,
    // immediately restore Pikachu cleanly in front of the player in the SAME 72Hz frame!
    if (!g_state.battle_active) {
        bool bad_state = !v3_finite(g_state.char_pos) || !isfinite(g_state.char_yaw) ||
                         !isfinite(g_state.char_scale) || !isfinite(g_state.gpu_bone_mats[0]) ||
                         !isfinite(g_state.eval_pose.summon_scale) ||
                         (g_state.char_pos.y < head_p.y - 2.75f) ||
                         (g_state.char_pos.y > head_p.y + 1.45f) ||
                         (v3_dist(g_state.char_pos, head_p) > 4.8f);
        if (bad_state) {
            g_state.gaze_rot_smooth = {0.0f, 0.0f, 0.0f};
            g_state.spring_lear = {};
            g_state.spring_rear = {};
            g_state.spring_tail = {};
            g_state.spring_init = false;
            g_state.pokeball_active = false;
            if (g_state.spatial_pet_mode) {
                Vec3 hf = extract_stable_horiz_fwd(g_state.head_pose.m, gaze_fwd);
                g_state.floor_y = head_p.y - g_feel.default_floor_drop_m;
                g_state.floor_from_slam = false;
                g_state.platforms[0].active = true;
                g_state.platforms[0].kind = PLAT_FLOOR;
                g_state.platforms[0].center = {head_p.x + hf.x * g_feel.default_floor_fwd_m, g_state.floor_y, head_p.z + hf.z * g_feel.default_floor_fwd_m};
                g_state.cur_platform = 0;
                g_state.pet_loco_state = PET_SURFACE_IDLE;
                g_state.char_pos = g_state.platforms[0].center;
                g_state.char_scale = g_state.surface_base_scale;
                g_state.char_yaw = atan2f(head_p.x - g_state.char_pos.x, head_p.z - g_state.char_pos.z);
                g_state.char_pitch = 0.0f;
            } else {
                g_state.char_pos = v3_add(head_p, v3_sub(v3_scale(gaze_fwd, 0.62f), v3_scale(head_up, 0.145f)));
                g_state.char_scale = 0.54f;
                g_state.char_yaw = 0.0f;
                g_state.char_pitch = 0.0f;
            }
            solve_skeleton_and_zones_locked(0.0f, head_p);
            LOGW("[SelfHealGuard] Restored Pikachu to safe visible anchor!");
        }
    }

    // Live Telemetry String for Phone Display 0
    const char* form_names[4] = {"雄性", "雌性爱心尾", "闪光", "37骨幻灵兽"};
    const char* spec_names[5] = {"皮卡丘", "喷火龙", "水箭龟", "妙蛙花", "超梦"};
    int tracked_hands = (g_state.hands[0].tracked ? 1 : 0) + (g_state.hands[1].tracked ? 1 : 0);

    if (g_state.battle_active) {
        const AppState::BattleCombatant& c0 = g_state.combatants[0];
        const AppState::BattleCombatant& c1 = g_state.combatants[1];
        if (g_state.bare_hand_cv_enabled) {
            snprintf(g_state.status_line, sizeof(g_state.status_line),
                     "⚔️R%d | %s(%d/%d) vs %s%s(%d/%d) | 🖐手势:开启(手:%d)",
                     g_state.battle_turn_num,
                     spec_names[c0.species % 5], (int)ceilf(c0.hp), (int)ceilf(c0.max_hp),
                     c1.is_shiny ? "✨" : "", spec_names[c1.species % 5],
                     (int)ceilf(c1.hp), (int)ceilf(c1.max_hp),
                     tracked_hands);
        } else {
            snprintf(g_state.status_line, sizeof(g_state.status_line),
                     "⚔️R%d | %s(%d/%d) vs %s%s(%d/%d) | ✋手势:休眠(点开)",
                     g_state.battle_turn_num,
                     spec_names[c0.species % 5], (int)ceilf(c0.hp), (int)ceilf(c0.max_hp),
                     c1.is_shiny ? "✨" : "", spec_names[c1.species % 5],
                     (int)ceilf(c1.hp), (int)ceilf(c1.max_hp));
        }
    } else {
        const char* place_str = "🎯眼前测试台";
        if (g_state.fetch_state == FETCH_BALL_FLYING || g_state.fetch_state == FETCH_PIKA_SCOOP) {
            place_str = "🎾狂奔追球中";
        } else if (g_state.fetch_state == FETCH_PIKA_RETURN) {
            place_str = "🎾抱球跑回中";
        } else if (g_state.fetch_state == FETCH_PIKA_OFFER) {
            place_str = "🎾双手献球中";
        } else if (g_state.spatial_pet_mode) {
            if (g_state.pet_loco_state == PET_POKEBALL_DROP) place_str = "🔴精灵球落地中";
            else if (g_state.pet_loco_state == PET_ON_HAND)  place_str = "🤲手掌心兜风中";
            else if (g_state.pet_loco_state == PET_JUMP_ARC || g_state.pet_loco_state == PET_JUMP_PREP) place_str = "🦘空间跨台跳跃";
            else {
                int pk = g_state.platforms[g_state.cur_platform].kind;
                place_str = (pk == PLAT_HIGH) ? "🖥️桌面巡游" : ((pk == PLAT_LOW) ? "🪑椅/床巡游" : "🏠地面巡游");
            }
        }
        if (g_state.bare_hand_cv_enabled) {
            snprintf(g_state.status_line, sizeof(g_state.status_line),
                     "%s | %s[%02d/24] | 6DoF:%s | 🖐手势:开启(手:%d)%s",
                     place_str,
                     form_names[g_state.current_form & 3],
                     g_state.current_anim + 1,
                     g_state.has_6dof_pose ? "稳" : "待",
                     tracked_hands,
                     g_state.pet_head_amount > 0.2f ? " 💕" : "");
        } else {
            snprintf(g_state.status_line, sizeof(g_state.status_line),
                     "%s | %s[%02d/24] | 6DoF:%s | ✋手势:休眠(点击上方开关)",
                     place_str,
                     form_names[g_state.current_form & 3],
                     g_state.current_anim + 1,
                     g_state.has_6dof_pose ? "稳" : "待");
        }
    }

    pthread_mutex_unlock(&g_state.lock);
}

// ============================================================================
// 8. 3D Sculpted Hand Geometry & Stereo / Mono OpenGL ES 3.0 Renderer
// ============================================================================
static void emit_sculpted_hand_geometry(const HandData& hd) {
    float s = clampf(hd.hand_span / 0.085f, 0.78f, 1.24f);
    Vec3 W = hd.cjoints[0];
    Vec3 along = v3_norm(v3_sub(hd.cjoints[9], W));
    Vec3 across = v3_norm(v3_sub(hd.cjoints[17], hd.cjoints[5]));
    Vec3 pnorm = hd.palm_normal;

    Vec3 W_base = v3_add(W, v3_scale(along, 0.005f * s));
    const float w_off[4] = {-0.020f, -0.007f, 0.007f, 0.020f};
    const float w_rad[4] = { 0.0094f * s, 0.0102f * s, 0.0100f * s, 0.0092f * s};
    const float c_rad[4] = { 0.0086f * s, 0.0093f * s, 0.0091f * s, 0.0084f * s};
    Vec3 W_col[4], C_col[4];
    for (int k = 0; k < 4; ++k) {
        W_col[k] = v3_add(W_base, v3_scale(across, w_off[k] * s));
        C_col[k] = v3_sub(W_col[k], v3_scale(along, 0.019f * s));
    }

    const Vec3 mcp[4] = {hd.cjoints[5], hd.cjoints[9], hd.cjoints[13], hd.cjoints[17]};
    const float mcp_rad[4] = {0.0085f * s, 0.0088f * s, 0.0082f * s, 0.0073f * s};

    auto draw_bone = [&](Vec3 a, Vec3 b, float r0, float r1) {
        float m_seg[16];
        float len = mat4_from_segment(m_seg, a, b);
        if (len < 1e-4f) return;
        glUniformMatrix4fv(g_hand_u.model, 1, GL_FALSE, m_seg);
        glUniform3f(g_hand_u.bone_params, r0, r1, len);
        glDrawElements(GL_TRIANGLES, g_cyl_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
    };

    glBindVertexArray(g_cyl_mesh.vao);
    glUniform1i(g_hand_u.is_bone, 1);

    for (int k = 0; k < 4; ++k) {
        draw_bone(C_col[k], W_col[k], c_rad[k], w_rad[k]);
        if (k < 3) {
            draw_bone(C_col[k], C_col[k + 1], c_rad[k], c_rad[k + 1]);
            draw_bone(W_col[k], W_col[k + 1], w_rad[k], w_rad[k + 1]);
        }
    }
    for (int k = 0; k < 4; ++k) {
        Vec3 cmc_k = v3_lerp(W_col[k], hd.metacarpals[k], 0.55f);
        float r_mid = (w_rad[k] + mcp_rad[k]) * 0.52f;
        draw_bone(W_col[k], cmc_k, w_rad[k], r_mid);
        draw_bone(cmc_k, mcp[k], r_mid, mcp_rad[k]);
    }
    for (int k = 0; k < 3; ++k) {
        Vec3 w_mid = v3_lerp(W_col[k], W_col[k + 1], 0.5f);
        Vec3 m_web = v3_sub(v3_lerp(mcp[k], mcp[k + 1], 0.5f), v3_scale(along, 0.007f * s));
        Vec3 cup = v3_scale(pnorm, (k == 1 ? -0.0022f : -0.0012f) * s);
        Vec3 p_mid = v3_add(v3_lerp(w_mid, m_web, 0.52f), cup);
        float rw0 = (w_rad[k] + w_rad[k + 1]) * 0.50f;
        float rw1 = (mcp_rad[k] + mcp_rad[k + 1]) * 0.48f;
        draw_bone(w_mid, p_mid, rw0, (rw0 + rw1) * 0.52f);
        draw_bone(p_mid, m_web, (rw0 + rw1) * 0.52f, rw1);
    }

    const float arch_u[6] = {0.18f, 0.34f, 0.50f, 0.66f, 0.81f, 0.94f};
    for (int ai = 0; ai < 6; ++ai) {
        float u = arch_u[ai];
        Vec3 row_pts[4];
        float row_r[4];
        for (int k = 0; k < 4; ++k) {
            Vec3 p = v3_lerp(W_col[k], mcp[k], u);
            if (k == 1 || k == 2) {
                p = v3_sub(p, v3_scale(pnorm, sinf(u * PI_F) * 0.0024f * s));
            }
            row_pts[k] = p;
            row_r[k] = (w_rad[k] * (1.0f - u) + mcp_rad[k] * u) * 0.96f;
        }
        for (int k = 0; k < 3; ++k) draw_bone(row_pts[k], row_pts[k + 1], row_r[k], row_r[k + 1]);
    }

    float r_tcmc = 0.0104f * s, r_tmcp = 0.0090f * s, r_tip_ip = 0.0076f * s, r_ttip = 0.0064f * s;
    draw_bone(W_col[0], hd.cjoints[1], w_rad[0], r_tcmc);
    const float web_t[4] = {0.16f, 0.42f, 0.68f, 0.92f};
    for (int wi = 0; wi < 4; ++wi) {
        float t = web_t[wi], iu = 0.20f + 0.56f * t;
        draw_bone(v3_lerp(hd.cjoints[1], hd.cjoints[2], t),
                  v3_lerp(W_col[0], mcp[0], iu),
                  (r_tcmc * (1.0f - t) + r_tmcp * t) * 0.92f,
                  (w_rad[0] * (1.0f - iu) + mcp_rad[0] * iu) * 0.92f);
    }

    draw_bone(hd.cjoints[1], hd.cjoints[2], r_tcmc,   r_tmcp);
    draw_bone(hd.cjoints[2], hd.cjoints[3], r_tmcp,   r_tip_ip);
    draw_bone(hd.cjoints[3], hd.cjoints[4], r_tip_ip, r_ttip);

    const int f_base[4] = {5, 9, 13, 17};
    const float f_rad[4][4] = {
        {0.0085f * s, 0.0071f * s, 0.0060f * s, 0.0051f * s},
        {0.0088f * s, 0.0074f * s, 0.0062f * s, 0.0053f * s},
        {0.0082f * s, 0.0068f * s, 0.0057f * s, 0.0049f * s},
        {0.0073f * s, 0.0059f * s, 0.0050f * s, 0.0044f * s}
    };
    for (int f = 0; f < 4; ++f) {
        int b = f_base[f];
        draw_bone(hd.cjoints[b + 0], hd.cjoints[b + 1], f_rad[f][0], f_rad[f][1]);
        draw_bone(hd.cjoints[b + 1], hd.cjoints[b + 2], f_rad[f][1], f_rad[f][2]);
        draw_bone(hd.cjoints[b + 2], hd.cjoints[b + 3], f_rad[f][2], f_rad[f][3]);
    }

    glBindVertexArray(g_joint_sphere_mesh.vao);
    glUniform1i(g_hand_u.is_bone, 0);
    auto draw_cap = [&](Vec3 c, float r) {
        glUniform4f(g_hand_u.sphere_pos_rad, c.x, c.y, c.z, r);
        glDrawElements(GL_TRIANGLES, g_joint_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
    };
    for (int k = 0; k < 4; ++k) {
        draw_cap(C_col[k], c_rad[k] * 1.004f);
        draw_cap(W_col[k], w_rad[k] * 0.996f);
    }
    draw_cap(hd.cjoints[1], r_tcmc * 0.996f);
    draw_cap(hd.cjoints[2], r_tmcp * 0.996f);
    draw_cap(hd.cjoints[3], r_tip_ip * 0.996f);
    draw_cap(hd.cjoints[4], r_ttip * 1.004f);
    for (int f = 0; f < 4; ++f) {
        int b = f_base[f];
        draw_cap(hd.cjoints[b + 0], f_rad[f][0] * 0.996f);
        draw_cap(hd.cjoints[b + 1], f_rad[f][1] * 0.996f);
        draw_cap(hd.cjoints[b + 2], f_rad[f][2] * 0.996f);
        draw_cap(hd.cjoints[b + 3], f_rad[f][3] * 1.004f);
    }
}

static void render_viewport_scene(int eye_idx, int vp_x, int vp_y, int vp_w, int vp_h, bool mono_phone) {
    glViewport(vp_x, vp_y, vp_w, vp_h);

    float eye_world[16];
    if (mono_phone) {
        mat4_identity(eye_world);
        eye_world[13] = 0.02f;
        eye_world[14] = 0.06f;
    } else {
        mat4_mul(eye_world, g_state.head_pose.m, g_state.eye_from_head[eye_idx].m);
    }
    Vec3 eye_pos     = {eye_world[12], eye_world[13], eye_world[14]};
    Vec3 head_center = mono_phone ? eye_pos : Vec3{g_state.head_pose.m[12], g_state.head_pose.m[13], g_state.head_pose.m[14]};
    Vec3 raw_right   = v3_norm({eye_world[0], eye_world[1], eye_world[2]});
    Vec3 gaze_fwd    = v3_norm({-eye_world[8], -eye_world[9], -eye_world[10]});
    if (v3_len(raw_right) < 0.5f) raw_right = {1.0f, 0.0f, 0.0f};
    if (v3_len(gaze_fwd)  < 0.5f) gaze_fwd  = {0.0f, 0.0f, -1.0f};
    Vec3 cur_head_up = v3_cross(raw_right, gaze_fwd);
    if (v3_len(cur_head_up) < 0.15f) {
        cur_head_up = v3_norm({eye_world[4], eye_world[5], eye_world[6]});
        if (v3_len(cur_head_up) < 0.5f) cur_head_up = {0.0f, 1.0f, 0.0f};
    } else {
        cur_head_up = v3_norm(cur_head_up);
    }

    float view[16], proj[16], vp[16];
    mat4_invert_rigid(view, eye_world);
    if (mono_phone) {
        float aspect = (float)vp_w / fmaxf(1.0f, (float)vp_h);
        float tv = tanf(22.0f * PI_F / 180.0f);
        float th = tv * aspect;
        mat4_frustum_fov(proj, -th, th, tv, -tv, 0.025f, 25.0f);
    } else {
        const NRFov4f& fov = g_state.eye_fov[eye_idx];
        mat4_frustum_fov(proj, fov.left_tan, fov.right_tan, fov.top_tan, fov.bottom_tan, 0.025f, 25.0f);
    }
    mat4_mul(vp, proj, view);

    Vec3 key_light = v3_add(head_center, v3_add(v3_scale(raw_right, 0.35f), v3_scale(cur_head_up, 0.55f)));

    // ========================================================================
    // PASS A: Opaque Skinned 3D Characters + Opaque 3D Props (True Z-Buffer Depth!)
    // ========================================================================
    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glDisable(GL_CULL_FACE);

    auto eye_uv = [&](int t) -> Vec3 {
        int col = (t >= 4) ? 1 : 0;
        int row = (t >= 4) ? (t - 4) : t;
        return {col * 0.5f, row * 0.25f, 0.0f};
    };
    auto mouth_uv = [&](int t) -> Vec3 {
        int col = (t >= 4) ? 1 : 0;
        int row = (t >= 4) ? (t - 4) : t;
        return {col * 0.5f, row * 0.25f, 0.0f};
    };

    if (!g_state.battle_active) {
        int mslot = get_active_model_slot();
        const SkinnedModel& mdl = g_models[mslot];
        const CharPose& cp = g_state.eval_pose;

        if (mdl.ready && g_prog_skinned != 0 && cp.summon_scale > 0.025f) {
            float m_char[16];
            build_char_world_matrix(m_char, cp.summon_scale);

            glUseProgram(g_prog_skinned);
            glUniformMatrix4fv(glGetUniformLocation(g_prog_skinned, "uVP"), 1, GL_FALSE, vp);
            glUniformMatrix4fv(glGetUniformLocation(g_prog_skinned, "uModel"), 1, GL_FALSE, m_char);
            glUniformMatrix4fv(glGetUniformLocation(g_prog_skinned, "uBoneMats"), mdl.num_bones, GL_FALSE, g_state.gpu_bone_mats);
            glUniform3f(glGetUniformLocation(g_prog_skinned, "uEyePos"), eye_pos.x, eye_pos.y, eye_pos.z);
            glUniform3f(glGetUniformLocation(g_prog_skinned, "uLightPos"), key_light.x, key_light.y, key_light.z);
            glUniform1f(glGetUniformLocation(g_prog_skinned, "uCheekGlow"), cp.cheek_glow);
            glUniform1f(glGetUniformLocation(g_prog_skinned, "uIronTailGlow"), cp.iron_tail_glow);
            glUniform1f(glGetUniformLocation(g_prog_skinned, "uSummonFlash"), cp.summon_flash);
            glUniform3f(glGetUniformLocation(g_prog_skinned, "uTouchGlowPos"),
                        g_state.touch_glow_pos.x, g_state.touch_glow_pos.y, g_state.touch_glow_pos.z);
            glUniform1f(glGetUniformLocation(g_prog_skinned, "uTouchGlowStr"), g_state.touch_glow_str);
            glUniform1i(glGetUniformLocation(g_prog_skinned, "uIsSpiritBeast"), (mslot == 2) ? 1 : 0);
            glUniform1f(glGetUniformLocation(g_prog_skinned, "uHitFlash"), 0.0f);
            glUniform4f(glGetUniformLocation(g_prog_skinned, "uAuraRim"), 0.0f, 0.0f, 0.0f, 0.0f);
            glUniform1f(glGetUniformLocation(g_prog_skinned, "uDynLightStr"), 0.0f);
            glUniform1i(glGetUniformLocation(g_prog_skinned, "uImpactInvert"), 0);
            glUniform1i(glGetUniformLocation(g_prog_skinned, "uAlbedoTex"), 0);

            GLint uMatSlotLoc = glGetUniformLocation(g_prog_skinned, "uMatSlot");
            GLint uTileOffLoc = glGetUniformLocation(g_prog_skinned, "uTileOffset");

            Vec3 e_off = eye_uv(cp.eye_tile);
            Vec3 m_off = mouth_uv(cp.mouth_tile);
            const float c_off_y = 0.0f;

            bool use_shiny = (g_state.current_form == 2);
            glActiveTexture(GL_TEXTURE0);

            for (int si = 0; si < mdl.num_submeshes; ++si) {
                const SubmeshGL& sm = mdl.submeshes[si];
                if (!sm.vao || sm.index_count <= 0) continue;

                GLuint tex_id = 0;
                float du = 0.0f, dv = 0.0f;
                if (mslot == 2) {
                    tex_id = g_char_textures[9];
                } else if (sm.mat_slot == 0) {
                    tex_id = g_char_textures[use_shiny ? 5 : 0];
                } else if (sm.mat_slot == 1) {
                    tex_id = g_char_textures[use_shiny ? 6 : 1];
                    dv = c_off_y;
                } else if (sm.mat_slot == 2) {
                    tex_id = g_char_textures[use_shiny ? 7 : 2];
                    du = m_off.x; dv = m_off.y;
                } else if (sm.mat_slot == 3) {
                    tex_id = g_char_textures[use_shiny ? 8 : 3];
                    du = e_off.x; dv = e_off.y;
                }

                glBindTexture(GL_TEXTURE_2D, tex_id);
                glUniform1i(uMatSlotLoc, (mslot == 2) ? 0 : (int)sm.mat_slot);
                glUniform2f(uTileOffLoc, du, dv);
                glBindVertexArray(sm.vao);
                glDrawElements(GL_TRIANGLES, sm.index_count, GL_UNSIGNED_SHORT, nullptr);
            }
        }
    } else if (g_prog_skinned != 0) {
        // Symmetric 2-Combatant Next-Gen Battle Rendering (Player [0] & Opponent [1], All 5 Official Species!)
        glUseProgram(g_prog_skinned);
        glUniformMatrix4fv(glGetUniformLocation(g_prog_skinned, "uVP"), 1, GL_FALSE, vp);
        glUniform3f(glGetUniformLocation(g_prog_skinned, "uEyePos"), eye_pos.x, eye_pos.y, eye_pos.z);
        glUniform3f(glGetUniformLocation(g_prog_skinned, "uLightPos"), key_light.x, key_light.y, key_light.z);
        glUniform3f(glGetUniformLocation(g_prog_skinned, "uTouchGlowPos"), 0.0f, 0.0f, 0.0f);
        glUniform1f(glGetUniformLocation(g_prog_skinned, "uTouchGlowStr"), 0.0f);
        glUniform3f(glGetUniformLocation(g_prog_skinned, "uDynLightPos"),
                    g_state.battle_dyn_light_pos.x, g_state.battle_dyn_light_pos.y, g_state.battle_dyn_light_pos.z);
        glUniform3f(glGetUniformLocation(g_prog_skinned, "uDynLightCol"),
                    g_state.battle_dyn_light_col.x, g_state.battle_dyn_light_col.y, g_state.battle_dyn_light_col.z);
        glUniform1f(glGetUniformLocation(g_prog_skinned, "uDynLightStr"), g_state.battle_dyn_light_str);
        glUniform1i(glGetUniformLocation(g_prog_skinned, "uImpactInvert"), (g_state.battle_impact_frames > 0) ? 1 : 0);
        glUniform1i(glGetUniformLocation(g_prog_skinned, "uAlbedoTex"), 0);

        GLint uModelLoc   = glGetUniformLocation(g_prog_skinned, "uModel");
        GLint uBonesLoc   = glGetUniformLocation(g_prog_skinned, "uBoneMats");
        GLint uMatSlotLoc = glGetUniformLocation(g_prog_skinned, "uMatSlot");
        GLint uTileOffLoc = glGetUniformLocation(g_prog_skinned, "uTileOffset");
        GLint uBeastLoc   = glGetUniformLocation(g_prog_skinned, "uIsSpiritBeast");
        GLint uHitFlLoc   = glGetUniformLocation(g_prog_skinned, "uHitFlash");
        GLint uAuraLoc    = glGetUniformLocation(g_prog_skinned, "uAuraRim");
        GLint uCheekLoc   = glGetUniformLocation(g_prog_skinned, "uCheekGlow");
        GLint uIronLoc    = glGetUniformLocation(g_prog_skinned, "uIronTailGlow");
        GLint uSumFlLoc   = glGetUniformLocation(g_prog_skinned, "uSummonFlash");

        glActiveTexture(GL_TEXTURE0);

        for (int side = 0; side < 2; ++side) {
            const AppState::BattleCombatant& cb = g_state.combatants[side];
            if (cb.summon_scale <= 0.02f) continue;
            int cmslot = get_combatant_model_slot(cb);
            const SkinnedModel& cmdl = g_models[cmslot];
            if (!cmdl.ready) continue;

            float m_cb[16];
            if (side == 0 && cb.species == BSPEC_PIKACHU) {
                build_char_world_matrix(m_cb, g_state.eval_pose.summon_scale * cb.summon_scale);
            } else {
                build_combatant_world_matrix(side, m_cb);
            }
            glUniformMatrix4fv(uModelLoc, 1, GL_FALSE, m_cb);

            float hf = clampf(cb.hit_flash_rem / 0.15f, 0.0f, 1.0f);
            glUniform1f(uHitFlLoc, hf);

            Vec3 rim_c = cb.aura_rim_col;
            float rim_s = cb.aura_rim_str;
            if (rim_s < 0.35f && cb.hp > 0.01f) {
                if (cb.status == BSTATUS_FRZ)      { rim_c = {0.42f, 0.90f, 1.00f}; rim_s = 0.78f; }
                else if (cb.status == BSTATUS_BRN) { rim_c = {1.00f, 0.35f, 0.06f}; rim_s = 0.55f + 0.20f * sinf(g_state.real_time * 10.0f); }
                else if (cb.status == BSTATUS_PAR) { rim_c = {1.00f, 0.86f, 0.18f}; rim_s = 0.50f + 0.25f * sinf(g_state.real_time * 18.0f); }
                else if (cb.status == BSTATUS_PSN) { rim_c = {0.76f, 0.20f, 1.00f}; rim_s = 0.58f + 0.18f * sinf(g_state.real_time * 7.0f); }
            }
            glUniform4f(uAuraLoc, rim_c.x, rim_c.y, rim_c.z, rim_s);
            glUniform1f(uSumFlLoc, (g_state.battle_phase == BPHASE_INTRO && g_state.battle_timer < 0.35f)
                                   ? (1.0f - g_state.battle_timer / 0.35f) * 0.75f : 0.0f);

            if (cb.species == BSPEC_PIKACHU) {
                const float* bmats = (side == 0) ? g_state.gpu_bone_mats : cb.gpu_bone_mats;
                glUniformMatrix4fv(uBonesLoc, cmdl.num_bones, GL_FALSE, bmats);
                glUniform1i(uBeastLoc, 0);
                bool casting_iron = ((g_state.battle_phase == BPHASE_FIRST_ATTACK || g_state.battle_phase == BPHASE_SECOND_ATTACK) &&
                                     g_state.cur_attacker_side == side && g_state.cur_cast_move == UMOVE_IRON_TAIL);
                glUniform1f(uCheekLoc, (side == 0) ? g_state.eval_pose.cheek_glow : 0.35f);
                glUniform1f(uIronLoc, casting_iron ? 1.0f : 0.0f);

                int e_tile = (side == 0) ? ((cb.hit_flash_rem > 0.01f) ? EYE_WINCE : g_state.eval_pose.eye_tile) : cb.eye_row;
                int m_tile = (side == 0) ? g_state.eval_pose.mouth_tile : MOUTH_OPEN_SMILE;
                Vec3 e_off = eye_uv(e_tile);
                Vec3 m_off = mouth_uv(m_tile);
                bool p_shiny = cb.is_shiny;

                for (int si = 0; si < cmdl.num_submeshes; ++si) {
                    const SubmeshGL& sm = cmdl.submeshes[si];
                    if (!sm.vao || sm.index_count <= 0) continue;
                    GLuint tex_id = 0;
                    float du = 0.0f, dv = 0.0f;
                    if (sm.mat_slot == 0)      tex_id = g_char_textures[p_shiny ? 5 : 0];
                    else if (sm.mat_slot == 1) tex_id = g_char_textures[p_shiny ? 6 : 1];
                    else if (sm.mat_slot == 2) { tex_id = g_char_textures[p_shiny ? 7 : 2]; du = m_off.x; dv = m_off.y; }
                    else if (sm.mat_slot == 3) { tex_id = g_char_textures[p_shiny ? 8 : 3]; du = e_off.x; dv = e_off.y; }
                    glBindTexture(GL_TEXTURE_2D, tex_id);
                    glUniform1i(uMatSlotLoc, (int)sm.mat_slot);
                    glUniform2f(uTileOffLoc, du, dv);
                    glBindVertexArray(sm.vao);
                    glDrawElements(GL_TRIANGLES, sm.index_count, GL_UNSIGNED_SHORT, nullptr);
                }
            } else if (cmdl.has_pkma) {
                glUniformMatrix4fv(uBonesLoc, cmdl.num_bones, GL_FALSE, cb.gpu_bone_mats);
                glUniform1i(uBeastLoc, 3);
                glUniform1f(uCheekLoc, 0.0f);
                glUniform1f(uIronLoc, 0.0f);

                int tex_slot = cb.is_shiny ? kSpeciesTable[cb.species].tex_shiny_slot
                                           : kSpeciesTable[cb.species].tex_norm_slot;
                glBindTexture(GL_TEXTURE_2D, g_char_textures[tex_slot]);

                for (int si = 0; si < cmdl.num_submeshes; ++si) {
                    const SubmeshGL& sm = cmdl.submeshes[si];
                    if (!sm.vao || sm.index_count <= 0) continue;
                    if (sm.mat_slot == 4 && cb.eye_row >= 2) continue; // Hide Iris pupil when eyelids closed!
                    float dv = (sm.mat_slot == 3) ? ((float)cb.eye_row * cmdl.pkma_eye_step_v) : 0.0f;
                    if (sm.mat_slot == 4) {
                        glEnable(GL_POLYGON_OFFSET_FILL);
                        glPolygonOffset(-1.0f, -1.0f);
                    }
                    glUniform1i(uMatSlotLoc, (int)sm.mat_slot);
                    glUniform2f(uTileOffLoc, 0.0f, dv);
                    glBindVertexArray(sm.vao);
                    glDrawElements(GL_TRIANGLES, sm.index_count, GL_UNSIGNED_SHORT, nullptr);
                    if (sm.mat_slot == 4) {
                        glDisable(GL_POLYGON_OFFSET_FILL);
                    }
                }
            } else {
                glUniformMatrix4fv(uBonesLoc, cmdl.num_bones, GL_FALSE, cb.gpu_bone_mats);
                glUniform1i(uBeastLoc, 2);
                glUniform1f(uCheekLoc, 0.0f);
                glUniform1f(uIronLoc, 0.0f);
                for (int si = 0; si < cmdl.num_submeshes; ++si) {
                    const SubmeshGL& sm = cmdl.submeshes[si];
                    if (!sm.vao || sm.index_count <= 0) continue;
                    GLuint tex_id = (sm.mat_slot == 0) ? g_char_textures[cb.is_shiny ? 13 : 10]
                                  : ((sm.mat_slot == 1) ? g_char_textures[cb.is_shiny ? 14 : 11]
                                                        : g_char_textures[cb.is_shiny ? 15 : 12]);
                    float dv = (sm.mat_slot == 3) ? clampf((float)cb.eye_row * 0.25f, 0.0f, 0.75f) : 0.0f;
                    glBindTexture(GL_TEXTURE_2D, tex_id);
                    glUniform1i(uMatSlotLoc, (int)sm.mat_slot);
                    glUniform2f(uTileOffLoc, 0.0f, dv);
                    glBindVertexArray(sm.vao);
                    glDrawElements(GL_TRIANGLES, sm.index_count, GL_UNSIGNED_SHORT, nullptr);
                }
            }
        }
    }

    // Opaque 3D Props: Oran Berry & PokéBall!
    if (g_prog_prop != 0 && g_sphere_mesh.vao != 0) {
        glUseProgram(g_prog_prop);
        glBindVertexArray(g_sphere_mesh.vao);
        GLint uPMVP   = glGetUniformLocation(g_prog_prop, "uMVP");
        GLint uPModel = glGetUniformLocation(g_prog_prop, "uModel");
        GLint uPMode  = glGetUniformLocation(g_prog_prop, "uPropMode");
        GLint uColA   = glGetUniformLocation(g_prog_prop, "uColorA");
        GLint uColB   = glGetUniformLocation(g_prog_prop, "uColorB");
        glUniform3f(glGetUniformLocation(g_prog_prop, "uEyePos"), eye_pos.x, eye_pos.y, eye_pos.z);
        glUniform3f(glGetUniformLocation(g_prog_prop, "uLightPos"), key_light.x, key_light.y, key_light.z);
        glUniform1f(glGetUniformLocation(g_prog_prop, "uTime"), g_state.real_time);

        // 1) 3D Juicy Food Prop (0=Oran Berry 蓝橘果, 1=Pecha Berry 粉桃桃果, 2=Sweet Apple 红苹果 + Green Leaf!)
        if (g_state.berry_active && g_state.berry_scale > 0.05f) {
            float food_sc = (g_state.berry_in_hand_idx >= 0) ? 1.0f : fmaxf(0.65f, g_state.char_scale / 0.54f);
            float br = 0.023f * g_state.berry_scale * food_sc;
            float mt[16], ms[16], mm[16], mmvp[16];
            mat4_translate(mt, g_state.berry_pos.x, g_state.berry_pos.y, g_state.berry_pos.z);
            mat4_scale(ms, br, br * 1.08f, br);
            mat4_mul(mm, mt, ms);
            mat4_mul(mmvp, vp, mm);
            glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
            glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
            glUniform1i(uPMode, 0);
            if (g_state.berry_food_kind == 1) { // Pecha Berry (粉嫩桃桃果)
                glUniform4f(uColA, 0.98f, 0.44f, 0.68f, 1.0f);
                glUniform4f(uColB, 1.00f, 0.80f, 0.88f, 1.0f);
            } else if (g_state.berry_food_kind == 2) { // Sweet Apple (脆甜红苹果)
                glUniform4f(uColA, 0.94f, 0.18f, 0.16f, 1.0f);
                glUniform4f(uColB, 1.00f, 0.76f, 0.32f, 1.0f);
            } else { // Oran Berry (经典蓝橘果)
                glUniform4f(uColA, 0.16f, 0.62f, 0.98f, 1.0f);
                glUniform4f(uColB, 0.52f, 0.90f, 1.00f, 1.0f);
            }
            glDrawElements(GL_TRIANGLES, g_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);

            // Cute fresh green calyx/leaf cap on top of the fruit!
            mat4_translate(mt, g_state.berry_pos.x, g_state.berry_pos.y + br * 0.95f, g_state.berry_pos.z);
            mat4_scale(ms, br * 0.52f, br * 0.24f, br * 0.34f);
            mat4_mul(mm, mt, ms);
            mat4_mul(mmvp, vp, mm);
            glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
            glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
            glUniform4f(uColA, 0.22f, 0.82f, 0.30f, 1.0f);
            glUniform4f(uColB, 0.58f, 0.96f, 0.48f, 1.0f);
            glDrawElements(GL_TRIANGLES, g_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
        }

        // 2) 3D Striped Pikachu Play Ball for Throw-and-Fetch ("丢球让他捡回来!")
        if (g_state.fetch_state != FETCH_NONE) {
            float fbr = 0.035f;
            float mt[16], mx[16], my[16], ms[16], t0[16], t1[16], mm[16], mmvp[16];
            mat4_translate(mt, g_state.fetch_ball_pos.x, g_state.fetch_ball_pos.y, g_state.fetch_ball_pos.z);
            mat4_rotate_y(my, g_state.char_yaw + g_state.fetch_ball_spin * 0.35f);
            mat4_rotate_z(mx, g_state.fetch_ball_spin);
            mat4_scale(ms, fbr, fbr, fbr);
            mat4_mul(t0, mt, my);
            mat4_mul(t1, t0, mx);
            mat4_mul(mm, t1, ms);
            mat4_mul(mmvp, vp, mm);
            glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
            glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
            glUniform1i(uPMode, 5);
            glUniform4f(uColA, 1.0f, 0.86f, 0.14f, 1.0f);
            glDrawElements(GL_TRIANGLES, g_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
        }

        if (g_state.pokeball_active) {
            bool is_drop = (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_POKEBALL_DROP);
            float base_r = is_drop ? 0.042f : (0.036f * (g_state.char_scale / 0.54f));
            float pr = base_r * (1.0f - 0.35f * g_state.pokeball_open);
            float mt[16], mr[16], my[16], ms[16], t0[16], t1[16], mm[16], mmvp[16];
            mat4_translate(mt, g_state.pokeball_pos.x, g_state.pokeball_pos.y, g_state.pokeball_pos.z);
            mat4_rotate_y(my, g_state.char_yaw);
            mat4_rotate_z(mr, g_state.pokeball_wobble);
            mat4_scale(ms, pr, pr, pr);
            mat4_mul(t0, mt, my);
            mat4_mul(t1, t0, mr);
            mat4_mul(mm, t1, ms);
            mat4_mul(mmvp, vp, mm);
            glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
            glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
            glUniform1i(uPMode, 1);
            glUniform4f(uColA, 1.0f, 1.0f, 1.0f, 1.0f);
            glDrawElements(GL_TRIANGLES, g_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
        }

        // Action 22: 3 Orbiting Golden Dizzy Stars above Pikachu's Head!
        if (!g_state.battle_active && g_state.current_anim == 21) {
            glUniform1i(uPMode, 2);
            glUniform4f(uColA, 1.0f, 0.88f, 0.24f, 1.0f);
            glUniform4f(uColB, 1.0f, 0.98f, 0.82f, 1.0f);
            for (int k = 0; k < 3; ++k) {
                float a = g_state.real_time * 5.2f + k * (2.0f * PI_F / 3.0f);
                Vec3 sp = v3_add(g_state.zone_head_crown, {cosf(a) * 0.055f, 0.032f, sinf(a) * 0.055f});
                float mt[16], ms[16], mm[16], mmvp[16];
                mat4_translate(mt, sp.x, sp.y, sp.z);
                mat4_scale(ms, 0.009f, 0.009f, 0.0028f);
                mat4_mul(mm, mt, ms);
                mat4_mul(mmvp, vp, mm);
                glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
                glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
                glDrawElements(GL_TRIANGLES, g_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
            }
        }
    }

    // ========================================================================
    // PASS B: Additive Electric VFX, Ground Holo-Pad, Particles & Hover Pearls
    // ========================================================================
    glEnable(GL_BLEND);
    glDepthMask(GL_FALSE);

    if (g_prog_prop != 0) {
        glUseProgram(g_prog_prop);
        GLint uPMVP   = glGetUniformLocation(g_prog_prop, "uMVP");
        GLint uPModel = glGetUniformLocation(g_prog_prop, "uModel");
        GLint uPMode  = glGetUniformLocation(g_prog_prop, "uPropMode");
        GLint uColA   = glGetUniformLocation(g_prog_prop, "uColorA");
        GLint uColB   = glGetUniformLocation(g_prog_prop, "uColorB");

        // (Removed artificial yellow holo-ring beneath Pikachu's feet so Pikachu stands naturally on real surfaces!)
        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
        glBindVertexArray(g_ring_mesh.vao);

        // 1B. Palm-Up Summon Halo & Palm-Down Surface Scan Ring on Tracked Bare Hands!
        if (!mono_phone) {
            for (int h = 0; h < 2; ++h) {
                const HandData& hd = g_state.hands[h];
                if (!hd.tracked) continue;
                float up_prog = clampf(g_state.palm_up_invite_hold[h] / 0.42f, 0.0f, 1.0f);
                float dn_prog = (g_state.palm_down_scan_hold[h] > 0.0f)
                              ? clampf(g_state.palm_down_scan_hold[h] / 0.48f, 0.0f, 1.0f) : 0.0f;
                if (up_prog > 0.08f || dn_prog > 0.08f) {
                    bool is_up = (up_prog >= dn_prog);
                    float prog = is_up ? up_prog : dn_prog;
                    float rad = 0.055f + 0.045f * prog;
                    float mt[16], ms[16], mm[16], mmvp[16];
                    mat4_translate(mt, hd.palm_center.x, hd.palm_center.y, hd.palm_center.z);
                    mat4_scale(ms, rad, 1.0f, rad);
                    mat4_mul(mm, mt, ms);
                    mat4_mul(mmvp, vp, mm);
                    glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
                    glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
                    glUniform1i(uPMode, 3);
                    if (is_up) {
                        glUniform4f(uColA, 1.00f, 0.88f, 0.30f, 0.45f + 0.50f * prog);
                    } else {
                        glUniform4f(uColA, 0.30f, 0.94f, 0.88f, 0.45f + 0.50f * prog);
                    }
                    glDrawElements(GL_TRIANGLES, g_ring_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                }

                // 1B-2. Golden Fingertip Lock-On Focus Halo for 2s Finger-Hold -> Circle Backflip Command!
                float f_prog = hd.point_cmd_armed ? 1.0f
                             : clampf((hd.point_cmd_hold - 0.24f) / fmaxf(0.25f, g_feel.dog_backflip_hold_sec - 0.24f), 0.0f, 1.0f);
                if (f_prog > 0.04f) {
                    Vec3 n_eye = v3_norm(v3_sub(head_center, hd.index_tip));
                    Vec3 ref_u = (fabsf(n_eye.y) < 0.92f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
                    Vec3 x_ax  = v3_norm(v3_cross(ref_u, n_eye));
                    Vec3 z_ax  = v3_cross(x_ax, n_eye);
                    float pulse = hd.point_cmd_armed ? (1.0f + 0.15f * sinf(g_state.real_time * 14.0f)) : 1.0f;
                    float frad  = (hd.point_cmd_armed ? 0.030f : (0.052f - 0.022f * f_prog)) * pulse;
                    float m_basis[16], ms[16], mm[16], mmvp[16];
                    mat4_identity(m_basis);
                    m_basis[0] = x_ax.x; m_basis[4] = n_eye.x; m_basis[8]  = z_ax.x; m_basis[12] = hd.index_tip.x;
                    m_basis[1] = x_ax.y; m_basis[5] = n_eye.y; m_basis[9]  = z_ax.y; m_basis[13] = hd.index_tip.y;
                    m_basis[2] = x_ax.z; m_basis[6] = n_eye.z; m_basis[10] = z_ax.z; m_basis[14] = hd.index_tip.z;
                    mat4_scale(ms, frad, 1.0f, frad);
                    mat4_mul(mm, m_basis, ms);
                    mat4_mul(mmvp, vp, mm);
                    glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
                    glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
                    glUniform1i(uPMode, 3);
                    if (hd.point_cmd_armed) {
                        glUniform4f(uColA, 1.00f, 0.94f, 0.36f, 0.95f);
                    } else {
                        glUniform4f(uColA, 1.00f, 0.80f, 0.24f, 0.35f + 0.55f * f_prog);
                    }
                    glDrawElements(GL_TRIANGLES, g_ring_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                }
            }
        }

        // 1C. Recognized Real-World Furniture Surfaces (100% invisible when idle; only flashes briefly on scan!)
        if (!mono_phone && g_state.spatial_pet_mode && g_quad_mesh.vao != 0) {
            glBindVertexArray(g_quad_mesh.vao);
            glUniform1i(uPMode, 4);
            for (int pi = 1; pi < MAX_PLATFORMS; ++pi) {
                const EnvPlatform& pl = g_state.platforms[pi];
                if (!pl.active) continue;
                float alpha = clampf(pl.reveal_glow * 0.45f, 0.0f, 0.55f);
                if (alpha < 0.02f) continue;

                float mt[16], my[16], mx[16], ms[16], t0[16], t1[16], mm[16], mmvp[16];
                mat4_translate(mt, pl.center.x, pl.center.y + 0.003f, pl.center.z);
                mat4_rotate_y(my, pl.yaw);
                mat4_rotate_x(mx, -PI_F * 0.5f); // Rotate XY quad onto horizontal XZ surface!
                mat4_scale(ms, pl.half_x * 2.0f, pl.half_z * 2.0f, 1.0f);
                mat4_mul(t0, mt, my);
                mat4_mul(t1, t0, mx);
                mat4_mul(mm, t1, ms);
                mat4_mul(mmvp, vp, mm);

                glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
                glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
                if (pl.kind == PLAT_HIGH) { // Brief Desk / Table Scan Confirmation
                    glUniform4f(uColA, 0.36f, 0.86f, 1.00f, alpha);
                    glUniform4f(uColB, 0.82f, 0.96f, 1.00f, alpha);
                } else { // Brief Chair / Bed Scan Confirmation
                    glUniform4f(uColA, 0.32f, 0.96f, 0.72f, alpha);
                    glUniform4f(uColB, 0.82f, 1.00f, 0.92f, alpha);
                }
                glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
            }
            glBindVertexArray(g_ring_mesh.vao);
        }

        // 2. Additive 3D Jagged Lightning Bolts, Electro Ball, Shockwave & Particles!
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        glUniform1i(uPMode, 2);

        if (g_state.shockwave_prog >= 0.0f) {
            float sr = (0.06f + g_state.shockwave_prog * 0.42f) * (g_state.char_scale / 0.54f);
            float a = (1.0f - g_state.shockwave_prog) * 0.85f;
            float m_pad[16], m_sc[16], m_sm[16], m_smvp[16];
            build_char_world_matrix(m_pad, 1.0f / g_state.char_scale);
            mat4_scale(m_sc, sr, 1.0f, sr);
            mat4_mul(m_sm, m_pad, m_sc);
            mat4_mul(m_smvp, vp, m_sm);
            glUniformMatrix4fv(uPMVP, 1, GL_FALSE, m_smvp);
            glUniformMatrix4fv(uPModel, 1, GL_FALSE, m_sm);
            glUniform4f(uColA, 1.00f, 0.88f, 0.25f, a);
            glUniform4f(uColB, 1.00f, 1.00f, 0.90f, a);
            glDrawElements(GL_TRIANGLES, g_ring_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
        }

        // 3D Jagged Lightning Segments
        glBindVertexArray(g_cyl_mesh.vao);
        for (int bi = 0; bi < MAX_LIGHTNING; ++bi) {
            const LightningBolt& b = g_state.bolts[bi];
            if (!b.active) continue;
            float alpha = 1.0f - (b.life / b.max_life);
            glUniform4f(uColA, 1.00f, 0.90f, 0.30f, alpha);
            glUniform4f(uColB, 1.00f, 1.00f, 1.00f, alpha);
            for (int k = 0; k < BOLT_PTS - 1; ++k) {
                float m_seg[16], m_sc[16], m_m[16], m_mvp[16];
                float len = mat4_from_segment(m_seg, b.pts[k], b.pts[k + 1]);
                if (len < 1e-4f) continue;
                float thick = 0.0038f * (1.0f - 0.55f * ((float)k / BOLT_PTS));
                mat4_scale(m_sc, thick, len, thick);
                mat4_mul(m_m, m_seg, m_sc);
                mat4_mul(m_mvp, vp, m_m);
                glUniformMatrix4fv(uPMVP, 1, GL_FALSE, m_mvp);
                glUniformMatrix4fv(uPModel, 1, GL_FALSE, m_m);
                glDrawElements(GL_TRIANGLES, g_cyl_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
            }
        }

        // 3D Electro Ball, Volt Tackle Aura & Floating Particles
        glBindVertexArray(g_joint_sphere_mesh.vao);
        if (g_state.eball_active) {
            float mt[16], ms[16], mm[16], mmvp[16];
            mat4_translate(mt, g_state.eball_pos.x, g_state.eball_pos.y, g_state.eball_pos.z);
            float r = g_state.eball_radius * (1.0f + 0.14f * sinf(g_state.real_time * 32.0f));
            mat4_scale(ms, r, r, r);
            mat4_mul(mm, mt, ms);
            mat4_mul(mmvp, vp, mm);
            glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
            glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
            glUniform4f(uColA, 1.00f, 0.86f, 0.22f, 0.88f);
            glUniform4f(uColB, 0.65f, 0.98f, 1.00f, 0.88f);
            glDrawElements(GL_TRIANGLES, g_joint_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
        }

        if (!g_state.battle_active && g_state.current_anim == 9) { // Volt Tackle Golden Shield!
            float mt[16], ms[16], mm[16], mmvp[16];
            mat4_translate(mt, g_state.zone_belly.x, g_state.zone_belly.y, g_state.zone_belly.z);
            float r = 0.17f * (g_state.char_scale / 0.54f);
            mat4_scale(ms, r, r * 0.9f, r * 1.25f);
            mat4_mul(mm, mt, ms);
            mat4_mul(mmvp, vp, mm);
            glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
            glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
            glUniform4f(uColA, 1.00f, 0.78f, 0.16f, 0.34f);
            glUniform4f(uColB, 1.00f, 0.98f, 0.72f, 0.34f);
            glDrawElements(GL_TRIANGLES, g_joint_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
        }

        for (int pi = 0; pi < MAX_PARTICLES; ++pi) {
            const FloatingParticle& pt = g_state.particles[pi];
            if (!pt.active) continue;
            float u = pt.life / pt.max_life;
            float a = sinf(u * PI_F);
            float mt[16], ms[16], mm[16], mmvp[16];
            mat4_translate(mt, pt.pos.x, pt.pos.y, pt.pos.z);
            mat4_scale(ms, pt.size, pt.size, pt.size);
            mat4_mul(mm, mt, ms);
            mat4_mul(mmvp, vp, mm);
            glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
            glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
            if (pt.kind == 1) { // Pink/Coral Heart Glow
                glUniform4f(uColA, 1.00f, 0.42f, 0.62f, a * 0.90f);
                glUniform4f(uColB, 1.00f, 0.85f, 0.90f, a * 0.90f);
            } else if (pt.kind == 2) { // Sleepy Lavender-Blue Zzz Bubble
                glUniform4f(uColA, 0.56f, 0.78f, 1.00f, a * 0.75f);
                glUniform4f(uColB, 0.92f, 0.96f, 1.00f, a * 0.75f);
            } else { // Golden Sparkle
                glUniform4f(uColA, 1.00f, 0.88f, 0.30f, a * 0.92f);
                glUniform4f(uColB, 1.00f, 1.00f, 0.92f, a * 0.92f);
            }
            glDrawElements(GL_TRIANGLES, g_joint_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
        }

        // ====================================================================
        // 2B. Next-Gen Console-Grade Battle Arena, Decals, 6 Flagship 3-Stage
        //     Ultimates, 4 Physical 3D Status Ailments & Floating HP Gauges!
        // ====================================================================
        if (g_state.battle_active) {
            if (g_prog_battle_vfx != 0) {
                glUseProgram(g_prog_battle_vfx);
                GLint uVVP    = glGetUniformLocation(g_prog_battle_vfx, "uVP");
                GLint uVModel = glGetUniformLocation(g_prog_battle_vfx, "uModel");
                GLint uVInst  = glGetUniformLocation(g_prog_battle_vfx, "uUseInstancing");
                GLint uVMode  = glGetUniformLocation(g_prog_battle_vfx, "uVfxMode");
                GLint uVParA  = glGetUniformLocation(g_prog_battle_vfx, "uParamA");
                GLint uVColA  = glGetUniformLocation(g_prog_battle_vfx, "uColorA");
                GLint uVColB  = glGetUniformLocation(g_prog_battle_vfx, "uColorB");
                GLint uVEye   = glGetUniformLocation(g_prog_battle_vfx, "uEyePos");
                GLint uVTime  = glGetUniformLocation(g_prog_battle_vfx, "uTime");

                glUniformMatrix4fv(uVVP, 1, GL_FALSE, vp);
                glUniform1i(uVInst, 0);
                glUniform3f(uVEye, eye_pos.x, eye_pos.y, eye_pos.z);
                glUniform1f(uVTime, g_state.battle_sim_time);

                auto draw_horiz_quad = [&](Vec3 pos, float yaw_rad, float sx, float sz) {
                    float mt[16], my[16], mx[16], ms[16], t0[16], t1[16], mm[16];
                    mat4_translate(mt, pos.x, pos.y, pos.z);
                    mat4_rotate_y(my, yaw_rad);
                    mat4_rotate_x(mx, -PI_F * 0.5f);
                    mat4_scale(ms, sx, sz, 1.0f);
                    mat4_mul(t0, mt, my);
                    mat4_mul(t1, t0, mx);
                    mat4_mul(mm, t1, ms);
                    glUniformMatrix4fv(uVModel, 1, GL_FALSE, mm);
                    glBindVertexArray(g_quad_mesh.vao);
                    glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                };

                auto draw_seg_vfx = [&](const MeshGL& mesh, Vec3 a, Vec3 b, float rx, float rz, float spin_y) {
                    if (mesh.vao == 0) return;
                    float m_seg[16], m_ry[16], m_sc[16], m_t0[16], m_out[16];
                    float len = mat4_from_segment(m_seg, a, b);
                    if (len < 1e-4f) return;
                    mat4_rotate_y(m_ry, spin_y);
                    mat4_scale(m_sc, rx, len, rz);
                    mat4_mul(m_t0, m_seg, m_ry);
                    mat4_mul(m_out, m_t0, m_sc);
                    glUniformMatrix4fv(uVModel, 1, GL_FALSE, m_out);
                    glBindVertexArray(mesh.vao);
                    glDrawElements(GL_TRIANGLES, mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                };

                auto draw_sphere_vfx = [&](const MeshGL& mesh, Vec3 pos, float rx, float ry, float rz, float spin_y) {
                    if (mesh.vao == 0) return;
                    float mt[16], my[16], ms[16], t0[16], mm[16];
                    mat4_translate(mt, pos.x, pos.y, pos.z);
                    mat4_rotate_y(my, spin_y);
                    mat4_scale(ms, rx, ry, rz);
                    mat4_mul(t0, mt, my);
                    mat4_mul(mm, t0, ms);
                    glUniformMatrix4fv(uVModel, 1, GL_FALSE, mm);
                    glBindVertexArray(mesh.vao);
                    glDrawElements(GL_TRIANGLES, mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                };

                // B1. Translucent Holographic Battle Arena Boundary Energy Ring (Preserves Pure Black AR Passthrough!)
                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                {
                    Vec3 arena_c = v3_lerp(g_state.combatants[0].home_pos, g_state.combatants[1].home_pos, 0.5f);
                    arena_c.y = g_state.battle_ground_y + 0.002f;
                    float ayaw = atan2f(g_state.battle_fwd.x, g_state.battle_fwd.z);
                    glUniform1i(uVMode, 0);
                    glUniform4f(uVParA, 0.68f, 0.0f, 0.0f, 0.0f);
                    glUniform4f(uVColA, 0.22f, 0.86f, 1.00f, 1.0f);
                    glUniform4f(uVColB, 1.00f, 0.86f, 0.32f, 1.0f);
                    draw_horiz_quad(arena_c, ayaw, 1.85f, 2.25f);
                }

                // B2. 5 Signature 3s-Fading Ground Decals ('大' Magma Brand, Puddle, Lightning Cracks, Leaf Halo, Crater)
                for (int di = 0; di < MAX_DECALS; ++di) {
                    const BattleGroundDecal& dc = g_state.battle_decals[di];
                    if (!dc.active) continue;
                    float fade = 1.0f - smoothstepf(0.50f, 1.0f, dc.life / fmaxf(0.1f, dc.max_life));
                    if (dc.kind == 10 || dc.kind == 12 || dc.kind == 13) {
                        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                    } else {
                        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                    }
                    glUniform1i(uVMode, dc.kind);
                    glUniform4f(uVParA, fade, dc.life, (float)di * 1.7f, 0.0f);
                    draw_horiz_quad(dc.pos, dc.yaw, dc.radius * 2.0f, dc.radius * 2.0f);
                }

                // B3. Active 6 Flagship 3-Stage Skill Shaders & GPU-Instanced / Midpoint-Displacement Meshes!
                if (g_state.battle_phase == BPHASE_FIRST_ATTACK || g_state.battle_phase == BPHASE_SECOND_ATTACK) {
                    int atk_s = g_state.cur_attacker_side;
                    int def_s = g_state.cur_defender_side;
                    const AppState::BattleCombatant& atk = g_state.combatants[atk_s];
                    const AppState::BattleCombatant& def = g_state.combatants[def_s];
                    float t   = g_state.battle_timer;
                    int   mv  = g_state.cur_cast_move;

                    Vec3 atk_mouth  = atk.mouth_world;
                    Vec3 atk_ground = atk.ground_world;
                    Vec3 def_hit    = def.hit_world;
                    Vec3 def_ground = def.ground_world;
                    Vec3 beam_vec   = v3_sub(def_hit, atk_mouth);
                    float beam_len  = fmaxf(0.25f, v3_len(beam_vec));
                    Vec3 beam_dir   = v3_scale(beam_vec, 1.0f / beam_len);
                    Vec3 ref_u      = (fabsf(beam_dir.y) < 0.90f) ? Vec3{0.0f, 1.0f, 0.0f} : Vec3{1.0f, 0.0f, 0.0f};
                    Vec3 wall_right = v3_norm(v3_cross(beam_dir, ref_u));
                    Vec3 wall_up    = v3_norm(v3_cross(wall_right, beam_dir));

                    glBlendFunc(GL_SRC_ALPHA, GL_ONE);

                    switch (mv) {
                        case UMOVE_FIRE_BLAST: {
                            Vec3 burst_pt = v3_sub(def_hit, v3_scale(beam_dir, fminf(0.55f, beam_len * 0.42f)));
                            if (t < 0.35f) {
                                // Stage 1 (0.00-0.35s): Multi-Layer FBM Solar Plasma Orb condensing & shooting forward!
                                float u = t / 0.35f;
                                Vec3 orb_p = (u < 0.45f) ? atk_mouth : v3_lerp(atk_mouth, burst_pt, (u - 0.45f) / 0.55f);
                                float rad  = 0.045f + 0.115f * smoothstepf(0.0f, 0.55f, u);
                                glUniform1i(uVMode, 1);
                                glUniform4f(uVParA, 0.98f, u, 0.0f, 0.0f);
                                draw_sphere_vfx(g_sphere_mesh, orb_p, rad, rad, rad, t * 8.0f);
                            } else if (t < 0.95f) {
                                // Stage 2 (0.35-0.95s): 5-Pillar 3D Kanji '大' Spinning Flame Wall Slamming Target!
                                float u = (t - 0.35f) / 0.60f;
                                Vec3 wc = v3_lerp(burst_pt, def_hit, smoothstepf(0.0f, 0.88f, u));
                                float spin = (1.0f - smoothstepf(0.0f, 0.92f, u)) * 2.0f * PI_F;
                                float cs = cosf(spin), ss = sinf(spin);
                                float S = 0.38f * smoothstepf(0.0f, 0.22f, u);
                                auto kanji_pt = [&](float kx, float ky) -> Vec3 {
                                    float rx = kx * cs - ky * ss;
                                    float ry = kx * ss + ky * cs;
                                    return v3_add(wc, v3_add(v3_scale(wall_right, rx * S), v3_scale(wall_up, ry * S)));
                                };
                                const float strokes[5][4] = {
                                    {-0.76f,  0.18f,  0.76f,  0.18f}, // 1. Horizontal bar '一'
                                    { 0.00f,  0.82f, -0.14f,  0.06f}, // 2. Upper center sweep '丿'
                                    {-0.14f,  0.06f, -0.74f, -0.78f}, // 3. Lower-left sweep
                                    {-0.02f,  0.18f,  0.34f, -0.30f}, // 4. Upper-right sweep '捺'
                                    { 0.34f, -0.30f,  0.78f, -0.78f}  // 5. Lower-right sweep
                                };
                                glUniform1i(uVMode, 1);
                                for (int si = 0; si < 5; ++si) {
                                    Vec3 pA = kanji_pt(strokes[si][0], strokes[si][1]);
                                    Vec3 pB = kanji_pt(strokes[si][2], strokes[si][3]);
                                    glUniform4f(uVParA, 0.98f, u, (float)si * 1.3f, 1.0f);
                                    draw_seg_vfx(g_cyl_mesh, pA, pB, 0.048f, 0.048f, t * 6.0f);
                                    glUniform4f(uVParA, 0.96f, u, (float)si * 1.3f, 0.0f);
                                    draw_sphere_vfx(g_sphere_mesh, pA, 0.052f, 0.052f, 0.052f, 0.0f);
                                    draw_sphere_vfx(g_sphere_mesh, pB, 0.052f, 0.052f, 0.052f, 0.0f);
                                }
                            } else {
                                // Stage 3 (0.95-1.58s): Searing Solar Blast Dome + 150 Embers + '大' Ground Brand!
                                float st = clampf((t - 0.95f) / 0.55f, 0.0f, 1.0f);
                                float rad = 0.14f + st * 0.48f;
                                glUniform1i(uVMode, 1);
                                glUniform4f(uVParA, (1.0f - st) * 0.92f, st, 3.1f, 0.0f);
                                draw_sphere_vfx(g_sphere_mesh, def_hit, rad, rad, rad, t * 5.0f);
                            }
                            break;
                        }

                        case UMOVE_HYDRO_PUMP: {
                            if (t < 0.30f) {
                                // Stage 1 (0.00-0.30s): High-Speed Inward-Contracting Cyan Water Pressure Rings!
                                float u = t / 0.30f;
                                glUniform1i(uVMode, 2);
                                for (int r = 0; r < 3; ++r) {
                                    float ph = fmodf(u * 2.2f + r * 0.33f, 1.0f);
                                    float rad = 0.24f * (1.0f - ph) + 0.03f;
                                    Vec3 rp = v3_add(atk_mouth, v3_scale(beam_dir, 0.04f + r * 0.045f));
                                    glUniform4f(uVParA, sinf(ph * PI_F) * 0.92f, ph, (float)r, 0.0f);
                                    draw_seg_vfx(g_cyl_mesh, rp, v3_add(rp, v3_scale(beam_dir, 0.018f)), rad, rad, t * 10.0f);
                                }
                            } else if (t < 1.10f) {
                                // Stage 2 (0.30-1.10s): Fresnel Water Core + 2 Counter-Rotating Voronoi Foam Spirals!
                                float u   = (t - 0.30f) / 0.80f;
                                float ext = clampf((t - 0.30f) / 0.14f, 0.0f, 1.0f);
                                Vec3 tip  = v3_lerp(atk_mouth, def_hit, ext);
                                float fade = 1.0f - smoothstepf(0.86f, 1.0f, u);
                                float core_r = (0.068f + 0.010f * sinf(t * 42.0f));

                                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                                glUniform1i(uVMode, 2);
                                glUniform4f(uVParA, 0.94f * fade, u, 0.0f, 1.0f);
                                draw_seg_vfx(g_cyl_mesh, atk_mouth, tip, core_r, core_r, t * 12.0f);

                                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                                draw_sphere_vfx(g_sphere_mesh, tip, core_r * 1.65f, core_r * 1.65f, core_r * 1.65f, -t * 14.0f);

                                // Twin Counter-Winding, Counter-Rotating Voronoi Foam Spirals!
                                glUniform1i(uVMode, 3);
                                glUniform4f(uVParA, 0.95f * fade, u, 1.0f, 0.0f);
                                draw_seg_vfx(g_spiral_ribbon_mesh, atk_mouth, tip,  0.118f, 0.118f,  t * 16.0f);
                                draw_seg_vfx(g_spiral_ribbon_mesh, atk_mouth, tip, -0.118f, 0.118f, -t * 16.0f);
                            } else {
                                // Stage 3 (1.10-1.65s): 3 Concentric Expanding Water Shockwave Rings!
                                float st = clampf((t - 1.10f) / 0.52f, 0.0f, 1.0f);
                                glUniform1i(uVMode, 2);
                                for (int r = 0; r < 3; ++r) {
                                    float ru = clampf((st - r * 0.14f) / 0.72f, 0.0f, 1.0f);
                                    if (ru <= 0.01f || ru >= 0.99f) continue;
                                    float rad = 0.10f + ru * 0.62f;
                                    Vec3 rp = v3_add(def_ground, {0.0f, 0.02f + r * 0.03f, 0.0f});
                                    glUniform4f(uVParA, (1.0f - ru) * 0.88f, ru, (float)r, 1.0f);
                                    draw_seg_vfx(g_cyl_mesh, rp, v3_add(rp, {0.0f, 0.035f, 0.0f}), rad, rad, t * 6.0f);
                                }
                            }
                            break;
                        }

                        case UMOVE_THUNDERBOLT: {
                            if (t < 0.35f) {
                                float u = t / 0.35f;
                                float r = 0.06f + 0.08f * sinf(u * PI_F);
                                glUniform1i(uVMode, 4);
                                glUniform4f(uVParA, 0.85f * sinf(u * PI_F), u, 0.0f, 0.0f);
                                draw_sphere_vfx(g_sphere_mesh, atk.hit_world, r, r, r, t * 20.0f);
                            } else if (t < 1.10f) {
                                // Stage 2 (0.35-1.10s): 30ms 3D Midpoint-Displacement Primary Bolt + 4 Forked Sub-Arcs!
                                float u = (t - 0.35f) / 0.75f;
                                float fade = 1.0f - smoothstepf(0.85f, 1.0f, u);
                                float m_ident[16];
                                mat4_identity(m_ident);
                                glUniformMatrix4fv(uVModel, 1, GL_FALSE, m_ident);
                                glUniform1i(uVMode, 4);
                                for (int a = 0; a < 5; ++a) {
                                    glUniform4f(uVParA, (a == 0 ? 1.0f : 0.85f) * fade, u, (float)a, 0.0f);
                                    draw_dynamic_bolt_arc(g_state.thunder_arcs[a], eye_pos);
                                }
                                float flash_r = 0.14f + 0.04f * sinf(t * 65.0f);
                                glUniform4f(uVParA, 0.90f * fade, u, 0.0f, 0.0f);
                                draw_sphere_vfx(g_sphere_mesh, def_hit, flash_r, flash_r, flash_r, t * 30.0f);
                            } else {
                                // Stage 3 (1.10-1.62s): Expanding Sawtooth Electric Current Ring!
                                float st = clampf((t - 1.10f) / 0.48f, 0.0f, 1.0f);
                                float rad = 0.18f + st * 0.76f;
                                glUniform1i(uVMode, 4);
                                glUniform4f(uVParA, (1.0f - st) * 0.96f, st, 0.0f, 1.0f);
                                draw_horiz_quad(v3_add(def_ground, {0.0f, 0.018f, 0.0f}), t * 3.0f, rad * 2.0f, rad * 2.0f);
                            }
                            break;
                        }

                        case UMOVE_LEAF_STORM: {
                            if (t < 0.35f) {
                                // Stage 1 (0.00-0.35s): Rising Emerald Wind-Pressure Vortex Rings!
                                float u = t / 0.35f;
                                glUniform1i(uVMode, 6);
                                glUniform4f(uVColA, 0.10f, 0.94f, 0.44f, 1.0f);
                                glUniform4f(uVColB, 0.86f, 1.00f, 0.76f, 1.0f);
                                for (int r = 0; r < 3; ++r) {
                                    float ry = u * 0.42f + r * 0.12f;
                                    float rad = 0.22f + r * 0.08f + u * 0.12f;
                                    Vec3 p0 = v3_add(atk_ground, {0.0f, ry, 0.0f});
                                    glUniform4f(uVParA, sinf(u * PI_F) * 0.90f, u, (float)r, 0.0f);
                                    draw_seg_vfx(g_spiral_ribbon_mesh, p0, v3_add(p0, {0.0f, 0.24f, 0.0f}), rad, rad, t * 14.0f + r * 2.1f);
                                }
                            } else {
                                // Stage 2 & 3 (0.35-1.70s): Hardware GPU-Instanced 140 Glowing-Vein Diamond Razor Leaves!
                                float fade = (t < 1.15f) ? 0.98f : (1.0f - clampf((t - 1.15f) / 0.52f, 0.0f, 1.0f));
                                if (g_state.leaf_inst_count > 0 && g_leaf_inst_mesh.vao != 0 && g_leaf_inst_vbo != 0) {
                                    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                                    glBindBuffer(GL_ARRAY_BUFFER, g_leaf_inst_vbo);
                                    glBufferSubData(GL_ARRAY_BUFFER, 0,
                                                    g_state.leaf_inst_count * 16 * sizeof(float),
                                                    g_state.leaf_inst_mats);
                                    glBindBuffer(GL_ARRAY_BUFFER, 0);
                                    glUniform1i(uVInst, 1);
                                    glUniform1i(uVMode, 5);
                                    glUniform4f(uVParA, fade, t, 0.0f, 0.0f);
                                    glBindVertexArray(g_leaf_inst_mesh.vao);
                                    glDrawElementsInstanced(GL_TRIANGLES, g_leaf_inst_mesh.index_count,
                                                            GL_UNSIGNED_SHORT, nullptr, g_state.leaf_inst_count);
                                    glUniform1i(uVInst, 0);
                                }
                                // 3 Translucent Emerald Wind-Blade Spiral Ribbons Wrapping the Funnel Tornado!
                                if (t < 1.15f) {
                                    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                                    float u = (t - 0.35f) / 0.80f;
                                    Vec3 fc = v3_lerp(atk_ground, def_ground, smoothstepf(0.05f, 0.92f, u));
                                    Vec3 ft = v3_add(fc, {0.0f, 0.88f, 0.0f});
                                    glUniform1i(uVMode, 6);
                                    glUniform4f(uVColA, 0.12f, 0.95f, 0.48f, 1.0f);
                                    glUniform4f(uVColB, 0.88f, 1.00f, 0.80f, 1.0f);
                                    for (int w = 0; w < 3; ++w) {
                                        float rad = 0.28f + 0.14f * w;
                                        glUniform4f(uVParA, 0.78f, u, (float)w, 0.0f);
                                        draw_seg_vfx(g_spiral_ribbon_mesh, fc, ft, rad, rad, -t * 15.0f + w * (2.0f * PI_F / 3.0f));
                                    }
                                }
                            }
                            break;
                        }

                        case UMOVE_DRACO_METEOR: {
                            // Stage 1 (0.00-0.45s): Ascending Crimson-Violet Dragon Soul Energy Orb!
                            if (t < 0.45f) {
                                float u = clampf(t / 0.38f, 0.0f, 1.0f);
                                Vec3 soul_p = v3_lerp(atk_mouth, g_state.draco_rift_pos, u * u);
                                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                                glUniform1i(uVMode, 8);
                                glUniform4f(uVParA, (1.0f - smoothstepf(0.80f, 1.0f, u)) * 0.98f, u, 0.5f, 1.0f);
                                draw_sphere_vfx(g_sphere_mesh, soul_p, 0.09f, 0.14f, 0.09f, t * 12.0f);
                            }
                            // Overhead Rotating Dark-Purple Dimensional Space Rift Vortex!
                            if (g_state.draco_rift_scale > 0.01f) {
                                glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                                glUniform1i(uVMode, 7);
                                glUniform4f(uVParA, clampf(g_state.draco_rift_scale / 0.50f, 0.0f, 1.0f), t, 0.0f, 0.0f);
                                float d = g_state.draco_rift_scale * 2.15f;
                                draw_horiz_quad(g_state.draco_rift_pos, 0.0f, d, d);
                            }
                            // Stage 2 & 3 (0.45-1.95s): 8 Giant Meteors (Volcanic Rock Core + FBM Dragon-Flame Cone + Wake Ribbon)!
                            for (int m = 0; m < MAX_METEORS; ++m) {
                                const DracoMeteorUnit& mu = g_state.draco_meteors[m];
                                if (!mu.spawned) continue;
                                if (!mu.impacted) {
                                    Vec3 mdir = v3_norm(v3_sub(mu.target_p, mu.start_p));
                                    Vec3 tail_end = v3_sub(mu.cur_p, v3_scale(mdir, 0.44f));
                                    Vec3 wake_end = v3_lerp(mu.cur_p, mu.start_p, 0.65f);

                                    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                                    glUniform1i(uVMode, 8);
                                    glUniform4f(uVParA, 1.0f, mu.prog, (float)m * 2.3f, 0.0f);
                                    draw_sphere_vfx(g_icosa_mesh, mu.cur_p, 0.076f, 0.076f, 0.076f, t * 14.0f + m);

                                    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                                    glUniform4f(uVParA, 0.94f, mu.prog, (float)m * 2.3f, 1.0f);
                                    draw_seg_vfx(g_cyl_mesh, mu.cur_p, tail_end, 0.088f, 0.088f, t * 10.0f + m);

                                    glUniform1i(uVMode, 6);
                                    glUniform4f(uVColA, 0.72f, 0.12f, 0.96f, 1.0f);
                                    glUniform4f(uVColB, 1.00f, 0.56f, 0.14f, 1.0f);
                                    glUniform4f(uVParA, 0.78f, mu.prog, (float)m, 0.0f);
                                    draw_seg_vfx(g_spiral_ribbon_mesh, mu.cur_p, wake_end, 0.065f, 0.065f, -t * 14.0f + m);
                                } else {
                                    float imp_t = t - (0.45f + m * 0.090f + 0.34f);
                                    if (imp_t >= 0.0f && imp_t < 0.28f) {
                                        float iu = imp_t / 0.28f;
                                        float rad = 0.10f + iu * 0.38f;
                                        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                                        glUniform1i(uVMode, 1);
                                        glUniform4f(uVParA, (1.0f - iu) * 0.90f, iu, (float)m, 0.0f);
                                        draw_horiz_quad(v3_add(mu.target_p, {0.0f, 0.015f, 0.0f}), m * 1.1f, rad * 2.0f, rad * 2.0f);
                                    }
                                }
                            }
                            break;
                        }

                        case UMOVE_PSYCHIC: {
                            if (t < 0.35f) {
                                // Stage 1 (0.00-0.35s): 3 Expanding Magenta Telekinetic Head Ripples!
                                float u = t / 0.35f;
                                glUniform1i(uVMode, 9);
                                for (int r = 0; r < 3; ++r) {
                                    float ru = clampf((u - r * 0.20f) / 0.75f, 0.0f, 1.0f);
                                    if (ru <= 0.01f) continue;
                                    float d = (0.12f + ru * 0.45f) * 2.0f;
                                    float mm[16];
                                    mat4_billboard_facing(mm, atk.head_world, head_center, cur_head_up, d * 0.5f, d * 0.5f);
                                    glUniformMatrix4fv(uVModel, 1, GL_FALSE, mm);
                                    glUniform4f(uVParA, (1.0f - ru) * 0.95f, ru, (float)r, 1.0f);
                                    glBindVertexArray(g_quad_mesh.vao);
                                    glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                                }
                            } else if (t < 1.32f) {
                                // Stage 2 & 3 (0.35-1.32s): Chromatic-Dispersion Sphere + 3 Cross-Axis Holo Protractor Rings!
                                float grow = smoothstepf(0.35f, 0.50f, t);
                                float impl = (t >= 1.15f) ? (1.0f - smoothstepf(1.15f, 1.29f, t) * 0.84f) : 1.0f;
                                float sc   = grow * impl;
                                Vec3 pc    = def.hit_world;

                                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                                glUniform1i(uVMode, 9);
                                glUniform4f(uVParA, 0.92f, t, 0.0f, 0.0f);
                                draw_sphere_vfx(g_sphere_mesh, pc, 0.34f * sc, 0.34f * sc, 0.34f * sc, t * 4.0f);

                                // 3 Orthogonal Gyroscopic Graduated Holographic Rings!
                                const float tilts[3][2] = {{0.62f, 0.20f}, {-0.78f, 1.05f}, {1.28f, -0.55f}};
                                const float spds[3]     = {5.4f, -6.2f, 4.8f};
                                glBindVertexArray(g_quad_mesh.vao);
                                for (int r = 0; r < 3; ++r) {
                                    float mt[16], mx[16], mz[16], my[16], ms[16], a0[16], a1[16], a2[16], mm[16];
                                    mat4_translate(mt, pc.x, pc.y, pc.z);
                                    mat4_rotate_x(mx, tilts[r][0]);
                                    mat4_rotate_z(mz, tilts[r][1]);
                                    mat4_rotate_y(my, t * spds[r]);
                                    float d = (0.76f + r * 0.06f) * sc;
                                    mat4_scale(ms, d, d, 1.0f);
                                    mat4_mul(a0, mt, mx);
                                    mat4_mul(a1, a0, mz);
                                    mat4_mul(a2, a1, my);
                                    mat4_mul(mm, a2, ms);
                                    glUniformMatrix4fv(uVModel, 1, GL_FALSE, mm);
                                    glUniform4f(uVParA, 0.96f, t, (float)r, 1.0f);
                                    glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                                }
                            }
                            if (t >= 1.22f) {
                                float su = clampf((t - 1.22f) / 0.40f, 0.0f, 1.0f);
                                float d  = (0.20f + su * 1.15f);
                                glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                                glUniform1i(uVMode, 9);
                                glUniform4f(uVParA, (1.0f - su) * 0.96f, su, 2.0f, 1.0f);
                                draw_horiz_quad(v3_add(def_ground, {0.0f, 0.02f, 0.0f}), t * 4.0f, d, d);
                            }
                            break;
                        }

                        case UMOVE_FLAMETHROWER: {
                            if (t > 0.28f && t < 1.12f) {
                                float ext = clampf((t - 0.28f) / 0.18f, 0.0f, 1.0f);
                                float fade = 1.0f - smoothstepf(0.95f, 1.12f, t);
                                glUniform1i(uVMode, 1);
                                glUniform4f(uVParA, 0.92f * fade, t, 0.7f, 1.0f);
                                draw_seg_vfx(g_cyl_mesh, atk_mouth, v3_lerp(atk_mouth, def_hit, ext), 0.058f, 0.058f, t * 14.0f);
                            }
                            break;
                        }

                        case UMOVE_ICE_BEAM: {
                            if (t > 0.28f && t < 1.10f) {
                                float ext = clampf((t - 0.28f) / 0.16f, 0.0f, 1.0f);
                                float fade = 1.0f - smoothstepf(0.92f, 1.10f, t);
                                glUniform1i(uVMode, 2);
                                glUniform4f(uVParA, 0.94f * fade, t, 2.0f, 1.0f);
                                draw_seg_vfx(g_cyl_mesh, atk_mouth, v3_lerp(atk_mouth, def_hit, ext), 0.046f, 0.046f, t * 18.0f);
                            }
                            break;
                        }

                        default:
                            break;
                    }
                }

                // B4. 4 Physical 3D Status Ailment Entities (BRN Flames, FRZ Ice Crystal Shell, PAR Arcs, PSN Bubbles)!
                for (int s = 0; s < 2; ++s) {
                    const AppState::BattleCombatant& cb = g_state.combatants[s];
                    if (cb.hp <= 0.01f || cb.summon_scale < 0.10f || cb.status == BSTATUS_NONE) continue;
                    float h_sc = kSpeciesTable[cb.species].target_ar_height_m;

                    if (cb.status == BSTATUS_BRN) {
                        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                        glUniform1i(uVMode, 1);
                        for (int k = 0; k < 3; ++k) {
                            float ang = g_state.real_time * 4.2f + k * (2.0f * PI_F / 3.0f);
                            float rad = h_sc * 0.34f;
                            float bob = 0.06f * sinf(g_state.real_time * 6.5f + k * 2.0f);
                            Vec3 fp = v3_add(cb.hit_world, {cosf(ang) * rad, bob, sinf(ang) * rad});
                            glUniform4f(uVParA, 0.88f, 0.5f, (float)k * 1.9f, 0.0f);
                            draw_sphere_vfx(g_sphere_mesh, fp, 0.036f, 0.072f, 0.036f, ang);
                        }
                    } else if (cb.status == BSTATUS_FRZ) {
                        // 3D Translucent Faceted Polyhedral Ice Crystal Shell Encasing Frozen Pokémon!
                        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                        glUniform1i(uVMode, 15);
                        glUniform4f(uVParA, 0.86f, 0.0f, 0.0f, 0.0f);
                        Vec3 ic = v3_add(cb.ground_world, {0.0f, h_sc * 0.52f, 0.0f});
                        draw_sphere_vfx(g_icosa_mesh, ic, h_sc * 0.48f, h_sc * 0.62f, h_sc * 0.48f, 0.35f);
                    } else if (cb.status == BSTATUS_PAR) {
                        // Stereo-Deterministic 16Hz Jumping 3D Surface Electric Arcs!
                        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
                        float m_ident[16];
                        mat4_identity(m_ident);
                        glUniformMatrix4fv(uVModel, 1, GL_FALSE, m_ident);
                        glUniform1i(uVMode, 4);
                        glUniform4f(uVParA, 0.95f, 0.5f, 0.0f, 0.0f);
                        float qstep = floorf(g_state.real_time * 16.0f);
                        for (int a = 0; a < 3; ++a) {
                            MidpointArc3D parc;
                            parc.active = true;
                            parc.width  = 0.010f;
                            parc.count  = 9;
                            float a0 = qstep * 1.7f + a * 2.1f + s * 3.0f;
                            float a1 = a0 + 1.85f;
                            float rr = h_sc * 0.36f;
                            Vec3 p0 = v3_add(cb.hit_world, {cosf(a0) * rr, -h_sc * 0.18f + 0.08f * sinf(a0 * 2.3f), sinf(a0) * rr});
                            Vec3 p1 = v3_add(cb.hit_world, {cosf(a1) * rr,  h_sc * 0.22f + 0.08f * cosf(a1 * 1.9f), sinf(a1) * rr});
                            for (int pi = 0; pi < 9; ++pi) {
                                float u = (float)pi / 8.0f;
                                Vec3 b = v3_lerp(p0, p1, u);
                                float j = sinf(u * PI_F) * 0.045f;
                                b.x += sinf(qstep * 3.1f + pi * 2.7f + a) * j;
                                b.y += cosf(qstep * 2.3f + pi * 3.3f + a) * j;
                                b.z += sinf(qstep * 4.1f + pi * 1.9f + a) * j;
                                parc.pts[pi] = b;
                            }
                            draw_dynamic_bolt_arc(parc, eye_pos);
                        }
                    } else if (cb.status == BSTATUS_PSN) {
                        // Rising Buoyant 3D Purple Toxic Miasma Bubbles!
                        glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
                        glUniform1i(uVMode, 15);
                        for (int b = 0; b < 5; ++b) {
                            float ph = fmodf(g_state.real_time * 0.65f + b * 0.20f, 1.0f);
                            float ang = b * 1.256f + g_state.real_time * 1.4f;
                            float rad = h_sc * (0.22f + 0.12f * sinf(ph * PI_F));
                            Vec3 bp = v3_add(cb.ground_world, {cosf(ang) * rad, 0.06f + ph * h_sc * 0.95f, sinf(ang) * rad});
                            float br = (0.022f + 0.016f * sinf(ph * PI_F));
                            glUniform4f(uVParA, sinf(ph * PI_F) * 0.92f, ph, (float)b, 1.0f);
                            draw_sphere_vfx(g_sphere_mesh, bp, br, br, br, 0.0f);
                        }
                    }
                }
            }

            // Switch back to g_prog_prop for Charizard Tail Flame, Physics Particles & 3D HP Bars!
            glUseProgram(g_prog_prop);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            glBindVertexArray(g_joint_sphere_mesh.vao);
            glUniform1i(uPMode, 2);

            // Iconic flickering 3D Charizard Tail Flame anchored 1:1 on tail tip (Player OR Opponent)!
            for (int s = 0; s < 2; ++s) {
                const AppState::BattleCombatant& cb = g_state.combatants[s];
                if (cb.species == BSPEC_CHARIZARD && cb.summon_scale > 0.10f && cb.hp > 0.01f) {
                    bool casting_fire = ((g_state.battle_phase == BPHASE_FIRST_ATTACK || g_state.battle_phase == BPHASE_SECOND_ATTACK) &&
                                         g_state.cur_attacker_side == s &&
                                         (g_state.cur_cast_move == UMOVE_FIRE_BLAST || g_state.cur_cast_move == UMOVE_FLAMETHROWER));
                    float fire_boost = casting_fire ? 1.85f : 1.0f;
                    float flk = 1.0f + 0.18f * sinf(g_state.real_time * 28.0f + s * 2.0f);
                    float fr  = 0.052f * fire_boost * flk;
                    Vec3  tp  = cb.tail_tip_world;
                    float mt[16], ms[16], mm[16], mmvp[16];
                    mat4_translate(mt, tp.x, tp.y + fr * 0.65f, tp.z);
                    mat4_scale(ms, fr, fr * 1.75f, fr);
                    mat4_mul(mm, mt, ms);
                    mat4_mul(mmvp, vp, mm);
                    glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
                    glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
                    glUniform4f(uColA, 1.00f, 0.34f, 0.05f, 0.88f);
                    glUniform4f(uColB, 1.00f, 0.82f, 0.18f, 0.88f);
                    glDrawElements(GL_TRIANGLES, g_joint_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);

                    mat4_translate(mt, tp.x, tp.y + fr * 0.35f, tp.z);
                    mat4_scale(ms, fr * 0.55f, fr * 0.95f, fr * 0.55f);
                    mat4_mul(mm, mt, ms);
                    mat4_mul(mmvp, vp, mm);
                    glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
                    glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
                    glUniform4f(uColA, 1.00f, 0.96f, 0.68f, 0.96f);
                    glUniform4f(uColB, 1.00f, 1.00f, 1.00f, 0.96f);
                    glDrawElements(GL_TRIANGLES, g_joint_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                }
            }

            // Physics-Simulated 3D Elemental Impact & Barrage Particles (150 Embers, 160 Droplets, 100 Sparks, Lava, Ice, Sludge)
            for (int bi = 0; bi < MAX_BATTLE_VFX; ++bi) {
                const BattleVfxOrb& fx = g_state.battle_vfx[bi];
                if (!fx.active) continue;
                float u = clampf(fx.life / fmaxf(0.05f, fx.max_life), 0.0f, 1.0f);
                float a = (fx.kind == 0 || fx.kind == 2) ? (1.0f - u * u) : sinf(u * PI_F);
                float mt[16], my[16], ms[16], t0[16], mm[16], mmvp[16];
                mat4_translate(mt, fx.pos.x, fx.pos.y, fx.pos.z);
                if (fx.kind == 7 || fx.kind == 8) {
                    mat4_rotate_y(my, fx.spin);
                    mat4_scale(ms, fx.size * 1.4f, fx.size * 0.22f, fx.size * 0.85f);
                    mat4_mul(t0, mt, my);
                    mat4_mul(mm, t0, ms);
                } else {
                    mat4_scale(ms, fx.size, fx.size * (fx.kind == 1 ? 1.35f : 1.0f), fx.size);
                    mat4_mul(mm, mt, ms);
                }
                mat4_mul(mmvp, vp, mm);
                glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
                glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
                glUniform4f(uColA, fx.color.x, fx.color.y, fx.color.z, a * 0.94f);
                glUniform4f(uColB, 1.00f, 0.99f, 0.94f, a * 0.94f);
                glDrawElements(GL_TRIANGLES, g_joint_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
            }

            // Symmetric Real-Time Glossy 3D Pokémon HP Bars floating above Player [0] & Opponent [1]!
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glBindVertexArray(g_quad_mesh.vao);
            glUniform1i(uPMode, 6);
            for (int s = 0; s < 2; ++s) {
                const AppState::BattleCombatant& cb = g_state.combatants[s];
                if (cb.summon_scale <= 0.10f) continue;
                float h_off = kSpeciesTable[cb.species].target_ar_height_m * (s == 1 ? 1.18f : 1.06f) + cb.levitate_y * 0.35f;
                Vec3 hp_pos = v3_add(cb.home_pos, {0.0f, h_off, 0.0f});
                float bw = (s == 1) ? 0.36f : 0.25f;
                float bh = (s == 1) ? 0.035f : 0.026f;
                float mm[16], mmvp[16];
                mat4_billboard_facing(mm, hp_pos, head_center, cur_head_up, bw, bh);
                mat4_mul(mmvp, vp, mm);
                glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
                glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
                glUniform4f(uColA, clampf(cb.hp_vis / fmaxf(1.0f, cb.max_hp), 0.0f, 1.0f), (float)s, 0.0f, 1.0f);
                glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
            }

            glBlendFunc(GL_SRC_ALPHA, GL_ONE);
            glBindVertexArray(g_joint_sphere_mesh.vao);
            glUniform1i(uPMode, 2);
        }

        // Far-field hover pearl & optional fingertip pearls (zero artificial laser lines!)
        if (!mono_phone) {
            for (int h = 0; h < 2; ++h) {
                const HandData& hd = g_state.hands[h];
                if (!hd.tracked || hd.in_rest_zone) continue;
                if (hd.ray_valid && (hd.ray_hover_toggle || hd.ray_hover_btn >= 0 || g_state.battle_hovered_card >= 0)) {
                    float hr = hd.pinching ? 0.0055f : 0.0038f;
                    float mt[16], ms[16], mm[16], mmvp[16];
                    mat4_translate(mt, hd.ray_end.x, hd.ray_end.y, hd.ray_end.z);
                    mat4_scale(ms, hr, hr, hr);
                    mat4_mul(mm, mt, ms);
                    mat4_mul(mmvp, vp, mm);
                    glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
                    glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
                    glUniform4f(uColA, 1.0f, 0.90f, 0.45f, 0.95f);
                    glUniform4f(uColB, 1.0f, 1.0f, 0.95f, 0.95f);
                    glDrawElements(GL_TRIANGLES, g_joint_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                }
                if (g_state.hand_vis_mode == 1) {
                    const int tips[5] = {4, 8, 12, 16, 20};
                    for (int ti = 0; ti < 5; ++ti) {
                        Vec3 tp = hd.cjoints[tips[ti]];
                        float mt[16], ms[16], mm[16], mmvp[16];
                        mat4_translate(mt, tp.x, tp.y, tp.z);
                        mat4_scale(ms, 0.0046f, 0.0046f, 0.0046f);
                        mat4_mul(mm, mt, ms);
                        mat4_mul(mmvp, vp, mm);
                        glUniformMatrix4fv(uPMVP, 1, GL_FALSE, mmvp);
                        glUniformMatrix4fv(uPModel, 1, GL_FALSE, mm);
                        glUniform4f(uColA, 1.0f, 0.88f, 0.55f, 0.88f);
                        glUniform4f(uColB, 1.0f, 0.98f, 0.90f, 0.88f);
                        glDrawElements(GL_TRIANGLES, g_joint_sphere_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                    }
                }
            }
        }
    }

    // ========================================================================
    // PASS C: Top-Mounted Spatial UI (Golden Rule: UI Strictly at Top!) + 3D Hands
    // ========================================================================
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    if (g_prog_tex != 0 && g_quad_mesh.vao != 0) {
        glUseProgram(g_prog_tex);
        glBindVertexArray(g_quad_mesh.vao);
        glActiveTexture(GL_TEXTURE0);
        GLint uTexMVP  = glGetUniformLocation(g_prog_tex, "uMVP");
        GLint uTexTint = glGetUniformLocation(g_prog_tex, "uTint");
        glUniform1i(glGetUniformLocation(g_prog_tex, "uTex"), 0);

        // C0. 3D Pokémon Battle Nameplates & Status Badges above Both Combatants!
        if (g_state.battle_active) {
            for (int s = 0; s < 2; ++s) {
                const AppState::BattleCombatant& cb = g_state.combatants[s];
                if (cb.summon_scale <= 0.10f) continue;
                float h_off = kSpeciesTable[cb.species].target_ar_height_m * (s == 1 ? 1.18f : 1.06f) + cb.levitate_y * 0.35f;
                int np_idx = (cb.is_shiny ? 30 : 25) + cb.species;
                if (g_battle_textures[np_idx] != 0) {
                    Vec3 np = v3_add(cb.home_pos, {0.0f, h_off + (s == 1 ? 0.056f : 0.042f), 0.0f});
                    float mm[16], mmvp[16];
                    mat4_billboard_facing(mm, np, head_center, cur_head_up, (s == 1 ? 0.34f : 0.23f), (s == 1 ? 0.054f : 0.038f));
                    mat4_mul(mmvp, vp, mm);
                    glBindTexture(GL_TEXTURE_2D, g_battle_textures[np_idx]);
                    glUniformMatrix4fv(uTexMVP, 1, GL_FALSE, mmvp);
                    glUniform4f(uTexTint, 1.0f, 1.0f, 1.0f, 0.96f);
                    glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                }
                if (cb.status >= BSTATUS_BRN && cb.status <= BSTATUS_PSN) {
                    int st_idx = 34 + cb.status; // 35=BRN, 36=FRZ, 37=PAR, 38=PSN
                    if (g_battle_textures[st_idx] != 0) {
                        Vec3 sp = v3_add(cb.home_pos, {0.0f, h_off + (s == 1 ? 0.106f : 0.080f), 0.0f});
                        float pulse = 1.0f + 0.06f * sinf(g_state.real_time * 7.0f);
                        float mm[16], mmvp[16];
                        mat4_billboard_facing(mm, sp, head_center, cur_head_up,
                                              (s == 1 ? 0.125f : 0.092f) * pulse,
                                              (s == 1 ? 0.034f : 0.025f) * pulse);
                        mat4_mul(mmvp, vp, mm);
                        glBindTexture(GL_TEXTURE_2D, g_battle_textures[st_idx]);
                        glUniformMatrix4fv(uTexMVP, 1, GL_FALSE, mmvp);
                        glUniform4f(uTexTint, 1.0f, 1.0f, 1.0f, 0.98f);
                        glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                    }
                }
            }
        }
    }

    if (!mono_phone && g_prog_tex != 0 && g_quad_mesh.vao != 0) {
        int hovered_btn = -1;
        bool hovered_toggle = false;
        for (int h = 0; h < 2; ++h) {
            if (g_state.hands[h].ray_valid && !g_state.hands[h].in_rest_zone) {
                if (g_state.hands[h].ray_hover_toggle) hovered_toggle = true;
                if (g_state.hands[h].ray_hover_btn >= 0) hovered_btn = g_state.hands[h].ray_hover_btn;
            }
        }

        glUseProgram(g_prog_tex);
        glBindVertexArray(g_quad_mesh.vao);
        glActiveTexture(GL_TEXTURE0);
        GLint uTexMVP  = glGetUniformLocation(g_prog_tex, "uMVP");
        GLint uTexTint = glGetUniformLocation(g_prog_tex, "uTint");
        glUniform1i(glGetUniformLocation(g_prog_tex, "uTex"), 0);

        // C1. Fixed Small Top Crystal Triangle Toggle (▼ collapsed / ▲ expanded)
        GLuint tri_tex = g_toggle_textures[g_state.spatial_ui_expanded ? 1 : 0];
        if (tri_tex != 0) {
            Vec3 tri_p = get_toggle_tri_world_pos();
            float sc = (g_state.toggle_flash_timer > 0.0f) ? 1.26f : (hovered_toggle ? 1.20f : 1.0f);
            float mm[16], mmvp[16];
            mat4_billboard_facing(mm, tri_p, head_center, cur_head_up, 0.025f * sc, 0.025f * sc);
            mat4_mul(mmvp, vp, mm);
            glBindTexture(GL_TEXTURE_2D, tri_tex);
            glUniformMatrix4fv(uTexMVP, 1, GL_FALSE, mmvp);
            glUniform4f(uTexTint, 1.0f, 1.0f, 1.0f, g_state.spatial_ui_expanded ? 0.95f : 0.80f);
            glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
        }

        // C2. Temporary Live Feedback Toast Banner (Only visible briefly when an interaction occurs!)
        if (g_state.ui_open_blend < 0.15f) {
            int bidx = g_state.active_banner_idx;
            if (g_state.banner_hold_timer > 0.0f && bidx > 0 && bidx < NUM_BANNERS && g_banner_textures[bidx] != 0) {
                Vec3 bp = ui_offset_world(0.0f, 0.062f, 0.006f);
                float mm[16], mmvp[16];
                mat4_billboard_facing(mm, bp, head_center, cur_head_up, 0.215f, 0.022f);
                mat4_mul(mmvp, vp, mm);
                glBindTexture(GL_TEXTURE_2D, g_banner_textures[bidx]);
                glUniformMatrix4fv(uTexMVP, 1, GL_FALSE, mmvp);
                glUniform4f(uTexTint, 1.0f, 1.0f, 1.0f, 0.90f);
                glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
            } else if (!g_state.spatial_pet_mode && !g_state.battle_active) {
                int aidx = g_state.current_anim;
                if (aidx >= 0 && aidx < NUM_ANIMS && g_info_textures[aidx] != 0) {
                    Vec3 cp_pos = ui_offset_world(0.0f, 0.056f, 0.008f);
                    float mm[16], mmvp[16];
                    mat4_billboard_facing(mm, cp_pos, head_center, cur_head_up, 0.156f, 0.045f);
                    mat4_mul(mmvp, vp, mm);
                    glBindTexture(GL_TEXTURE_2D, g_info_textures[aidx]);
                    glUniformMatrix4fv(uTexMVP, 1, GL_FALSE, mmvp);
                    glUniform4f(uTexTint, 1.0f, 1.0f, 1.0f, 0.84f);
                    glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                }
            }
        }

        // C3. Expanded 3-Button Play Drawer Inside the Fixed Top Triangle (🍓 喂食物 · ⚔️ 宝可梦对战 · 🎾 丢球捡回)
        if (g_state.ui_open_blend > 0.02f) {
            const int kPlayBtns[3] = {5, 12, 7};
            float ub  = g_state.ui_open_blend;
            float usc = 0.88f + 0.12f * ub;
            for (int slot = 0; slot < 3; ++slot) {
                int b = kPlayBtns[slot];
                if (g_btn_textures[b] == 0) continue;
                Vec3 bp = get_play_button_world_pos(slot);
                bool flash = (g_state.active_button_flash == b && g_state.button_flash_timer > 0.0f);
                bool hov   = (hovered_btn == b);
                float sc   = (flash ? 1.18f : (hov ? 1.12f : 1.0f)) * usc;
                float mm[16], mmvp[16];
                mat4_billboard_facing(mm, bp, head_center, cur_head_up, 0.064f * sc, 0.025f * sc);
                mat4_mul(mmvp, vp, mm);
                glBindTexture(GL_TEXTURE_2D, g_btn_textures[b]);
                glUniformMatrix4fv(uTexMVP, 1, GL_FALSE, mmvp);
                if (flash || hov || (b == 12 && g_state.battle_active)) {
                    glUniform4f(uTexTint, 1.0f, 0.96f, 0.72f, 1.0f * ub);
                } else {
                    glUniform4f(uTexTint, 1.0f, 1.0f, 1.0f, 0.95f * ub);
                }
                glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
            }
        }

        // C4. 3D Pokémon Battle Voice Status Pill, Symmetric Roster Switchers & Dynamic 4-Move Deck!
        if (g_state.battle_active && !g_state.spatial_ui_expanded) {
            int qm = g_state.battle_queued_move;
            int v_tex_idx = 39;
            if (qm >= 100 && qm < 100 + NUM_UNIFIED_MOVES) {
                v_tex_idx = 40 + (qm - 100);
            } else if (qm >= 0 && qm < 4) {
                v_tex_idx = 40 + g_state.combatants[0].moves[qm];
            }
            if (g_battle_textures[v_tex_idx] != 0 &&
                (qm >= 0 || g_state.banner_hold_timer <= 0.0f)) {
                Vec3 vp_pos = battle_ui_offset_world(0.0f, -0.022f, 0.0f);
                float mm[16], mmvp[16];
                mat4_billboard_facing(mm, vp_pos, head_center, cur_head_up, 0.190f, 0.019f);
                mat4_mul(mmvp, vp, mm);
                glBindTexture(GL_TEXTURE_2D, g_battle_textures[v_tex_idx]);
                glUniformMatrix4fv(uTexMVP, 1, GL_FALSE, mmvp);
                bool queued = (qm >= 0);
                glUniform4f(uTexTint, 1.0f, queued ? 0.96f : 1.0f, queued ? 0.68f : 1.0f, queued ? 0.98f : 0.82f);
                glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
            }

            bool on_result = (g_state.battle_phase == BPHASE_VICTORY || g_state.battle_phase == BPHASE_DEFEAT);
            if (!on_result) {
                float deck_alpha = (g_state.battle_phase == BPHASE_PLAYER_TURN) ? 0.96f : 0.45f;
                for (int cid = 0; cid < 4; ++cid) {
                    int mid = g_state.combatants[0].moves[cid];
                    if (mid < 0 || mid >= NUM_UNIFIED_MOVES || g_battle_textures[mid] == 0) continue;
                    Vec3 cp = get_battle_card_world_pos(cid);
                    bool hov    = (g_state.battle_hovered_card == cid);
                    bool flash  = (g_state.battle_flash_card == cid && g_state.battle_card_flash_tmr > 0.0f);
                    bool queued = (qm == cid || qm == 100 + mid);
                    float sc    = (flash ? 1.16f : ((hov || queued) ? 1.10f : 1.0f));
                    float mm[16], mmvp[16];
                    mat4_billboard_facing(mm, cp, head_center, cur_head_up, 0.080f * sc, 0.023f * sc);
                    mat4_mul(mmvp, vp, mm);
                    glBindTexture(GL_TEXTURE_2D, g_battle_textures[mid]);
                    glUniformMatrix4fv(uTexMVP, 1, GL_FALSE, mmvp);
                    if (flash || hov || queued) {
                        glUniform4f(uTexTint, 1.0f, 0.96f, 0.68f, 1.0f);
                    } else {
                        glUniform4f(uTexTint, 1.0f, 1.0f, 1.0f, deck_alpha);
                    }
                    glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                }

                // Symmetric Bare-Hand Roster Switcher Pills: [🔄 我方: xxx ▶] (cid=6) & [🔄 对手: xxx ▶] (cid=7)
                int p_sw_tex = 15 + (g_state.combatants[0].species % NUM_BATTLE_SPECIES);
                if (g_battle_textures[p_sw_tex] != 0) {
                    Vec3 sp = get_battle_card_world_pos(6);
                    bool hov = (g_state.battle_hovered_card == 6);
                    float sc = hov ? 1.12f : 1.0f;
                    float mm[16], mmvp[16];
                    mat4_billboard_facing(mm, sp, head_center, cur_head_up, 0.068f * sc, 0.018f * sc);
                    mat4_mul(mmvp, vp, mm);
                    glBindTexture(GL_TEXTURE_2D, g_battle_textures[p_sw_tex]);
                    glUniformMatrix4fv(uTexMVP, 1, GL_FALSE, mmvp);
                    glUniform4f(uTexTint, 1.0f, hov ? 0.96f : 1.0f, hov ? 0.72f : 1.0f, 0.92f);
                    glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                }
                int e_sw_tex = 20 + (g_state.combatants[1].species % NUM_BATTLE_SPECIES);
                if (g_battle_textures[e_sw_tex] != 0) {
                    Vec3 sp = get_battle_card_world_pos(7);
                    bool hov = (g_state.battle_hovered_card == 7);
                    float sc = hov ? 1.12f : 1.0f;
                    float mm[16], mmvp[16];
                    mat4_billboard_facing(mm, sp, head_center, cur_head_up, 0.068f * sc, 0.018f * sc);
                    mat4_mul(mmvp, vp, mm);
                    glBindTexture(GL_TEXTURE_2D, g_battle_textures[e_sw_tex]);
                    glUniformMatrix4fv(uTexMVP, 1, GL_FALSE, mmvp);
                    glUniform4f(uTexTint, 1.0f, hov ? 0.96f : 1.0f, hov ? 0.72f : 1.0f, 0.92f);
                    glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
                }
            } else if (g_battle_textures[13] != 0) {
                // 🔄 再战一场 Card on Victory / Defeat
                Vec3 rp = get_battle_card_world_pos(4);
                bool hov = (g_state.battle_hovered_card == 4);
                float sc = hov ? 1.12f : 1.0f;
                float mm[16], mmvp[16];
                mat4_billboard_facing(mm, rp, head_center, cur_head_up, 0.072f * sc, 0.025f * sc);
                mat4_mul(mmvp, vp, mm);
                glBindTexture(GL_TEXTURE_2D, g_battle_textures[13]);
                glUniformMatrix4fv(uTexMVP, 1, GL_FALSE, mmvp);
                glUniform4f(uTexTint, 1.0f, hov ? 0.96f : 1.0f, hov ? 0.70f : 1.0f, 0.96f);
                glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
            }

            // 🏳️ 退出对战 Pill (index 14)
            if (g_battle_textures[14] != 0) {
                Vec3 ep = get_battle_card_world_pos(5);
                bool hov = (g_state.battle_hovered_card == 5);
                float sc = hov ? 1.12f : 1.0f;
                float sx = on_result ? 0.072f : 0.048f;
                float sy = on_result ? 0.025f : 0.018f;
                float mm[16], mmvp[16];
                mat4_billboard_facing(mm, ep, head_center, cur_head_up, sx * sc, sy * sc);
                mat4_mul(mmvp, vp, mm);
                glBindTexture(GL_TEXTURE_2D, g_battle_textures[14]);
                glUniformMatrix4fv(uTexMVP, 1, GL_FALSE, mmvp);
                glUniform4f(uTexTint, 1.0f, 1.0f, 1.0f, on_result ? 0.96f : 0.88f);
                glDrawElements(GL_TRIANGLES, g_quad_mesh.index_count, GL_UNSIGNED_SHORT, nullptr);
            }
        }
    }

    // ========================================================================
    // C5. 2-Pass Depth-Unified Subsurface Pearl 3D Hands (True Z-Buffer Occlusion!)
    //     When reaching behind Pikachu's ears or tail, Pikachu's Z-buffer cleanly
    //     occludes the fingers! When petting in front, hand occludes Pikachu!
    // ========================================================================
    if (!mono_phone && g_state.hand_vis_mode == 0 && g_prog_hand != 0 &&
        (g_state.hands[0].tracked || g_state.hands[1].tracked)) {
        glUseProgram(g_prog_hand);
        glUniformMatrix4fv(g_hand_u.vp, 1, GL_FALSE, vp);
        glUniform3f(g_hand_u.eye_pos, eye_pos.x, eye_pos.y, eye_pos.z);
        glUniform3f(g_hand_u.sun_pos, key_light.x, key_light.y, key_light.z);
        glUniform1f(g_hand_u.time, g_state.real_time);

        for (int h = 0; h < 2; ++h) {
            const HandData& hd = g_state.hands[h];
            if (!hd.tracked) continue;

            Vec3 forearm_dir = v3_norm(v3_sub(hd.cjoints[0], hd.cjoints[9]));
            float tips_flat[15] = {
                hd.cjoints[4].x,  hd.cjoints[4].y,  hd.cjoints[4].z,
                hd.cjoints[8].x,  hd.cjoints[8].y,  hd.cjoints[8].z,
                hd.cjoints[12].x, hd.cjoints[12].y, hd.cjoints[12].z,
                hd.cjoints[16].x, hd.cjoints[16].y, hd.cjoints[16].z,
                hd.cjoints[20].x, hd.cjoints[20].y, hd.cjoints[20].z
            };
            float rest_dim   = 1.0f - 0.80f * hd.rest_fade;
            float pinch_glow = hd.in_rest_zone ? 0.0f : clampf((0.056f - hd.pinch_dist) / 0.038f, 0.0f, 1.0f);
            float pose_glow  = (!hd.in_rest_zone &&
                                (hd.pose == GEST_OPEN_PALM || hd.pose == GEST_FIST || hd.pose == GEST_VICTORY_V)) ? 1.0f : 0.0f;

            glUniform3f(g_hand_u.wrist_pos, hd.cjoints[0].x, hd.cjoints[0].y, hd.cjoints[0].z);
            glUniform3f(g_hand_u.forearm_dir, forearm_dir.x, forearm_dir.y, forearm_dir.z);
            glUniform3f(g_hand_u.palm_pos, hd.palm_center.x, hd.palm_center.y, hd.palm_center.z);
            glUniform3f(g_hand_u.palm_normal, hd.palm_normal.x, hd.palm_normal.y, hd.palm_normal.z);
            glUniform3fv(g_hand_u.finger_tips, 5, tips_flat);
            glUniform3f(g_hand_u.pinch_pos, hd.pinch_pos.x, hd.pinch_pos.y, hd.pinch_pos.z);
            glUniform1f(g_hand_u.pinch_glow, pinch_glow);
            glUniform1f(g_hand_u.pose_glow, pose_glow);
            glUniform1f(g_hand_u.rest_dim, rest_dim);

            // Pass 1: Outer skin depth stamp (GL_LESS)
            glDisable(GL_BLEND);
            glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
            glDepthMask(GL_TRUE);
            glDepthFunc(GL_LESS);
            glUniform1i(g_hand_u.depth_only, 1);
            emit_sculpted_hand_geometry(hd);

            // Pass 2: Seamless subsurface pearl skin (GL_EQUAL)
            glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
            glDepthMask(GL_FALSE);
            glDepthFunc(GL_EQUAL);
            glEnable(GL_BLEND);
            glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
            glUniform1i(g_hand_u.depth_only, 0);
            emit_sculpted_hand_geometry(hd);
        }

        glDepthFunc(GL_LESS);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }

    glEnable(GL_DEPTH_TEST);
    glDepthMask(GL_TRUE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
}

// ============================================================================
// 9. JNI Entry Points for com.xreal.pikachuxr.PikaNative
// ============================================================================
#ifndef GL_TEXTURE_MAX_ANISOTROPY_EXT
#define GL_TEXTURE_MAX_ANISOTROPY_EXT     0x84FE
#define GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT 0x84FF
#endif

extern "C" {

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetNebulaStageDir(
        JNIEnv* env, jclass /*clazz*/, jstring dir) {
    if (!dir) return;
    const char* cstr = env->GetStringUTFChars(dir, nullptr);
    if (cstr && cstr[0] != '\0') {
        snprintf(g_nebula_stage_dir, sizeof(g_nebula_stage_dir), "%s", cstr);
    }
    if (cstr) env->ReleaseStringUTFChars(dir, cstr);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetNebulaLibDir(
        JNIEnv* env, jclass /*clazz*/, jstring dir) {
    if (!dir) return;
    const char* cstr = env->GetStringUTFChars(dir, nullptr);
    if (cstr && cstr[0] != '\0') {
        snprintf(g_nebula_lib_dir, sizeof(g_nebula_lib_dir), "%s", cstr);
        populate_nebula_stage_symlinks(g_nebula_lib_dir);
    }
    if (cstr) env->ReleaseStringUTFChars(dir, cstr);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetServiceParams(
        JNIEnv* env, jclass /*clazz*/, jstring params) {
    pthread_mutex_lock(&g_state.lock);
    if (params) {
        const char* cstr = env->GetStringUTFChars(params, nullptr);
        if (cstr) {
            snprintf(g_state.service_params, sizeof(g_state.service_params), "%s", cstr);
            env->ReleaseStringUTFChars(params, cstr);
        }
    }
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativePrepareSession(
        JNIEnv* env, jclass /*clazz*/, jstring service_params) {
    g_stop_requested = false;
    g_api_cycle_count = 0;
    g_perc_6dof_wait_attempts = 0;
    g_has_prev_head_rot = false;
    pthread_mutex_lock(&g_state.lock);
    ensure_defaults_locked();
    if (service_params) {
        const char* cstr = env->GetStringUTFChars(service_params, nullptr);
        if (cstr && cstr[0] != '\0') {
            snprintf(g_state.service_params, sizeof(g_state.service_params), "%s", cstr);
        }
        if (cstr) env->ReleaseStringUTFChars(service_params, cstr);
    }
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT jboolean JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeTryStartSessionSync(
        JNIEnv* env, jclass /*clazz*/, jobject context, jstring service_params) {
    if (!context) return JNI_FALSE;
    if (service_params) {
        const char* cstr = env->GetStringUTFChars(service_params, nullptr);
        if (cstr && cstr[0] != '\0') {
            pthread_mutex_lock(&g_state.lock);
            snprintf(g_state.service_params, sizeof(g_state.service_params), "%s", cstr);
            pthread_mutex_unlock(&g_state.lock);
        }
        if (cstr) env->ReleaseStringUTFChars(service_params, cstr);
    }
    bool ok = try_start_nrsdk_session_sync(env, context);
    return ok ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeOnSurfaceCreated(
        JNIEnv* env, jclass /*clazz*/, jobject /*context*/, jstring service_params) {
    g_stop_requested = false;
    pthread_mutex_lock(&g_state.lock);
    ensure_defaults_locked();
    if (service_params) {
        const char* cstr = env->GetStringUTFChars(service_params, nullptr);
        if (cstr && cstr[0] != '\0') {
            snprintf(g_state.service_params, sizeof(g_state.service_params), "%s", cstr);
        }
        if (cstr) env->ReleaseStringUTFChars(service_params, cstr);
    }
    for (int m = 0; m < NUM_MODELS; ++m) {
        g_models[m].ready = false;
        for (int s = 0; s < MAX_SUBMESHES; ++s) {
            g_models[m].submeshes[s] = {};
        }
    }
    pthread_mutex_unlock(&g_state.lock);

    memset(g_info_textures,   0, sizeof(g_info_textures));
    memset(g_btn_textures,    0, sizeof(g_btn_textures));
    memset(g_banner_textures, 0, sizeof(g_banner_textures));
    memset(g_wrist_textures,  0, sizeof(g_wrist_textures));
    memset(g_char_textures,   0, sizeof(g_char_textures));
    memset(g_battle_textures, 0, sizeof(g_battle_textures));
    memset(g_toggle_textures, 0, sizeof(g_toggle_textures));

    g_prog_skinned    = link_program(kSkinnedVS,   kSkinnedFS);
    g_prog_prop       = link_program(kPropVS,      kPropFS);
    g_prog_tex        = link_program(kTexVS,       kTexFS);
    g_prog_hand       = link_program(kHandVS,      kHandFS);
    g_prog_battle_vfx = link_program(kBattleVfxVS, kBattleVfxFS);

    g_hand_u.vp             = glGetUniformLocation(g_prog_hand, "uVP");
    g_hand_u.model          = glGetUniformLocation(g_prog_hand, "uModel");
    g_hand_u.is_bone        = glGetUniformLocation(g_prog_hand, "uIsBone");
    g_hand_u.bone_params    = glGetUniformLocation(g_prog_hand, "uBoneParams");
    g_hand_u.sphere_pos_rad = glGetUniformLocation(g_prog_hand, "uSpherePosRad");
    g_hand_u.depth_only     = glGetUniformLocation(g_prog_hand, "uDepthOnly");
    g_hand_u.eye_pos        = glGetUniformLocation(g_prog_hand, "uEyePos");
    g_hand_u.sun_pos        = glGetUniformLocation(g_prog_hand, "uSunPos");
    g_hand_u.time           = glGetUniformLocation(g_prog_hand, "uTime");
    g_hand_u.wrist_pos      = glGetUniformLocation(g_prog_hand, "uWristPos");
    g_hand_u.forearm_dir    = glGetUniformLocation(g_prog_hand, "uForearmDir");
    g_hand_u.palm_pos       = glGetUniformLocation(g_prog_hand, "uPalmPos");
    g_hand_u.palm_normal    = glGetUniformLocation(g_prog_hand, "uPalmNormal");
    g_hand_u.finger_tips    = glGetUniformLocation(g_prog_hand, "uFingerTips");
    g_hand_u.pinch_pos      = glGetUniformLocation(g_prog_hand, "uPinchPos");
    g_hand_u.pinch_glow     = glGetUniformLocation(g_prog_hand, "uPinchGlow");
    g_hand_u.pose_glow      = glGetUniformLocation(g_prog_hand, "uPoseGlow");
    g_hand_u.rest_dim       = glGetUniformLocation(g_prog_hand, "uRestDim");

    build_sphere_mesh(&g_sphere_mesh, 36, 48);
    build_sphere_mesh(&g_joint_sphere_mesh, 16, 20);
    build_cylinder_mesh(&g_cyl_mesh, 18);
    build_ring_mesh(&g_ring_mesh, 0.0f, 1.0f, 96);
    build_quad_mesh(&g_quad_mesh);
    build_icosa_crystal_mesh(&g_icosa_mesh);
    build_spiral_ribbon_mesh(&g_spiral_ribbon_mesh, 72, 2.75f, 0.30f);
    build_instanced_leaf_mesh(&g_leaf_inst_mesh, &g_leaf_inst_vbo);
    init_dynamic_bolt_mesh(&g_bolt_dyn_mesh);
    g_msaa_ready = false;
    g_msaa_fbo = 0;

    const char* gl_rend = reinterpret_cast<const char*>(glGetString(GL_RENDERER));
    const char* gl_vend = reinterpret_cast<const char*>(glGetString(GL_VENDOR));
    const char* gl_ver  = reinterpret_cast<const char*>(glGetString(GL_VERSION));
    snprintf(g_diag_gl_renderer, sizeof(g_diag_gl_renderer), "%s", gl_rend ? gl_rend : "null");
    snprintf(g_diag_gl_vendor,   sizeof(g_diag_gl_vendor),   "%s", gl_vend ? gl_vend : "null");
    snprintf(g_diag_gl_version,  sizeof(g_diag_gl_version),  "%s", gl_ver  ? gl_ver  : "null");
    GLint max_ts = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &max_ts);
    g_diag_max_tex_size = (int)max_ts;

    LOGI("PikachuXR GL Surface initialized: gpu='%s' maxTex=%d skinned=%u prop=%u tex=%u hand=%u vfx=%u",
         g_diag_gl_renderer, g_diag_max_tex_size, g_prog_skinned, g_prog_prop, g_prog_tex, g_prog_hand, g_prog_battle_vfx);
    g_last_frame_ns = now_monotonic_ns();
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeLoadFeelConfig(
        JNIEnv* env, jclass /*clazz*/, jstring config_text) {
    if (!config_text) return;
    const char* utf = env->GetStringUTFChars(config_text, nullptr);
    if (!utf) return;
    pthread_mutex_lock(&g_state.lock);
    apply_feel_config_text_locked(utf);
    pthread_mutex_unlock(&g_state.lock);
    env->ReleaseStringUTFChars(config_text, utf);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeUploadModelBytes(
        JNIEnv* env, jclass /*clazz*/, jint model_slot, jbyteArray pkmr_bytes) {
    if (!pkmr_bytes) return;
    jsize len = env->GetArrayLength(pkmr_bytes);
    if (len <= 16) return;
    jbyte* ptr = env->GetByteArrayElements(pkmr_bytes, nullptr);
    if (!ptr) return;
    pthread_mutex_lock(&g_state.lock);
    load_pkmr_from_memory((int)model_slot, reinterpret_cast<const uint8_t*>(ptr), (size_t)len);
    pthread_mutex_unlock(&g_state.lock);
    env->ReleaseByteArrayElements(pkmr_bytes, ptr, JNI_ABORT);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeUploadTexture(
        JNIEnv* env, jclass /*clazz*/, jint category, jint index, jobject bitmap) {
    if (!bitmap) return;
    AndroidBitmapInfo info;
    if (AndroidBitmap_getInfo(env, bitmap, &info) < 0) return;
    void* pixels = nullptr;
    if (AndroidBitmap_lockPixels(env, bitmap, &pixels) < 0 || !pixels) return;

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)info.width, (GLsizei)info.height,
                 0, GL_RGBA, GL_UNSIGNED_BYTE, pixels);

    bool is_face_atlas = (category == 4 && (index == 1 || index == 2 || index == 3 ||
                                            index == 6 || index == 7 || index == 8 ||
                                            index == 12 || index == 15));
    if (is_face_atlas) {
        // Pure linear filter on facial UV atlases prevents any cross-tile mipmap bleeding!
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    } else {
        glGenerateMipmap(GL_TEXTURE_2D);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    }

    bool wrap_repeat = (category == 4 && index < 16);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap_repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap_repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);

    if (!is_face_atlas) {
        GLfloat max_aniso = 1.0f;
        glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &max_aniso);
        if (glGetError() == GL_NO_ERROR && max_aniso > 1.0f) {
            glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, fminf(max_aniso, 16.0f));
            (void)glGetError();
        }
    }

    glBindTexture(GL_TEXTURE_2D, 0);
    AndroidBitmap_unlockPixels(env, bitmap);

    if (category == 0 && index >= 0 && index < NUM_ANIMS) {
        if (g_info_textures[index]) glDeleteTextures(1, &g_info_textures[index]);
        g_info_textures[index] = tex;
    } else if (category == 1 && index >= 0 && index < NUM_BUTTONS) {
        if (g_btn_textures[index]) glDeleteTextures(1, &g_btn_textures[index]);
        g_btn_textures[index] = tex;
    } else if (category == 2 && index >= 0 && index < NUM_BANNERS) {
        if (g_banner_textures[index]) glDeleteTextures(1, &g_banner_textures[index]);
        g_banner_textures[index] = tex;
    } else if (category == 3 && index >= 0 && index < NUM_WRIST_BTNS) {
        if (g_wrist_textures[index]) glDeleteTextures(1, &g_wrist_textures[index]);
        g_wrist_textures[index] = tex;
    } else if (category == 4 && index >= 0 && index < NUM_CHAR_TEX) {
        if (g_char_textures[index]) glDeleteTextures(1, &g_char_textures[index]);
        g_char_textures[index] = tex;
    } else if (category == 5 && index >= 0 && index < 2) {
        if (g_toggle_textures[index]) glDeleteTextures(1, &g_toggle_textures[index]);
        g_toggle_textures[index] = tex;
    } else if (category == 6 && index >= 0 && index < NUM_BATTLE_TEX) {
        if (g_battle_textures[index]) glDeleteTextures(1, &g_battle_textures[index]);
        g_battle_textures[index] = tex;
    } else {
        glDeleteTextures(1, &tex);
    }
}

static GLuint* get_tex_slot_ptr_by_cat(int category, int index) {
    if (category == 0 && index >= 0 && index < NUM_ANIMS)       return &g_info_textures[index];
    if (category == 1 && index >= 0 && index < NUM_BUTTONS)     return &g_btn_textures[index];
    if (category == 2 && index >= 0 && index < NUM_BANNERS)     return &g_banner_textures[index];
    if (category == 3 && index >= 0 && index < NUM_WRIST_BTNS)  return &g_wrist_textures[index];
    if (category == 4 && index >= 0 && index < NUM_CHAR_TEX)    return &g_char_textures[index];
    if (category == 5 && index >= 0 && index < 2)               return &g_toggle_textures[index];
    if (category == 6 && index >= 0 && index < NUM_BATTLE_TEX)  return &g_battle_textures[index];
    return nullptr;
}

JNIEXPORT jboolean JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeAllocEmptyTexture2D(
        JNIEnv* /*env*/, jclass /*clazz*/, jint category, jint index, jint width, jint height) {
    GLuint* slot = get_tex_slot_ptr_by_cat((int)category, (int)index);
    if (!slot || width <= 0 || height <= 0) return JNI_FALSE;
    if (g_diag_max_tex_size > 0 && (width > g_diag_max_tex_size || height > g_diag_max_tex_size)) {
        return JNI_FALSE;
    }
    if (*slot != 0) {
        glDeleteTextures(1, slot);
        *slot = 0;
    }
    GLuint tex = 0;
    glGenTextures(1, &tex);
    if (tex == 0) return JNI_FALSE;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    (void)glGetError();
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, (GLsizei)width, (GLsizei)height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    if (glGetError() != GL_NO_ERROR) {
        glBindTexture(GL_TEXTURE_2D, 0);
        glDeleteTextures(1, &tex);
        return JNI_FALSE;
    }
    bool wrap_repeat = (category == 4 && index < 16);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap_repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap_repeat ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glBindTexture(GL_TEXTURE_2D, 0);
    *slot = tex;
    return JNI_TRUE;
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeUploadTextureSubImage(
        JNIEnv* env, jclass /*clazz*/, jint category, jint index, jint xoff, jint yoff, jobject bitmap) {
    if (!bitmap) return;
    GLuint* slot = get_tex_slot_ptr_by_cat((int)category, (int)index);
    if (!slot || *slot == 0) return;
    AndroidBitmapInfo info;
    if (AndroidBitmap_getInfo(env, bitmap, &info) < 0) return;
    void* pixels = nullptr;
    if (AndroidBitmap_lockPixels(env, bitmap, &pixels) < 0 || !pixels) return;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, *slot);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexSubImage2D(GL_TEXTURE_2D, 0, (GLint)xoff, (GLint)yoff,
                    (GLsizei)info.width, (GLsizei)info.height, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    glBindTexture(GL_TEXTURE_2D, 0);
    AndroidBitmap_unlockPixels(env, bitmap);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeFinalizeTextureMipmaps(
        JNIEnv* /*env*/, jclass /*clazz*/, jint category, jint index) {
    GLuint* slot = get_tex_slot_ptr_by_cat((int)category, (int)index);
    if (!slot || *slot == 0) return;
    bool is_face_atlas = (category == 4 && (index == 1 || index == 2 || index == 3 ||
                                            index == 6 || index == 7 || index == 8 ||
                                            index == 12 || index == 15));
    if (is_face_atlas) return;
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, *slot);
    glGenerateMipmap(GL_TEXTURE_2D);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    GLfloat max_aniso = 1.0f;
    glGetFloatv(GL_MAX_TEXTURE_MAX_ANISOTROPY_EXT, &max_aniso);
    if (glGetError() == GL_NO_ERROR && max_aniso > 1.0f) {
        glTexParameterf(GL_TEXTURE_2D, GL_TEXTURE_MAX_ANISOTROPY_EXT, fminf(max_aniso, 16.0f));
        (void)glGetError();
    }
    glBindTexture(GL_TEXTURE_2D, 0);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeRenderStereoFrame(
        JNIEnv* /*env*/, jclass /*clazz*/, jint width, jint height) {
    uint64_t now_ns = now_monotonic_ns();
    float dt = (g_last_frame_ns > 0) ? (float)(now_ns - g_last_frame_ns) * 1e-9f : (1.0f / 72.0f);
    g_last_frame_ns = now_ns;
    if (dt > 0.0005f && dt < 0.25f) {
        g_diag_smooth_fps = g_diag_smooth_fps * 0.92f + (1.0f / dt) * 0.08f;
    }
    if (dt <= 0.0f || dt > 0.1f) dt = 1.0f / 72.0f;
    g_diag_vp_w = (int)width;
    g_diag_vp_h = (int)height;
    g_diag_rendered_frames++;

    update_scene_and_interactions(dt, false);

    ensure_msaa_fbo(width, height);
    glBindFramebuffer(GL_FRAMEBUFFER, g_msaa_ready ? g_msaa_fbo : 0);

    // Pure RGB(0, 0, 0) optical see-through background for XREAL Micro-OLED!
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    pthread_mutex_lock(&g_state.lock);
    int rmode = g_state.display_render_mode;
    bool render_sbs = (rmode == 1) || (rmode == 0 && width >= 3000);
    if (render_sbs) {
        int eye_w = width / 2;
        render_viewport_scene(0, 0,     0, eye_w, height, false);
        render_viewport_scene(1, eye_w, 0, eye_w, height, false);
    } else {
        // Mode 2 (1920x1080 Single 2D Spatial): un-split centered frame for XREAL One default 2D plug-and-play!
        float saved_ipd_x = g_state.eye_from_head[0].m[12];
        g_state.eye_from_head[0].m[12] = 0.0f;
        render_viewport_scene(0, 0, 0, width, height, false);
        g_state.eye_from_head[0].m[12] = saved_ipd_x;
    }
    pthread_mutex_unlock(&g_state.lock);

    if (g_msaa_ready) {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, g_msaa_fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
        glBlitFramebuffer(0, 0, width, height, 0, 0, width, height, GL_COLOR_BUFFER_BIT, GL_NEAREST);
        glBindFramebuffer(GL_FRAMEBUFFER, 0);
    }
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeRenderMonoFrame(
        JNIEnv* /*env*/, jclass /*clazz*/, jint width, jint height) {
    uint64_t now_ns = now_monotonic_ns();
    float dt = (g_last_frame_ns > 0) ? (float)(now_ns - g_last_frame_ns) * 1e-9f : (1.0f / 60.0f);
    g_last_frame_ns = now_ns;
    if (dt > 0.0005f && dt < 0.25f) {
        g_diag_smooth_fps = g_diag_smooth_fps * 0.92f + (1.0f / dt) * 0.08f;
    }
    if (dt <= 0.0f || dt > 0.1f) dt = 1.0f / 60.0f;
    g_diag_vp_w = (int)width;
    g_diag_vp_h = (int)height;
    g_diag_rendered_frames++;

    update_scene_and_interactions(dt, true);

    bool mirror_black = false;
    pthread_mutex_lock(&g_state.lock);
    mirror_black = g_state.mirror_glass_bg_black;
    pthread_mutex_unlock(&g_state.lock);

    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (mirror_black) {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    } else {
        glClearColor(0.06f, 0.05f, 0.10f, 1.0f);
    }
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    pthread_mutex_lock(&g_state.lock);
    render_viewport_scene(0, 0, 0, width, height, true);
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativePlayAnim(
        JNIEnv* /*env*/, jclass /*clazz*/, jint anim_idx) {
    pthread_mutex_lock(&g_state.lock);
    g_state.auto_cycle = false;
    g_state.manual_action_hold_timer = 5.8f;
    if (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_WALK) {
        g_state.pet_loco_state = PET_SURFACE_IDLE;
    }
    play_anim_locked((int)anim_idx);
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeStepAnim(
        JNIEnv* /*env*/, jclass /*clazz*/, jint delta) {
    pthread_mutex_lock(&g_state.lock);
    g_state.manual_action_hold_timer = 5.8f;
    if (g_state.spatial_pet_mode && g_state.pet_loco_state == PET_SURFACE_WALK) {
        g_state.pet_loco_state = PET_SURFACE_IDLE;
    }
    play_anim_locked(g_state.current_anim + (int)delta);
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeToggleAutoCycle(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    g_state.auto_cycle = !g_state.auto_cycle;
    g_state.auto_cycle_timer = 0.0f;
    if (g_state.auto_cycle) set_banner_locked(14, 2.2f);
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetCharacterForm(
        JNIEnv* /*env*/, jclass /*clazz*/, jint form_id) {
    pthread_mutex_lock(&g_state.lock);
    g_state.current_form = clampf((float)form_id, 0.0f, 3.0f);
    if (g_state.current_form == 3) set_banner_locked(15, 2.8f);
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetExpressionOverride(
        JNIEnv* /*env*/, jclass /*clazz*/, jint expr_preset) {
    pthread_mutex_lock(&g_state.lock);
    g_state.expr_override = (expr_preset >= -1 && expr_preset <= 4) ? (int)expr_preset : -1;
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeTriggerUiAction(
        JNIEnv* /*env*/, jclass /*clazz*/, jint action_id) {
    pthread_mutex_lock(&g_state.lock);
    trigger_ui_button_locked((int)action_id);
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeAdjustScale(
        JNIEnv* /*env*/, jclass /*clazz*/, jfloat ratio) {
    pthread_mutex_lock(&g_state.lock);
    g_state.char_scale = clampf(g_state.char_scale * ratio, 0.18f, 1.65f);
    if (g_state.spatial_pet_mode && g_state.pet_loco_state != PET_ON_HAND) {
        g_state.surface_base_scale = g_state.char_scale;
    }
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetHandVisMode(
        JNIEnv* /*env*/, jclass /*clazz*/, jint mode) {
    pthread_mutex_lock(&g_state.lock);
    g_state.hand_vis_mode = (mode >= 0 && mode <= 2) ? (int)mode : 0;
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetHandTrackingEnabled(
        JNIEnv* /*env*/, jclass /*clazz*/, jboolean enabled) {
    pthread_mutex_lock(&g_state.lock);
    g_state.bare_hand_cv_enabled = (enabled == JNI_TRUE);
    g_state.hand_cv_rearm_requested = true;
    g_state.hand_cv_retry_timer = 0.0f;
    g_state.hand_cv_retry_count = 0;
    if (!g_state.bare_hand_cv_enabled) {
        reset_single_hand_tracking_locked(g_state.hands[0]);
        reset_single_hand_tracking_locked(g_state.hands[1]);
    }
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT jboolean JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeIsHandTrackingEnabled(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    bool en = g_state.bare_hand_cv_enabled;
    pthread_mutex_unlock(&g_state.lock);
    return en ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeGetTrackedHandCount(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    int cnt = (g_state.hands[0].tracked ? 1 : 0) + (g_state.hands[1].tracked ? 1 : 0);
    pthread_mutex_unlock(&g_state.lock);
    return cnt;
}

JNIEXPORT jboolean JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeIsPerceptionActive(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    bool pa = g_nr.perception_active;
    pthread_mutex_unlock(&g_state.lock);
    return pa ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeOnSensorQuaternion(
        JNIEnv* /*env*/, jclass /*clazz*/, jfloat qx, jfloat qy, jfloat qz, jfloat qw) {
    pthread_mutex_lock(&g_state.lock);
    if (g_state.ext_glasses_connected) {
        g_state.has_sensor_quat = false;
    } else {
        g_state.sensor_quat = {qx, qy, qz, qw};
        g_state.has_sensor_quat = true;
    }
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeOnTouchpad(
        JNIEnv* /*env*/, jclass /*clazz*/, jint action, jfloat norm_x, jfloat norm_y, jfloat dx, jfloat dy) {
    pthread_mutex_lock(&g_state.lock);
    if (action == 0 || action == 2) {
        g_state.touch_active = true;
        g_state.touch_norm_x = norm_x;
        g_state.touch_norm_y = norm_y;
        g_state.char_yaw  += dx * 3.0f;
        g_state.vel_yaw    = dx * 10.0f;
        g_state.char_pitch = clampf(g_state.char_pitch + dy * 0.9f, -0.45f, 0.45f);
        // Gentle head-pet bliss when stroking near upper center on phone 3D preview!
        if (fabsf(dx) < 0.015f && norm_y > 0.08f && norm_y < 0.65f && fabsf(norm_x) < 0.35f) {
            g_state.pet_head_amount = fminf(1.0f, g_state.pet_head_amount + 0.18f);
        }
    } else {
        g_state.touch_active = false;
    }
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT jint JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativePollPendingEvent(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    int ev = 0;
    if (g_state.pending_event_type != 0) {
        ev = (g_state.pending_event_type << 8) | (g_state.pending_event_arg & 0xFF);
        g_state.pending_event_type = 0;
        g_state.pending_event_arg = 0;
    }
    pthread_mutex_unlock(&g_state.lock);
    return ev;
}

JNIEXPORT jint JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeGetCurrentAnim(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    int a = g_state.current_anim;
    pthread_mutex_unlock(&g_state.lock);
    return a;
}

JNIEXPORT jint JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeGetCurrentForm(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    int f = g_state.current_form;
    pthread_mutex_unlock(&g_state.lock);
    return f;
}

JNIEXPORT jboolean JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeIsAutoCycle(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    bool c = g_state.auto_cycle;
    pthread_mutex_unlock(&g_state.lock);
    return c ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeIsSpatialPetMode(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    bool sp = g_state.spatial_pet_mode;
    pthread_mutex_unlock(&g_state.lock);
    return sp ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jboolean JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeIsBattleActive(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    bool ba = g_state.battle_active;
    pthread_mutex_unlock(&g_state.lock);
    return ba ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT jint JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeGetBattlePhase(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    int bp = g_state.battle_active ? g_state.battle_phase : 0;
    pthread_mutex_unlock(&g_state.lock);
    return bp;
}

JNIEXPORT jint JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeGetBattleQueuedMove(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    int qm = g_state.battle_active ? g_state.battle_queued_move : -1;
    pthread_mutex_unlock(&g_state.lock);
    return qm;
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeQueueVoiceBattleMove(
        JNIEnv* /*env*/, jclass /*clazz*/, jint move_id) {
    pthread_mutex_lock(&g_state.lock);
    queue_or_cast_battle_move_locked((int)move_id, true);
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeUseBattleMove(
        JNIEnv* /*env*/, jclass /*clazz*/, jint move_id) {
    pthread_mutex_lock(&g_state.lock);
    queue_or_cast_battle_move_locked((int)move_id, false);
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetBattleSpecies(
        JNIEnv* /*env*/, jclass /*clazz*/, jint side, jint species_id) {
    pthread_mutex_lock(&g_state.lock);
    set_battle_species_locked((int)side, (int)species_id);
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT jint JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeGetBattleSpecies(
        JNIEnv* /*env*/, jclass /*clazz*/, jint side) {
    pthread_mutex_lock(&g_state.lock);
    if (!g_battle_roster_inited) {
        g_battle_roster_inited = true;
        g_state.combatants[0].species = BSPEC_PIKACHU;
        g_state.combatants[1].species = BSPEC_CHARIZARD;
    }
    int sp = (side == 1) ? g_state.combatants[1].species : g_state.combatants[0].species;
    pthread_mutex_unlock(&g_state.lock);
    return sp;
}

JNIEXPORT jint JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeGetBattleMoveId(
        JNIEnv* /*env*/, jclass /*clazz*/, jint slot_idx) {
    pthread_mutex_lock(&g_state.lock);
    if (!g_battle_roster_inited) {
        g_battle_roster_inited = true;
        g_state.combatants[0].species = BSPEC_PIKACHU;
        g_state.combatants[1].species = BSPEC_CHARIZARD;
    }
    int s = (slot_idx < 0) ? 0 : ((slot_idx > 3) ? 3 : (int)slot_idx);
    int mid = g_state.battle_active
            ? g_state.combatants[0].moves[s]
            : kSpeciesTable[g_state.combatants[0].species % NUM_BATTLE_SPECIES].default_moves[s];
    pthread_mutex_unlock(&g_state.lock);
    return mid;
}

JNIEXPORT jstring JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeGetStatusText(
        JNIEnv* env, jclass /*clazz*/) {
    char buf[256];
    pthread_mutex_lock(&g_state.lock);
    snprintf(buf, sizeof(buf), "%s", g_state.status_line);
    pthread_mutex_unlock(&g_state.lock);
    return env->NewStringUTF(buf);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetPreferNoElectrochromic(
        JNIEnv* /*env*/, jclass /*clazz*/, jboolean prefer_no_ec) {
    pthread_mutex_lock(&g_state.lock);
    g_state.prefer_no_electrochromic = (prefer_no_ec == JNI_TRUE);
    g_state.ec_sync_requested = false;
    if (g_state.prefer_no_electrochromic) {
        g_state.ec_guard_timer = 0.0f;
        g_state.ec_guard_stage = 0;
    }
    sync_electrochromic_preference_locked();
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT jboolean JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeIsPreferNoElectrochromic(
        JNIEnv* /*env*/, jclass /*clazz*/) {
    pthread_mutex_lock(&g_state.lock);
    bool pref = g_state.prefer_no_electrochromic;
    pthread_mutex_unlock(&g_state.lock);
    return pref ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeOnGlassForegroundChanged(
        JNIEnv* /*env*/, jclass /*clazz*/, jboolean in_foreground) {
    pthread_mutex_lock(&g_state.lock);
    g_state.glass_in_foreground = (in_foreground == JNI_TRUE);
    if (g_state.glass_in_foreground && g_state.prefer_no_electrochromic) {
        g_state.ec_guard_timer = 0.0f;
        g_state.ec_guard_stage = 0;
    }
    sync_electrochromic_preference_locked();
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeStopSession(
        JNIEnv* env, jclass /*clazz*/) {
    stop_nrsdk_session(env);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetExternalGlassesConnected(
        JNIEnv* /*env*/, jclass /*clazz*/, jboolean connected) {
    pthread_mutex_lock(&g_state.lock);
    g_state.ext_glasses_connected = (connected == JNI_TRUE);
    if (g_state.ext_glasses_connected) {
        g_state.has_sensor_quat = false;
    }
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetDisplayRenderMode(
        JNIEnv* /*env*/, jclass /*clazz*/, jint mode) {
    pthread_mutex_lock(&g_state.lock);
    int m = (int)mode;
    if (m < 0) m = 0;
    if (m > 2) m = 2;
    g_state.display_render_mode = m;
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetMirrorGlassMode(
        JNIEnv* /*env*/, jclass /*clazz*/, jboolean enabled) {
    pthread_mutex_lock(&g_state.lock);
    g_state.mirror_glass_bg_black = (enabled == JNI_TRUE);
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT void JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeSetGamepadInput(
        JNIEnv* /*env*/, jclass /*clazz*/, jfloat lx, jfloat lz, jfloat rx, jfloat ry) {
    pthread_mutex_lock(&g_state.lock);
    g_state.gamepad_walk_input = {lx, 0.0f, lz};
    g_state.gamepad_yaw_rate   = rx;
    g_state.gamepad_pitch_rate = ry;
    pthread_mutex_unlock(&g_state.lock);
}

JNIEXPORT jstring JNICALL
Java_com_xreal_pikachuxr_PikaNative_nativeGetDiagnosticSummary(
        JNIEnv* env, jclass /*clazz*/) {
    char buf[4096];
    pthread_mutex_lock(&g_state.lock);
    int models_ready = 0;
    for (int m = 0; m < NUM_MODELS; ++m) {
        if (g_models[m].ready) models_ready++;
    }
    snprintf(buf, sizeof(buf),
             "GPU: %s (%s)\n"
             "GL_VERSION: %s | MAX_TEX_SIZE: %d\n"
             "Viewport: %dx%d | RenderedFrames: %llu | SmoothFPS: %.1f\n"
             "Shaders: skinned=%u prop=%u tex=%u hand=%u vfx=%u | ModelsReady: %d/%d\n"
             "NRSDK: loader=%d session=%d apiRc=%d percActive=%d is6DoF=%d pid=%d percRc=%d has6DoFCand=%d wait6DoF=%d\n"
             "Pose: has6DoF=%d anchored6DoF=%d headFrames=%u headPos=(%.3f, %.3f, %.3f) floorY=%.3f\n"
             "Hands: cvEnabled=%d handFrames=%u h0=(trk=%d,j=%u,lay=%d) h1=(trk=%d,j=%u,lay=%d)\n"
             "DisplayMode: renderMode=%d extGlasses=%d mirrorBlack=%d preferNoEc=%d ecOverridden=%d ecSaved=%d\n"
             "PercGroup: %s\n"
             "NebulaLibDir: %s\n"
             "NebulaStageDir: %s\n"
             "ServiceParamsLen: %zu | Status: %s",
             g_diag_gl_renderer, g_diag_gl_vendor,
             g_diag_gl_version, g_diag_max_tex_size,
             g_diag_vp_w, g_diag_vp_h, (unsigned long long)g_diag_rendered_frames, g_diag_smooth_fps,
             g_prog_skinned, g_prog_prop, g_prog_tex, g_prog_hand, g_prog_battle_vfx, models_ready, NUM_MODELS,
             g_nr.loaded ? 1 : 0, g_nr.session_active ? 1 : 0, g_diag_last_api_rc,
             g_nr.perception_active ? 1 : 0, g_diag_perc_is_6dof ? 1 : 0, g_diag_active_pid,
             g_diag_last_perc_rc, g_diag_has_6dof_cand ? 1 : 0, g_perc_6dof_wait_attempts,
             g_state.has_6dof_pose ? 1 : 0, g_state.anchored_6dof ? 1 : 0, g_state.head_pose_frames,
             g_state.head_pose.m[12], g_state.head_pose.m[13], g_state.head_pose.m[14], g_state.floor_y,
             g_state.bare_hand_cv_enabled ? 1 : 0, g_state.hand_frames,
             g_state.hands[0].tracked ? 1 : 0, g_state.hands[0].joint_count, g_state.hands[0].detected_layout,
             g_state.hands[1].tracked ? 1 : 0, g_state.hands[1].joint_count, g_state.hands[1].detected_layout,
             g_state.display_render_mode, g_state.ext_glasses_connected ? 1 : 0,
             g_state.mirror_glass_bg_black ? 1 : 0, g_state.prefer_no_electrochromic ? 1 : 0,
             g_nr.ec_overridden ? 1 : 0, g_nr.saved_ec_level,
             g_diag_perc_group[0] ? g_diag_perc_group : "(none)",
             g_nebula_lib_dir[0] ? g_nebula_lib_dir : "(none)",
             g_nebula_stage_dir[0] ? g_nebula_stage_dir : "(none)",
             strlen(g_state.service_params), g_state.status_line);
    pthread_mutex_unlock(&g_state.lock);
    return env->NewStringUTF(buf);
}

} // extern "C"
