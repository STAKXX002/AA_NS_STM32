#include "alignment.h"
#include "axis.h"
#include "system.h"
#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>

typedef enum {
    AX_UNHOMED,
    AX_HOMING_MAX,
    AX_HOMING_BACKOFF,
    AX_READY,
    AX_MOVING
} AxState;

typedef enum {
    ALIGN_IDLE,
    ALIGN_HOMING,
    ALIGN_STAGE_1_MOVING,
    ALIGN_STAGE_2_MOVING,
    ALIGN_RETURN_0_MOVING
} AlignState;

static MotionStage current_stage = STAGE_UNHOMED;
static AlignState  align_state   = ALIGN_IDLE;
static AxState     ax_state[NUM_AXES];
static uint32_t    stateStart[NUM_AXES];
static uint32_t    stageStart = 0;
static long        travel[NUM_AXES];

static void init_axis_state(int i) {
    ax_state[i] = AX_UNHOMED;
    travel[i] = AXIS_TRAVEL_STEPS;
}

static void fmt_mm(char *out, size_t n, long steps) {
    long a = labs(steps);
    long milli = (a * 1000L + STEPS_PER_MM / 2) / STEPS_PER_MM;
    snprintf(out, n, "%s%ld.%03ld", steps < 0 ? "-" : "", milli / 1000L, milli % 1000L);
}

static void fault_axis(int i, const char *msg) {
    char buf[40];
    snprintf(buf, sizeof(buf), "A%d %s", i + 1, msg);
    system_fault(buf);
}

static const char *state_name(AxState s) {
    switch (s) {
    case AX_UNHOMED:        return "UNHOMED";
    case AX_HOMING_MAX:     return "HOMING";
    case AX_HOMING_BACKOFF: return "HOMING";
    case AX_READY:          return "READY";
    case AX_MOVING:         return "MOVING";
    }
    return "?";
}

void alignment_init(TIM_HandleTypeDef *htim) {
    axis_init(htim);
    current_stage = STAGE_UNHOMED;
    align_state = ALIGN_IDLE;
    for (int i = 0; i < NUM_AXES; i++) init_axis_state(i);
}

void alignment_home(int axis, bool measure_travel) {
    (void)measure_travel;
    int lo, hi;
    if (axis < 0) {
        lo = 0;
        hi = NUM_AXES - 1;
    } else {
        if (axis >= NUM_AXES) return;
        lo = hi = axis;
    }

    /* Check switches before initiating motion */
    for (int i = lo; i <= hi; i++) {
        if (axis_min_active(i)) { fault_axis(i, "MIN ACTIVE"); return; }
        if (axis_max_active(i)) { fault_axis(i, "MAX ACTIVE"); return; }
    }

    align_state = ALIGN_HOMING;
    for (int i = lo; i <= hi; i++) {
        axis_enable(i, true);
        axis_set_zero(i);
        axis_move_to(i, SEARCH_STEPS);
        ax_state[i] = AX_HOMING_MAX;
        stateStart[i] = HAL_GetTick();
        printf("A%d HOME\r\n", i + 1);
    }
}

bool alignment_stage_goto(int target_stage) {
    if (system_in_fault()) {
        printf("FAULT - RST REQUIRED\r\n");
        return false;
    }
    if (alignment_any_busy()) {
        printf("BUSY\r\n");
        return false;
    }

    if (target_stage == 0) {
        if (current_stage == STAGE_UNHOMED) {
            alignment_home(-1, false);
            return true;
        } else if (current_stage == STAGE_0) {
            printf("STAGE 0 READY\r\n");
            return true;
        } else if (current_stage == STAGE_1) {
            /* Return to Stage 0 from Stage 1: move Pair 1 (A1, A3) back to MAX */
            printf("STAGE 0 START\r\n");
            ax_state[0] = AX_MOVING;
            ax_state[2] = AX_MOVING;
            align_state = ALIGN_RETURN_0_MOVING;
            stageStart = HAL_GetTick();
            axis_move_pair(0, travel[0]);
            return true;
        } else if (current_stage == STAGE_2) {
            /* Return to Stage 0 from Stage 2: move all axes back to MAX */
            printf("STAGE 0 START\r\n");
            for (int i = 0; i < NUM_AXES; i++) ax_state[i] = AX_MOVING;
            align_state = ALIGN_RETURN_0_MOVING;
            stageStart = HAL_GetTick();
            axis_move_all(AXIS_TRAVEL_STEPS);
            return true;
        }
    } else if (target_stage == 1) {
        if (current_stage == STAGE_UNHOMED) {
            printf("NO HOME\r\n");
            return false;
        }
        if (current_stage != STAGE_0) {
            printf("INVALID STAGE\r\n");
            return false;
        }
        /* Stage 1: Pair 1 (A1, A3) move together to MIN position (0) */
        printf("STAGE 1 START\r\n");
        ax_state[0] = AX_MOVING;
        ax_state[2] = AX_MOVING;
        align_state = ALIGN_STAGE_1_MOVING;
        stageStart = HAL_GetTick();
        axis_move_pair(0, 0);
        return true;
    } else if (target_stage == 2) {
        if (current_stage == STAGE_UNHOMED) {
            printf("NO HOME\r\n");
            return false;
        }
        if (current_stage != STAGE_1) {
            printf("INVALID STAGE\r\n");
            return false;
        }
        /* Stage 2: Pair 2 (A2, A4) move together to MIN position (0) */
        printf("STAGE 2 START\r\n");
        ax_state[1] = AX_MOVING;
        ax_state[3] = AX_MOVING;
        align_state = ALIGN_STAGE_2_MOVING;
        stageStart = HAL_GetTick();
        axis_move_pair(1, 0);
        return true;
    }

    printf("INVALID\r\n");
    return false;
}

bool alignment_stage_next(void) {
    if (current_stage == STAGE_UNHOMED) return alignment_stage_goto(0);
    if (current_stage == STAGE_0)       return alignment_stage_goto(1);
    if (current_stage == STAGE_1)       return alignment_stage_goto(2);
    if (current_stage == STAGE_2)       return alignment_stage_goto(0);
    return false;
}

int alignment_current_stage(void) {
    return (int)current_stage;
}

void alignment_halt(int i) {
    if (i < 0 || i >= NUM_AXES) return;
    axis_halt(i);
    ax_state[i] = AX_UNHOMED;
    current_stage = STAGE_UNHOMED;
    align_state = ALIGN_IDLE;
    printf("A%d HALT\r\n", i + 1);
}

void alignment_reset(void) {
    current_stage = STAGE_UNHOMED;
    align_state = ALIGN_IDLE;
    axis_enable_all(true);
    for (int i = 0; i < NUM_AXES; i++) {
        axis_halt(i);
        axis_set_zero(i);
        axis_clear_stop(i);
        init_axis_state(i);
    }
}

void alignment_emergency_stop(void) {
    current_stage = STAGE_UNHOMED;
    align_state = ALIGN_IDLE;
    for (int i = 0; i < NUM_AXES; i++) {
        axis_halt(i);
        init_axis_state(i);
    }
    axis_enable_all(false);
}

bool alignment_axis_busy(int i) {
    if (i < 0 || i >= NUM_AXES) return false;
    return ax_state[i] != AX_UNHOMED && ax_state[i] != AX_READY;
}

bool alignment_axis_homed(int i) {
    if (i < 0 || i >= NUM_AXES) return false;
    return current_stage != STAGE_UNHOMED && ax_state[i] == AX_READY;
}

bool alignment_any_busy(void) {
    if (align_state != ALIGN_IDLE) return true;
    for (int i = 0; i < NUM_AXES; i++) {
        if (alignment_axis_busy(i)) return true;
    }
    return false;
}

long alignment_travel_steps(int i) {
    if (i < 0 || i >= NUM_AXES) return 0;
    return travel[i];
}

void alignment_print_status(void) {
    for (int i = 0; i < NUM_AXES; i++) {
        char p[16], t[16];
        fmt_mm(p, sizeof(p), axis_pos(i));
        fmt_mm(t, sizeof(t), travel[i]);
        printf("A%d %s POS %s TRAVEL %s MIN %d MAX %d\r\n", i + 1, state_name(ax_state[i]),
               p, t, axis_min_active(i) ? 1 : 0, axis_max_active(i) ? 1 : 0);
    }
    if (current_stage == STAGE_UNHOMED) {
        printf("STAGE UNHOMED\r\n");
    } else {
        printf("STAGE %d\r\n", (int)current_stage);
    }
}

void alignment_update(uint32_t now) {
    if (system_in_fault()) return;

    if (align_state == ALIGN_HOMING) {
        bool all_ready = true;
        for (int i = 0; i < NUM_AXES; i++) {
            if (ax_state[i] == AX_HOMING_MAX) {
                AxisStop stop = axis_stop_reason(i);
                uint32_t elapsed = now - stateStart[i];
                if (stop == STOP_MAX) {
                    axis_clear_stop(i);
                    printf("A%d MAX HIT\r\n", i + 1);
                    axis_move_to(i, axis_pos(i) - BACKOFF_STEPS);
                    ax_state[i] = AX_HOMING_BACKOFF;
                    stateStart[i] = now;
                    all_ready = false;
                } else if (axis_min_active(i) || stop == STOP_MIN) {
                    fault_axis(i, "MIN HIT WHILE HOMING");
                    return;
                } else if (elapsed > HOME_TIMEOUT_MS) {
                    fault_axis(i, "HOME TIMEOUT");
                    return;
                } else if (axis_done(i) && axis_pos(i) >= SEARCH_STEPS) {
                    fault_axis(i, "MAX NOT FOUND");
                    return;
                } else {
                    all_ready = false;
                }
            } else if (ax_state[i] == AX_HOMING_BACKOFF) {
                AxisStop stop = axis_stop_reason(i);
                uint32_t elapsed = now - stateStart[i];
                if (stop == STOP_MIN || axis_min_active(i)) {
                    fault_axis(i, "MIN HIT WHILE HOMING");
                    return;
                } else if (elapsed > BACKOFF_TIMEOUT_MS) {
                    fault_axis(i, "BACKOFF TIMEOUT");
                    return;
                } else if (axis_done(i)) {
                    if (axis_max_active(i)) {
                        fault_axis(i, "MAX STUCK");
                        return;
                    }
                    axis_set_pos(i, travel[i]);
                    axis_clear_stop(i);
                    ax_state[i] = AX_READY;
                    printf("A%d HOMED\r\n", i + 1);
                } else {
                    all_ready = false;
                }
            } else if (ax_state[i] != AX_READY) {
                all_ready = false;
            }
        }
        if (all_ready) {
            align_state = ALIGN_IDLE;
            current_stage = STAGE_0;
            printf("STAGE 0 READY\r\n");
        }
        return;
    }

    if (align_state == ALIGN_STAGE_1_MOVING) {
        int pair_axes[2] = {0, 2};
        for (int k = 0; k < 2; k++) {
            int i = pair_axes[k];
            AxisStop stop = axis_stop_reason(i);
            if (stop == STOP_MIN || stop == STOP_MAX || axis_min_active(i) || axis_max_active(i)) {
                fault_axis(i, "SWITCH ACTIVE");
                return;
            }
        }
        if (now - stageStart > STAGE_TIMEOUT_MS) {
            system_fault("STAGE 1 TIMEOUT");
            return;
        }
        if (axis_done(0) && axis_done(2)) {
            ax_state[0] = AX_READY;
            ax_state[2] = AX_READY;
            align_state = ALIGN_IDLE;
            current_stage = STAGE_1;
            printf("STAGE 1 READY\r\n");
        }
        return;
    }

    if (align_state == ALIGN_STAGE_2_MOVING) {
        int pair_axes[2] = {1, 3};
        for (int k = 0; k < 2; k++) {
            int i = pair_axes[k];
            AxisStop stop = axis_stop_reason(i);
            if (stop == STOP_MIN || stop == STOP_MAX || axis_min_active(i) || axis_max_active(i)) {
                fault_axis(i, "SWITCH ACTIVE");
                return;
            }
        }
        if (now - stageStart > STAGE_TIMEOUT_MS) {
            system_fault("STAGE 2 TIMEOUT");
            return;
        }
        if (axis_done(1) && axis_done(3)) {
            ax_state[1] = AX_READY;
            ax_state[3] = AX_READY;
            align_state = ALIGN_IDLE;
            current_stage = STAGE_2;
            printf("STAGE 2 READY\r\n");
        }
        return;
    }

    if (align_state == ALIGN_RETURN_0_MOVING) {
        for (int i = 0; i < NUM_AXES; i++) {
            AxisStop stop = axis_stop_reason(i);
            if (stop == STOP_MIN || stop == STOP_MAX || axis_min_active(i) || axis_max_active(i)) {
                fault_axis(i, "SWITCH ACTIVE");
                return;
            }
        }
        if (now - stageStart > STAGE_TIMEOUT_MS) {
            system_fault("STAGE 0 TIMEOUT");
            return;
        }
        bool all_done = true;
        for (int i = 0; i < NUM_AXES; i++) {
            if (!axis_done(i)) { all_done = false; break; }
        }
        if (all_done) {
            for (int i = 0; i < NUM_AXES; i++) ax_state[i] = AX_READY;
            align_state = ALIGN_IDLE;
            current_stage = STAGE_0;
            printf("STAGE 0 READY\r\n");
        }
        return;
    }
}
