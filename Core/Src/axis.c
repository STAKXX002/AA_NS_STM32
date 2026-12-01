#include "axis.h"
#include "critical.h"
#include <stddef.h>

/* ---------------------------------------------------------------------
 * Pin table - grouped so each axis lands on ONE Nucleo connector:
 *   A1 -> CN8  analog header A0..A4
 *   A2 -> CN5  digital header D8..D12
 *   A3 -> CN9  digital header D2, D4..D7   (D3 = PB3/SWO left empty)
 *   A4 -> CN10 morpho, top block (pins 1-6; PB9 left spare)
 * Within each axis: STEP, DIR, EN, MIN, MAX in connector order.
 * Update this table when the PCB is redesigned - it is the only place the
 * pins are defined. Endstop polarity: see ENDSTOP_ACTIVE_LOW in aa_config.h.
 * ------------------------------------------------------------------- */
typedef struct {
    GPIO_TypeDef *step_port; uint16_t step_pin;
    GPIO_TypeDef *dir_port;  uint16_t dir_pin;
    GPIO_TypeDef *en_port;   uint16_t en_pin;   /* active-LOW */
    GPIO_TypeDef *min_port;  uint16_t min_pin;
    GPIO_TypeDef *max_port;  uint16_t max_pin;
    bool dir_invert;                            /* flip if the actuator is mounted mirrored */
} AxisHw;

static const AxisHw hw[NUM_AXES] = {
    /*          STEP              DIR               EN                MIN                MAX            */
    /* A1 */ { GPIOA, GPIO_PIN_0,  GPIOA, GPIO_PIN_1,  GPIOA, GPIO_PIN_4,  GPIOB, GPIO_PIN_0,  GPIOC, GPIO_PIN_1,  false },
    /* A2 */ { GPIOA, GPIO_PIN_9,  GPIOC, GPIO_PIN_7,  GPIOB, GPIO_PIN_6,  GPIOA, GPIO_PIN_7,  GPIOA, GPIO_PIN_6,  false },
    /* A3 */ { GPIOA, GPIO_PIN_10, GPIOB, GPIO_PIN_5,  GPIOB, GPIO_PIN_4,  GPIOB, GPIO_PIN_10, GPIOA, GPIO_PIN_8,  false },
    /* A4 */ { GPIOC, GPIO_PIN_6,  GPIOC, GPIO_PIN_5,  GPIOC, GPIO_PIN_8,  GPIOC, GPIO_PIN_9,  GPIOB, GPIO_PIN_8,  false },
};

typedef struct {
    volatile AxisDir  run_dir;
    volatile long     acc;               /* ticks since last step */
    volatile uint32_t move_start_tick;
    volatile bool     step_high;         /* STEP is high, clear on next tick */
    volatile bool     enabled;
    volatile AxisStop stop;
    uint8_t  min_cnt, max_cnt;           /* debounce integrators, 0..DEBOUNCE */
    volatile bool min_state, max_state;
} AxisState;

static AxisState ax[NUM_AXES];
static volatile uint32_t isr_ticks = 0;
static TIM_HandleTypeDef *tim = NULL;

/* ---- GPIO helpers ---- */
static inline void pin_high(GPIO_TypeDef *p, uint16_t pin) { HAL_GPIO_WritePin(p, pin, GPIO_PIN_SET); }
static inline void pin_low (GPIO_TypeDef *p, uint16_t pin) { HAL_GPIO_WritePin(p, pin, GPIO_PIN_RESET); }
static inline bool pin_read(GPIO_TypeDef *p, uint16_t pin) { return HAL_GPIO_ReadPin(p, pin) == GPIO_PIN_SET; }

static void dir_write(int i, bool toward_max) {
    if (toward_max ^ hw[i].dir_invert) pin_high(hw[i].dir_port, hw[i].dir_pin);
    else                               pin_low (hw[i].dir_port, hw[i].dir_pin);
}

/* Debounce: integrator saturating in [0, N]. State goes active when it
 * reaches N and inactive when it falls back to 0, so a bouncing switch
 * has to agree for 5 ms either way before the state changes. */
static void filter(uint8_t *cnt, volatile bool *state, bool pressed) {
    if (pressed) { if (*cnt < ENDSTOP_DEBOUNCE_TICKS) (*cnt)++; }
    else         { if (*cnt > 0) (*cnt)--; }
    if (*cnt >= ENDSTOP_DEBOUNCE_TICKS) *state = true;
    else if (*cnt == 0)                 *state = false;
}

void axis_init(TIM_HandleTypeDef *htim) {
    tim = htim;

    __HAL_RCC_GPIOA_CLK_ENABLE();
    __HAL_RCC_GPIOB_CLK_ENABLE();
    __HAL_RCC_GPIOC_CLK_ENABLE();

    GPIO_InitTypeDef g = {0};
    for (int i = 0; i < NUM_AXES; i++) {
        /* Safe levels first: STEP/DIR low, driver disabled (EN high). */
        pin_low (hw[i].step_port, hw[i].step_pin);
        pin_low (hw[i].dir_port,  hw[i].dir_pin);
        pin_high(hw[i].en_port,   hw[i].en_pin);

        g.Mode = GPIO_MODE_OUTPUT_PP; g.Pull = GPIO_NOPULL; g.Speed = GPIO_SPEED_FREQ_LOW;
        g.Pin = hw[i].step_pin; HAL_GPIO_Init(hw[i].step_port, &g);
        g.Pin = hw[i].dir_pin;  HAL_GPIO_Init(hw[i].dir_port,  &g);
        g.Pin = hw[i].en_pin;   HAL_GPIO_Init(hw[i].en_port,   &g);

        g.Mode = GPIO_MODE_INPUT; g.Pull = ENDSTOP_ACTIVE_LOW ? GPIO_PULLUP : GPIO_PULLDOWN;
        g.Pin = hw[i].min_pin;  HAL_GPIO_Init(hw[i].min_port,  &g);
        g.Pin = hw[i].max_pin;  HAL_GPIO_Init(hw[i].max_port,  &g);

        ax[i].run_dir = DIR_NONE;
        ax[i].acc = 0;
        ax[i].move_start_tick = 0;
        ax[i].step_high = false;
        ax[i].stop = STOP_NONE;
        ax[i].enabled = false;

        bool minp = pin_read(hw[i].min_port, hw[i].min_pin) != ENDSTOP_ACTIVE_LOW;
        bool maxp = pin_read(hw[i].max_port, hw[i].max_pin) != ENDSTOP_ACTIVE_LOW;
        ax[i].min_state = minp;
        ax[i].min_cnt   = minp ? ENDSTOP_DEBOUNCE_TICKS : 0;
        ax[i].max_state = maxp;
        ax[i].max_cnt   = maxp ? ENDSTOP_DEBOUNCE_TICKS : 0;
    }
    axis_enable_all(true);
}

void axis_enable(int i, bool on) {
    if (i < 0 || i >= NUM_AXES) return;
    CRITICAL_ENTER();
    ax[i].enabled = on;
    if (!on) ax[i].run_dir = DIR_NONE;
    CRITICAL_EXIT();
    if (on) pin_low (hw[i].en_port, hw[i].en_pin);
    else    pin_high(hw[i].en_port, hw[i].en_pin);
}

void axis_enable_all(bool on) {
    for (int i = 0; i < NUM_AXES; i++) axis_enable(i, on);
}

void axis_run(int i, AxisDir dir) {
    if (i < 0 || i >= NUM_AXES) return;
    axis_run_mask((uint8_t)(1U << i), dir);
}

void axis_run_mask(uint8_t mask, AxisDir dir) {
    if (dir != DIR_MIN && dir != DIR_MAX) return;
    CRITICAL_ENTER();
    uint32_t start_tick = isr_ticks;
    for (int i = 0; i < NUM_AXES; i++) {
        if (!(mask & (1U << i))) continue;
        ax[i].stop = STOP_NONE;
        if ((dir == DIR_MIN && ax[i].min_state) ||
            (dir == DIR_MAX && ax[i].max_state)) {
            ax[i].run_dir = DIR_NONE;
            ax[i].stop = (dir == DIR_MIN) ? STOP_MIN : STOP_MAX;
        } else {
            dir_write(i, dir == DIR_MAX);
            ax[i].run_dir = dir;
            ax[i].move_start_tick = start_tick;
            ax[i].acc = 0;
        }
    }
    CRITICAL_EXIT();
}

void axis_halt(int i) {
    if (i < 0 || i >= NUM_AXES) return;
    CRITICAL_ENTER();
    ax[i].run_dir = DIR_NONE;
    CRITICAL_EXIT();
}

void axis_halt_all(void) {
    CRITICAL_ENTER();
    for (int i = 0; i < NUM_AXES; i++) {
        ax[i].run_dir = DIR_NONE;
    }
    CRITICAL_EXIT();
}

bool axis_running(int i) {
    if (i < 0 || i >= NUM_AXES) return false;
    CRITICAL_ENTER();
    bool r = (ax[i].run_dir != DIR_NONE);
    CRITICAL_EXIT();
    return r;
}

bool axis_min_active(int i) { return (i >= 0 && i < NUM_AXES) ? ax[i].min_state : false; }
bool axis_max_active(int i) { return (i >= 0 && i < NUM_AXES) ? ax[i].max_state : false; }

AxisStop axis_stop_reason(int i) { return (i >= 0 && i < NUM_AXES) ? ax[i].stop : STOP_NONE; }
void     axis_clear_stop(int i)  { if (i >= 0 && i < NUM_AXES) ax[i].stop = STOP_NONE; }

void axis_force_safe_outputs(void) {
    for (int i = 0; i < NUM_AXES; i++) pin_high(hw[i].en_port, hw[i].en_pin);
}

/* TIM3 tick (100 us). HAL weak-callback override - this module owns the
 * timer and every axis, so nothing else defines it. */
void HAL_TIM_PeriodElapsedCallback(TIM_HandleTypeDef *htim) {
    if (tim == NULL || htim->Instance != tim->Instance) return;

    isr_ticks++;

    /* Finish pulses started last tick first: guarantees a full ~100 us
     * HIGH time on STEP. */
    for (int i = 0; i < NUM_AXES; i++) {
        if (ax[i].step_high) {
            pin_low(hw[i].step_port, hw[i].step_pin);
            ax[i].step_high = false;
        }
    }

    for (int i = 0; i < NUM_AXES; i++) {
        AxisState *a = &ax[i];

        filter(&a->min_cnt, &a->min_state, pin_read(hw[i].min_port, hw[i].min_pin) != ENDSTOP_ACTIVE_LOW);
        filter(&a->max_cnt, &a->max_state, pin_read(hw[i].max_port, hw[i].max_pin) != ENDSTOP_ACTIVE_LOW);

        if (!a->enabled || a->run_dir == DIR_NONE) continue;

        /* Never step toward a pressed target switch; stop within one tick of
         * the debounced target switch becoming active. */
        if ((a->run_dir == DIR_MIN && a->min_state) ||
            (a->run_dir == DIR_MAX && a->max_state)) {
            a->stop = (a->run_dir == DIR_MIN) ? STOP_MIN : STOP_MAX;
            a->run_dir = DIR_NONE;
            continue;
        }

        uint32_t elapsed = isr_ticks - a->move_start_tick;
        long interval;
        if (elapsed >= (uint32_t)RAMP_TICKS) {
            interval = STEP_INTERVAL_CRUISE;
        } else {
            long delta = STEP_INTERVAL_START - STEP_INTERVAL_CRUISE;
            interval = STEP_INTERVAL_START - ((delta * (long)elapsed) / RAMP_TICKS);
        }

        if (++a->acc >= interval) {
            a->acc = 0;
            pin_high(hw[i].step_port, hw[i].step_pin);
            a->step_high = true;
        }
    }
}
