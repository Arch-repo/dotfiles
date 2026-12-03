#include "motion.h"
#include <math.h>

static void rate_independence(void) {
    for (int mode = 0; mode < 3; mode++) {
        double damping = mode == 0 ? .9 : mode == 1 ? 1 : 1.4;
        AntoSpring a, b;
        anto_spring_init(&a, 144);anto_spring_init(&b, 144);
        anto_spring_retarget(&a, 496);anto_spring_retarget(&b, 496);
        for (int i = 0; i < 12; i++) anto_spring_step(&a, 1.0/60, 4.8, damping);
        for (int i = 0; i < 24; i++) anto_spring_step(&b, 1.0/120, 4.8, damping);
        g_assert_cmpfloat_with_epsilon(a.value, b.value, 1e-8);
        g_assert_cmpfloat_with_epsilon(a.velocity, b.velocity, 1e-8);
    }
}
static void settle_and_idle(void) {
    AntoSpring spring;
    anto_spring_init(&spring, 40);anto_spring_retarget(&spring, 330);
    double maximum = 40;
    gboolean moving = TRUE;
    int frames = 0;
    while (moving && frames++ < 120) {
        moving = anto_spring_step(&spring, 1.0/120, 4.8, .9);
        maximum = MAX(maximum, spring.value);
    }
    g_assert_false(moving);
    g_assert_cmpfloat(spring.value, ==, 330);
    g_assert_cmpfloat(spring.velocity, ==, 0);
    g_assert_cmpfloat(maximum, <, 334);
    g_assert_false(anto_spring_step(&spring, 1.0/120, 4.8, .9));
}
static void interrupted(void) {
    AntoSpring spring;
    anto_spring_init(&spring, 144);anto_spring_retarget(&spring, 496);
    for (int i = 0; i < 7; i++) anto_spring_step(&spring, 1.0/120, 4.8, .9);
    double velocity = spring.velocity, position = spring.value;
    anto_spring_retarget(&spring, 144);
    g_assert_cmpfloat(spring.velocity, ==, velocity);
    g_assert_cmpfloat(spring.value, ==, position);
    /* A dropped frame and several rapid direction changes stay finite. */
    for (int i = 0; i < 20; i++) {
        anto_spring_retarget(&spring, i%2 ? 144 : 496);
        anto_spring_step(&spring, i == 6 ? .07 : 1.0/144, 5.5, 1);
        g_assert_true(isfinite(spring.value));g_assert_true(isfinite(spring.velocity));
    }
    anto_spring_retarget(&spring, 144);
    for (int i = 0; i < 144; i++) anto_spring_step(&spring, 1.0/144, 6.6, 1);
    g_assert_cmpfloat(spring.value, ==, 144);
    g_assert_cmpfloat(spring.velocity, ==, 0);
}
static void invalid_input(void) {
    AntoSpring spring;
    anto_spring_init(&spring, NAN);g_assert_cmpfloat(spring.value, ==, 0);
    anto_spring_retarget(&spring, INFINITY);g_assert_cmpfloat(spring.target, ==, 0);
    anto_spring_retarget(&spring, 1);
    anto_spring_step(&spring, NAN, NAN, NAN);
    g_assert_true(isfinite(spring.value));
    anto_spring_step(&spring, 5, 5, 1);
    g_assert_cmpfloat(spring.value, ==, 1);
}
int main(int argc, char **argv) {
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/motion/refresh-rate", rate_independence);
    g_test_add_func("/motion/settles-idle", settle_and_idle);
    g_test_add_func("/motion/retarget", interrupted);
    g_test_add_func("/motion/invalid", invalid_input);
    return g_test_run();
}
