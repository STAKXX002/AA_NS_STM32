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

#define MAX_ARGS 3

static bool reject_if_faulted(void) {
    if (system_in_fault()) { printf("FAULT - RST REQUIRED\r\n"); return true; }
    return false;
}

/* ---- individual command handlers ---- */

static void cmd_next(uint32_t now, int argc, char **argv) {
    (void)now; (void)argc; (void)argv;
    if (reject_if_faulted()) return;
    if (hatch_is_busy() || alignment_busy()) { printf("BUSY\r\n"); return; }
    alignment_next();
}

static void cmd_zero(uint32_t now, int argc, char **argv) {
    (void)now; (void)argc; (void)argv;
    if (reject_if_faulted()) return;
    if (hatch_is_busy() || alignment_busy()) { printf("BUSY\r\n"); return; }
    alignment_zero();
}

static void cmd_stage(uint32_t now, int argc, char **argv) {
    (void)now; (void)argv;
    if (argc != 1) {
        printf("UNKNOWN\r\n");
        return;
    }
    alignment_print_stage();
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
    printf("RST\r\n");
    alignment_print_stage();
}

static void cmd_open(uint32_t now, int argc, char **argv) {
    (void)argc; (void)argv;
    if (reject_if_faulted()) return;
    if (hatch_is_busy() || alignment_busy()) printf("BUSY\r\n");
    else hatch_open(now);
}

static void cmd_close(uint32_t now, int argc, char **argv) {
    (void)argc; (void)argv;
    if (reject_if_faulted()) return;
    if (hatch_is_busy() || alignment_busy()) printf("BUSY\r\n");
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
    { "NEXT",  cmd_next  },
    { "ZERO",  cmd_zero  },
    { "STAGE", cmd_stage },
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
