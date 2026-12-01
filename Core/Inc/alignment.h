#ifndef ALIGNMENT_H
#define ALIGNMENT_H

#include "main.h"
#include "aa_config.h"
#include <stdint.h>
#include <stdbool.h>

/* Simplified Active Alignment: 3 Stages, Paired Axes, No Intermediate Stops.
 *
 * Pair 1: A1 (index 0) and A3 (index 2)
 * Pair 2: A2 (index 1) and A4 (index 3)
 *
 * Stage 0: All axes (A1, A2, A3, A4) at MAX position.
 * Stage 1: A1 & A3 move together to MIN position (A2 & A4 stay at MAX).
 * Stage 2: A2 & A4 move together to MIN position (A1 & A3 stay at MIN).
 * Return to Stage 0: All four axes return to MAX position together.
 */

typedef enum {
    STAGE_UNHOMED = -1,
    STAGE_0       = 0,
    STAGE_1       = 1,
    STAGE_2       = 2
} MotionStage;

/* Call once at startup, after MX_TIM3_Init(). */
void alignment_init(TIM_HandleTypeDef *htim);

/* Call once per main-loop iteration. Runs stage & axis state machines. */
void alignment_update(uint32_t now);

/* Stage transitions */
bool alignment_stage_goto(int stage);
bool alignment_stage_next(void);
int  alignment_current_stage(void);

/* Homing: axis 0..3 or -1 (ALL) initializes to Stage 0 at MAX */
void alignment_home(int axis, bool measure_travel);

/* Halts & Resets */
void alignment_halt(int axis);
void alignment_reset(void);
void alignment_emergency_stop(void);
void alignment_print_status(void);

/* Queries */
bool alignment_axis_busy(int axis);
bool alignment_axis_homed(int axis);
bool alignment_any_busy(void);
long alignment_travel_steps(int axis);

#endif /* ALIGNMENT_H */
