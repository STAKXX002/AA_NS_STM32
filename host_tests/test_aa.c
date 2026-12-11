/* Host-side logic tests for the switch-driven 3-stage AA firmware:
 * Paired Axes (P13 = A1+A3, P24 = A2+A4), no position tracking in firmware.
 *
 * Real axis.c, alignment.c, commands.c, hatch.c, relay.c, system.c
 * compiled against fake GPIO with a physical actuator model living ONLY
 * inside this test file. */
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
static uint8_t *uart3_rx_ptr;
static UART_HandleTypeDef huart_fake  = { (void*)1 };
static UART_HandleTypeDef huart5_fake = { (void*)5 };
static UART_HandleTypeDef huart3_fake = { (void*)3 };
static TIM_HandleTypeDef  htim_fake   = { (void*)2 };

typedef struct { GPIO_TypeDef *p; uint16_t pin; } PinRef;
static const PinRef STEP_PIN[NUM_AXES] = { {GPIOA,GPIO_PIN_0},  {GPIOA,GPIO_PIN_9},  {GPIOA,GPIO_PIN_10}, {GPIOC,GPIO_PIN_6} };
static const PinRef DIR_PIN [NUM_AXES] = { {GPIOA,GPIO_PIN_1},  {GPIOC,GPIO_PIN_7},  {GPIOB,GPIO_PIN_5},  {GPIOC,GPIO_PIN_5} };
static const PinRef EN_PIN  [NUM_AXES] = { {GPIOA,GPIO_PIN_4},  {GPIOB,GPIO_PIN_6},  {GPIOB,GPIO_PIN_4},  {GPIOC,GPIO_PIN_8} };
static const PinRef MIN_PIN [NUM_AXES] = { {GPIOB,GPIO_PIN_0},  {GPIOA,GPIO_PIN_7},  {GPIOB,GPIO_PIN_10}, {GPIOC,GPIO_PIN_9} };
static const PinRef MAX_PIN [NUM_AXES] = { {GPIOC,GPIO_PIN_1},  {GPIOA,GPIO_PIN_6},  {GPIOA,GPIO_PIN_8},  {GPIOB,GPIO_PIN_8} };

/* Physical model (hidden from firmware; firmware only reads switches via HAL_GPIO_ReadPin) */
#define SPAN_STEPS 8000L
static long phys[NUM_AXES];            /* real screw position in steps */
static long min_trig[NUM_AXES];        /* MIN pressed when phys <= this */
static long max_trig[NUM_AXES];        /* MAX pressed when phys >= this */
static bool force_min[NUM_AXES];       /* force MIN pressed */
static bool force_max[NUM_AXES];       /* force MAX pressed */
static long total_steps[NUM_AXES];     /* total rising STEP edges */
static long first_pulse_tick[NUM_AXES];/* tick of first rising edge since reset_pulse_marks */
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
            if (first_pulse_tick[i] < 0) first_pulse_tick[i] = (long)tick_count;
        }
    }
}
int HAL_UART_Receive_IT(UART_HandleTypeDef *h, uint8_t *buf, uint16_t n) {
    (void)n;
    if (h == &huart5_fake)      uart5_rx_ptr = buf;
    else if (h == &huart3_fake) uart3_rx_ptr = buf;
    else                        uart_rx_ptr  = buf;
    return 0;
}

static bool en_disabled(int i) { return (EN_PIN[i].p->ODR & EN_PIN[i].pin) != 0; }

/* ------------------------------------------------------------ harness */
static char  *outbuf; static size_t outlen; static size_t mark;
static int failures, checks;

static void set_switch(PinRef r, bool pressed) {      /* active-low */
    if (pressed) r.p->IDR &= ~(uint32_t)r.pin; else r.p->IDR |= r.pin;
}

static void sync_physical_switches(void) {
    for (int i = 0; i < NUM_AXES; i++) {
        bool minp = (phys[i] <= min_trig[i]) || force_min[i];
        bool maxp = (phys[i] >= max_trig[i]) || force_max[i];
        set_switch(MIN_PIN[i], minp);
        set_switch(MAX_PIN[i], maxp);
    }
}

static void reset_pulse_marks(void) {
    for (int i = 0; i < NUM_AXES; i++) first_pulse_tick[i] = -1;
}

static void step_tick(void) {
    sync_physical_switches();
    HAL_TIM_PeriodElapsedCallback(&htim_fake);
    tick_count++;
}

static void step_ms(void) {
    for (int t = 0; t < 10; t++) {
        step_tick();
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
    for (uint32_t i = 0; i <= max_ms; i++) {
        if (seen(s)) return true;
        step_ms();
    }
    return seen(s);
}

static void feed_uart(UART_HandleTypeDef *h, const char *s) {
    uint8_t **ptr = (h == &huart5_fake) ? &uart5_rx_ptr
                  : (h == &huart3_fake) ? &uart3_rx_ptr
                                        : &uart_rx_ptr;
    for (const char *c = s; *c; c++) {
        **ptr = (uint8_t)*c;
        HAL_UART_RxCpltCallback(h);
    }
}

static void send(const char *line) {
    new_mark();
    feed_uart(&huart_fake, line);
    feed_uart(&huart_fake, "\n");
    step_ms();
}

static void send_uart5(const char *line) {
    new_mark();
    feed_uart(&huart5_fake, line);
    feed_uart(&huart5_fake, "\n");
    step_ms();
}

static void send_uart3(const char *line) {
    new_mark();
    feed_uart(&huart3_fake, line);
    feed_uart(&huart3_fake, "\n");
    step_ms();
}

#define CHECK(cond, ...) do { checks++; if (!(cond)) { failures++; fprintf(stderr, "    FAIL %s:%d: ", __FILE__, __LINE__); fprintf(stderr, __VA_ARGS__); fprintf(stderr, "\n"); } } while (0)
#define SEEN(s)     CHECK(seen(s), "expected \"%s\" in output, got:\n%s", s, out_since_mark())
#define NOT_SEEN(s) CHECK(!seen(s), "unexpected \"%s\" in output:\n%s", s, out_since_mark())

static void boot_with_positions(long p0, long p1, long p2, long p3) {
    memset(&fakeGPIOA, 0, sizeof fakeGPIOA);
    memset(&fakeGPIOB, 0, sizeof fakeGPIOB);
    memset(&fakeGPIOC, 0, sizeof fakeGPIOC);
    memset(total_steps, 0, sizeof total_steps);
    reset_pulse_marks();
    tick_count = 0;

    phys[0] = p0; phys[1] = p1; phys[2] = p2; phys[3] = p3;
    for (int i = 0; i < NUM_AXES; i++) {
        min_trig[i] = 0;
        max_trig[i] = SPAN_STEPS;
        force_min[i] = false;
        force_max[i] = false;
        dir_flip[i] = false;
    }
    sync_physical_switches();

    new_mark();
    relay_init();
    alignment_init(&htim_fake);
    commands_init();
    CHECK(commands_add_port(&huart_fake),  "register USART2 failed");
    CHECK(commands_add_port(&huart5_fake), "register UART5 failed");
    CHECK(commands_add_port(&huart3_fake), "register USART3 failed");
    system_clear_fault();

    printf("READY\r\n");
    alignment_print_stage();
    printf("AA_BUILD: test\r\n");
}

static void reinit_keep_physics(void) {
    /* Simulate MCU reset while physical positions/switches stay as-is */
    sync_physical_switches();
    new_mark();
    relay_init();
    alignment_init(&htim_fake);
    commands_init();
    CHECK(commands_add_port(&huart_fake),  "register USART2 failed");
    CHECK(commands_add_port(&huart5_fake), "register UART5 failed");
    CHECK(commands_add_port(&huart3_fake), "register USART3 failed");
    system_clear_fault();

    printf("READY\r\n");
    alignment_print_stage();
    printf("AA_BUILD: test\r\n");
}

static void check_ordered(const char *haystack, const char *const *needles, int count) {
    const char *cursor = haystack;
    for (int i = 0; i < count; i++) {
        const char *found = strstr(cursor, needles[i]);
        CHECK(found != NULL, "missing ordered string \"%s\" after offset %td in:\n%s",
              needles[i], cursor - haystack, haystack);
        if (!found) return;
        cursor = found + strlen(needles[i]);
    }
}

/* ------------------------------------------------------------ tests */

/* T01: boot with all four MAX active -> banner and STAGE report stage 0 */
static void t01_boot_stage0(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);
    SEEN("READY\r\nSTAGE 0\r\nAA_BUILD:");
    send("STAGE");
    SEEN("STAGE 0\r\n");
}

/* T02: boot with A1,A3 on MIN and A2,A4 on MAX -> stage 1; all four on MIN -> stage 2 */
static void t02_boot_stage1_and_stage2(void) {
    boot_with_positions(0, SPAN_STEPS, 0, SPAN_STEPS);
    SEEN("READY\r\nSTAGE 1\r\nAA_BUILD:");
    send("STAGE");
    SEEN("STAGE 1\r\n");

    boot_with_positions(0, 0, 0, 0);
    SEEN("READY\r\nSTAGE 2\r\nAA_BUILD:");
    send("STAGE");
    SEEN("STAGE 2\r\n");
}

/* T03: boot with mixed or no switches -> STAGE UNKNOWN, NEXT answers NO STAGE, zero step pulses */
static void t03_boot_unknown_no_stage(void) {
    boot_with_positions(SPAN_STEPS / 2, SPAN_STEPS / 2, SPAN_STEPS / 2, SPAN_STEPS / 2);
    SEEN("READY\r\nSTAGE UNKNOWN\r\nAA_BUILD:");
    send("STAGE");
    SEEN("STAGE UNKNOWN\r\n");
    send("NEXT");
    SEEN("NO STAGE\r\n");
    run_ms(50);
    for (int i = 0; i < NUM_AXES; i++) CHECK(total_steps[i] == 0, "A%d pulsed in UNKNOWN", i + 1);

    /* Mixed switches (A1 MIN, A2 MIN, A3 MAX, A4 MAX) */
    boot_with_positions(0, 0, SPAN_STEPS, SPAN_STEPS);
    SEEN("READY\r\nSTAGE UNKNOWN\r\n");
    send("NEXT");
    SEEN("NO STAGE\r\n");
    for (int i = 0; i < NUM_AXES; i++) CHECK(total_steps[i] == 0, "A%d pulsed in mixed", i + 1);
}

/* T04: full cycle 0 to 1 to 2 to 0: correct axes pulse in each phase and only those;
 * A1 and A3 start on the same tick; output strings in order */
static void t04_full_cycle_0_1_2_0(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);

    /* Phase 0 -> 1: {A1, A3} to MIN */
    long before1[NUM_AXES];
    for (int i = 0; i < NUM_AXES; i++) before1[i] = total_steps[i];
    reset_pulse_marks();

    send("NEXT");
    SEEN("STAGE 1 START\r\n");
    CHECK(run_until("STAGE 1 READY\r\n", 15000), "Stage 1 did not complete:\n%s", out_since_mark());
    const char *s1[] = { "STAGE 1 START\r\n", "A1 MIN HIT\r\n", "A3 MIN HIT\r\n", "STAGE 1 READY\r\n" };
    check_ordered(out_since_mark(), s1, 4);
    CHECK(total_steps[0] > before1[0], "A1 did not pulse in stage 0->1");
    CHECK(total_steps[2] > before1[2], "A3 did not pulse in stage 0->1");
    CHECK(total_steps[1] == before1[1], "A2 pulsed unexpectedly in stage 0->1");
    CHECK(total_steps[3] == before1[3], "A4 pulsed unexpectedly in stage 0->1");
    CHECK(first_pulse_tick[0] >= 0 && first_pulse_tick[0] == first_pulse_tick[2],
          "A1 (%ld) and A3 (%ld) did not start pulsing on the same tick",
          first_pulse_tick[0], first_pulse_tick[2]);

    /* Verify POS in Stage 1 */
    send("POS");
    const char *p1[] = { "STAGE 1\r\n", "A1 MIN\r\n", "A2 MAX\r\n", "A3 MIN\r\n", "A4 MAX\r\n" };
    check_ordered(out_since_mark(), p1, 5);

    /* Phase 1 -> 2: {A2, A4} to MIN */
    long before2[NUM_AXES];
    for (int i = 0; i < NUM_AXES; i++) before2[i] = total_steps[i];
    reset_pulse_marks();

    send("NEXT");
    SEEN("STAGE 2 START\r\n");
    CHECK(run_until("STAGE 2 READY\r\n", 15000), "Stage 2 did not complete:\n%s", out_since_mark());
    const char *s2[] = { "STAGE 2 START\r\n", "A2 MIN HIT\r\n", "A4 MIN HIT\r\n", "STAGE 2 READY\r\n" };
    check_ordered(out_since_mark(), s2, 4);
    CHECK(total_steps[0] == before2[0], "A1 pulsed unexpectedly in stage 1->2");
    CHECK(total_steps[2] == before2[2], "A3 pulsed unexpectedly in stage 1->2");
    CHECK(total_steps[1] > before2[1], "A2 did not pulse in stage 1->2");
    CHECK(total_steps[3] > before2[3], "A4 did not pulse in stage 1->2");
    CHECK(first_pulse_tick[1] >= 0 && first_pulse_tick[1] == first_pulse_tick[3],
          "A2 and A4 did not start on same tick");

    /* Phase 2 -> 0: all four to MAX */
    long before0[NUM_AXES];
    for (int i = 0; i < NUM_AXES; i++) before0[i] = total_steps[i];

    send("NEXT");
    SEEN("STAGE 0 START\r\n");
    CHECK(run_until("STAGE 0 READY\r\n", 15000), "Stage 2->0 did not complete:\n%s", out_since_mark());
    const char *s0[] = { "STAGE 0 START\r\n", "A1 MAX HIT\r\n", "A2 MAX HIT\r\n", "A3 MAX HIT\r\n", "A4 MAX HIT\r\n", "STAGE 0 READY\r\n" };
    check_ordered(out_since_mark(), s0, 6);
    for (int i = 0; i < NUM_AXES; i++) {
        CHECK(total_steps[i] > before0[i], "A%d did not pulse in stage 2->0", i + 1);
        CHECK(!en_disabled(i), "A%d driver not holding after phase", i + 1);
    }
    send("STAGE");
    SEEN("STAGE 0\r\n");
}

/* T05: 20 consecutive cycles without fault, ending in stage 0 */
static void t05_20_consecutive_cycles(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);
    for (int c = 0; c < 20; c++) {
        send("NEXT");
        CHECK(run_until("STAGE 1 READY\r\n", 15000), "cycle %d stage 1 failed", c);
        send("NEXT");
        CHECK(run_until("STAGE 2 READY\r\n", 15000), "cycle %d stage 2 failed", c);
        send("NEXT");
        CHECK(run_until("STAGE 0 READY\r\n", 15000), "cycle %d stage 0 failed", c);
        CHECK(!system_in_fault(), "fault latched in cycle %d", c);
    }
    send("STAGE");
    SEEN("STAGE 0\r\n");
}

/* T06: pair skew inside the limit (A3 switch 40 ms after A1): completes, A1 stops pulsing when its switch hits */
static void t06_skew_within_limit(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);
    min_trig[0] = 40; /* A1 hits 40 steps (= 40 ms at cruise) before A3 */

    send("NEXT");
    CHECK(run_until("A1 MIN HIT\r\n", 15000), "A1 MIN HIT not seen");
    long a1_steps_on_hit = total_steps[0];
    CHECK(run_until("STAGE 1 READY\r\n", 5000), "Stage 1 did not complete with 40ms skew:\n%s", out_since_mark());
    SEEN("A3 MIN HIT\r\n");
    NOT_SEEN("FAULT");
    CHECK(total_steps[0] == a1_steps_on_hit, "A1 kept pulsing after MIN HIT (%ld vs %ld)",
          total_steps[0], a1_steps_on_hit);
}

/* T07: pair skew beyond the limit -> FAULT: SKEW, all drivers disabled, latched */
static void t07_skew_beyond_limit(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);
    min_trig[2] = -20000L; /* A3 MIN switch misses by far > 5s */

    send("NEXT");
    CHECK(run_until("A1 MIN HIT\r\n", 15000), "A1 MIN HIT not seen");
    CHECK(run_until("FAULT: SKEW\r\n", PAIR_SKEW_TIMEOUT_MS + 500),
          "expected FAULT: SKEW, got:\n%s", out_since_mark());
    CHECK(system_in_fault(), "fault must be latched");
    for (int i = 0; i < NUM_AXES; i++) CHECK(en_disabled(i), "A%d driver enabled after SKEW", i + 1);
    send("NEXT");
    SEEN("FAULT - RST REQUIRED\r\n");
}

/* T08: target switch never arrives -> FAULT: A<n> TIMEOUT at STAGE_TIMEOUT_MS */
static void t08_target_timeout(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);
    min_trig[0] = -100000L;
    min_trig[2] = -100000L;

    uint32_t t0 = HAL_GetTick();
    send("NEXT");
    SEEN("STAGE 1 START\r\n");
    CHECK(run_until("FAULT: A1 TIMEOUT\r\n", STAGE_TIMEOUT_MS + 100),
          "expected FAULT: A1 TIMEOUT, got:\n%s", out_since_mark());
    uint32_t elapsed = HAL_GetTick() - t0;
    CHECK(elapsed >= STAGE_TIMEOUT_MS && elapsed <= STAGE_TIMEOUT_MS + 2,
          "timeout fired at %lu ms instead of %lu ms",
          (unsigned long)elapsed, (unsigned long)STAGE_TIMEOUT_MS);
    for (int i = 0; i < NUM_AXES; i++) CHECK(en_disabled(i), "A%d driver enabled after TIMEOUT", i + 1);
}

/* T09: origin switch never releases -> FAULT: A<n> SWITCH STUCK */
static void t09_origin_switch_stuck(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);
    force_max[0] = true; /* A1 origin switch MAX welded closed */

    send("NEXT");
    SEEN("STAGE 1 START\r\n");
    CHECK(run_until("FAULT: A1 SWITCH STUCK\r\n", RELEASE_TIMEOUT_MS + 100),
          "expected FAULT: A1 SWITCH STUCK, got:\n%s", out_since_mark());
    for (int i = 0; i < NUM_AXES; i++) CHECK(en_disabled(i), "A%d driver enabled after STUCK", i + 1);
}

/* T10: MIN and MAX of one axis both active, moving and idle -> FAULT: A<n> SWITCH CONFLICT */
static void t10_switch_conflict(void) {
    /* Case A: while idle */
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);
    force_min[1] = true;
    force_max[1] = true;
    CHECK(run_until("FAULT: A2 SWITCH CONFLICT\r\n", 100),
          "idle conflict not detected:\n%s", out_since_mark());
    for (int i = 0; i < NUM_AXES; i++) CHECK(en_disabled(i), "A%d enabled after idle conflict", i + 1);

    /* Case B: while moving */
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);
    send("NEXT");
    SEEN("STAGE 1 START\r\n");
    run_ms(500);
    force_min[2] = true;
    force_max[2] = true;
    CHECK(run_until("FAULT: A3 SWITCH CONFLICT\r\n", 100),
          "moving conflict not detected:\n%s", out_since_mark());
    for (int i = 0; i < NUM_AXES; i++) CHECK(en_disabled(i), "A%d enabled after moving conflict", i + 1);
}

/* T11: gating */
static void t11_gating(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);

    /* Removed commands answer UNKNOWN */
    send("HOME ALL");   SEEN("UNKNOWN\r\n");
    send("HOME 1");     SEEN("UNKNOWN\r\n");
    send("CAL ALL");    SEEN("UNKNOWN\r\n");
    send("MOVE 1 5");   SEEN("UNKNOWN\r\n");
    send("HALT 1");     SEEN("UNKNOWN\r\n");
    send("STAGE 1");    SEEN("UNKNOWN\r\n");

    /* NEXT while moving -> BUSY */
    send("NEXT");
    SEEN("STAGE 1 START\r\n");
    send("NEXT");
    SEEN("BUSY\r\n");
    send("ZERO");
    SEEN("BUSY\r\n");

    /* Wait for STAGE 1 READY, then send NEXT immediately after READY */
    new_mark();
    CHECK(run_until("STAGE 1 READY\r\n", 15000), "Stage 1 did not finish");
    send("NEXT");
    SEEN("STAGE 2 START\r\n");
    CHECK(run_until("STAGE 2 READY\r\n", 15000), "Stage 2 did not finish");

    /* Faulted gating for NEXT and ZERO */
    force_max[0] = true;
    CHECK(run_until("FAULT: A1 SWITCH CONFLICT\r\n", 100), "expected conflict fault");
    send("NEXT"); SEEN("FAULT - RST REQUIRED\r\n");
    send("ZERO"); SEEN("FAULT - RST REQUIRED\r\n");
}

/* T12: STOP mid-phase: pulses cease within one tick, drivers disabled, no fault,
 * stage UNKNOWN unless switches say otherwise; ZERO after STOP recovers to stage 0 */
static void t12_stop_mid_phase_and_zero_recovers(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);
    send("NEXT");
    SEEN("STAGE 1 START\r\n");
    run_ms(1000);

    /* Feed STOP and complete command processing */
    send("STOP");
    SEEN("HATCH STOPPED\r\n");
    long steps_after_stop[NUM_AXES];
    for (int i = 0; i < NUM_AXES; i++) steps_after_stop[i] = total_steps[i];

    /* Run 1 tick and then 200 ms: zero further rising step edges allowed */
    step_tick();
    for (int i = 0; i < NUM_AXES; i++) {
        CHECK(total_steps[i] == steps_after_stop[i], "A%d pulsed after STOP", i + 1);
        CHECK(en_disabled(i), "A%d driver not disabled by STOP", i + 1);
    }
    run_ms(200);
    for (int i = 0; i < NUM_AXES; i++) {
        CHECK(total_steps[i] == steps_after_stop[i], "A%d kept pulsing after STOP", i + 1);
    }
    CHECK(!system_in_fault(), "STOP must not latch a fault");

    send("STAGE");
    SEEN("STAGE UNKNOWN\r\n");

    /* ZERO after STOP recovers back to stage 0 */
    send("ZERO");
    SEEN("STAGE 0 START\r\n");
    CHECK(run_until("STAGE 0 READY\r\n", 15000), "ZERO after STOP did not recover:\n%s", out_since_mark());
    send("STAGE");
    SEEN("STAGE 0\r\n");
}

/* T13: reset mid-phase (re-init firmware with switches in transit):
 * banner UNKNOWN, no motion, ZERO reaches stage 0 */
static void t13_reset_mid_phase(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);
    send("NEXT");
    SEEN("STAGE 1 START\r\n");
    run_ms(2000); /* now A1 & A3 are in transit (neither MAX nor MIN) */

    reinit_keep_physics();
    SEEN("READY\r\nSTAGE UNKNOWN\r\nAA_BUILD:");

    long s[NUM_AXES];
    for (int i = 0; i < NUM_AXES; i++) s[i] = total_steps[i];
    run_ms(200);
    for (int i = 0; i < NUM_AXES; i++) CHECK(total_steps[i] == s[i], "A%d moved after reset", i + 1);

    send("ZERO");
    SEEN("STAGE 0 START\r\n");
    CHECK(run_until("STAGE 0 READY\r\n", 15000), "ZERO after reset did not recover");
    send("STAGE");
    SEEN("STAGE 0\r\n");
}

/* T14: ZERO from stage 1, stage 2 and UNKNOWN reaches stage 0 */
static void t14_zero_from_all_non_fault_states(void) {
    /* From stage 1 (A2 & A4 already at MAX with 0 pulses; A1 & A3 travel > 5s from MIN to MAX) */
    boot_with_positions(0, SPAN_STEPS, 0, SPAN_STEPS);
    long s2_before = total_steps[1], s4_before = total_steps[3];
    send("ZERO");
    SEEN("STAGE 0 START\r\n");
    CHECK(run_until("STAGE 0 READY\r\n", 15000), "ZERO from Stage 1 failed:\n%s", out_since_mark());
    CHECK(total_steps[1] == s2_before, "A2 pulsed when already at MAX during ZERO from stage 1");
    CHECK(total_steps[3] == s4_before, "A4 pulsed when already at MAX during ZERO from stage 1");
    send("STAGE"); SEEN("STAGE 0\r\n");

    /* From stage 2 */
    boot_with_positions(0, 0, 0, 0);
    send("ZERO");
    SEEN("STAGE 0 START\r\n");
    CHECK(run_until("STAGE 0 READY\r\n", 15000), "ZERO from Stage 2 failed:\n%s", out_since_mark());
    send("STAGE"); SEEN("STAGE 0\r\n");

    /* From UNKNOWN (unequal positions > 5s apart) */
    boot_with_positions(100, SPAN_STEPS - 100, 4000, SPAN_STEPS / 2);
    send("ZERO");
    SEEN("STAGE 0 START\r\n");
    CHECK(run_until("STAGE 0 READY\r\n", 15000), "ZERO from UNKNOWN failed:\n%s", out_since_mark());
    send("STAGE"); SEEN("STAGE 0\r\n");

    /* From Stage 0: prints STAGE 0 READY with no motion */
    long s0[NUM_AXES];
    for (int i = 0; i < NUM_AXES; i++) s0[i] = total_steps[i];
    send("ZERO");
    SEEN("STAGE 0 READY\r\n");
    NOT_SEEN("STAGE 0 START\r\n");
    run_ms(50);
    for (int i = 0; i < NUM_AXES; i++) CHECK(total_steps[i] == s0[i], "A%d pulsed on ZERO at stage 0", i + 1);
}

/* T15: RST clears a fault, prints the stage line, motion works again */
static void t15_rst_clears_fault_and_prints_stage(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);
    force_min[0] = true;
    CHECK(run_until("FAULT: A1 SWITCH CONFLICT\r\n", 50), "conflict fault expected");
    force_min[0] = false;
    run_ms(20); /* let debounce clear conflict before RST */

    send("RST");
    const char *rst_seq[] = { "RST\r\n", "STAGE 0\r\n" };
    check_ordered(out_since_mark(), rst_seq, 2);
    NOT_SEEN("HOME REQUIRED");
    CHECK(!system_in_fault(), "fault still set after RST");

    send("NEXT");
    SEEN("STAGE 1 START\r\n");
    CHECK(run_until("STAGE 1 READY\r\n", 15000), "motion did not work after RST");
}

/* T16: hatch interlock unchanged; relay commands unchanged */
static void t16_hatch_interlock_and_relay(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);

    /* Relay */
    send("ON");  SEEN("LIGHT ON\r\n");
    send("OFF"); SEEN("LIGHT OFF\r\n");

    /* OPEN rejected while axes run */
    send("NEXT");
    SEEN("STAGE 1 START\r\n");
    send("OPEN");
    SEEN("BUSY\r\n");
    CHECK(run_until("STAGE 1 READY\r\n", 15000), "Stage 1 did not finish");

    /* NEXT & ZERO rejected while hatch runs */
    send("OPEN");
    SEEN("OPENING\r\n");
    send("NEXT");
    SEEN("BUSY\r\n");
    send("ZERO");
    SEEN("BUSY\r\n");
    send("STOP");
    SEEN("HATCH STOPPED\r\n");
}

/* T17: line parser: overlong or partial lines never corrupt the next command, on both serial ports */
static void t17_line_parser_both_ports(void) {
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);

    /* Overlong line (> 47 chars) on port 1 (USART2) */
    new_mark();
    char overlong[70];
    memset(overlong, 'X', 65);
    overlong[65] = '\0';
    feed_uart(&huart_fake, overlong);
    feed_uart(&huart_fake, "\n");
    step_ms();
    SEEN("UNKNOWN\r\n");
    send("STAGE");
    SEEN("STAGE 0\r\n");

    /* Overlong line on port 2 (UART5) */
    new_mark();
    feed_uart(&huart5_fake, overlong);
    feed_uart(&huart5_fake, "\n");
    step_ms();
    SEEN("UNKNOWN\r\n");
    send_uart5("STAGE");
    SEEN("STAGE 0\r\n");

    /* Overlong line on port 3 (USART3 service port) */
    new_mark();
    feed_uart(&huart3_fake, overlong);
    feed_uart(&huart3_fake, "\n");
    step_ms();
    SEEN("UNKNOWN\r\n");
    send_uart3("STAGE");
    SEEN("STAGE 0\r\n");

    /* Busy cmd_ready collision between port 1 and port 2: dropped line resets index cleanly */
    new_mark();
    feed_uart(&huart_fake, "STAGE\n");   /* sets cmd_ready = true before commands_update runs */
    feed_uart(&huart5_fake, "GARBAGE\n");/* completes while cmd_ready is still true -> dropped, idx reset */
    feed_uart(&huart3_fake, "NOPE\n");   /* port 3 also dropped cleanly while cmd_ready is true */
    step_ms();
    SEEN("STAGE 0\r\n");
    NOT_SEEN("UNKNOWN\r\n");
    send_uart5("POS");                   /* next command on port 2 must not contain GARBAGE */
    SEEN("STAGE 0\r\n");
    SEEN("A1 MAX\r\n");
    send_uart3("POS");                   /* next command on port 3 must not contain NOPE */
    SEEN("STAGE 0\r\n");
    SEEN("A4 MAX\r\n");

    /* Same collision with port 3 winning and port 1/2 dropped cleanly */
    new_mark();
    feed_uart(&huart3_fake, "ON\n");
    feed_uart(&huart_fake, "STALE_CMD\n");
    feed_uart(&huart5_fake, "STALE_CMD2\n");
    step_ms();
    SEEN("LIGHT ON\r\n");
    NOT_SEEN("UNKNOWN\r\n");
    send("OFF");
    SEEN("LIGHT OFF\r\n");

    /* Port table capacity guard (MAX_CMD_PORTS = 3) */
    UART_HandleTypeDef huart_extra = { (void*)6 };
    CHECK(!commands_add_port(&huart_extra), "4th UART port should be rejected");
}

/* T18: no step pulses at boot or while idle */
static void t18_no_pulses_at_boot_or_idle(void) {
    long configs[4][4] = {
        { SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS }, /* Stage 0 */
        { 0, SPAN_STEPS, 0, SPAN_STEPS },                   /* Stage 1 */
        { 0, 0, 0, 0 },                                     /* Stage 2 */
        { SPAN_STEPS / 2, SPAN_STEPS / 2, SPAN_STEPS / 2, SPAN_STEPS / 2 }, /* UNKNOWN */
    };
    for (int c = 0; c < 4; c++) {
        boot_with_positions(configs[c][0], configs[c][1], configs[c][2], configs[c][3]);
        run_ms(500);
        for (int i = 0; i < NUM_AXES; i++) {
            CHECK(total_steps[i] == 0, "config %d axis %d pulsed while idle (%ld)",
                  c, i + 1, total_steps[i]);
        }
    }
}

/* T19: BUILD replies on every port, while moving and while faulted, without side effects */
static void t19_build_command(void) {
    /* 1. Idle in Stage 0: responds identically across all 3 UART ports, no pulses or state change */
    boot_with_positions(SPAN_STEPS, SPAN_STEPS, SPAN_STEPS, SPAN_STEPS);
    send("BUILD");       SEEN("AA_BUILD: test\r\n");
    send_uart5("BUILD"); SEEN("AA_BUILD: test\r\n");
    send_uart3("BUILD"); SEEN("AA_BUILD: test\r\n");
    send("BUILD extra"); SEEN("UNKNOWN\r\n");
    for (int i = 0; i < NUM_AXES; i++) CHECK(total_steps[i] == 0, "BUILD caused A%d pulse", i + 1);
    send("STAGE");       SEEN("STAGE 0\r\n");

    /* 2. While moving: replies without aborting phase */
    send("NEXT");
    SEEN("STAGE 1 START\r\n");
    run_ms(500);
    send_uart3("BUILD");
    SEEN("AA_BUILD: test\r\n");
    CHECK(run_until("STAGE 1 READY\r\n", 15000), "Stage 1 failed after BUILD mid-move");

    /* 3. While faulted: replies without clearing fault */
    force_min[1] = true;
    force_max[1] = true;
    CHECK(run_until("FAULT: A2 SWITCH CONFLICT\r\n", 100), "expected conflict fault");
    send_uart3("BUILD");
    SEEN("AA_BUILD: test\r\n");
    NOT_SEEN("FAULT - RST REQUIRED");
    CHECK(system_in_fault(), "BUILD must not clear fault");
    send("NEXT");
    SEEN("FAULT - RST REQUIRED\r\n");
}

int main(void) {
    FILE *m = open_memstream(&outbuf, &outlen);
    FILE *real_stdout = stdout;
    stdout = m;

    struct { const char *name; void (*fn)(void); } tests[] = {
        {"T01_boot_stage0",                 t01_boot_stage0},
        {"T02_boot_stage1_and_stage2",      t02_boot_stage1_and_stage2},
        {"T03_boot_unknown_no_stage",       t03_boot_unknown_no_stage},
        {"T04_full_cycle_0_1_2_0",          t04_full_cycle_0_1_2_0},
        {"T05_20_consecutive_cycles",       t05_20_consecutive_cycles},
        {"T06_skew_within_limit",           t06_skew_within_limit},
        {"T07_skew_beyond_limit",           t07_skew_beyond_limit},
        {"T08_target_timeout",              t08_target_timeout},
        {"T09_origin_switch_stuck",         t09_origin_switch_stuck},
        {"T10_switch_conflict",             t10_switch_conflict},
        {"T11_gating",                      t11_gating},
        {"T12_stop_mid_phase_and_zero",     t12_stop_mid_phase_and_zero_recovers},
        {"T13_reset_mid_phase",             t13_reset_mid_phase},
        {"T14_zero_from_all_states",        t14_zero_from_all_non_fault_states},
        {"T15_rst_clears_fault",            t15_rst_clears_fault_and_prints_stage},
        {"T16_hatch_interlock_and_relay",   t16_hatch_interlock_and_relay},
        {"T17_line_parser_both_ports",      t17_line_parser_both_ports},
        {"T18_no_pulses_at_boot_or_idle",   t18_no_pulses_at_boot_or_idle},
        {"T19_build_command",               t19_build_command},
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
