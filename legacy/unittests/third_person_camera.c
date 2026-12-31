/* third_person_camera.c: unit tests for third_person_rule.c and pad button naming. */
#include "unittest.h"

#include "third_person_rule.h"

#include "common/pad_buttons.h"

#include <math.h>

#define DEG_TO_RAD 0.017453292519943295f

/* Reproduces bapview_buildCameraTransform (0x004181B9) + mat34_fromEuler (0x0047CFBC) +
 * mat34_rotateVec (0x0047E34D) for state <= 1 and roll = 0, so the back-solved view->offset is
 * verified against the engine's own composition formula rather than against itself. */
static void engine_compose_eye(const float anchor[3], const float view_offset[3], float pitch_deg,
                               float yaw_deg, float out_eye[3])
{
    float pr = third_person_wrap360(pitch_deg) * DEG_TO_RAD;
    float yr = third_person_wrap360(yaw_deg) * DEG_TO_RAD;
    float cp = cosf(pr);
    float cy = cosf(yr);
    float sy = sinf(yr);

    out_eye[0] = anchor[0] + view_offset[0] * cy - view_offset[1] * sy * cp;
    out_eye[1] = anchor[1] + view_offset[0] * sy + view_offset[1] * cy * cp;
    out_eye[2] = anchor[2] + view_offset[2];
}

static void test_config_sanitization(void)
{
    third_person_config_t cfg;

    ut_section("configuration bounds and NaN guards");
    cfg.distance        = NAN;
    cfg.height          = INFINITY;
    cfg.shoulder_offset = -99.0f;
    cfg.pitch_degrees   = -120.0f;
    cfg.wall_margin     = 0.0f;
    cfg.min_distance    = 50.0f;
    cfg.wall_collision  = true;

    third_person_sanitize_config(&cfg);
    ut_near(cfg.distance, THIRD_PERSON_DEFAULT_DISTANCE, 0.0001f,
            "a non-finite distance falls back to the 2.50 m default");
    ut_near(cfg.height, THIRD_PERSON_DEFAULT_HEIGHT, 0.0001f,
            "an infinite height is rejected as non-finite and falls back to the 1.85 m default");
    cfg.height = 99.0f;
    third_person_sanitize_config(&cfg);
    ut_near(cfg.height, THIRD_PERSON_MAX_HEIGHT_CFG, 0.0001f,
            "an oversized finite height clamps to the 5.00 m ceiling");
    ut_near(cfg.shoulder_offset, THIRD_PERSON_MIN_SHOULDER_CFG, 0.0001f,
            "shoulder offset clamps at -2.00 m");
    ut_near(cfg.pitch_degrees, THIRD_PERSON_MIN_PITCH_CFG, 0.0001f,
            "pitch clamps at -65 degrees");
    ut_near(cfg.wall_margin, THIRD_PERSON_MIN_WALL_MARGIN_CFG, 0.0001f,
            "wall margin clamps at 0.05 m");
    ut_near(cfg.min_distance, THIRD_PERSON_MAX_FLOOR_DIST_CFG, 0.0001f,
            "minimum distance clamps to its 2.00 m ceiling and below distance");
}

static void test_toggle_edge_and_gating(void)
{
    uint32_t                     prev = 0u;
    uint32_t                     select_bit = pad_buttons_named("Select");
    uint32_t                     chord = pad_buttons_named("LS RS");
    third_person_gameplay_gate_t gate;

    ut_section("Select button alias and rising-edge toggle detection");
    ut_check(select_bit == PAD_BUTTON_BACK, "Select maps to PAD_BUTTON_BACK (0x0020)");

    ut_check(!third_person_button_triggered(select_bit, 0u, &prev, true),
             "an idle controller does not toggle");
    ut_check(third_person_button_triggered(select_bit, select_bit, &prev, true),
             "pressing Select triggers once on the rising edge");
    ut_check(!third_person_button_triggered(select_bit, select_bit, &prev, true),
             "holding Select across frames does not retrigger");
    ut_check(!third_person_button_triggered(select_bit, 0u, &prev, true),
             "releasing Select does not trigger");

    /* Pressing Select while paused or in a cutscene must be swallowed, not queued. */
    ut_check(!third_person_button_triggered(select_bit, select_bit, &prev, false),
             "a press while toggle_allowed is false does not fire");
    ut_check(!third_person_button_triggered(select_bit, select_bit, &prev, true),
             "still holding Select when gameplay resumes does not fire a stale toggle");
    (void)third_person_button_triggered(select_bit, 0u, &prev, true);

    /* Multi-button chord support. */
    prev = 0u;
    ut_check(!third_person_button_triggered(chord, PAD_BUTTON_LEFT_THUMB, &prev, true),
             "half of a two-button chord does not fire");
    ut_check(third_person_button_triggered(chord, chord, &prev, true),
             "completing the chord fires once");

    ut_section("cutscene, dialogue, menu and focus gating");
    gate.player_valid        = true;
    gate.player_module_state = 1;
    gate.view_valid          = true;
    gate.camera_override     = 0;
    gate.snap_countdown      = 0;
    gate.cinematic_lock      = false;

    ut_check(third_person_can_control_camera(&gate) &&
             third_person_can_toggle(&gate, true, true, false),
             "ordinary active gameplay allows both camera control and toggling");

    gate.camera_override = 1;
    ut_check(!third_person_can_control_camera(&gate),
             "a forced scripted camera region (gOver != 0) exempts the camera");
    gate.camera_override = 0;

    gate.cinematic_lock = true;
    ut_check(!third_person_can_control_camera(&gate),
             "the cinematic input lock exempts the camera");
    gate.cinematic_lock = false;

    gate.player_module_state = 2;
    ut_check(!third_person_can_control_camera(&gate),
             "a non-gameplay player state (such as death) exempts the camera");
    gate.player_module_state = 1;

    ut_check(!third_person_can_toggle(&gate, false, true, false),
             "pressing Select while another window is in front does not toggle");
    ut_check(!third_person_can_toggle(&gate, true, false, false),
             "pressing Select in a menu or dialogue binding mode does not toggle");
    ut_check(!third_person_can_toggle(&gate, true, true, true),
             "pressing Select while simulation is paused does not toggle");
}

static void test_camera_geometry_and_wall_backsolve(void)
{
    static const float YAWS[]      = { 0.0f, 37.5f, 90.0f, 180.0f, 270.0f, 359.2f };
    static const float FRACTIONS[] = { 1.0f, 0.72f, 0.40f, 0.15f };
    third_person_config_t cfg;
    float                 anchor[3] = { 12.0f, -8.5f, 3.25f };
    float                 pivot[3];
    float                 desired_eye[3];
    float                 solved_offset[3];
    float                 composed_eye[3];
    float                 ray_len = 0.0f;
    float                 pivot_z = 0.0f;
    size_t                i;
    size_t                j;

    ut_section("camera ray geometry and exact bapview_buildCameraTransform back-solve");
    cfg.distance        = 2.50f;
    cfg.height          = 1.85f;
    cfg.shoulder_offset = 0.35f;
    cfg.pitch_degrees   = -12.0f;
    cfg.wall_margin     = 0.22f;
    cfg.min_distance    = 0.45f;
    cfg.wall_collision  = true;

    for (i = 0; i < sizeof YAWS / sizeof YAWS[0]; ++i) {
        bool ok = third_person_compose_desired_ray(anchor, YAWS[i], &cfg, pivot, desired_eye,
                                                   &ray_len, &pivot_z);
        ut_check(ok && ray_len > 2.0f, "desired ray builds with finite positive length");

        for (j = 0; j < sizeof FRACTIONS / sizeof FRACTIONS[0]; ++j) {
            float t = FRACTIONS[j];
            float expected_x = pivot[0] + t * (desired_eye[0] - pivot[0]);
            float expected_y = pivot[1] + t * (desired_eye[1] - pivot[1]);
            float expected_z = pivot[2] + t * (desired_eye[2] - pivot[2]);

            third_person_solve_view_offset(&cfg, pivot_z, t, solved_offset);
            engine_compose_eye(anchor, solved_offset, cfg.pitch_degrees, YAWS[i], composed_eye);

            ut_check(fabsf(composed_eye[0] - expected_x) < 0.0005f &&
                     fabsf(composed_eye[1] - expected_y) < 0.0005f &&
                     fabsf(composed_eye[2] - expected_z) < 0.0005f,
                     "engine-composed eye lands directly on the collision-clamped ray point");
        }
    }

    ut_section("wall collision pull-in and ease-out");
    ut_near(third_person_collision_fraction(2.5f, false, 0.0f, 0.22f, 0.45f), 1.0f, 0.0001f,
            "an unobstructed ray uses full camera distance");
    ut_near(third_person_collision_fraction(2.5f, true, 1.50f, 0.22f, 0.45f),
            (1.50f - 0.22f) / 2.5f, 0.0001f,
            "a wall at 1.50 m pulls the eye in by the 0.22 m margin");
    {
        /* Player backed flush against a wall 0.25 m behind the pivot: eye must stay < 0.25 m! */
        float close_t = third_person_collision_fraction(2.5f, true, 0.25f, 0.22f, 0.45f);
        ut_check(close_t * 2.5f < 0.25f && close_t * 2.5f >= 0.05f,
                 "a wall closer than min_distance never pushes the eye behind the wall");
    }
    ut_near(third_person_smooth_fraction(1.0f, 0.40f, 0.016f, false), 0.40f, 0.0001f,
            "pulling in against a wall is immediate so no frame clips behind geometry");
    {
        float eased = third_person_smooth_fraction(0.40f, 1.0f, 0.016f, false);
        ut_check(eased > 0.40f && eased < 1.0f,
                 "returning to full distance eases out smoothly once the wall clears");
    }
    ut_near(third_person_smooth_fraction(0.40f, 1.0f, 0.016f, true), 1.0f, 0.0001f,
            "a fresh toggle or cutscene return snaps immediately to the target distance");

    ut_section("heading seam interpolation");
    ut_near(third_person_interpolated_heading(358.0f, 2.0f, 0.5f), 0.0f, 0.001f,
            "heading interpolation crosses the 360/0 seam the short way");
}

int main(void)
{
    test_config_sanitization();
    test_toggle_edge_and_gating();
    test_camera_geometry_and_wall_backsolve();
    return ut_summary("third_person_camera");
}
