/* third_person_rule.h: pure arithmetic and gating rules for the third-person camera.
 *
 * Kept free of engine pointers and OS calls so unittests/third_person_camera.c can link and prove
 * the real module directly: configuration bounds, button chord rising-edge detection, cutscene and
 * menu exemptions, optical-axis pivot ray construction, wall-collision pull-in and ease-out, and
 * the exact view->offset back-solve for bapview_buildCameraTransform (0x004181B9).
 */
#ifndef THIRD_PERSON_RULE_H
#define THIRD_PERSON_RULE_H

#include <stdbool.h>
#include <stdint.h>

#define THIRD_PERSON_DEFAULT_DISTANCE        2.50f
#define THIRD_PERSON_DEFAULT_HEIGHT          1.85f
#define THIRD_PERSON_DEFAULT_SHOULDER        0.00f
#define THIRD_PERSON_DEFAULT_PITCH_DEG      -12.0f
#define THIRD_PERSON_DEFAULT_WALL_MARGIN     0.22f
#define THIRD_PERSON_DEFAULT_MIN_DISTANCE    0.45f

#define THIRD_PERSON_MIN_DISTANCE_CFG        0.50f
#define THIRD_PERSON_MAX_DISTANCE_CFG       10.00f
#define THIRD_PERSON_MIN_HEIGHT_CFG          0.50f
#define THIRD_PERSON_MAX_HEIGHT_CFG          5.00f
#define THIRD_PERSON_MIN_SHOULDER_CFG       -2.00f
#define THIRD_PERSON_MAX_SHOULDER_CFG        2.00f
#define THIRD_PERSON_MIN_PITCH_CFG         -65.00f
#define THIRD_PERSON_MAX_PITCH_CFG          45.00f
#define THIRD_PERSON_MIN_WALL_MARGIN_CFG     0.05f
#define THIRD_PERSON_MAX_WALL_MARGIN_CFG     1.00f
#define THIRD_PERSON_MIN_FLOOR_DIST_CFG      0.10f
#define THIRD_PERSON_MAX_FLOOR_DIST_CFG      2.00f

typedef struct third_person_config {
    float distance;
    float height;
    float shoulder_offset;
    float pitch_degrees;
    float wall_margin;
    float min_distance;
    bool  wall_collision;
} third_person_config_t;

typedef struct third_person_gameplay_gate {
    bool    player_valid;
    int32_t player_module_state;
    bool    view_valid;
    int32_t camera_override;
    int32_t snap_countdown;
    bool    cinematic_lock;
} third_person_gameplay_gate_t;

/* Replaces non-finite values with defaults and clamps every field into its valid range. */
void third_person_sanitize_config(third_person_config_t *cfg);

/* Normalises a finite angle in degrees into [0, 360), matching the engine's wrap helper. */
float third_person_wrap360(float degrees);

/* Reproduces updateCam's 0x004185E5 heading blend: previous + wrap180(current - previous) * a. */
float third_person_interpolated_heading(float previous, float current, float alpha);

/* True on the rising edge that completes `button_mask`, and only while `toggle_allowed` is true.
 * Always updates `*in_out_prev_held` so a button pressed during a pause or cutscene never fires
 * a delayed toggle when gameplay resumes. */
bool third_person_button_triggered(uint32_t button_mask, uint32_t held, uint32_t *in_out_prev_held,
                                   bool toggle_allowed);

/* True when the player is alive in active gameplay and no script, dialogue, cutscene or load snap
 * owns the camera. */
bool third_person_can_control_camera(const third_person_gameplay_gate_t *gate);

/* True when a toggle button press should be acted on: gameplay owns the camera, the game process
 * owns the foreground window, the gameplay binding set is active, and simulation is not paused. */
bool third_person_can_toggle(const third_person_gameplay_gate_t *gate, bool foreground,
                             bool input_is_gameplay, bool sim_paused);

/* Builds the ray from a chest/shoulder pivot inside the player's collision cylinder out to the
 * unobstructed third-person eye that bapview_buildCameraTransform (0x004181B9) would compose for
 * `anchor` and `yaw_degrees`. Returns false if any input is non-finite. */
bool third_person_compose_desired_ray(const float anchor[3], float yaw_degrees,
                                      const third_person_config_t *cfg, float out_pivot[3],
                                      float out_desired_eye[3], float *out_ray_length,
                                      float *out_pivot_z);

/* Converts a world raycast result along `pivot -> desired_eye` into a safe fraction in (0, 1]. */
float third_person_collision_fraction(float ray_length, bool hit, float hit_distance,
                                      float wall_margin, float min_distance);

/* Pulls in immediately when a wall moves closer (`target <= current` or `snap`), and eases back
 * out smoothly when the obstruction clears so doorways do not pop. */
float third_person_smooth_fraction(float current_fraction, float target_fraction, float dt_seconds,
                                   bool snap);

/* Back-solves `view->offset` (+0x04..+0x0C) so that bapview_buildCameraTransform (0x004181B9)
 * places `view->eye` at `pivot + fraction * (desired_eye - pivot)` identically. */
void third_person_solve_view_offset(const third_person_config_t *cfg, float pivot_z,
                                    float fraction, float out_view_offset[3]);

#endif /* THIRD_PERSON_RULE_H */
