/* SPDX-License-Identifier: MIT */
#include "arm.h"

#include <math.h>
#include <string.h>

static double clamp(double v, double lo, double hi) { return v < lo ? lo : (v > hi ? hi : v); }

static double pid_update(pid_t_ *p, double err, double dt)
{
    p->integ = clamp(p->integ + err * dt, -1.0, 1.0);
    double deriv = (err - p->prev_err) / dt;
    p->prev_err = err;
    return clamp(p->kp * err + p->ki * p->integ + p->kd * deriv, -p->out_limit, p->out_limit);
}

void arm_fk(const arm_t *a, double q1, double q2, double *x, double *y)
{
    *x = a->l1 * cos(q1) + a->l2 * cos(q1 + q2);
    *y = a->l1 * sin(q1) + a->l2 * sin(q1 + q2);
}

int arm_ik(const arm_t *a, double x, double y, double *q1, double *q2)
{
    double r2 = x * x + y * y;
    double c2 = (r2 - a->l1 * a->l1 - a->l2 * a->l2) / (2.0 * a->l1 * a->l2);
    if (c2 < -1.0 || c2 > 1.0)
        return -1;
    double s2 = sqrt(1.0 - c2 * c2);
    *q2 = atan2(s2, c2);
    *q1 = atan2(y, x) - atan2(a->l2 * s2, a->l1 + a->l2 * c2);
    return 0;
}

void arm_init(arm_t *a)
{
    memset(a, 0, sizeof *a);
    a->l1 = 0.40;
    a->l2 = 0.30;
    a->circle_cx = 0.45;
    a->circle_cy = 0.15;
    a->circle_r = 0.10;
    a->circle_hz = 0.5;
    for (int i = 0; i < 2; i++) {
        a->j[i].inertia = i == 0 ? 0.08 : 0.03;
        a->j[i].damping = 0.02;
        a->j[i].pid = (pid_t_){ .kp = i == 0 ? 120.0 : 50.0, .ki = 5.0,
                                .kd = i == 0 ? 5.0 : 2.0, .out_limit = 20.0 };
    }
    /* Start on the trajectory so the run measures tracking, not homing. */
    double q1, q2;
    arm_ik(a, a->circle_cx + a->circle_r, a->circle_cy, &q1, &q2);
    a->j[0].angle = q1;
    a->j[1].angle = q2;
    a->j[0].pid.prev_err = 0;
    a->j[1].pid.prev_err = 0;
}

double arm_step(arm_t *a, double dt, double late_s)
{
    /* 1. trajectory */
    double w = 2.0 * M_PI * a->circle_hz;
    a->target_x = a->circle_cx + a->circle_r * cos(w * a->t);
    a->target_y = a->circle_cy + a->circle_r * sin(w * a->t);

    /* 2. inverse kinematics -> joint setpoints */
    double q1, q2;
    if (arm_ik(a, a->target_x, a->target_y, &q1, &q2) == 0) {
        a->j[0].setpoint = q1;
        a->j[1].setpoint = q2;
    }

    /* 3. joint position servos */
    for (int i = 0; i < 2; i++) {
        joint_t *j = &a->j[i];
        j->command = pid_update(&j->pid, j->setpoint - j->angle, dt);
    }

    /* 4. plant: the previous command was held for (dt + late_s); a late cycle
     *    means the joint coasted on a stale command for longer. */
    double hold = dt + late_s;
    const int sub = 4;
    double h = hold / sub;
    for (int s = 0; s < sub; s++) {
        for (int i = 0; i < 2; i++) {
            joint_t *j = &a->j[i];
            double acc = (j->command - j->damping * j->rate) / j->inertia;
            j->rate += acc * h;
            j->angle += j->rate * h;
        }
    }
    a->t += hold;

    double x, y;
    arm_fk(a, a->j[0].angle, a->j[1].angle, &x, &y);
    double err = hypot(x - a->target_x, y - a->target_y);
    if (a->t > 0.5 && err > a->max_track_err) /* ignore the start-up transient */
        a->max_track_err = err;
    return err;
}
