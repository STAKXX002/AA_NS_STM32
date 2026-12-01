#ifndef AXIS_H
#define AXIS_H

#include "main.h"
#include "aa_config.h"
#include <stdint.h>
#include <stdbool.h>

/* Low-level switch-driven stepper axis engine. Owns TIM3 and the NUM_AXES
 * axes: step pulse generation, time-based ramping, and endstop sampling all
 * happen in the 100 us tick ISR, so the target endstop halts its axis within
 * one tick regardless of main-loop load. Nothing outside this module touches
 * the motor or switch pins.
 *
 * Direction convention: DIR_MAX = toward MAX switch, DIR_MIN = toward MIN switch. */

typedef enum { DIR_NONE = 0, DIR_MIN, DIR_MAX } AxisDir;
typedef enum { STOP_NONE = 0, STOP_MIN, STOP_MAX } AxisStop;

/* Configures the axis GPIO (see axis.c pin table), stores the timer handle,
 * samples initial endstop states, and enables all drivers. Call after
 * MX_GPIO_Init()/MX_TIM3_Init(), before starting the timer interrupt. */
void axis_init(TIM_HandleTypeDef *htim);

void axis_enable(int i, bool on);
void axis_enable_all(bool on);

/* Start a run toward DIR_MIN or DIR_MAX for one axis or a bitmask of axes,
 * all started on the same tick inside one critical section. If an axis's
 * target switch is already active, that axis finishes immediately with no
 * step pulses and latches STOP_MIN/STOP_MAX. */
void axis_run(int i, AxisDir dir);
void axis_run_mask(uint8_t mask, AxisDir dir);

/* Stop stepping immediately. */
void axis_halt(int i);
void axis_halt_all(void);

bool axis_running(int i);

/* Debounced endstop state (true = switch pressed). */
bool axis_min_active(int i);
bool axis_max_active(int i);

/* Which target switch (if any) ended the last run.
 * axis_stop_reason() peeks, axis_clear_stop() resets. */
AxisStop axis_stop_reason(int i);
void     axis_clear_stop(int i);

/* Raw-GPIO "drivers off", no module state needed. Safe from Error_Handler(). */
void axis_force_safe_outputs(void);

#endif /* AXIS_H */
