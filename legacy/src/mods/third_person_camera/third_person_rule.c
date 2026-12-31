/* third_person_rule.c: see third_person_rule.h. */
#include "third_person_rule.h"

#include <math.h>
#include <stddef.h>

#define DEG_TO_RAD          0.017453292519943295f
#define PIVOT_Z_MIN         0.50f
#define PIVOT_Z_MAX         1.55f
#define WALL_HARD_FLOOR     0.05f
#define CLOSE_WALL_RATIO    0.80f
#define EASE_OUT_RATE       10.0f
#define DT_CAP_SECONDS      0.10f
#define PLAYER_STATE_ACTIVE 1

static float clamp_or_default(float value, float low, float high, float fallback)
{
    if (!isfinite(value)) {
        return fallback;
    }
    if (value < low) {
        return low;
    }
    if (value > high) {
        return high;
    }
    return value;
}

void third_person_sanitize_config(third_person_config_t *cfg)
{
    if (cfg == NULL) {
        return;
    }
    cfg->distance = clamp_or_default(cfg->distance, THIRD_PERSON_MIN_DISTANCE_CFG,
                                     THIRD_PERSON_MAX_DISTANCE_CFG, THIRD_PERSON_DEFAULT_DISTANCE);
    cfg->height = clamp_or_default(cfg->height, THIRD_PERSON_MIN_HEIGHT_CFG,
                                   THIRD_PERSON_MAX_HEIGHT_CFG, THIRD_PERSON_DEFAULT_HEIGHT);
    cfg->shoulder_offset = clamp_or_default(cfg->shoulder_offset, THIRD_PERSON_MIN_SHOULDER_CFG,
                                            THIRD_PERSON_MAX_SHOULDER_CFG,
                                            THIRD_PERSON_DEFAULT_SHOULDER);
    cfg->pitch_degrees = clamp_or_default(cfg->pitch_degrees, THIRD_PERSON_MIN_PITCH_CFG,
                                          THIRD_PERSON_MAX_PITCH_CFG,
                                          THIRD_PERSON_DEFAULT_PITCH_DEG);
    cfg->wall_margin = clamp_or_default(cfg->wall_margin, THIRD_PERSON_MIN_WALL_MARGIN_CFG,
                                        THIRD_PERSON_MAX_WALL_MARGIN_CFG,
                                        THIRD_PERSON_DEFAULT_WALL_MARGIN);
    cfg->min_distance = clamp_or_default(cfg->min_distance, THIRD_PERSON_MIN_FLOOR_DIST_CFG,
                                         THIRD_PERSON_MAX_FLOOR_DIST_CFG,
                                         THIRD_PERSON_DEFAULT_MIN_DISTANCE);
    if (cfg->min_distance > cfg->distance) {
        cfg->min_distance = cfg->distance;
    }
}

float third_person_wrap360(float degrees)
{
    float wrapped;

    if (!isfinite(degrees)) {
        return 0.0f;
    }
    wrapped = fmodf(degrees, 360.0f);
    if (wrapped < 0.0f) {
        wrapped += 360.0f;
    }
    /* A tiny negative value such as -1e-9 rounds to 360.0f after adding 360.0f in float32. */
    if (wrapped >= 360.0f) {
        wrapped -= 360.0f;
    }
    return wrapped;
}

static float wrap180(float degrees)
{
    float wrapped = third_person_wrap360(degrees);

    if (wrapped >= 180.0f) {
        wrapped -= 360.0f;
    }
    return wrapped;
}

float third_person_interpolated_heading(float previous, float current, float alpha)
{
    float clamped_alpha;

    if (!isfinite(previous) || !isfinite(current) || !isfinite(alpha)) {
        return 0.0f;
    }
    clamped_alpha = alpha;
    if (clamped_alpha < 0.0f) {
        clamped_alpha = 0.0f;
    } else if (clamped_alpha > 1.0f) {
        clamped_alpha = 1.0f;
    }
    return third_person_wrap360(previous + wrap180(current - previous) * clamped_alpha);
}

bool third_person_button_triggered(uint32_t button_mask, uint32_t held, uint32_t *in_out_prev_held,
                                   bool toggle_allowed)
{
    uint32_t prev;
    uint32_t pressed;

    if (in_out_prev_held == NULL) {
        return false;
    }
    prev = *in_out_prev_held;
    *in_out_prev_held = held;

    if (!toggle_allowed || button_mask == 0u) {
        return false;
    }
    pressed = held & ~prev;
    return (pressed & button_mask) != 0u && (held & button_mask) == button_mask;
}

bool third_person_can_control_camera(const third_person_gameplay_gate_t *gate)
{
    if (gate == NULL) {
        return false;
    }
    return gate->player_valid &&
           gate->player_module_state == PLAYER_STATE_ACTIVE &&
           gate->view_valid &&
           gate->camera_override == 0 &&
           gate->snap_countdown == 0 &&
           !gate->cinematic_lock;
}

bool third_person_can_toggle(const third_person_gameplay_gate_t *gate, bool foreground,
                             bool input_is_gameplay, bool sim_paused)
{
    return foreground && input_is_gameplay && !sim_paused && third_person_can_control_camera(gate);
}

bool third_person_compose_desired_ray(const float anchor[3], float yaw_degrees,
                                      const third_person_config_t *cfg, float out_pivot[3],
                                      float out_desired_eye[3], float *out_ray_length,
                                      float *out_pivot_z)
{
    float pitch_rad;
    float yaw_rad;
    float cp;
    float sp;
    float cy;
    float sy;
    float off_x;
    float off_y;
    float pivot_z;
    float dx;
    float dy;
    float dz;

    if (anchor == NULL || cfg == NULL || out_pivot == NULL || out_desired_eye == NULL ||
        out_ray_length == NULL || out_pivot_z == NULL ||
        !isfinite(anchor[0]) || !isfinite(anchor[1]) || !isfinite(anchor[2]) ||
        !isfinite(yaw_degrees)) {
        return false;
    }

    /* Matches bapview_buildCameraTransform (0x004181B9) + mat34_fromEuler (0x0047CFBC) for roll=0:
     *   eye.x = anchor.x + offset.x * cos(yaw) - offset.y * sin(yaw) * cos(pitch)
     *   eye.y = anchor.y + offset.x * sin(yaw) + offset.y * cos(yaw) * cos(pitch)
     *   eye.z = anchor.z + offset.z */
    pitch_rad = third_person_wrap360(cfg->pitch_degrees) * DEG_TO_RAD;
    yaw_rad   = third_person_wrap360(yaw_degrees) * DEG_TO_RAD;
    cp        = cosf(pitch_rad);
    sp        = sinf(pitch_rad);
    cy        = cosf(yaw_rad);
    sy        = sinf(yaw_rad);

    off_x = cfg->shoulder_offset;
    off_y = -cfg->distance;

    /* Place the ray origin on the camera's own optical centerline above the player's feet, clamped
     * well inside Obi-Wan's 1.75 m body cylinder so a wall can never sit between the player and the
     * pivot and pulling the eye inward along the ray preserves vertical framing. */
    pivot_z = cfg->height + cfg->distance * sp;
    if (pivot_z < PIVOT_Z_MIN) {
        pivot_z = PIVOT_Z_MIN;
    } else if (pivot_z > PIVOT_Z_MAX) {
        pivot_z = PIVOT_Z_MAX;
    }

    out_pivot[0] = anchor[0];
    out_pivot[1] = anchor[1];
    out_pivot[2] = anchor[2] + pivot_z;

    out_desired_eye[0] = anchor[0] + off_x * cy - off_y * sy * cp;
    out_desired_eye[1] = anchor[1] + off_x * sy + off_y * cy * cp;
    out_desired_eye[2] = anchor[2] + cfg->height;

    dx = out_desired_eye[0] - out_pivot[0];
    dy = out_desired_eye[1] - out_pivot[1];
    dz = out_desired_eye[2] - out_pivot[2];

    *out_ray_length = sqrtf(dx * dx + dy * dy + dz * dz);
    *out_pivot_z    = pivot_z;
    return isfinite(*out_ray_length);
}

float third_person_collision_fraction(float ray_length, bool hit, float hit_distance,
                                      float wall_margin, float min_distance)
{
    float safe_distance;
    float fraction;

    if (!hit || !(ray_length > 1e-4f) || !isfinite(ray_length) || !isfinite(hit_distance)) {
        return 1.0f;
    }
    if (hit_distance >= ray_length) {
        return 1.0f;
    }
    if (hit_distance <= 0.0f) {
        safe_distance = WALL_HARD_FLOOR;
    } else {
        safe_distance = hit_distance - wall_margin;
        if (safe_distance < min_distance) {
            /* Never clamp past the wall itself when the player backs flush against one. */
            safe_distance = (hit_distance > min_distance) ? min_distance
                                                          : (hit_distance * CLOSE_WALL_RATIO);
        }
        if (safe_distance < WALL_HARD_FLOOR) {
            safe_distance = (hit_distance > WALL_HARD_FLOOR) ? WALL_HARD_FLOOR
                                                             : (hit_distance * 0.50f);
        }
    }
    if (safe_distance > ray_length) {
        safe_distance = ray_length;
    }
    fraction = safe_distance / ray_length;
    if (fraction < 0.0f) {
        return 0.0f;
    }
    if (fraction > 1.0f) {
        return 1.0f;
    }
    return fraction;
}

float third_person_smooth_fraction(float current_fraction, float target_fraction, float dt_seconds,
                                   bool snap)
{
    float dt;
    float weight;

    if (!isfinite(target_fraction)) {
        return 1.0f;
    }
    if (target_fraction < 0.0f) {
        target_fraction = 0.0f;
    } else if (target_fraction > 1.0f) {
        target_fraction = 1.0f;
    }

    if (snap || !isfinite(current_fraction) || !(current_fraction > 0.0f) ||
        target_fraction <= current_fraction) {
        return target_fraction;
    }

    dt = isfinite(dt_seconds) ? dt_seconds : 0.0f;
    if (dt <= 0.0f) {
        return current_fraction;
    }
    if (dt > DT_CAP_SECONDS) {
        dt = DT_CAP_SECONDS;
    }
    weight = 1.0f - expf(-dt * EASE_OUT_RATE);
    return current_fraction + (target_fraction - current_fraction) * weight;
}

void third_person_solve_view_offset(const third_person_config_t *cfg, float pivot_z,
                                    float fraction, float out_view_offset[3])
{
    float t;

    if (cfg == NULL || out_view_offset == NULL) {
        return;
    }
    t = isfinite(fraction) ? fraction : 1.0f;
    if (t < 0.0f) {
        t = 0.0f;
    } else if (t > 1.0f) {
        t = 1.0f;
    }

    /* Because bapview_buildCameraTransform rotates (offset.x, offset.y, 0) linearly by (pitch, yaw)
     * and adds offset.z unrotated, scaling X and Y by `t` and interpolating Z from `pivot_z` to
     * `height` yields eye == pivot + t * (desired_eye - pivot) for every yaw and pitch. */
    out_view_offset[0] = t * cfg->shoulder_offset;
    out_view_offset[1] = t * (-cfg->distance);
    out_view_offset[2] = pivot_z + t * (cfg->height - pivot_z);
}
