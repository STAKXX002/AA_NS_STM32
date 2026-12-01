#include "alignment.h"
#include "axis.h"
#include "system.h"
#include <stdio.h>
#include <stdbool.h>

#define MASK_A1   (1U << 0)
#define MASK_A2   (1U << 1)
#define MASK_A3   (1U << 2)
#define MASK_A4   (1U << 3)
#define MASK_P13  (MASK_A1 | MASK_A3)
#define MASK_P24  (MASK_A2 | MASK_A4)
#define MASK_ALL  (MASK_A1 | MASK_A2 | MASK_A3 | MASK_A4)

typedef struct {
    MotionStage from_stage;
    MotionStage target_stage;
    uint8_t     axis_mask;
    AxisDir     dir;
    bool        check_skew;
} PhaseDef;

static const PhaseDef phase_table[] = {
    { STAGE_0, STAGE_1, MASK_P13, DIR_MIN, true },
    { STAGE_1, STAGE_2, MASK_P24, DIR_MIN, true },
    { STAGE_2, STAGE_0, MASK_ALL, DIR_MAX, true },
};
#define NUM_PHASES (sizeof(phase_table) / sizeof(phase_table[0]))

/* ZERO can run from Stage 1 (where A2/A4 are already on MAX while A1/A3 are on
 * MIN) or from arbitrary UNKNOWN states with unequal distances to MAX; skew
 * timeout is therefore not applied to ZERO, while STAGE_TIMEOUT_MS,
 * RELEASE_TIMEOUT_MS, and CONFLICT remain active. */
static const PhaseDef zero_phase = { STAGE_UNKNOWN, STAGE_0, MASK_ALL, DIR_MAX, false };

static bool     phase_active = false;
static PhaseDef active_phase;
static uint32_t phase_start = 0;
static bool     first_hit_seen = false;
static uint32_t first_hit_tick = 0;
static bool     ax_done[NUM_AXES];
static bool     need_release[NUM_AXES];

static void fault_axis(int i, const char *msg) {
    char buf[40];
    snprintf(buf, sizeof(buf), "A%d %s", i + 1, msg);
    system_fault(buf);
}

static bool at_min(int i) { return axis_min_active(i) && !axis_max_active(i); }
static bool at_max(int i) { return axis_max_active(i) && !axis_min_active(i); }

static void clear_phase_state(void) {
    phase_active = false;
    first_hit_seen = false;
    first_hit_tick = 0;
    for (int i = 0; i < NUM_AXES; i++) {
        ax_done[i] = false;
        need_release[i] = false;
    }
}

static bool start_phase(const PhaseDef *p) {
    for (int i = 0; i < NUM_AXES; i++) {
        if (axis_min_active(i) && axis_max_active(i)) {
            fault_axis(i, "SWITCH CONFLICT");
            return false;
        }
    }

    active_phase = *p;
    phase_active = true;
    phase_start = HAL_GetTick();
    first_hit_seen = false;
    first_hit_tick = 0;

    for (int i = 0; i < NUM_AXES; i++) {
        ax_done[i] = false;
        if (p->axis_mask & (1U << i)) {
            bool origin_active = (p->dir == DIR_MIN) ? axis_max_active(i)
                                                     : axis_min_active(i);
            need_release[i] = origin_active;
        } else {
            need_release[i] = false;
        }
    }

    axis_enable_all(true);
    printf("STAGE %d START\r\n", (int)p->target_stage);
    axis_run_mask(p->axis_mask, p->dir);
    return true;
}

void alignment_init(TIM_HandleTypeDef *htim) {
    axis_init(htim);
    clear_phase_state();
}

MotionStage alignment_stage(void) {
    if (at_max(0) && at_max(1) && at_max(2) && at_max(3)) return STAGE_0;
    if (at_min(0) && at_max(1) && at_min(2) && at_max(3)) return STAGE_1;
    if (at_min(0) && at_min(1) && at_min(2) && at_min(3)) return STAGE_2;
    return STAGE_UNKNOWN;
}

void alignment_print_stage(void) {
    MotionStage s = alignment_stage();
    if (s == STAGE_UNKNOWN) printf("STAGE UNKNOWN\r\n");
    else                    printf("STAGE %d\r\n", (int)s);
}

bool alignment_next(void) {
    if (system_in_fault()) {
        printf("FAULT - RST REQUIRED\r\n");
        return false;
    }
    if (alignment_busy()) {
        printf("BUSY\r\n");
        return false;
    }

    MotionStage s = alignment_stage();
    for (unsigned i = 0; i < NUM_PHASES; i++) {
        if (phase_table[i].from_stage == s) {
            return start_phase(&phase_table[i]);
        }
    }

    printf("NO STAGE\r\n");
    return false;
}

bool alignment_zero(void) {
    if (system_in_fault()) {
        printf("FAULT - RST REQUIRED\r\n");
        return false;
    }
    if (alignment_busy()) {
        printf("BUSY\r\n");
        return false;
    }

    if (alignment_stage() == STAGE_0) {
        printf("STAGE 0 READY\r\n");
        return true;
    }

    return start_phase(&zero_phase);
}

void alignment_reset(void) {
    clear_phase_state();
    axis_halt_all();
    for (int i = 0; i < NUM_AXES; i++) {
        axis_clear_stop(i);
    }
    axis_enable_all(true);
}

void alignment_emergency_stop(void) {
    clear_phase_state();
    axis_halt_all();
    axis_enable_all(false);
}

bool alignment_busy(void) {
    if (phase_active) return true;
    for (int i = 0; i < NUM_AXES; i++) {
        if (axis_running(i)) return true;
    }
    return false;
}

void alignment_print_status(void) {
    alignment_print_stage();
    for (int i = 0; i < NUM_AXES; i++) {
        const char *pos = "MID";
        if (at_min(i))      pos = "MIN";
        else if (at_max(i)) pos = "MAX";
        printf("A%d %s\r\n", i + 1, pos);
    }
}

void alignment_update(uint32_t now) {
    if (system_in_fault()) return;

    /* Switch conflict is checked every main loop iteration, even while idle. */
    for (int i = 0; i < NUM_AXES; i++) {
        if (axis_min_active(i) && axis_max_active(i)) {
            fault_axis(i, "SWITCH CONFLICT");
            return;
        }
    }

    if (!phase_active) return;

    AxisStop target_stop = (active_phase.dir == DIR_MIN) ? STOP_MIN : STOP_MAX;
    bool all_done = true;

    for (int i = 0; i < NUM_AXES; i++) {
        if (!(active_phase.axis_mask & (1U << i))) continue;
        if (ax_done[i]) continue;

        if (need_release[i]) {
            bool origin_active = (active_phase.dir == DIR_MIN) ? axis_max_active(i)
                                                                : axis_min_active(i);
            if (!origin_active) {
                need_release[i] = false;
            } else if ((now - phase_start) >= RELEASE_TIMEOUT_MS) {
                fault_axis(i, "SWITCH STUCK");
                return;
            }
        }

        if (axis_stop_reason(i) == target_stop) {
            ax_done[i] = true;
            axis_clear_stop(i);
            printf("A%d %s HIT\r\n", i + 1, (target_stop == STOP_MIN) ? "MIN" : "MAX");
            if (!first_hit_seen) {
                first_hit_seen = true;
                first_hit_tick = now;
            }
        } else {
            all_done = false;
        }
    }

    if (all_done) {
        MotionStage done_stage = active_phase.target_stage;
        clear_phase_state();
        printf("STAGE %d READY\r\n", (int)done_stage);
        return;
    }

    if (active_phase.check_skew && first_hit_seen &&
        (now - first_hit_tick) >= PAIR_SKEW_TIMEOUT_MS) {
        system_fault("SKEW");
        return;
    }

    if ((now - phase_start) >= STAGE_TIMEOUT_MS) {
        for (int i = 0; i < NUM_AXES; i++) {
            if ((active_phase.axis_mask & (1U << i)) && !ax_done[i]) {
                fault_axis(i, "TIMEOUT");
                return;
            }
        }
    }
}
