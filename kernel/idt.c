/*
 * idt.c - Interrupt Descriptor Table setup
 */

#include "types.h"
#include "x86.h"
#include "gdt.h"
#include "idt.h"

struct gate_desc {
    uint16 off_lo;
    uint16 sel;
    uint8  zero;
    uint8  type_attr;
    uint16 off_hi;
} __attribute__((packed));

#define NIDT 256
static struct gate_desc idt[NIDT];
static struct desc_ptr  idt_ptr;

#define GATE_PRESENT  0x80
#define GATE_DPL_U    0x60
#define GATE_INT32    0x0E   /* 32-bit interrupt gate */
#define GATE_TRAP32   0x0F   /* 32-bit trap gate */

/* Vector stubs from vectors.S */
extern void vector0(void);  extern void vector1(void);  extern void vector2(void);  extern void vector3(void);
extern void vector4(void);  extern void vector5(void);  extern void vector6(void);  extern void vector7(void);
extern void vector8(void);  extern void vector9(void);  extern void vector10(void); extern void vector11(void);
extern void vector12(void); extern void vector13(void); extern void vector14(void); extern void vector15(void);
extern void vector16(void); extern void vector17(void); extern void vector18(void); extern void vector19(void);
extern void vector20(void); extern void vector21(void); extern void vector22(void); extern void vector23(void);
extern void vector24(void); extern void vector25(void); extern void vector26(void); extern void vector27(void);
extern void vector28(void); extern void vector29(void); extern void vector30(void); extern void vector31(void);
extern void vector32(void); extern void vector33(void); extern void vector34(void); extern void vector35(void);
extern void vector36(void); extern void vector37(void); extern void vector38(void); extern void vector39(void);
extern void vector40(void); extern void vector41(void); extern void vector42(void); extern void vector43(void);
extern void vector44(void); extern void vector45(void); extern void vector46(void); extern void vector47(void);
extern void vector128(void);

static void *vectors[NIDT];

static void set_gate(int n, void *handler, uint16 sel, uint8 type_attr)
{
    uint32 off = (uint32)handler;
    idt[n].off_lo    = off & 0xFFFF;
    idt[n].sel       = sel;
    idt[n].zero      = 0;
    idt[n].type_attr = type_attr;
    idt[n].off_hi    = (off >> 16) & 0xFFFF;
}

void idt_init(void)
{
    /* Build the vectors[] table for installed entries. Anything we don't
       set explicitly stays at NULL and we just install a fault stub for
       it (vector0 -- divide error -- gives a useful diagnostic). */
    for (int i = 0; i < NIDT; i++)
        vectors[i] = (void *)0;

    vectors[0]  = vector0;  vectors[1]  = vector1;  vectors[2]  = vector2;  vectors[3]  = vector3;
    vectors[4]  = vector4;  vectors[5]  = vector5;  vectors[6]  = vector6;  vectors[7]  = vector7;
    vectors[8]  = vector8;  vectors[9]  = vector9;  vectors[10] = vector10; vectors[11] = vector11;
    vectors[12] = vector12; vectors[13] = vector13; vectors[14] = vector14; vectors[15] = vector15;
    vectors[16] = vector16; vectors[17] = vector17; vectors[18] = vector18; vectors[19] = vector19;
    vectors[20] = vector20; vectors[21] = vector21; vectors[22] = vector22; vectors[23] = vector23;
    vectors[24] = vector24; vectors[25] = vector25; vectors[26] = vector26; vectors[27] = vector27;
    vectors[28] = vector28; vectors[29] = vector29; vectors[30] = vector30; vectors[31] = vector31;
    vectors[32] = vector32; vectors[33] = vector33; vectors[34] = vector34; vectors[35] = vector35;
    vectors[36] = vector36; vectors[37] = vector37; vectors[38] = vector38; vectors[39] = vector39;
    vectors[40] = vector40; vectors[41] = vector41; vectors[42] = vector42; vectors[43] = vector43;
    vectors[44] = vector44; vectors[45] = vector45; vectors[46] = vector46; vectors[47] = vector47;
    vectors[0x80] = vector128;

    for (int i = 0; i < NIDT; i++) {
        if (vectors[i] != (void *)0) {
            uint8 attr = GATE_PRESENT | GATE_INT32;
            if (i == 0x80)
                attr |= GATE_DPL_U;       /* int $0x80 callable from ring 3 */
            set_gate(i, vectors[i], KCODE_SEL, attr);
        } else {
            /* Unhandled -- point at vector0 so we get *some* diagnostic. */
            set_gate(i, vector0, KCODE_SEL, GATE_PRESENT | GATE_INT32);
        }
    }

    idt_ptr.limit = sizeof(idt) - 1;
    idt_ptr.base  = (uint32)idt;
    lidt(&idt_ptr);
}
