/* third_person_camera.c: behind-the-back third-person perspective toggle.
 *
 * ==============================================================================================
 * Why this hooks bapview_updateCam and cooperates with enhanced_input and framerate_fix
 *
 * The 1999 camera is authored per floor polygon: open areas place the eye three to five metres
 * above the player pitched steeply down (-40 to -70 degrees), and corridors switch to fixed room
 * corners (view->state 1 or 2). Both styles are written inside bapview_updateCam (0x00418544)
 * once per rendered frame, and bapview_buildCameraTransform (0x004181B9) composes the matrix and
 * the eye position from view->state, view->offset, view->anchor and view->euler at the start of
 * the following frame.
 *
 * Chaining onto bapview_updateCam lets every upstream mod do its own job untouched:
 *   * framerate_fix keeps smoothing view->anchor between simulation substeps;
 *   * enhanced_input keeps driving mouse look, per-frame view_lead, pad left-stick steering and
 *     optional FreeLook / CameraFollow;
 *   * when a script takes the camera (gOver != 0 or the cinematic input lock is held) or the
 *     player is not in active gameplay, this hook stands aside completely so cutscenes, dialogues
 *     and death cameras play as authored, then snaps cleanly back to third-person afterwards;
 *   * toggling third-person OFF raises snap_countdown = 1 for that one call, which tells the
 *     engine's own cut branch (0x00418D5E) to restore the current floor polygon's authored state,
 *     offset, pitch and yaw immediately and decrement snap_countdown back to 0 at 0x00418FBF.
 */
#include "third_person_camera.h"

#include "third_person_rule.h"
#include "third_person_sites.h"

#include "common/cinematic_gate.h"
#include "common/detour.h"
#include "common/host_image.h"
#include "common/ini.h"
#include "common/logging.h"
#include "common/memory.h"
#include "common/pad_buttons.h"
#include "common/text.h"

#include <windows.h>
#include <xinput.h>

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define TP_SECTION             "third_person_camera"
#define PAD_SECTION            "controller_input"
#define ENHANCED_INPUT_SECTION "enhanced_input"
#define TOGGLE_DEFAULT         "Select"
#define PAD_RETRY_SECONDS      2.0f
#define DT_MAX_SECONDS         0.10f
#define FOREGROUND_POLL_MS     8u
#define INI_POLL_MS            500u
#define RECENTRE_FROZEN        1.0f
#define MIN_RAYCAST_LENGTH     0.10f
#define MAX_TOGGLE_LOGS        64u

typedef int32_t (__cdecl *update_cam_fn_t)(void);

static struct {
    bool                  installed;
    bool                  active;
    bool                  just_toggled;
    bool                  driving_last_frame;
    float                 current_fraction;

    int32_t               pad_slot;
    uint32_t              toggle_buttons;
    int32_t               toggle_key;
    uint32_t              prev_pad_buttons;
    bool                  prev_key_down;
    float                 pad_retry_in;
    bool                  pad_logged;

    LARGE_INTEGER         qpc_freq;
    LONGLONG              last_qpc;

    DWORD                 fg_last_ms;
    bool                  fg_cached;
    bool                  fg_polled;

    DWORD                 ini_last_ms;
    bool                  free_look_owns_yaw;
    bool                  ini_polled;

    uint32_t              toggle_log_count;
    third_person_config_t cfg;
    third_person_sites_t  sites;
    detour_t              update_detour;
} tp;

static float frame_seconds(void)
{
    LARGE_INTEGER now;
    float         dt = 0.0f;

    QueryPerformanceCounter(&now);
    if (tp.last_qpc != 0 && tp.qpc_freq.QuadPart > 0) {
        dt = (float)((double)(now.QuadPart - tp.last_qpc) / (double)tp.qpc_freq.QuadPart);
    }
    tp.last_qpc = now.QuadPart;
    if (dt < 0.0f || dt > DT_MAX_SECONDS) {
        dt = DT_MAX_SECONDS;
    }
    return dt;
}

static bool foreground_is_ours(void)
{
    DWORD now = GetTickCount();

    if (!tp.fg_polled || (now - tp.fg_last_ms) >= FOREGROUND_POLL_MS) {
        HWND  front = GetForegroundWindow();
        DWORD owner = 0;

        tp.fg_last_ms = now;
        tp.fg_polled  = true;
        if (front == NULL) {
            tp.fg_cached = false;
        } else {
            GetWindowThreadProcessId(front, &owner);
            tp.fg_cached = (owner == GetCurrentProcessId());
        }
    }
    return tp.fg_cached;
}

static bool free_look_drives_yaw(void)
{
    DWORD now = GetTickCount();

    if (!tp.ini_polled || (now - tp.ini_last_ms) >= INI_POLL_MS) {
        bool free_look = ini_read_bool(ENHANCED_INPUT_SECTION, "FreeLook", false);
        bool strafe    = ini_read_bool(ENHANCED_INPUT_SECTION, "Strafe", false);
        bool follow    = ini_read_bool(ENHANCED_INPUT_SECTION, "CameraFollow", false);

        tp.ini_last_ms        = now;
        tp.ini_polled         = true;
        tp.free_look_owns_yaw = free_look || (strafe && follow);
    }
    return tp.free_look_owns_yaw;
}

static bool poll_toggle_pressed(float dt, bool allow_toggle)
{
    bool triggered = false;

    if (tp.toggle_buttons != 0u) {
        if (tp.pad_retry_in > 0.0f) {
            tp.pad_retry_in -= dt;
        } else {
            XINPUT_STATE raw;
            DWORD        res;

            memset(&raw, 0, sizeof raw);
            res = XInputGetState((DWORD)tp.pad_slot, &raw);
            if (res == ERROR_SUCCESS) {
                if (!tp.pad_logged) {
                    tp.pad_logged = true;
                    log_info("controller answered in XInput slot %d for perspective toggle",
                             (int)tp.pad_slot);
                }
                if (third_person_button_triggered(tp.toggle_buttons,
                                                  (uint32_t)raw.Gamepad.wButtons,
                                                  &tp.prev_pad_buttons, allow_toggle)) {
                    triggered = true;
                }
            } else {
                tp.prev_pad_buttons = 0u;
                tp.pad_retry_in     = PAD_RETRY_SECONDS;
            }
        }
    }

    if (tp.toggle_key > 0 && tp.toggle_key < 256) {
        bool down = (((uint16_t)GetAsyncKeyState(tp.toggle_key) & 0x8000u) != 0u);

        if (allow_toggle && down && !tp.prev_key_down) {
            triggered = true;
        }
        tp.prev_key_down = down;
    }

    return triggered;
}

static void build_gameplay_gate(third_person_gameplay_gate_t *gate, uint8_t **out_view)
{
    void *player = NULL;
    void *view   = NULL;

    memset(gate, 0, sizeof *gate);
    *out_view = NULL;

    if (memory_try_read((uintptr_t)tp.sites.player_record, &player, sizeof player) &&
        player != NULL && memory_try_readable((uintptr_t)player, TP_PLAYER_READ_BYTES)) {
        gate->player_valid        = true;
        gate->player_module_state = *(const int32_t *)((const uint8_t *)player +
                                                       TP_PLAYER_MODULE_STATE);
    }

    if (memory_try_read((uintptr_t)tp.sites.view, &view, sizeof view) &&
        view != NULL && memory_try_readable((uintptr_t)view, TP_VIEW_READ_BYTES)) {
        gate->view_valid = true;
        *out_view        = (uint8_t *)view;
    }

    gate->camera_override = *tp.sites.camera_override;
    gate->snap_countdown  = *tp.sites.snap_countdown;
    gate->cinematic_lock  = cinematic_gate_script_owns_camera();
}

static void apply_third_person_view(uint8_t *view, float dt, bool free_look_yaw)
{
    float anchor[3];
    float pivot[3];
    float desired_eye[3];
    float solved_offset[3];
    float ray_length = 0.0f;
    float pivot_z    = 0.0f;
    float yaw;
    float target_fraction;
    bool  hit        = false;
    float hit_dist   = 0.0f;
    bool  snap;

    yaw = third_person_wrap360(*(const float *)(view + TP_VIEW_EULER_YAW));
    if (!free_look_yaw) {
        *tp.sites.camera_yaw_offset = 0.0f;
    } else if (*(const int32_t *)(view + TP_VIEW_STATE_OFFSET) != 0) {
        float interp = third_person_interpolated_heading(*tp.sites.head_previous,
                                                         *tp.sites.head_current,
                                                         *tp.sites.substep_alpha);

        *tp.sites.camera_yaw_offset = third_person_wrap360(yaw - interp);
    }

    *(int32_t *)(view + TP_VIEW_STATE_OFFSET) = 0;
    if (tp.sites.current_region != NULL) {
        *tp.sites.current_region = NULL;
    }

    memcpy(anchor, view + TP_VIEW_ANCHOR_X, sizeof anchor);
    if (!third_person_compose_desired_ray(anchor, yaw, &tp.cfg, pivot, desired_eye, &ray_length,
                                          &pivot_z)) {
        return;
    }

    if (tp.cfg.wall_collision && tp.sites.raycast_line != NULL && tp.sites.world != NULL &&
        ray_length > MIN_RAYCAST_LENGTH) {
        uintptr_t world = 0;

        if (memory_try_read((uintptr_t)tp.sites.world, &world, sizeof world) && world != 0u) {
            float raw_hit = tp.sites.raycast_line(world, pivot, desired_eye);

            if (isfinite(raw_hit) && raw_hit > 0.0f) {
                hit      = true;
                hit_dist = (raw_hit > 1e-5f) ? (raw_hit - 1e-5f) : 0.0f;
            }
        }
    }

    target_fraction = third_person_collision_fraction(ray_length, hit, hit_dist,
                                                      tp.cfg.wall_margin, tp.cfg.min_distance);
    snap = tp.just_toggled || !tp.driving_last_frame;
    tp.current_fraction = third_person_smooth_fraction(tp.current_fraction, target_fraction, dt,
                                                       snap);

    third_person_solve_view_offset(&tp.cfg, pivot_z, tp.current_fraction, solved_offset);

    *(float *)(view + TP_VIEW_OFFSET_X)    = solved_offset[0];
    *(float *)(view + TP_VIEW_OFFSET_Y)    = solved_offset[1];
    *(float *)(view + TP_VIEW_OFFSET_Z)    = solved_offset[2];
    *(float *)(view + TP_VIEW_EULER_PITCH) = third_person_wrap360(tp.cfg.pitch_degrees);
    *(float *)(view + TP_VIEW_EULER_YAW)   = yaw;
    *(float *)(view + TP_VIEW_EULER_ROLL)  = 0.0f;

    tp.driving_last_frame = true;
    tp.just_toggled       = false;
}

static int32_t __cdecl hook_update_cam(void)
{
    update_cam_fn_t              original = (update_cam_fn_t)tp.update_detour.original;
    third_person_gameplay_gate_t gate;
    uint8_t                     *view = NULL;
    float                        dt   = frame_seconds();
    bool                         input_gameplay;
    bool                         sim_paused;
    bool                         allow_toggle;
    bool                         free_look_yaw;
    int32_t                      result;

    build_gameplay_gate(&gate, &view);
    input_gameplay = (tp.sites.input_mode == NULL) ||
                     (*tp.sites.input_mode == TP_INPUT_MODE_GAMEPLAY);
    sim_paused     = (tp.sites.sim_pause != NULL) && (*tp.sites.sim_pause != 0);
    allow_toggle   = third_person_can_toggle(&gate, foreground_is_ours(), input_gameplay,
                                             sim_paused);

    if (poll_toggle_pressed(dt, allow_toggle)) {
        tp.active       = !tp.active;
        tp.just_toggled = true;
        if (tp.toggle_log_count < MAX_TOGGLE_LOGS) {
            ++tp.toggle_log_count;
            log_info("perspective toggled to %s",
                     tp.active ? "third-person" : "authored default");
        }
        if (!tp.active) {
            /* Ask updateCam's own cut branch to restore the floor polygon's authored camera
             * immediately and decrement snap_countdown back to zero before returning. */
            *tp.sites.snap_countdown = 1;
            tp.driving_last_frame    = false;
            tp.just_toggled          = false;
            tp.current_fraction      = 1.0f;
            return original();
        }
    }

    if (!tp.active || !third_person_can_control_camera(&gate) || view == NULL) {
        tp.driving_last_frame = false;
        tp.just_toggled       = false;
        return original();
    }

    free_look_yaw = free_look_drives_yaw();

    /* Present a clean follow state to enhanced_input before it builds its own camera gate, and
     * freeze the region-yaw damper while behind-the-back follow owns the yaw so angled regions on
     * the floor never pull the camera sideways. updateCam rewrites yaw_lag at its tail. */
    *(int32_t *)(view + TP_VIEW_STATE_OFFSET) = 0;
    if (tp.sites.current_region != NULL) {
        *tp.sites.current_region = NULL;
    }
    if (!free_look_yaw) {
        *tp.sites.camera_yaw_offset = 0.0f;
        *tp.sites.yaw_lag           = RECENTRE_FROZEN;
    }

    result = original();

    /* Re-read the view pointer in case original() replaced or invalidated anything. */
    build_gameplay_gate(&gate, &view);
    if (view != NULL && gate.camera_override == 0 && !gate.cinematic_lock) {
        apply_third_person_view(view, dt, free_look_yaw);
    } else {
        tp.driving_last_frame = false;
    }

    return result;
}

void third_person_camera_install(void)
{
    char toggle_words[64];

    log_init(TP_SECTION, false);
    if (!host_image_resolve()) {
        log_error("no 32-bit host image, so third_person_camera stays off");
        return;
    }

    if (!ini_read_bool(TP_SECTION, "Enabled", true)) {
        log_info("Enabled=0, so third_person_camera leaves the camera untouched");
        return;
    }

    tp.active            = ini_read_bool(TP_SECTION, "StartActive", false);
    tp.current_fraction  = 1.0f;
    tp.pad_slot          = ini_read_int(PAD_SECTION, "ControllerIndex", 0);
    if (tp.pad_slot < 0 || tp.pad_slot > 3) {
        tp.pad_slot = 0;
    }

    if (!ini_read_string(TP_SECTION, "ToggleButton", TOGGLE_DEFAULT, toggle_words,
                         sizeof toggle_words)) {
        text_format(toggle_words, sizeof toggle_words, "%s", TOGGLE_DEFAULT);
    }
    tp.toggle_buttons = pad_buttons_named(toggle_words);
    if (tp.toggle_buttons == 0u && _stricmp(toggle_words, "none") != 0) {
        log_warning("ToggleButton=%s names no known controller button; falling back to %s",
                    toggle_words, TOGGLE_DEFAULT);
        tp.toggle_buttons = pad_buttons_named(TOGGLE_DEFAULT);
        text_format(toggle_words, sizeof toggle_words, "%s", TOGGLE_DEFAULT);
    }

    tp.toggle_key = ini_read_int(TP_SECTION, "ToggleKey", 0);
    if (tp.toggle_key < 0 || tp.toggle_key >= 256) {
        tp.toggle_key = 0;
    }

    tp.cfg.distance        = ini_read_float(TP_SECTION, "Distance", THIRD_PERSON_DEFAULT_DISTANCE);
    tp.cfg.height          = ini_read_float(TP_SECTION, "Height", THIRD_PERSON_DEFAULT_HEIGHT);
    tp.cfg.shoulder_offset = ini_read_float(TP_SECTION, "ShoulderOffset",
                                            THIRD_PERSON_DEFAULT_SHOULDER);
    tp.cfg.pitch_degrees   = ini_read_float(TP_SECTION, "Pitch", THIRD_PERSON_DEFAULT_PITCH_DEG);
    tp.cfg.wall_collision  = ini_read_bool(TP_SECTION, "WallCollision", true);
    tp.cfg.wall_margin     = ini_read_float(TP_SECTION, "WallMargin",
                                            THIRD_PERSON_DEFAULT_WALL_MARGIN);
    tp.cfg.min_distance    = ini_read_float(TP_SECTION, "MinDistance",
                                            THIRD_PERSON_DEFAULT_MIN_DISTANCE);
    third_person_sanitize_config(&tp.cfg);

    (void)cinematic_gate_install();
    if (!third_person_sites_resolve(&tp.sites)) {
        log_warning("required camera sites did not resolve; third_person_camera stays off");
        return;
    }

    QueryPerformanceFrequency(&tp.qpc_freq);
    tp.installed = true;

    if (!detour_install(&tp.update_detour, tp.sites.update_cam, (const void *)hook_update_cam,
                        THIRD_PERSON_UPDATE_CAM_PROLOGUE)) {
        tp.installed = false;
        log_error("bapview_updateCam at %08X could not be detoured; third_person_camera stays off",
                  (unsigned)tp.sites.update_cam);
        return;
    }

    log_info("installed on bapview_updateCam (%08X): start=%s, pad_slot=%d, button=%s (mask %04X), "
             "key=%d, distance=%.2f, height=%.2f, shoulder=%.2f, pitch=%.1f, wall_collision=%s",
             (unsigned)tp.sites.update_cam, tp.active ? "third-person" : "default",
             (int)tp.pad_slot, toggle_words, (unsigned)tp.toggle_buttons, (int)tp.toggle_key,
             (double)tp.cfg.distance, (double)tp.cfg.height, (double)tp.cfg.shoulder_offset,
             (double)tp.cfg.pitch_degrees,
             (tp.cfg.wall_collision && tp.sites.raycast_line != NULL && tp.sites.world != NULL)
                 ? "on" : "off");
}
