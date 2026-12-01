#ifndef AA_CONFIG_H
#define AA_CONFIG_H

/* Active Alignment (AA) - tunables in ONE place.
 * Simplified motion: 3 stages, paired axes (A1+A3, A2+A4), no intermediate stops. */

#define NUM_AXES              4

/* ---- mechanics ---- */
#define STEPS_PER_MM          200L   /* 200 steps/mm */
#define AXIS_TRAVEL_MM        40L    /* Usable stroke length: 40 mm */
#define BACKOFF_MM            5L     /* Backoff from endstop */
#define SEARCH_MM             200L   /* Max distance searched for endstop */

#define BACKOFF_STEPS         (BACKOFF_MM * STEPS_PER_MM)
#define SEARCH_STEPS          (SEARCH_MM  * STEPS_PER_MM)
#define AXIS_TRAVEL_STEPS     (AXIS_TRAVEL_MM * STEPS_PER_MM)

/* ---- step generation (TIM3 tick = 100 us) ---- */
#define TICK_US               100UL
#define STEP_INTERVAL_START   60L    /* slow start: 10 kHz / 60 ~= 167 steps/s */
#define STEP_INTERVAL_CRUISE  10L    /* 10 kHz / 10 = 1 kHz = 5 mm/s at 200 steps/mm */
#define RAMP_TICKS            5000L  /* ramp duration: 5000 * 100 us = 500 ms */

/* ---- endstops (sampled in the tick ISR) ---- */
#define ENDSTOP_ACTIVE_LOW    1
#define ENDSTOP_DEBOUNCE_TICKS 50    /* 50 * 100 us = 5 ms continuous agreement */

/* ---- timeouts (ms) ---- */
#define HOME_TIMEOUT_MS       60000UL
#define CAL_TIMEOUT_MS        90000UL
#define BACKOFF_TIMEOUT_MS    15000UL
#define MOVE_TIMEOUT_MS       60000UL
#define STAGE_TIMEOUT_MS      60000UL

#endif /* AA_CONFIG_H */
