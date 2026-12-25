/*
 * Copyright (c) 2026, ProbeX Contributors
 * SPDX-License-Identifier: BSD-3-Clause
 */
#include "probex_pal.h"

#include "alta.h"

#include <string.h>

#define AG32_FAULT_MAGIC        0x50584654UL /* "PXFT" */
#define AG32_DEFAULT_SYSCLK_HZ  240000000UL

typedef struct {
    uint32_t magic;
    uint32_t cause;
    uint32_t pc;
    uint32_t value;
} ag32_fault_record_t;

__attribute__((section(".noinit")))
static volatile ag32_fault_record_t s_fault_record;

static uint32_t s_cycles_hz = AG32_DEFAULT_SYSCLK_HZ;

extern int main(void);

extern uint8_t __data_vma[],      __data_lma[],      __data_size[];
extern uint8_t __rodata_vma[],    __rodata_lma[],    __rodata_size[];
extern uint8_t __sdata_vma[],     __sdata_lma[],     __sdata_size[];
extern uint8_t __sram_text_vma[], __sram_text_lma[], __sram_text_size[];
extern uint8_t __itim_text_vma[], __itim_text_lma[], __itim_text_size[];
extern uint8_t __exec_text_vma[], __exec_text_lma[], __exec_text_size[];
extern uint8_t __bss_vma[],       __bss_size[];
extern uint8_t __sbss_vma[],      __sbss_size[];

__attribute__((section(".text.init"), always_inline))
static inline uintptr_t ld_sym_val(const void *sym)
{
    uintptr_t v = (uintptr_t)sym;
    __asm__ volatile("" : "+r"(v));
    return v;
}

__attribute__((section(".text.init"), noinline))
static void boot_copy_bytes(uint8_t *dst, const uint8_t *src, uintptr_t len)
{
    if (dst == src || len == 0U) {
        return;
    }
    volatile uint8_t *d = dst;
    const volatile uint8_t *s = src;
    for (uintptr_t i = 0U; i < len; ++i) {
        d[i] = s[i];
    }
}

__attribute__((section(".text.init"), noinline))
static void boot_zero_bytes(uint8_t *dst, uintptr_t len)
{
    volatile uint8_t *d = dst;
    for (uintptr_t i = 0U; i < len; ++i) {
        d[i] = 0U;
    }
}

__attribute__((section(".text.init"), used))
void _init(void)
{
    boot_copy_bytes(__exec_text_vma, __exec_text_lma, ld_sym_val(__exec_text_size));
    boot_copy_bytes(__itim_text_vma, __itim_text_lma, ld_sym_val(__itim_text_size));
    boot_copy_bytes(__sram_text_vma, __sram_text_lma, ld_sym_val(__sram_text_size));
    boot_copy_bytes(__data_vma,      __data_lma,      ld_sym_val(__data_size));
    boot_copy_bytes(__rodata_vma,    __rodata_lma,    ld_sym_val(__rodata_size));
    boot_copy_bytes(__sdata_vma,     __sdata_lma,     ld_sym_val(__sdata_size));
    boot_zero_bytes(__bss_vma,  ld_sym_val(__bss_size));
    boot_zero_bytes(__sbss_vma, ld_sym_val(__sbss_size));
    __asm__ volatile("fence.i" ::: "memory");

    (void)main();
    for (;;) {
        __asm__ volatile("wfi");
    }
}

uint32_t probex_pal_cycles_hz(void)
{
    uint32_t hz = SYS_GetSysClkFreq();
    if (hz != 0U) {
        s_cycles_hz = hz;
    }
    return s_cycles_hz;
}

uint64_t probex_pal_timer_ticks(void)
{
    return probex_pal_cycles_now();
}

uint32_t probex_pal_timer_hz(void)
{
    return probex_pal_cycles_hz();
}

void probex_pal_delay_us(uint32_t delay_us)
{
    if (delay_us == 0U) {
        return;
    }
    const uint32_t cyc_per_us = probex_pal_cycles_hz() / 1000000UL;
    const uint64_t start = probex_pal_cycles_now();
    const uint64_t wait  = (uint64_t)delay_us * (uint64_t)(cyc_per_us > 0U ? cyc_per_us : 240U);
    while ((probex_pal_cycles_now() - start) < wait) {
    }
}

uint32_t probex_pal_take_reset_flags(void)
{
    return PROBEX_RESET_REASON_POWER_ON;
}

bool probex_pal_fault_read(uint32_t *cause, uint32_t *pc, uint32_t *value, bool clear)
{
    if (s_fault_record.magic != AG32_FAULT_MAGIC) {
        return false;
    }
    if (cause != NULL) {
        *cause = s_fault_record.cause;
    }
    if (pc != NULL) {
        *pc = s_fault_record.pc;
    }
    if (value != NULL) {
        *value = s_fault_record.value;
    }
    if (clear) {
        s_fault_record.magic = 0U;
    }
    return true;
}

void probex_pal_fault_write(uint32_t cause, uint32_t pc, uint32_t value)
{
    s_fault_record.magic = 0U;
    s_fault_record.cause = cause;
    s_fault_record.pc    = pc;
    s_fault_record.value = value;
    s_fault_record.magic = AG32_FAULT_MAGIC;
}

size_t probex_pal_read_uid_words(uint32_t *words, size_t max_words)
{
    if (words == NULL || max_words == 0U) {
        return 0U;
    }
    uint32_t uid[2] = { 0x41473332UL, 0x50583031UL };
    /* Derive deterministic chip identity from SPI flash JEDEC/Device ID if available. */
    uint32_t dev_id = SYS_GetDeviceID();
    if (dev_id != 0U) {
        uid[0] = dev_id;
        uid[1] = dev_id ^ 0xA55A5AA5UL;
    }
    const size_t n = (max_words < 2U) ? max_words : 2U;
    memcpy(words, uid, n * sizeof(uint32_t));
    return n;
}

void probex_pal_watchdog_start(void)
{
    /* Optional: AG32 IWDG can be enabled once standalone board power-rail brings up. */
}

void probex_pal_watchdog_kick(void)
{
}

void probex_pal_usb_hw_init(uint8_t busid, uintptr_t *reg_base)
{
    (void)busid;
    SYS_EnableAHBClock(AHB_MASK_USB0);
    if (reg_base != NULL) {
        *reg_base = (uintptr_t)USB0_BASE;
    }
}

_Noreturn void probex_pal_fatal_reset(uint32_t cause, uint32_t pc, uint32_t value)
{
    (void)probex_pal_irq_lock();
    probex_pal_fault_write(cause, pc, value);
    SYS_SoftwareReset();
    for (;;) {
        __asm__ volatile("wfi");
    }
}
