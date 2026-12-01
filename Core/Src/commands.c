#include "commands.h"
#include "alignment.h"
#include "hatch.h"
#include "relay.h"
#include "system.h"
#include "critical.h"
#include <string.h>
#include <stdio.h>
#include <stdbool.h>

static UART_HandleTypeDef *uart_primary = NULL;
static UART_HandleTypeDef *uart_secondary = NULL;

static volatile char rx_buffer1[48];
static uint8_t        rx_char1;
static uint8_t        rx_idx1 = 0;

static volatile char rx_buffer2[48];
static uint8_t        rx_char2;
static uint8_t        rx_idx2 = 0;

static volatile char active_buffer[48];
static volatile bool  cmd_ready = false;

/* ---- argument helpers ---- */

#define MAX_ARGS 3

/* "1".."NUM_AXES" -> 0-based index, else -1 */
static int parse_axis(const char *s) {
    if (s == NULL || s[0] < '1' || s[0] > '0' + NUM_AXES || s[1] != '\0') return -1;
    return s[0] - '1';
}

/* "[-]W[.fff]" millimetres -> steps, rounded to nearest step.
 * Integer-only (no strtof): at most 3 fractional digits. Returns false on
 * anything malformed. */
static bool parse_mm(const char *s, long *steps) {
    bool neg = false;
    if (*s == '-') { neg = true; s++; }
    else if (*s == '+') { s++; }
    if (*s < '0' || *s > '9') return false;

    long whole = 0;
    while (*s >= '0' && *s <= '9') {
        whole = whole * 10 + (*s++ - '0');
        if (whole > 100000L) return false;
    }
    long milli = whole * 1000L;
    if (*s == '.') {
        s++;
        long scale = 100L;
        if (*s < '0' || *s > '9') return false;
        while (*s >= '0' && *s <= '9') {
            if (scale == 0) return false;      /* more than 3 decimals */
            milli += (*s++ - '0') * scale;
            scale /= 10;
        }
    }
    if (*s != '\0') return false;

    long st = (milli * STEPS_PER_MM + 500L) / 1000L;
    *steps = neg ? -st : st;
    return true;
}

static bool reject_if_faulted(void) {
    if (system_in_fault()) { printf("FAULT - RST REQUIRED\r\n"); return true; }
    return false;
}

/* HOME initializes Stage 0 (all axes to MAX). Argument can be ALL or 1..NUM_AXES. */
static void start_homing(int argc, char **argv, bool measure) {
    if (reject_if_faulted()) return;
    if (argc < 2) { printf("INVALID\r\n"); return; }

    int lo, hi;
    if (strcmp(argv[1], "ALL") == 0) {
        lo = 0;
        hi = NUM_AXES - 1;
    } else {
        lo = hi = parse_axis(argv[1]);
        if (lo < 0) { printf("INVALID\r\n"); return; }
    }
    for (int i = lo; i <= hi; i++) {
        if (alignment_axis_busy(i)) { printf("BUSY\r\n"); return; }
    }
    if (lo == 0 && hi == NUM_AXES - 1) {
        alignment_home(-1, measure);
    } else {
        alignment_home(lo, measure);
    }
}

/* ---- individual command handlers ---- */

static void cmd_stage(uint32_t now, int argc, char **argv) {
    (void)now;
    if (reject_if_faulted()) return;
    if (hatch_is_busy() || alignment_any_busy()) { printf("BUSY\r\n"); return; }

    if (argc == 1 || (argc == 2 && strcmp(argv[1], "NEXT") == 0)) {
        alignment_stage_next();
        return;
    }
    if (argc == 2) {
        if (strcmp(argv[1], "0") == 0) {
            alignment_stage_goto(0);
        } else if (strcmp(argv[1], "1") == 0) {
            alignment_stage_goto(1);
        } else if (strcmp(argv[1], "2") == 0) {
            alignment_stage_goto(2);
        } else {
            printf("INVALID\r\n");
        }
        return;
    }
    printf("INVALID\r\n");
}

static void cmd_home(uint32_t now, int argc, char **argv) { (void)now; start_homing(argc, argv, false); }
static void cmd_cal (uint32_t now, int argc, char **argv) { (void)now; start_homing(argc, argv, true);  }

static void cmd_move(uint32_t now, int argc, char **argv) {
    (void)now;
    if (reject_if_faulted()) return;
    int i; long steps;
    if (argc < 3 || (i = parse_axis(argv[1])) < 0 || !parse_mm(argv[2], &steps)) {
        printf("INVALID\r\n");
        return;
    }
    if (!alignment_axis_homed(i)) { printf("NO HOME\r\n"); return; }
    printf("NO INTERMEDIATE STOPS\r\n");
}

static void cmd_halt(uint32_t now, int argc, char **argv) {
    (void)now;
    int i;
    if (argc < 2 || (i = parse_axis(argv[1])) < 0) { printf("INVALID\r\n"); return; }
    alignment_halt(i);
}

static void cmd_pos(uint32_t now, int argc, char **argv) {
    (void)now; (void)argc; (void)argv;
    alignment_print_status();
}

static void cmd_rst(uint32_t now, int argc, char **argv) {
    (void)now; (void)argc; (void)argv;
    hatch_emergency_stop();
    alignment_reset();
    system_clear_fault();
    printf("RST\r\nHOME REQUIRED\r\n");
}

static void cmd_open(uint32_t now, int argc, char **argv) {
    (void)argc; (void)argv;
    if (reject_if_faulted()) return;
    if (hatch_is_busy() || alignment_any_busy()) printf("BUSY\r\n");
    else hatch_open(now);
}

static void cmd_close(uint32_t now, int argc, char **argv) {
    (void)argc; (void)argv;
    if (reject_if_faulted()) return;
    if (hatch_is_busy() || alignment_any_busy()) printf("BUSY\r\n");
    else hatch_close(now);
}

static void cmd_stop(uint32_t now, int argc, char **argv) {
    (void)now; (void)argc; (void)argv;
    alignment_emergency_stop();
    hatch_stop_cmd();
}

static void cmd_on(uint32_t now, int argc, char **argv) {
    (void)now; (void)argc; (void)argv;
    if (reject_if_faulted()) return;
    light_on();
    printf("LIGHT ON\r\n");
}

static void cmd_off(uint32_t now, int argc, char **argv) {
    (void)now; (void)argc; (void)argv;
    light_off();
    printf("LIGHT OFF\r\n");
}

typedef void (*CommandFn)(uint32_t now, int argc, char **argv);
typedef struct { const char *name; CommandFn fn; } Command;

static const Command commandTable[] = {
    { "STAGE", cmd_stage },
    { "HOME",  cmd_home  },
    { "CAL",   cmd_cal   },
    { "MOVE",  cmd_move  },
    { "HALT",  cmd_halt  },
    { "POS",   cmd_pos   },
    { "RST",   cmd_rst   },
    { "OPEN",  cmd_open  },
    { "CLOSE", cmd_close },
    { "STOP",  cmd_stop  },
    { "ON",    cmd_on    },
    { "OFF",   cmd_off   },
};
#define NUM_COMMANDS (sizeof(commandTable) / sizeof(commandTable[0]))

/* ---- public API ---- */

void commands_init(UART_HandleTypeDef *huart) {
    uart_primary = huart;
    if (uart_primary != NULL) {
        HAL_UART_Receive_IT(uart_primary, &rx_char1, 1);
    }
}

void commands_init_secondary(UART_HandleTypeDef *huart) {
    uart_secondary = huart;
    if (uart_secondary != NULL) {
        HAL_UART_Receive_IT(uart_secondary, &rx_char2, 1);
    }
}

void commands_update(uint32_t now) {
    if (!cmd_ready) return;

    char local_buf[sizeof(active_buffer)];
    CRITICAL_ENTER();
    memcpy(local_buf, (const void*)active_buffer, sizeof(local_buf));
    cmd_ready = false;
    CRITICAL_EXIT();

    char *argv[MAX_ARGS];
    int argc = 0;
    char *p = local_buf;
    while (*p != '\0') {
        while (*p == ' ') *p++ = '\0';
        if (*p == '\0') break;
        if (argc == MAX_ARGS) { printf("UNKNOWN\r\n"); return; }
        argv[argc++] = p;
        while (*p != '\0' && *p != ' ') p++;
    }
    if (argc == 0) return;

    for (unsigned i = 0; i < NUM_COMMANDS; i++) {
        if (strcmp(argv[0], commandTable[i].name) == 0) {
            commandTable[i].fn(now, argc, argv);
            return;
        }
    }
    printf("UNKNOWN\r\n");
}

void HAL_UART_ErrorCallback(UART_HandleTypeDef *huart) {
    if (uart_primary != NULL && huart->Instance == uart_primary->Instance) {
        __HAL_UART_CLEAR_OREFLAG(huart);
        __HAL_UART_CLEAR_NEFLAG(huart);
        __HAL_UART_CLEAR_FEFLAG(huart);
        __HAL_UART_CLEAR_PEFLAG(huart);
        rx_idx1 = 0;
        HAL_UART_Receive_IT(uart_primary, &rx_char1, 1);
    } else if (uart_secondary != NULL && huart->Instance == uart_secondary->Instance) {
        __HAL_UART_CLEAR_OREFLAG(huart);
        __HAL_UART_CLEAR_NEFLAG(huart);
        __HAL_UART_CLEAR_FEFLAG(huart);
        __HAL_UART_CLEAR_PEFLAG(huart);
        rx_idx2 = 0;
        HAL_UART_Receive_IT(uart_secondary, &rx_char2, 1);
    }
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart) {
    if (uart_primary != NULL && huart->Instance == uart_primary->Instance) {
        if (rx_char1 == '\r') {
            /* ignore CR */
        } else if (rx_char1 == '\n') {
            if (rx_idx1 > 0 && !cmd_ready) {
                rx_buffer1[rx_idx1] = '\0';
                memcpy((void*)active_buffer, (const void*)rx_buffer1, rx_idx1 + 1);
                cmd_ready = true;
            }
            rx_idx1 = 0;
        } else {
            if (rx_idx1 < sizeof(rx_buffer1) - 1 && !cmd_ready) {
                rx_buffer1[rx_idx1++] = rx_char1;
            }
        }
        HAL_UART_Receive_IT(uart_primary, &rx_char1, 1);
    } else if (uart_secondary != NULL && huart->Instance == uart_secondary->Instance) {
        if (rx_char2 == '\r') {
            /* ignore CR */
        } else if (rx_char2 == '\n') {
            if (rx_idx2 > 0 && !cmd_ready) {
                rx_buffer2[rx_idx2] = '\0';
                memcpy((void*)active_buffer, (const void*)rx_buffer2, rx_idx2 + 1);
                cmd_ready = true;
            }
            rx_idx2 = 0;
        } else {
            if (rx_idx2 < sizeof(rx_buffer2) - 1 && !cmd_ready) {
                rx_buffer2[rx_idx2++] = rx_char2;
            }
        }
        HAL_UART_Receive_IT(uart_secondary, &rx_char2, 1);
    }
}
