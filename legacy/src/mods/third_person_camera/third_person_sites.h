/* third_person_sites.h: engine signature resolution for third_person_camera.
 *
 * Every function and data cell is resolved by byte pattern with operand cross-checks; no virtual
 * address is hardcoded. Optional sites degrade cleanly with a log line naming what was lost.
 */
#ifndef THIRD_PERSON_SITES_H
#define THIRD_PERSON_SITES_H

#include <stdbool.h>
#include <stdint.h>

/* push ebp; mov ebp,esp; sub esp,0x88 at the head of bapview_updateCam (0x00418544). */
#define THIRD_PERSON_UPDATE_CAM_PROLOGUE 9u

/* bapView field offsets verified from bapview_buildCameraTransform (0x004181B9) and
 * bapview_updateCam (0x00418544):
 *   +0x00  int32_t state      0 follow, 1 fixed look-at / fixed heading, 2 world-fixed
 *   +0x04  float   offset[3]  camera offset from anchor (X, Y rotated; Z added unrotated)
 *   +0x14  float   anchor[3]  smoothed target position at the player's feet
 *   +0x24  float   eye[3]     composed world-space camera position
 *   +0x34  float   euler[3]   pitch (+0x34), yaw (+0x38), roll (+0x3C) in degrees */
#define TP_VIEW_STATE_OFFSET  0x00u
#define TP_VIEW_OFFSET_X      0x04u
#define TP_VIEW_OFFSET_Y      0x08u
#define TP_VIEW_OFFSET_Z      0x0Cu
#define TP_VIEW_ANCHOR_X      0x14u
#define TP_VIEW_EULER_PITCH   0x34u
#define TP_VIEW_EULER_YAW     0x38u
#define TP_VIEW_EULER_ROLL    0x3Cu
#define TP_VIEW_READ_BYTES    0x40u

/* Player record module-state field read by Plr_IsSuspended (0x00450FD8): 1 = active gameplay. */
#define TP_PLAYER_MODULE_STATE 0x04u
#define TP_PLAYER_READ_BYTES   0x08u

/* Engine input binding set value for active gameplay (0x004658C1). */
#define TP_INPUT_MODE_GAMEPLAY 0

typedef float (__cdecl *tp_raycast_line_fn_t)(uintptr_t world, const float *from, const float *to);

typedef struct third_person_sites {
    /* Required detour target and follow-camera cells. */
    uintptr_t            update_cam;
    const int32_t       *camera_override;
    volatile int32_t    *snap_countdown;
    const float         *substep_alpha;
    const float         *head_previous;
    const float         *head_current;
    volatile float      *camera_yaw_offset;
    volatile float      *yaw_lag;
    void *const         *view;
    void *const         *player_record;

    /* Optional cells: floor region pointer, world pointer + line raycast for wall collision,
     * input binding mode cell and simulation pause cell for menu/pause gating. */
    const uint8_t      **current_region;
    const uintptr_t     *world;
    tp_raycast_line_fn_t raycast_line;
    const int32_t       *input_mode;
    const int32_t       *sim_pause;
} third_person_sites_t;

bool third_person_sites_resolve(third_person_sites_t *out);

#endif /* THIRD_PERSON_SITES_H */
