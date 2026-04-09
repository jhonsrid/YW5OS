#pragma once

void uart_init(void);
int  uart_is_present(void);
void uart_intr_enable(void);
void uart_drain(void);
void uart_putc(char c);
void uart_puts(const char *s);
char uart_getc(void);
int  uart_getc_nonblock(void);  /* Returns -1 if no data */
