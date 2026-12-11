#include "commands.h"
#include "alignment.h"
#include "hatch.h"
#include "relay.h"
#include "system.h"
#include "critical.h"
#ifdef __has_include
#  if __has_include("aa_build_info.h")
#    include "aa_build_info.h"
#  endif
#else
#  include "aa_build_info.h"
#endif
#ifndef AA_BUILD_HASH
#define AA_BUILD_HASH "test"
#endif
#include <string.h>
#include <stdio.h>
#include <stdbool.h>

#define RX_LINE_LEN 48
#define MAX_ARGS    3

typedef struct {
    UART_HandleTypeDef *huart;
    volatile char       rx_buffer[RX_LINE_LEN];
    uint8_t             rx_char;
    uint8_t             rx_idx;
} CmdPort;

static CmdPort       ports[MAX_CMD_PORTS];
static unsigned      num_ports = 0;

static volatile char active_buffer[RX_LINE_LEN];
static volatile bool cmd_ready = false;

static CmdPort *find_port(const UART_HandleTypeDef *huart) {
    if (huart == NULL || huart->Instance == NULL) return NULL;
    for (unsigned i = 0; i < num_ports; i++) {
        if (ports[i].huart != NULL && ports[i].huart->Instance == huart->Instance) {
            return &ports[i];
        }
    }
    return NULL;
}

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

static void cmd_build(uint32_t now, int argc, char **argv) {
    (void)now; (void)argv;
    if (argc != 1) {
        printf("UNKNOWN\r\n");
        return;
    }
    printf("AA_BUILD: %s\r\n", AA_BUILD_HASH);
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
    { "BUILD", cmd_build },
};
#define NUM_COMMANDS (sizeof(commandTable) / sizeof(commandTable[0]))

/* ---- public API ---- */

void commands_init(void) {
    CRITICAL_ENTER();
    memset((void *)ports, 0, sizeof(ports));
    num_ports = 0;
    cmd_ready = false;
    CRITICAL_EXIT();
}

bool commands_add_port(UART_HandleTypeDef *huart) {
    if (huart == NULL || huart->Instance == NULL) return false;
    if (find_port(huart) != NULL) return true;
    if (num_ports >= MAX_CMD_PORTS) return false;

    CmdPort *p = &ports[num_ports++];
    p->huart  = huart;
    p->rx_idx = 0;
    HAL_UART_Receive_IT(p->huart, &p->rx_char, 1);
    return true;
}

void commands_update(uint32_t now) {
    if (!cmd_ready) return;

    char local_buf[sizeof(active_buffer)];
    CRITICAL_ENTER();
    memcpy(local_buf, (const void *)active_buffer, sizeof(local_buf));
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
    CmdPort *p = find_port(huart);
    if (p == NULL) return;

    __HAL_UART_CLEAR_OREFLAG(huart);
    __HAL_UART_CLEAR_NEFLAG(huart);
    __HAL_UART_CLEAR_FEFLAG(huart);
    __HAL_UART_CLEAR_PEFLAG(huart);
    p->rx_idx = 0;
    HAL_UART_Receive_IT(p->huart, &p->rx_char, 1);
}

void HAL_UART_RxCpltCallback(UART_HandleTypeDef *huart) {
    CmdPort *p = find_port(huart);
    if (p == NULL) return;

    if (p->rx_char == '\r') {
        /* ignore CR */
    } else if (p->rx_char == '\n') {
        if (p->rx_idx > 0 && !cmd_ready) {
            p->rx_buffer[p->rx_idx] = '\0';
            memcpy((void *)active_buffer, (const void *)p->rx_buffer, p->rx_idx + 1);
            cmd_ready = true;
        }
        p->rx_idx = 0;
    } else {
        if (p->rx_idx < sizeof(p->rx_buffer) - 1 && !cmd_ready) {
            p->rx_buffer[p->rx_idx++] = p->rx_char;
        }
    }
    HAL_UART_Receive_IT(p->huart, &p->rx_char, 1);
}
