#pragma once

#include "types.h"

void pic_init(void);
void pic_eoi(uint8 irq);
void pic_unmask(uint8 irq);
void pic_mask(uint8 irq);
