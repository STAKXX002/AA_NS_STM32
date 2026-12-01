/* Host-side logic tests for the simplified AA firmware:
 * 3 Stages, Paired Axes (A1+A3, A2+A4), No Intermediate Stops.
 *
 * Real axis.c, alignment.c, commands.c, hatch.c, relay.c, system.c
 * compiled against fake GPIO with a physical actuator model. */
#define _GNU_SOURCE
#include "main.h"
#include "aa_config.h"
#include "axis.h"
#include "alignment.h"
#include "commands.h"
#include "hatch.h"
#include "relay.h"
#include "system.h"
#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------ fake HAL */
GPIO_TypeDef fakeGPIOA, fakeGPIOB, fakeGPIOC;
static uint32_t tick_count;            /* 100 us ticks */
static uint8_t *uart_rx_ptr;
static uint8_t *uart5_rx_ptr;
static UART_HandleTypeDef huart_fake = { (void*)1 };
static UART_HandleTypeDef huart5_fake = { (void*)5 };
static TIM_HandleTypeDef  htim_fake  = { (void*)2 };

typedef struct { GPIO_TypeDef *p; uint16_t pin; } PinRef;
static const PinRef STEP_PIN[NUM_AXES] = { {GPIOA,GPIO_PIN_0},  {GPIOA,GPIO_PIN_9},  {GPIOA,GPIO_PIN_10}, {GPIOC,GPIO_PIN_6} };
static const PinRef DIR_PIN [NUM_AXES] = { {GPIOA,GPIO_PIN_1},  {GPIOC,GPIO_PIN_7},  {GPIOB,GPIO_PIN_5},  {GPIOC,GPIO_PIN_5} };
static const PinRef EN_PIN  [NUM_AXES] = { {GPIOA,GPIO_PIN_4},  {GPIOB,GPIO_PIN_6},  {GPIOB,GPIO_PIN_4},  {GPIOC,GPIO_PIN_8} };
static const PinRef MIN_PIN [NUM_AXES] = { {GPIOB,GPIO_PIN_0},  {GPIOA,GPIO_PIN_7},  {GPIOB,GPIO_PIN_10}, {GPIOC,GPIO_PIN_9} };
static const PinRef MAX_PIN [NUM_AXES] = { {GPIOC,GPIO_PIN_1},  {GPIOA,GPIO_PIN_6},  {GPIOA,GPIO_PIN_8},  {GPIOB,GPIO_PIN_8} };

/* physical model */
static long phys[NUM_AXES];            /* real screw position, steps */
static long min_trig[NUM_AXES];        /* MIN pressed when phys <= this */
static long max_trig[NUM_AXES];        /* MAX pressed when phys >= this */
static int  glitch_ticks[NUM_AXES];    /* force MIN/MAX pressed for N ticks */
static long total_steps[NUM_AXES];     /* every STEP rising edge, either direction */
static bool dir_flip[NUM_AXES];        /* model reversed motor wiring */

uint32_t HAL_GetTick(void) { return tick_count / 10; }
void HAL_GPIO_Init(GPIO_TypeDef *p, GPIO_InitTypeDef *g) { (void)p; (void)g; }
GPIO_PinState HAL_GPIO_ReadPin(GPIO_TypeDef *p, uint16_t pin) { return (p->IDR & pin) ? GPIO_PIN_SET : GPIO_PIN_RESET; }
void HAL_GPIO_WritePin(GPIO_TypeDef *p, uint16_t pin, GPIO_PinState s) {
    uint32_t before = p->ODR;
    if (s) p->ODR |= pin; else p->ODR &= ~(uint32_t)pin;
    for (int i = 0; i < NUM_AXES; i++) {
        if (p == STEP_PIN[i].p && pin == STEP_PIN[i].pin && s && !(before & pin)) {
            bool pos_dir = (DIR_PIN[i].p->ODR & DIR_PIN[i].pin) != 0;
            phys[i] += (pos_dir != dir_flip[i]) ? 1 : -1;
            total_steps[i]++;
        }
    }
}
int HAL_UART_Receive_IT(UART_HandleTypeDef *h, uint8_t *buf, uint16_t n) {
    (void)n;
    if (h == &huart5_fake) {
        uart5_rx_ptr = buf;
    } else {
        uart_rx_ptr = buf;
    }
    return 0;
}

static bool en_disabled(int i) { return (EN_PIN[i].p->ODR & EN_PIN[i].pin) != 0; }

/* ------------------------------------------------------------ harness */
static char  *outbuf; static size_t outlen; static size_t mark;
static int failures, checks;

static void set_switch(PinRef r, bool pressed) {      /* active-low */
    if (pressed) r.p->IDR &= ~(uint32_t)r.pin; else r.p->IDR |= r.pin;
}

static void step_ms(void) {
    for (int t = 0; t < 10; t++) {
        for (int i = 0; i < NUM_AXES; i++) {
            bool minp = phys[i] <= min_trig[i] || glitch_ticks[i] > 0;
            if (glitch_ticks[i] > 0) glitch_ticks[i]--;
            set_switch(MIN_PIN[i], minp);
            set_switch(MAX_PIN[i], phys[i] >= max_trig[i]);
        }
        HAL_TIM_PeriodElapsedCallback(&htim_fake);
        tick_count++;
    }
    uint32_t now = HAL_GetTick();
    alignment_update(now);
    hatch_update(now);
    commands_update(now);
}
static void run_ms(uint32_t ms) { while (ms--) step_ms(); }

static const char *out_since_mark(void) { fflush(stdout); outbuf[outlen] = 0; return outbuf + mark; }
static bool seen(const char *s) { return strstr(out_since_mark(), s) != NULL; }
static void new_mark(void) { fflush(stdout); mark = outlen; }

static bool run_until(const char *s, uint32_t max_ms) {
    for (uint32_t i = 0; i < max_ms; i++) { if (seen(s)) return true; step_ms(); }
    return seen(s);
}
static void send(const char *line) {
    new_mark();
    for (const char *c = line; *c; c++) { *uart_rx_ptr = (uint8_t)*c; HAL_UART_RxCpltCallback(&huart_fake); }
    *uart_rx_ptr = '\n'; HAL_UART_RxCpltCallback(&huart_fake);
    step_ms();
}
static void send_uart5(const char *line) {
    new_mark();
    for (const char *c = line; *c; c++) { *uart5_rx_ptr = (uint8_t)*c; HAL_UART_RxCpltCallback(&huart5_fake); }
    *uart5_rx_ptr = '\n'; HAL_UART_RxCpltCallback(&huart5_fake);
    step_ms();
}

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; fprintf(stderr, "    FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)
#define SEEN(s)  CHECK(seen(s), "expected \"%s\" in output, got:\n%s", s, out_since_mark())
#define NOT_SEEN(s) CHECK(!seen(s), "unexpected \"%s\" in output:\n%s", s, out_since_mark())

#define MM(x) ((long)((x) * STEPS_PER_MM))

/* Fresh firmware setup:
 * MIN switch is at phys = 0.
 * Usable MIN (0 mm) is at phys = MM(BACKOFF_MM) = MM(5).
 * Usable MAX (40 mm) is at phys = MM(BACKOFF_MM + AXIS_TRAVEL_MM) = MM(45).
 * MAX switch is at phys = MM(BACKOFF_MM + AXIS_TRAVEL_MM + BACKOFF_MM) = MM(50).
 * Initial start position is start_mm. */
static void fresh(double total_span_mm, double start_mm) {
    memset(&fakeGPIOA, 0, sizeof fakeGPIOA);
    memset(&fakeGPIOB, 0, sizeof fakeGPIOB);
    memset(&fakeGPIOC, 0, sizeof fakeGPIOC);
    memset(total_steps, 0, sizeof total_steps);
    tick_count = 0;
    for (int i = 0; i < NUM_AXES; i++) {
        min_trig[i] = 0;
        max_trig[i] = MM(total_span_mm);
        phys[i] = MM(start_mm);
        glitch_ticks[i] = 0;
        dir_flip[i] = false;
    }
    alignment_init(&htim_fake);
    commands_init(&huart_fake);
    commands_init_secondary(&huart5_fake);
    relay_init();
    system_clear_fault();
    alignment_reset();
    new_mark();
}

static void home_stage0_and_wait(void) {
    send("STAGE 0");
    CHECK(run_until("STAGE 0 READY", 60000), "Stage 0 initialization did not complete:\n%s", out_since_mark());
}

/* ------------------------------------------------------------ tests */

static void t_boot_idle(void) {
    fresh(50, 20);
    run_ms(100);
    for (int i = 0; i < NUM_AXES; i++) CHECK(total_steps[i] == 0, "A%d stepped while idle", i + 1);
    send("POS");
    SEEN("A1 UNHOMED");
    SEEN("A4 UNHOMED");
    SEEN("STAGE UNHOMED");
    send("STAGE 1");
    SEEN("NO HOME");
    send("MOVE 1 5");
    SEEN("NO HOME");
}

static void t_stage0_init_max(void) {
    fresh(50, 20);
    home_stage0_and_wait();
    SEEN("A1 MAX HIT");
    SEEN("A1 HOMED");
    SEEN("A4 HOMED");
    SEEN("STAGE 0 READY");
    /* After homing to MAX and backoff, all 4 axes are at MAX position */
    send("POS");
    SEEN("A1 READY POS 40.000");
    SEEN("A2 READY POS 40.000");
    SEEN("A3 READY POS 40.000");
    SEEN("A4 READY POS 40.000");
    SEEN("STAGE 0");
}

static void t_stage1_paired_motion(void) {
    fresh(50, 20);
    home_stage0_and_wait();

    long a2_steps_before = total_steps[1];
    long a4_steps_before = total_steps[3];

    send("STAGE 1");
    SEEN("STAGE 1 START");
    CHECK(run_until("STAGE 1 READY", 30000), "Stage 1 did not complete:\n%s", out_since_mark());

    /* A1 and A3 must have moved to MIN (0.000 mm), while A2 and A4 stayed at MAX */
    CHECK(total_steps[1] == a2_steps_before, "A2 stepped during Stage 1");
    CHECK(total_steps[3] == a4_steps_before, "A4 stepped during Stage 1");
    CHECK(axis_pos(0) == 0, "A1 not at MIN (pos=%ld)", axis_pos(0));
    CHECK(axis_pos(2) == 0, "A3 not at MIN (pos=%ld)", axis_pos(2));
    CHECK(axis_pos(1) == AXIS_TRAVEL_STEPS, "A2 not at MAX (pos=%ld)", axis_pos(1));
    CHECK(axis_pos(3) == AXIS_TRAVEL_STEPS, "A4 not at MAX (pos=%ld)", axis_pos(3));

    send("POS");
    SEEN("A1 READY POS 0.000");
    SEEN("A2 READY POS 40.000");
    SEEN("A3 READY POS 0.000");
    SEEN("A4 READY POS 40.000");
    SEEN("STAGE 1");
}

static void t_stage2_paired_motion(void) {
    fresh(50, 20);
    home_stage0_and_wait();

    send("STAGE 1");
    CHECK(run_until("STAGE 1 READY", 30000), "Stage 1 did not finish");

    long a1_steps_before = total_steps[0];
    long a3_steps_before = total_steps[2];

    send("STAGE 2");
    SEEN("STAGE 2 START");
    CHECK(run_until("STAGE 2 READY", 30000), "Stage 2 did not complete:\n%s", out_since_mark());

    /* A1 and A3 must remain at MIN, while A2 and A4 moved to MIN */
    CHECK(total_steps[0] == a1_steps_before, "A1 stepped during Stage 2");
    CHECK(total_steps[2] == a3_steps_before, "A3 stepped during Stage 2");
    for (int i = 0; i < NUM_AXES; i++) {
        CHECK(axis_pos(i) == 0, "A%d not at MIN in Stage 2 (pos=%ld)", i + 1, axis_pos(i));
    }

    send("POS");
    SEEN("A1 READY POS 0.000");
    SEEN("A2 READY POS 0.000");
    SEEN("A3 READY POS 0.000");
    SEEN("A4 READY POS 0.000");
    SEEN("STAGE 2");
}

static void t_return_to_stage0(void) {
    fresh(50, 20);
    home_stage0_and_wait();

    send("STAGE 1");
    CHECK(run_until("STAGE 1 READY", 30000), "Stage 1 did not finish");
    send("STAGE 2");
    CHECK(run_until("STAGE 2 READY", 30000), "Stage 2 did not finish");

    /* Return to Stage 0: all four axes return to MAX position together */
    send("STAGE 0");
    SEEN("STAGE 0 START");
    CHECK(run_until("STAGE 0 READY", 30000), "Return to Stage 0 did not complete:\n%s", out_since_mark());

    for (int i = 0; i < NUM_AXES; i++) {
        CHECK(axis_pos(i) == AXIS_TRAVEL_STEPS, "A%d not at MAX after Return to Stage 0 (pos=%ld)", i + 1, axis_pos(i));
    }

    send("POS");
    SEEN("A1 READY POS 40.000");
    SEEN("A2 READY POS 40.000");
    SEEN("A3 READY POS 40.000");
    SEEN("A4 READY POS 40.000");
    SEEN("STAGE 0");
}

static void t_stage_next_cycle(void) {
    fresh(50, 20);
    home_stage0_and_wait();

    /* 0 -> 1 */
    send("STAGE NEXT");
    CHECK(run_until("STAGE 1 READY", 30000), "STAGE NEXT 0->1 failed");
    CHECK(alignment_current_stage() == STAGE_1, "Expected STAGE_1");

    /* 1 -> 2 */
    send("STAGE NEXT");
    CHECK(run_until("STAGE 2 READY", 30000), "STAGE NEXT 1->2 failed");
    CHECK(alignment_current_stage() == STAGE_2, "Expected STAGE_2");

    /* 2 -> 0 */
    send("STAGE NEXT");
    CHECK(run_until("STAGE 0 READY", 30000), "STAGE NEXT 2->0 failed");
    CHECK(alignment_current_stage() == STAGE_0, "Expected STAGE_0");

    /* Ready for next cycle: 0 -> 1 */
    send("STAGE NEXT");
    CHECK(run_until("STAGE 1 READY", 30000), "STAGE NEXT repeat failed");
    CHECK(alignment_current_stage() == STAGE_1, "Expected STAGE_1");
}

static void t_paired_axis_synchronization(void) {
    fresh(50, 20);
    home_stage0_and_wait();

    /* Trigger Stage 1 and inspect step counts during movement */
    send("STAGE 1");
    for (int step = 0; step < 50; step++) {
        run_ms(20);
        /* A1 and A3 must remain strictly synchronized */
        CHECK(total_steps[0] == total_steps[2], "A1 and A3 desynchronized: %ld vs %ld", total_steps[0], total_steps[2]);
        if (seen("STAGE 1 READY")) break;
    }
    CHECK(run_until("STAGE 1 READY", 20000), "Stage 1 did not complete");

    /* Trigger Stage 2 and inspect step counts during movement */
    send("STAGE 2");
    for (int step = 0; step < 50; step++) {
        run_ms(20);
        /* A2 and A4 must remain strictly synchronized */
        CHECK(total_steps[1] == total_steps[3], "A2 and A4 desynchronized: %ld vs %ld", total_steps[1], total_steps[3]);
        if (seen("STAGE 2 READY")) break;
    }
    CHECK(run_until("STAGE 2 READY", 20000), "Stage 2 did not complete");
}

static void t_no_intermediate_stops(void) {
    fresh(50, 20);
    home_stage0_and_wait();

    /* Intermediate stops and arbitrary position commands must be rejected */
    send("MOVE 1 12.5");
    SEEN("NO INTERMEDIATE STOPS");

    send("MOVE 2 20.0");
    SEEN("NO INTERMEDIATE STOPS");

    send("STAGE 1.5");
    SEEN("INVALID");

    /* No spurious stepping took place */
    for (int i = 0; i < NUM_AXES; i++) {
        CHECK(axis_pos(i) == AXIS_TRAVEL_STEPS, "A%d moved unexpectedly", i + 1);
    }
}

static void t_invalid_stage_transition(void) {
    fresh(50, 20);
    home_stage0_and_wait();

    /* Cannot jump directly from Stage 0 to Stage 2 */
    send("STAGE 2");
    SEEN("INVALID STAGE");
    CHECK(alignment_current_stage() == STAGE_0, "Stage changed unexpectedly");

    /* Transition cleanly to Stage 1 */
    send("STAGE 1");
    CHECK(run_until("STAGE 1 READY", 30000), "Stage 1 failed");

    /* From Stage 1, can return directly to Stage 0 */
    send("STAGE 0");
    CHECK(run_until("STAGE 0 READY", 30000), "Return from Stage 1 to Stage 0 failed");
    CHECK(alignment_current_stage() == STAGE_0, "Expected Stage 0");
}

static void t_max_not_found(void) {
    fresh(50, 20);
    max_trig[0] = MM(100000);  /* MAX switch missing */
    send("HOME 1");
    CHECK(run_until("FAULT", 90000), "expected fault on missing MAX switch");
    SEEN("A1 MAX NOT FOUND");
    for (int i = 0; i < NUM_AXES; i++) CHECK(en_disabled(i), "A%d driver still enabled after fault", i + 1);

    send("STAGE 0");
    SEEN("FAULT - RST REQUIRED");
    send("RST");
    SEEN("HOME REQUIRED");
    for (int i = 0; i < NUM_AXES; i++) CHECK(!en_disabled(i), "A%d driver not re-enabled by RST", i + 1);
}

static void t_start_on_switch(void) {
    fresh(50, 50);  /* sitting ON MAX switch */
    run_ms(20);
    send("HOME 1");
    SEEN("A1 MAX ACTIVE");
    SEEN("FAULT");

    fresh(50, 0);   /* sitting ON MIN switch */
    run_ms(20);
    send("HOME 1");
    SEEN("A1 MIN ACTIVE");
    SEEN("FAULT");
}

static void t_reversed_direction(void) {
    fresh(50, 20);
    dir_flip[0] = true;  /* Motor reversed: drives toward MIN during Stage 0 homing */
    send("HOME 1");
    CHECK(run_until("FAULT", 30000), "reversed axis must fault:\n%s", out_since_mark());
    SEEN("A1 MIN HIT WHILE HOMING");
    for (int i = 0; i < NUM_AXES; i++) CHECK(en_disabled(i), "driver enabled after fault");
}

static void t_switch_during_stage_motion(void) {
    fresh(50, 20);
    home_stage0_and_wait();

    send("STAGE 1");
    run_ms(500);
    /* Trip switch unexpectedly during motion */
    glitch_ticks[0] = 120;  /* 12 ms (> 5 ms debounce) switch press */
    CHECK(run_until("FAULT", 5000), "switch press during stage motion must fault:\n%s", out_since_mark());
    SEEN("A1 SWITCH ACTIVE");
    for (int i = 0; i < NUM_AXES; i++) CHECK(en_disabled(i), "A%d driver enabled after fault", i + 1);
}

static void t_fault_stops_all(void) {
    fresh(50, 20);
    home_stage0_and_wait();

    send("STAGE 1");
    run_ms(500);
    long a3_before = total_steps[2];
    /* Trigger a fault on A1 */
    glitch_ticks[0] = 120;
    CHECK(run_until("FAULT", 5000), "fault not detected:\n%s", out_since_mark());
    run_ms(500);
    long a3_after = total_steps[2];
    CHECK(a3_after - a3_before < 200, "A3 ran on for %ld steps after A1 faulted", a3_after - a3_before);
    for (int i = 0; i < NUM_AXES; i++) CHECK(en_disabled(i), "A%d driver enabled after fault", i + 1);
}

static void t_hatch_interlock(void) {
    fresh(50, 20);
    home_stage0_and_wait();

    send("STAGE 1");
    run_ms(500);
    send("OPEN");
    SEEN("BUSY");  /* Hatch cannot move while axes are moving */
    CHECK(run_until("STAGE 1 READY", 30000), "Stage 1 did not finish");

    send("OPEN");
    SEEN("OPENING");
    send("STAGE 2");
    SEEN("BUSY");  /* Axes cannot move while hatch is moving */
    send("STOP");
    SEEN("HATCH STOPPED");
}

static void t_stop_and_rst(void) {
    fresh(50, 20);
    home_stage0_and_wait();

    send("STAGE 1");
    run_ms(500);
    send("STOP");
    SEEN("HATCH STOPPED");
    long s = total_steps[0];
    run_ms(500);
    CHECK(total_steps[0] == s, "stepping continued after STOP");
    for (int i = 0; i < NUM_AXES; i++) CHECK(en_disabled(i), "driver %d enabled after STOP", i + 1);
    send("POS");
    SEEN("STAGE UNHOMED");

    send("RST");
    SEEN("RST");
    SEEN("HOME REQUIRED");
    home_stage0_and_wait();  /* usable again after RST */
}

static void t_commands(void) {
    fresh(50, 20);
    send("FOO");        SEEN("UNKNOWN");
    send("HOME");       SEEN("INVALID");
    send("HOME 9");     SEEN("INVALID");
    send("STAGE abc");  SEEN("INVALID");
    send("STAGE 9");    SEEN("INVALID");
}

static void t_uart5_pi_commands(void) {
    fresh(50, 20);
    send_uart5("FOO");        SEEN("UNKNOWN");
    send_uart5("HOME");       SEEN("INVALID");
    send_uart5("POS");        SEEN("STAGE UNHOMED");
    send_uart5("STAGE 0");
    CHECK(run_until("STAGE 0 READY", 60000), "UART5 STAGE 0 failed:\n%s", out_since_mark());
    send_uart5("STAGE 1");
    CHECK(run_until("STAGE 1 READY", 30000), "UART5 STAGE 1 failed:\n%s", out_since_mark());
    send_uart5("STOP");
    SEEN("HATCH STOPPED");
}

int main(void) {
    FILE *m = open_memstream(&outbuf, &outlen);
    FILE *real_stdout = stdout;
    stdout = m;

    struct { const char *name; void (*fn)(void); } tests[] = {
        {"boot_idle", t_boot_idle},
        {"stage0_init_max", t_stage0_init_max},
        {"stage1_paired_motion", t_stage1_paired_motion},
        {"stage2_paired_motion", t_stage2_paired_motion},
        {"return_to_stage0", t_return_to_stage0},
        {"stage_next_cycle", t_stage_next_cycle},
        {"paired_axis_synchronization", t_paired_axis_synchronization},
        {"no_intermediate_stops", t_no_intermediate_stops},
        {"invalid_stage_transition", t_invalid_stage_transition},
        {"max_not_found", t_max_not_found},
        {"start_on_switch", t_start_on_switch},
        {"reversed_direction", t_reversed_direction},
        {"switch_during_stage_motion", t_switch_during_stage_motion},
        {"fault_stops_all", t_fault_stops_all},
        {"hatch_interlock", t_hatch_interlock},
        {"stop_and_rst", t_stop_and_rst},
        {"commands", t_commands},
        {"uart5_pi_commands", t_uart5_pi_commands},
    };
    int n = sizeof tests / sizeof tests[0], failed_tests = 0;
    for (int i = 0; i < n; i++) {
        int before = failures;
        tests[i].fn();
        bool ok = failures == before;
        if (!ok) failed_tests++;
        fprintf(stderr, "%s %s\n", ok ? "PASS" : "FAIL", tests[i].name);
    }
    fprintf(stderr, "\n%d/%d tests passed (%d checks)\n", n - failed_tests, n, checks);
    (void)real_stdout;
    return failed_tests ? 1 : 0;
}
