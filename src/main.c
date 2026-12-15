#include <pspkernel.h>
#include <pspdisplay.h>
#include <pspge.h>
#include <pspgu.h>
#include <pspgum.h>
#include <pspctrl.h>
#include <math.h>
#include <stdlib.h>

PSP_MODULE_INFO("RDR1Demake", 0, 1, 0);
PSP_MAIN_THREAD_ATTR(THREAD_ATTR_USER | THREAD_ATTR_VFPU);

#define BUF_WIDTH 512
#define SCR_WIDTH 480
#define SCR_HEIGHT 272

#define GRID_N 64
#define CELL_SIZE 1.4f
#define VERTEX_COUNT ((GRID_N) * (GRID_N) * 6)
#define PROP_COUNT 20
#define TARGET_COUNT 6
#define BULLET_COUNT 14

typedef struct {
    unsigned int color;
    float x, y, z;
} TerrainVertex;

typedef struct {
    float x, y, z;
    float radius;
    float sx, sy, sz;
    float yaw;
    unsigned int color;
} WorldProp;

typedef struct {
    float x, y, z;
    float vx, vy, vz;
    float yaw;
    float pitch, roll;
    float speed;
    float stride;
} Mount;

typedef struct {
    float x, y, z;
    float vx, vy, vz;
    float pitch, roll;
    float spin_x, spin_z;
    int knocked;
    float hit_flash;
} TargetDummy;

typedef struct {
    int active;
    float x, y, z;
    float vx, vy, vz;
    float life;
} Projectile;

static unsigned int __attribute__((aligned(16))) g_list[262144];
static TerrainVertex __attribute__((aligned(16))) g_terrain[VERTEX_COUNT];
static WorldProp g_props[PROP_COUNT];
static TargetDummy g_targets[TARGET_COUNT];
static Projectile g_bullets[BULLET_COUNT];

static int g_running = 1;
static int g_round_num = 1;

static int exit_callback(int arg1, int arg2, void *common) {
    g_running = 0;
    return 0;
}

static int callback_thread(SceSize args, void *argp) {
    int cbid = sceKernelCreateCallback("Exit Callback", exit_callback, NULL);
    sceKernelRegisterExitCallback(cbid);
    sceKernelSleepThreadCB();
    return 0;
}

static void setup_callbacks(void) {
    int thid = sceKernelCreateThread("update_thread", callback_thread, 0x11, 0xFA0, 0, NULL);
    if (thid >= 0) {
        sceKernelStartThread(thid, 0, NULL);
    }
}

static float clampf(float v, float lo, float hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

static float lerpf(float a, float b, float t) {
    return a + (b - a) * t;
}

static float wrap_angle(float a) {
    while (a > 3.14159265f) a -= 6.2831853f;
    while (a < -3.14159265f) a += 6.2831853f;
    return a;
}

static unsigned int make_abgr(float r, float g, float b) {
    int ir = (int)clampf(r, 0.0f, 255.0f);
    int ig = (int)clampf(g, 0.0f, 255.0f);
    int ib = (int)clampf(b, 0.0f, 255.0f);
    return 0xFF000000 | ((ib & 0xFF) << 16) | ((ig & 0xFF) << 8) | (ir & 0xFF);
}

static float terrain_height(float x, float z) {
    float h1 = sinf(x * 0.10f) * cosf(z * 0.10f) * 3.4f;
    float h2 = sinf(x * 0.045f + 0.6f) * cosf(z * 0.045f - 0.35f) * 4.8f;
    float mesa = expf(-((x - 12.0f) * (x - 12.0f) + (z + 10.0f) * (z + 10.0f)) * 0.0028f) * 3.6f;
    float bowl = -expf(-((x + 13.0f) * (x + 13.0f) + (z - 11.0f) * (z - 11.0f)) * 0.0032f) * 2.8f;
    float ridge = sinf((x * 0.07f) - (z * 0.05f)) * 1.3f;
    return h1 + h2 + mesa + bowl + ridge;
}

static unsigned int height_to_color(float h, int shade_boost) {
    float t = clampf((h + 7.0f) / 15.5f, 0.0f, 1.0f);
    int r = (int)lerpf(96.0f,  212.0f, t) + shade_boost;
    int g = (int)lerpf(64.0f,  158.0f, t) + shade_boost;
    int b = (int)lerpf(42.0f,  104.0f, t) + shade_boost;
    r = (int)clampf((float)r, 0.0f, 255.0f);
    g = (int)clampf((float)g, 0.0f, 255.0f);
    b = (int)clampf((float)b, 0.0f, 255.0f);
    return 0xFF000000 | ((b & 0xFF) << 16) | ((ig_or_g: g & 0xFF) << 8) | (r & 0xFF);
}
