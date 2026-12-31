/* third_person_sites.c: see third_person_sites.h. */
#include "third_person_sites.h"

#include "common/logging.h"
#include "common/memory.h"
#include "common/signature.h"

#include <stddef.h>
#include <string.h>

/* --- 0x00418544  bapview_updateCam prologue, scripted override, snap countdown and alpha ------ *
 *
 *   55 8B EC 81 EC 88000000   push ebp; mov ebp,esp; sub esp,0x88   <- 9-byte detour prologue
 *   A1 <gr>          / 50     forced camera region index
 *   8B 0D <gOver>    / 51     non-zero while a script forces a camera region
 *   8B 15 <reset>    / 52     snap countdown frames remaining
 *   A1 <frames>      / 50     target updates since last camera update
 *   68 <fmt> / 6A 01 / 6A 00 / E8 <printf> / 83 C4 1C
 *   C7 05 <frames> 00000000   frames := 0 (cross-checked against the first frames operand)
 *   8B 0D <alpha> / 89 4D C4  substep interpolation factor */
static const uint8_t SIG_CAMERA_UPDATE[] = {
    0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x88, 0x00, 0x00, 0x00,
    0xA1, 0x00, 0x00, 0x00, 0x00, 0x50,
    0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, 0x51,
    0x8B, 0x15, 0x00, 0x00, 0x00, 0x00, 0x52,
    0xA1, 0x00, 0x00, 0x00, 0x00, 0x50,
    0x68, 0x00, 0x00, 0x00, 0x00,
    0x6A, 0x01, 0x6A, 0x00,
    0xE8, 0x00, 0x00, 0x00, 0x00,
    0x83, 0xC4, 0x1C,
    0xC7, 0x05, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00,
    0x89, 0x4D, 0xC4
};
static const uint8_t MSK_CAMERA_UPDATE[] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF
};
#define OFFSET_UPDATE_OVERRIDE  0x11u
#define OFFSET_UPDATE_RESET     0x18u
#define OFFSET_UPDATE_FRAMES_1  0x1Eu
#define OFFSET_UPDATE_FRAMES_2  0x36u
#define OFFSET_UPDATE_ALPHA     0x40u

/* --- 0x004185E5  updateCam interpolated player heading history -------------------------------- */
static const uint8_t SIG_CAMERA_INTERP[] = {
    0x8B, 0x15, 0x00, 0x00, 0x00, 0x00, 0x52,
    0xA1, 0x00, 0x00, 0x00, 0x00, 0x50,
    0xE8, 0x00, 0x00, 0x00, 0x00,
    0x83, 0xC4, 0x08,
    0xD9, 0x55, 0xD4,
    0xD8, 0x4D, 0xC4,
    0xD8, 0x05, 0x00, 0x00, 0x00, 0x00,
    0xD9, 0x5D, 0xD8
};
static const uint8_t MSK_CAMERA_INTERP[] = {
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF
};
#define OFFSET_INTERP_HEAD_CUR    0x02u
#define OFFSET_INTERP_HEAD_PREV_1 0x08u
#define OFFSET_INTERP_HEAD_PREV_2 0x1Du

/* --- 0x00418C81  updateCam yaw offset recentre lerp ------------------------------------------ */
static const uint8_t SIG_CAMERA_RECENTRE[] = {
    0x8B, 0x0D, 0x00, 0x00, 0x00, 0x00, 0x51,
    0x8B, 0x15, 0x00, 0x00, 0x00, 0x00, 0x52,
    0xA1, 0x00, 0x00, 0x00, 0x00, 0x50,
    0xE8, 0x00, 0x00, 0x00, 0x00,
    0x83, 0xC4, 0x0C,
    0xD9, 0x1D, 0x00, 0x00, 0x00, 0x00
};
static const uint8_t MSK_CAMERA_RECENTRE[] = {
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00
};
#define OFFSET_RECENTRE_OFFSET_1 0x09u
#define OFFSET_RECENTRE_YAW_LAG  0x0Fu
#define OFFSET_RECENTRE_OFFSET_2 0x1Eu

/* --- 0x00418EDD  updateCam camera object pointer and yaw offset cross-check ------------------- */
static const uint8_t SIG_CAMERA_VIEW[] = {
    0xA1, 0x00, 0x00, 0x00, 0x00,
    0xD9, 0x40, 0x38,
    0xD9, 0x5D, 0xE0,
    0xD9, 0x45, 0xD8,
    0xD8, 0x05, 0x00, 0x00, 0x00, 0x00
};
static const uint8_t MSK_CAMERA_VIEW[] = {
    0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00
};
#define OFFSET_VIEW_OBJECT 0x01u
#define OFFSET_VIEW_OFFSET 0x10u

/* --- 0x004187CE  updateCam world pointer and region array lookup ------------------------------ *
 *
 *   83 3D <g_world> 00        cmp [g_world], 0
 *   0F 84 <rel32>             je  no_world
 *   8B 4D DC                  mov ecx, [ebp-0x24]        region index 0..15
 *   C1 E1 05                  shl ecx, 5                 32 bytes per region
 *   8B 15 <g_world>           mov edx, [g_world]         same world pointer again
 *   8D 84 0A B40A0000         lea eax, [edx+ecx+0x0AB4]  world->cameraRegions[idx]
 *   A3 <current_region>       mov [current_region], eax */
static const uint8_t SIG_CAMERA_WORLD[] = {
    0x83, 0x3D, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x0F, 0x84, 0x00, 0x00, 0x00, 0x00,
    0x8B, 0x4D, 0xDC,
    0xC1, 0xE1, 0x05,
    0x8B, 0x15, 0x00, 0x00, 0x00, 0x00,
    0x8D, 0x84, 0x0A, 0xB4, 0x0A, 0x00, 0x00,
    0xA3, 0x00, 0x00, 0x00, 0x00
};
static const uint8_t MSK_CAMERA_WORLD[] = {
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00
};
#define OFFSET_WORLD_CELL_1 0x02u
#define OFFSET_WORLD_CELL_2 0x15u
#define OFFSET_WORLD_REGION 0x21u

/* --- 0x00450FD8  Plr_IsSuspended: loads the player record pointer and tests +0x04 ------------ */
static const uint8_t SIG_IS_SUSPENDED[] = {
    0x55, 0x8B, 0xEC,
    0xA1, 0x00, 0x00, 0x00, 0x00,
    0x83, 0x78, 0x04, 0x00,
    0x75, 0x07,
    0xB8, 0x01, 0x00, 0x00, 0x00,
    0xEB, 0x02,
    0x33, 0xC0,
    0x5D, 0xC3
};
static const uint8_t MSK_IS_SUSPENDED[] = {
    0xFF, 0xFF, 0xFF,
    0xFF, 0x00, 0x00, 0x00, 0x00,
    0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF,
    0xFF, 0xFF,
    0xFF, 0xFF
};
#define OFFSET_PLAYER_CELL 0x04u

/* --- 0x0040D933  bapmap_raycastLine(world, from, to) -> hit distance + 1e-5, or <= 0 --------- */
static const uint8_t SIG_RAYCAST_LINE[] = {
    0x55, 0x8B, 0xEC, 0x81, 0xEC, 0x28, 0x02, 0x00, 0x00, 0x57,
    0x8B, 0x45, 0x10, 0x8B, 0x4D, 0x0C,
    0xD9, 0x00, 0xD8, 0x21, 0xD9, 0x9D, 0xE0, 0xFD, 0xFF, 0xFF,
    0x8B, 0x55, 0x10, 0x8B, 0x45, 0x0C,
    0xD9, 0x42, 0x04, 0xD8, 0x60, 0x04, 0xD9, 0x9D, 0xE4, 0xFD, 0xFF, 0xFF
};
#define RAYCAST_LINE_PROLOGUE 9u

/* --- 0x004658C1  input_setMode: active input binding set cell (0 = gameplay) ----------------- */
static const uint8_t SIG_INPUT_SET_MODE[] = {
    0x55, 0x8B, 0xEC, 0x51, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x3B, 0x45, 0x08,
    0x75, 0x02, 0xEB, 0x4A
};
static const uint8_t MSK_INPUT_SET_MODE[] = {
    0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0xFF, 0xFF
};
#define OFFSET_INPUT_MODE_CELL 0x05u

/* --- 0x0043EA13  sys_frame simulation pause gate --------------------------------------------- */
static const uint8_t SIG_SIM_GATE[] = {
    0x83, 0x3D, 0x00, 0x00, 0x00, 0x00, 0x00, 0x75, 0x13,
    0x83, 0x3D, 0x00, 0x00, 0x00, 0x00, 0x00, 0x75, 0x0A, 0x6A, 0x00, 0xE8
};
static const uint8_t MSK_SIM_GATE[] = {
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF,
    0xFF, 0xFF, 0x00, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF
};
#define OFFSET_SIM_PAUSE_CELL 0x0Bu

_Static_assert(sizeof SIG_CAMERA_UPDATE == sizeof MSK_CAMERA_UPDATE, "updateCam mask length");
_Static_assert(sizeof SIG_CAMERA_INTERP == sizeof MSK_CAMERA_INTERP, "camera_interp mask length");
_Static_assert(sizeof SIG_CAMERA_RECENTRE == sizeof MSK_CAMERA_RECENTRE, "recentre mask length");
_Static_assert(sizeof SIG_CAMERA_VIEW == sizeof MSK_CAMERA_VIEW, "camera_view mask length");
_Static_assert(sizeof SIG_CAMERA_WORLD == sizeof MSK_CAMERA_WORLD, "camera_world mask length");
_Static_assert(sizeof SIG_IS_SUSPENDED == sizeof MSK_IS_SUSPENDED, "is_suspended mask length");
_Static_assert(sizeof SIG_INPUT_SET_MODE == sizeof MSK_INPUT_SET_MODE, "input_setMode mask length");
_Static_assert(sizeof SIG_SIM_GATE == sizeof MSK_SIM_GATE, "sim_gate mask length");

enum {
    SITE_CAMERA_UPDATE,
    SITE_CAMERA_INTERP,
    SITE_CAMERA_RECENTRE,
    SITE_CAMERA_VIEW,
    SITE_CAMERA_WORLD,
    SITE_PLAYER_SUSPEND,
    SITE_RAYCAST_LINE,
    SITE_INPUT_MODE,
    SITE_SIM_GATE,
    SITE_COUNT
};

static signature_t sites[SITE_COUNT] = {
    SIGNATURE_ENTRY_DETOUR_MASKED("camera_update", SIG_CAMERA_UPDATE, MSK_CAMERA_UPDATE,
                                  THIRD_PERSON_UPDATE_CAM_PROLOGUE),
    SIGNATURE_ENTRY_MASKED("camera_interp", SIG_CAMERA_INTERP, MSK_CAMERA_INTERP),
    SIGNATURE_ENTRY_MASKED("camera_recentre", SIG_CAMERA_RECENTRE, MSK_CAMERA_RECENTRE),
    SIGNATURE_ENTRY_MASKED("camera_view", SIG_CAMERA_VIEW, MSK_CAMERA_VIEW),
    SIGNATURE_ENTRY_MASKED("camera_world", SIG_CAMERA_WORLD, MSK_CAMERA_WORLD),
    SIGNATURE_ENTRY_MASKED("player_suspend", SIG_IS_SUSPENDED, MSK_IS_SUSPENDED),
    SIGNATURE_ENTRY_DETOUR("raycast_line", SIG_RAYCAST_LINE, RAYCAST_LINE_PROLOGUE),
    SIGNATURE_ENTRY_MASKED("input_set_mode", SIG_INPUT_SET_MODE, MSK_INPUT_SET_MODE),
    SIGNATURE_ENTRY_MASKED("sim_gate", SIG_SIM_GATE, MSK_SIM_GATE)
};

static bool read_cell(uintptr_t site, uintptr_t offset, const char *what, uint32_t *out)
{
    if (site == 0 || !memory_read_image_cell(site + offset, sizeof(uint32_t), out)) {
        log_warning("%s did not resolve inside the host image", what);
        return false;
    }
    return true;
}

static bool read_cell_twice(uintptr_t site, uintptr_t first, uintptr_t second, const char *what,
                            uint32_t *out)
{
    uint32_t a = 0;
    uint32_t b = 0;

    if (!read_cell(site, first, what, &a) || !read_cell(site, second, what, &b)) {
        return false;
    }
    if (a != b) {
        log_warning("%s operands disagree (%08X vs %08X), refused", what, (unsigned)a,
                    (unsigned)b);
        return false;
    }
    *out = a;
    return true;
}

bool third_person_sites_resolve(third_person_sites_t *out)
{
    uint32_t frames = 0;
    uint32_t override_cell = 0;
    uint32_t reset_cell = 0;
    uint32_t alpha_cell = 0;
    uint32_t head_prev = 0;
    uint32_t head_cur = 0;
    uint32_t yaw_offset = 0;
    uint32_t yaw_lag = 0;
    uint32_t view_cell = 0;
    uint32_t view_offset_check = 0;
    uint32_t player_cell = 0;
    uint32_t world_cell = 0;
    uint32_t region_cell = 0;
    uint32_t mode_cell = 0;
    uint32_t pause_cell = 0;

    if (out == NULL) {
        return false;
    }
    memset(out, 0, sizeof *out);

    (void)signature_resolve_table(sites, SITE_COUNT);

    if (sites[SITE_CAMERA_UPDATE].address == 0 ||
        !read_cell_twice(sites[SITE_CAMERA_UPDATE].address, OFFSET_UPDATE_FRAMES_1,
                         OFFSET_UPDATE_FRAMES_2, "camera frame counter", &frames) ||
        !read_cell(sites[SITE_CAMERA_UPDATE].address, OFFSET_UPDATE_OVERRIDE,
                   "scripted-camera flag", &override_cell) ||
        !read_cell(sites[SITE_CAMERA_UPDATE].address, OFFSET_UPDATE_RESET,
                   "camera snap countdown", &reset_cell) ||
        !read_cell(sites[SITE_CAMERA_UPDATE].address, OFFSET_UPDATE_ALPHA,
                   "substep alpha", &alpha_cell)) {
        return false;
    }

    if (sites[SITE_CAMERA_INTERP].address == 0 ||
        !read_cell_twice(sites[SITE_CAMERA_INTERP].address, OFFSET_INTERP_HEAD_PREV_1,
                         OFFSET_INTERP_HEAD_PREV_2, "previous player heading", &head_prev) ||
        !read_cell(sites[SITE_CAMERA_INTERP].address, OFFSET_INTERP_HEAD_CUR,
                   "current player heading", &head_cur) ||
        head_prev == head_cur) {
        return false;
    }

    if (sites[SITE_CAMERA_RECENTRE].address == 0 ||
        !read_cell_twice(sites[SITE_CAMERA_RECENTRE].address, OFFSET_RECENTRE_OFFSET_1,
                         OFFSET_RECENTRE_OFFSET_2, "camera yaw offset", &yaw_offset) ||
        !read_cell(sites[SITE_CAMERA_RECENTRE].address, OFFSET_RECENTRE_YAW_LAG,
                   "camera yaw recentre rate", &yaw_lag) ||
        yaw_offset == yaw_lag) {
        return false;
    }

    if (sites[SITE_CAMERA_VIEW].address == 0 ||
        !read_cell(sites[SITE_CAMERA_VIEW].address, OFFSET_VIEW_OBJECT,
                   "camera view object", &view_cell) ||
        !read_cell(sites[SITE_CAMERA_VIEW].address, OFFSET_VIEW_OFFSET,
                   "camera view yaw offset", &view_offset_check) ||
        view_offset_check != yaw_offset) {
        log_warning("camera_view did not agree on the yaw offset cell, refused");
        return false;
    }

    if (sites[SITE_PLAYER_SUSPEND].address == 0 ||
        !read_cell(sites[SITE_PLAYER_SUSPEND].address, OFFSET_PLAYER_CELL,
                   "player record pointer", &player_cell)) {
        return false;
    }

    out->update_cam        = sites[SITE_CAMERA_UPDATE].address;
    out->camera_override   = (const int32_t *)(uintptr_t)override_cell;
    out->snap_countdown    = (volatile int32_t *)(uintptr_t)reset_cell;
    out->substep_alpha     = (const float *)(uintptr_t)alpha_cell;
    out->head_previous     = (const float *)(uintptr_t)head_prev;
    out->head_current      = (const float *)(uintptr_t)head_cur;
    out->camera_yaw_offset = (volatile float *)(uintptr_t)yaw_offset;
    out->yaw_lag           = (volatile float *)(uintptr_t)yaw_lag;
    out->view              = (void *const *)(uintptr_t)view_cell;
    out->player_record     = (void *const *)(uintptr_t)player_cell;

    if (sites[SITE_CAMERA_WORLD].address != 0 &&
        read_cell_twice(sites[SITE_CAMERA_WORLD].address, OFFSET_WORLD_CELL_1, OFFSET_WORLD_CELL_2,
                        "camera world pointer", &world_cell) &&
        read_cell(sites[SITE_CAMERA_WORLD].address, OFFSET_WORLD_REGION,
                  "current camera region", &region_cell)) {
        out->world          = (const uintptr_t *)(uintptr_t)world_cell;
        out->current_region = (const uint8_t **)(uintptr_t)region_cell;
    } else {
        log_warning("camera_world did not resolve; wall collision raycast will stay inactive");
    }

    if (sites[SITE_RAYCAST_LINE].address != 0) {
        out->raycast_line = (tp_raycast_line_fn_t)sites[SITE_RAYCAST_LINE].address;
    } else {
        log_warning("raycast_line did not resolve; wall collision raycast will stay inactive");
    }

    if (sites[SITE_INPUT_MODE].address != 0 &&
        memory_read_image_cell(sites[SITE_INPUT_MODE].address + OFFSET_INPUT_MODE_CELL,
                               sizeof(int32_t), &mode_cell)) {
        out->input_mode = (const int32_t *)(uintptr_t)mode_cell;
    }
    if (sites[SITE_SIM_GATE].address != 0 &&
        memory_read_image_cell(sites[SITE_SIM_GATE].address + OFFSET_SIM_PAUSE_CELL,
                               sizeof(int32_t), &pause_cell)) {
        out->sim_pause = (const int32_t *)(uintptr_t)pause_cell;
    }

    return true;
}
