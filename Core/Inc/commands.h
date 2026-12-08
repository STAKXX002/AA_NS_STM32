#ifndef COMMANDS_H
#define COMMANDS_H

#include "main.h"
#include <stdbool.h>
#include <stdint.h>

#define MAX_CMD_PORTS 3

/* Reset the command port table and parser state. Call once before registering ports. */
void commands_init(void);

/* Register a UART handle in the command port table and arm its 1-byte RX IT.
 * Up to MAX_CMD_PORTS ports (e.g. USART2, UART5, USART3) may be registered. */
bool commands_add_port(UART_HandleTypeDef *huart);

/* Call once per main-loop iteration. If a full line has been received,
 * looks it up in the command table and dispatches it. */
void commands_update(uint32_t now);

#endif /* COMMANDS_H */
