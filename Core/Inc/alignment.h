#ifndef ALIGNMENT_H
#define ALIGNMENT_H

#include "main.h"
#include "aa_config.h"
#include <stdint.h>
#include <stdbool.h>

/* Switch-driven Active Alignment: 3 Stages, Paired Axes, No Position Tracking.
 *
 * Pair 1 (P13): A1 (index 0) and A3 (index 2)
 * Pair 2 (P24): A2 (index 1) and A4 (index 3)
 *
 * Stage is NEVER stored; it is computed on demand from the debounced limit switches:
 *   Stage 0: all four MAX active
 *   Stage 1: A1 & A3 MIN active, A2 & A4 MAX active
 *   Stage 2: all four MIN active
 *   UNKNOWN: anything else
 */

typedef enum {
    STAGE_UNKNOWN = -1,
    STAGE_0       = 0,
    STAGE_1       = 1,
    STAGE_2       = 2
} MotionStage;

/* Call once at startup, after MX_TIM3_Init(). */
void alignment_init(TIM_HandleTypeDef *htim);

/* Call once per main-loop iteration. Supervises active phases and switch conflicts. */
void alignment_update(uint32_t now);

/* Stage queries (computed directly from debounced switches). */
MotionStage alignment_stage(void);
void        alignment_print_stage(void);

/* Phase control: NEXT advances along the phase table; ZERO returns all axes to MAX. */
bool alignment_next(void);
bool alignment_zero(void);

/* Halts & Resets */
void alignment_reset(void);
void alignment_emergency_stop(void);
void alignment_print_status(void);

/* True if a phase is in progress or any axis is still stepping. */
bool alignment_busy(void);

#endif /* ALIGNMENT_H */
