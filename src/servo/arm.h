/*
 * arm.h - simulated 2-link planar robot arm with per-joint position servos.
 *
 * Each control cycle: the end-effector target moves along a circle, inverse
 * kinematics turns it into joint-angle setpoints, two PID position servos
 * compute actuator commands, and a simple rigid-joint model integrates the
 * joint motion. All doubles, no allocation, bounded execution time.
 *
 * SPDX-License-Identifier: MIT
 */
#ifndef CT_ARM_H
#define CT_ARM_H

typedef struct {
    double kp, ki, kd;
    double integ;
    double prev_err;
    double out_limit;
} pid_t_;

typedef struct {
    double angle;    /* rad */
    double rate;     /* rad/s */
    double inertia;  /* kg m^2 */
    double damping;  /* N m s/rad */
    pid_t_ pid;
    double setpoint; /* rad */
    double command;  /* actuator command, N m (clamped) */
} joint_t;

typedef struct {
    double l1, l2;        /* link lengths, m */
    joint_t j[2];
    double t;             /* simulated time, s */
    double circle_cx, circle_cy, circle_r, circle_hz;
    double target_x, target_y;
    double max_track_err; /* worst end-effector tracking error seen, m */
} arm_t;

void arm_init(arm_t *a);

/*
 * Run one control cycle of dt seconds (the configured period). `late_s` is how
 * late this cycle started; it is fed to the model as extra integration time so
 * that a deadline miss has a visible effect on tracking error.
 * Returns the end-effector tracking error in metres.
 */
double arm_step(arm_t *a, double dt, double late_s);

/* Forward kinematics. */
void arm_fk(const arm_t *a, double q1, double q2, double *x, double *y);

/* Inverse kinematics (elbow-down). Returns 0 if reachable. */
int arm_ik(const arm_t *a, double x, double y, double *q1, double *q2);

#endif
