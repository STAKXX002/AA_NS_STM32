#ifndef AA_CONFIG_H
#define AA_CONFIG_H

/* Active Alignment (AA) - tunables in ONE place.
 * Switch-driven 3-stage sequence: paired axes (A1+A3, A2+A4), no position tracking. */

#define NUM_AXES              4

/* ---- step generation (TIM3 tick = 100 us) ---- */
#define TICK_US                100UL
#define STEP_INTERVAL_START    60L    /* slow start: 10 kHz / 60 ~= 167 steps/s */
#define STEP_INTERVAL_CRUISE   10L    /* 10 kHz / 10 = 1 kHz */
#define RAMP_TICKS             5000L  /* ramp duration: 5000 * 100 us = 500 ms */

/* ---- endstops (sampled in the tick ISR) ---- */
#define ENDSTOP_ACTIVE_LOW     1
#define ENDSTOP_DEBOUNCE_TICKS 50     /* 50 * 100 us = 5 ms continuous agreement */

/* ---- supervision timeouts (ms) - placeholders to tune ---- */
#ifndef RENODE_BUILD
#define STAGE_TIMEOUT_MS       60000UL
#define PAIR_SKEW_TIMEOUT_MS   5000UL
#define RELEASE_TIMEOUT_MS     3000UL
#else
/* Simulation-only reduced timeouts so timeout tests finish in reasonable
 * simulated time. NEVER flash a RENODE_BUILD binary (see main.c IWDG note). */
#define STAGE_TIMEOUT_MS       6000UL
#define PAIR_SKEW_TIMEOUT_MS   3000UL
#define RELEASE_TIMEOUT_MS     2000UL
#endif

#endif /* AA_CONFIG_H */
