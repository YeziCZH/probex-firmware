#!/usr/bin/env bash
# Copyright (c) 2026, ProbeX Contributors
# SPDX-License-Identifier: BSD-3-Clause
# Verify ProbeX V2.0 firmware portability across MCU/ISA targets, feature gates,
# compact-SRAM configurations, and static hygiene checks.
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
FW_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
CHERRYUSB_DIR="${PROBEX_CHERRYUSB_DIR:-${HPM_SDK_BASE:-${FW_DIR}/../../hpm_sdk}/middleware/cherryusb}"
ARM_BIN="${ARM_GCC_BIN:-/opt/SEGGER/segger_embedded_studio_8.30b/gcc/arm-none-eabi/bin}"
ARM_SYSINC="${ARM_GCC_SYSINC:-/opt/SEGGER/segger_embedded_studio_8.30b/include}"

echo "[1/5] Static hygiene checks..."
cd "${FW_DIR}"
if grep -rnE "hpm_|HPM_|board\.h" src/main.c src/core src/pal src/jtag/jtag_* src/protocol src/target src/usb boards/board_hal.h; then
    echo "ERROR: SoC-specific HPM references found in portable core!" >&2
    exit 1
fi
if grep -rn "fgpio_" src/ boards/board_hal.h; then
    echo "ERROR: FGPIO-specific naming found in portable core or board_hal.h!" >&2
    exit 1
fi
if grep -rnE "PROBEX_HSLINK_[A-Z0-9_]+|PROBEX_OB_[A-Z0-9_]+" src; then
    echo "ERROR: Board-specific capability macro leaked into firmware/src!" >&2
    echo "Use board-agnostic capability/strategy macros supplied by the board build." >&2
    exit 1
fi
if grep -rnE "arm_paced_|jtag_paced_|#include \"tunnel_arm\.h\"" \
    src/main.c src/core src/usb src/protocol/tunnel_dispatch.c \
    src/protocol/tunnel_control.c ports/hpm/hpm_usb_dcd.c ports/hpm/hpm_cdc_uart.c; then
    echo "ERROR: Architecture-specific paced sampling references (arm_paced_/jtag_paced_/tunnel_arm.h) leaked into shared layers! Route through a generic stream/timer interface." >&2
    exit 1
fi
if grep -rnE "#include \"tunnel_arm\.h\"|arm_paced_" boards/common/jtag_paced.c; then
    echo "ERROR: Cross-architecture dependency from RISC-V jtag_paced.c to Arm tunnel_arm.h/arm_paced_! Extract a shared paced timer interface." >&2
    exit 1
fi

WORK="$(mktemp -d)"
trap 'rm -rf "${WORK}"' EXIT

cat > "${WORK}/probex_build_info.h" <<'EOF'
#ifndef PROBEX_BUILD_INFO_H
#define PROBEX_BUILD_INFO_H
#define PROBER_FIRMWARE_VERSION     "0.5.0-portable"
#define PROBER_FIRMWARE_GIT_SHA     "portable"
#define PROBER_FIRMWARE_BUILD_UTC   "2026-12-01T00:00:00Z"
#define PROBER_FIRMWARE_PROFILE     "port-check"
#define PROBER_FIRMWARE_PROFILE_ID  0x01U
#define PROBER_FIRMWARE_TOOLCHAIN   "portable"
#define PROBER_FIRMWARE_BUILD_TYPE  "release"
#define PROBER_FIRMWARE_UF2_ADDRESS "0x0"
#endif
EOF

cat > "${WORK}/probex_usb_port_config.h" <<'EOF'
#ifndef PROBEX_HOST_USB_PORT_CONFIG_H
#define PROBEX_HOST_USB_PORT_CONFIG_H
#define CONFIG_USB_DEVICE_FS
#define CONFIG_USB_ALIGN_SIZE            4
#define CONFIG_USBDEV_EP_NUM             8
#define CONFIG_USBDEV_REQUEST_BUFFER_LEN 512
#define USB_NOCACHE_RAM_SECTION
#define CONFIG_USB_PRINTF(...) ((void)0)
#define CONFIG_USB_DBG_LEVEL 0
#define CONFIG_USBDEV_MAX_BUS 1
#endif
EOF

CORE_SRCS=(
    src/main.c
    src/core/probex_sched.c
    src/core/probex_stream.c
    src/jtag/jtag_gpio.c
    src/jtag/jtag_tap.c
    src/protocol/tunnel_frame.c
    src/protocol/tunnel_dispatch.c
    src/protocol/tunnel_control.c
    src/protocol/tunnel_arm.c
    src/protocol/tunnel_arm_monitor.c
    src/protocol/tunnel_jtag.c
    src/protocol/tunnel_wch.c
    src/protocol/tunnel_reset.c
    src/protocol/riscv/tunnel_riscv.c
    src/protocol/riscv/tunnel_riscv_memory.c
    src/protocol/riscv/tunnel_riscv_monitor.c
    src/target/debug_transport.c
    src/target/arm_dap.c
    src/target/arm_jtag.c
    src/target/wch_sdi.c
    src/target/wch_rvswd.c
    src/target/reset_transaction.c
    src/target/probex_pin_arbiter.c
    src/target/riscv/riscv_debug.c
    src/target/riscv/riscv_debug_reset.c
    src/target/riscv/riscv_debug_sba.c
    src/target/riscv/riscv_debug_progbuf.c
    src/target/riscv/riscv_debug_trigger.c
    src/target/riscv/riscv_dtm.c
    src/target/riscv/riscv_dtm_batch.c
    src/usb/probex_usb.c
    src/usb/probex_usb_rx_queue.c
    src/usb/probex_vendor_tx_slots.c
    src/usb/probex_usb_descriptors.c
    src/core/probex_memory.c
)

CORE_INCS=(
    -I "${FW_DIR}/src"
    -I "${FW_DIR}/src/core"
    -I "${FW_DIR}/src/pal"
    -I "${FW_DIR}/src/jtag"
    -I "${FW_DIR}/src/protocol"
    -I "${FW_DIR}/src/protocol/riscv"
    -I "${FW_DIR}/src/target"
    -I "${FW_DIR}/src/target/riscv"
    -I "${FW_DIR}/src/usb"
    -I "${FW_DIR}/boards"
)

USB_INCS=(
    -I "${CHERRYUSB_DIR}/core"
    -I "${CHERRYUSB_DIR}/common"
    -I "${CHERRYUSB_DIR}/class/cdc"
    -I "${CHERRYUSB_DIR}/osal"
)

if [[ -d "${CHERRYUSB_DIR}" ]]; then
    echo "[2/5] Host C11 syntax verification across 33 core sources + feature matrix..."
    for f in "${CORE_SRCS[@]}"; do
        gcc -std=c11 -Os -Wall -Wextra -Werror -fsyntax-only \
            -DPROBEX_USE_SCAN_OVERLAY=0 \
            -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
            "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${WORK}" "${USB_INCS[@]}" "$f"
    done

    for defs in \
        "-DPROBEX_ENABLE_ARM=0 -DPROBEX_ENABLE_RISCV=1 -DPROBEX_ENABLE_CJTAG=0 -DPROBEX_ENABLE_WCH=0" \
        "-DPROBEX_ENABLE_ARM=1 -DPROBEX_ENABLE_RISCV=0 -DPROBEX_ENABLE_CJTAG=0 -DPROBEX_ENABLE_WCH=0" \
        "-DPROBEX_ENABLE_ARM=0 -DPROBEX_ENABLE_RISCV=0 -DPROBEX_ENABLE_CJTAG=0 -DPROBEX_ENABLE_WCH=0 -DPROBER_MAX_WIRE_PAYLOAD=2044 -DPROBER_USB_RX_QUEUE_BUFFER_COUNT=2 -DPROBER_VENDOR_TX_SLOT_COUNT=2"; do
        for f in "${CORE_SRCS[@]}"; do
            # shellcheck disable=SC2086
            gcc -std=c11 -Os -Wall -Wextra -Werror -fsyntax-only \
                -DPROBEX_USE_SCAN_OVERLAY=0 \
                -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
                ${defs} \
                "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${WORK}" "${USB_INCS[@]}" "$f"
        done
    done
else
    echo "[2/5] Skipped CherryUSB compile checks (set PROBEX_CHERRYUSB_DIR or HPM_SDK_BASE)."
fi

if [[ -x "${ARM_BIN}/cc1" && -x "${ARM_BIN}/as" && -x "${ARM_BIN}/ld" && -d "${CHERRYUSB_DIR}" ]]; then
    echo "[3/5] ARM Cortex-M7 (ports/cortex_m7 + mimxrt1011.ld) cross-compile & link..."
    CM7_OUT="${WORK}/cm7"
    mkdir -p "${CM7_OUT}"
    cat > "${WORK}/cm7_rt_stub.c" <<'EOF'
#include "board_hal.h"
#include "probex_memory.h"
#include "probex_pal.h"
#include <stddef.h>
#include <stdint.h>
extern int main(void);
extern void USB_OTG1_IRQHandler(void);
extern void imxrt1011_cortex_m7_init(void);
extern uint32_t __StackTop, __itcm_func_load__, __itcm_func_start__, __itcm_func_end__;
extern uint32_t __data_load__, __data_start__, __data_end__, __bss_start__, __bss_end__, __nc_bss_start__, __nc_bss_end__;
void Default_Handler(void) { for (;;) { __asm__ volatile("wfi"); } }
void Reset_Handler(void) {
    imxrt1011_cortex_m7_init();
    for (uint32_t *d = &__itcm_func_start__, *s = &__itcm_func_load__; d < &__itcm_func_end__; ) *d++ = *s++;
    for (uint32_t *d = &__data_start__, *s = &__data_load__; d < &__data_end__; ) *d++ = *s++;
    for (uint32_t *d = &__bss_start__; d < &__bss_end__; ) *d++ = 0U;
    for (uint32_t *d = &__nc_bss_start__; d < &__nc_bss_end__; ) *d++ = 0U;
    (void)main();
    Default_Handler();
}
__attribute__((section(".isr_vector"), used)) void (*const g_pfnVectors[])(void) = {
    (void (*)(void))(&__StackTop), Reset_Handler, Default_Handler, Default_Handler,
    Default_Handler, Default_Handler, Default_Handler, 0, 0, 0, 0,
    Default_Handler, Default_Handler, 0, Default_Handler, Default_Handler, USB_OTG1_IRQHandler,
};
void *memcpy(void *d, const void *s, size_t n) { return probex_memcpy(d, s, n); }
void *memset(void *d, int v, size_t n) { return probex_memset(d, v, n); }
int memcmp(const void *a, const void *b, size_t n) {
    const uint8_t *p = a, *q = b;
    for (size_t i = 0; i < n; ++i) if (p[i] != q[i]) return p[i] < q[i] ? -1 : 1;
    return 0;
}
size_t strlen(const char *s) { size_t n = 0; while (s[n]) ++n; return n; }
int strcmp(const char *a, const char *b) { while (*a && *a == *b) { ++a; ++b; } return (uint8_t)*a - (uint8_t)*b; }
int __paritysi2(unsigned int x) { x ^= x >> 16; x ^= x >> 8; x ^= x >> 4; return (0x6996U >> (x & 0x0FU)) & 1; }
__attribute__((used)) void cm7_u64_divmod(uint64_t num, uint64_t den, uint64_t out[2]) {
    uint64_t q = 0ULL, r = 0ULL;
    if (den) for (int i = 63; i >= 0; --i) { r = (r << 1) | ((num >> i) & 1ULL); if (r >= den) { r -= den; q |= (1ULL << i); } }
    out[0] = q; out[1] = r;
}
__attribute__((naked)) void __aeabi_uldivmod(void) {
    __asm__ volatile("push {lr}\n\tsub sp, sp, #24\n\tadd ip, sp, #8\n\tstr ip, [sp, #0]\n\tbl cm7_u64_divmod\n\tadd sp, sp, #8\n\tpop {r0, r1, r2, r3, pc}");
}
static const probex_board_info_t s_bi = { .cpu_clock_hz = 500000000U, .jtag_max_clock_hz = 30000000U, .arm_jtag_max_clock_hz = 30000000U, .swd_max_clock_hz = 30000000U, .vtref_default_preset = PROBEX_VOLTAGE_3V3, .status_led_supported = true, .target_reset_supported = true };
const probex_board_info_t *probex_board_info(void) { return &s_bi; }
void probex_board_init(void) {} void probex_board_mark_boot_success(void) {}
bool probex_board_poll(bool o) { (void)o; return false; }
probex_status_t probex_board_bootloader_status(probex_bootloader_t d) { (void)d; return PROBER_STATUS_UNSUPPORTED_OPCODE; }
probex_status_t probex_board_enter_bootloader(probex_bootloader_t d) { (void)d; return PROBER_STATUS_UNSUPPORTED_OPCODE; }
bool probex_board_cdc_tx_ready(bool o) { return o; }
bool probex_board_get_voltage_status(probex_board_voltage_status_t *out) { if (out) *out = (probex_board_voltage_status_t){0}; return false; }
probex_voltage_preset_t probex_board_get_voltage_preset(void) { return PROBEX_VOLTAGE_3V3; }
probex_status_t probex_board_set_voltage_preset(probex_voltage_preset_t p, bool *r) { (void)p; if (r) *r = false; return PROBER_STATUS_UNSUPPORTED_OPCODE; }
bool probex_board_voltage_matched_for_debug(void) { return true; }
bool probex_board_target_reset(uint8_t op, bool *a) { (void)op; if (a) *a = false; return true; }
void probex_board_target_reset_release(void) {}
void probex_status_led_init(void) {} void probex_status_led_poll(void) {}
bool probex_board_status_led_init(void) { return true; }
void probex_board_status_led_poll(probex_status_led_state_t s) { (void)s; }
bool probex_board_debug_gpio_available(void) { return true; }
bool probex_board_swj_pins(bool jtag, uint8_t out, uint8_t select, uint8_t *sample) { (void)jtag; (void)out; (void)select; *sample = 0U; return false; }
bool probex_board_debug_pins_acquire(uint32_t hz) { (void)hz; return true; }
void probex_board_debug_pins_park(void) {} void probex_board_debug_pins_clear_park(void) {}
void probex_board_debug_pins_emergency_disable(void) {} void probex_board_debug_pins_release(void) {}
void probex_wire_emergency_disable(void) {}
bool probex_board_jtag_clock_supported(uint32_t hz) { return hz > 0U; }
void probex_board_jtag_get_supported_frequency_bitmap(uint32_t w[4]) { w[0] = 0xFFU; w[1] = w[2] = w[3] = 0U; }
bool probex_board_arm_jtag_rate_supported(uint32_t hz) { return hz > 0U; }
uint32_t probex_board_jtag_half_period_cycles(uint32_t hz) { return hz ? 250000000U / hz : 10U; }
bool probex_board_jtag_clock_sample(bool a, bool b, uint32_t h, uint32_t z, bool *t) { (void)a; (void)b; (void)h; (void)z; if (t) *t = false; return true; }
bool probex_board_jtag_repeat(bool a, bool b, size_t n, uint32_t h, uint32_t z) { (void)a; (void)b; (void)n; (void)h; (void)z; return true; }
bool probex_board_jtag_execute(const uint8_t *c, uint8_t *t, size_t n, uint32_t h, uint32_t z) { (void)c; (void)t; (void)n; (void)h; (void)z; return true; }
bool probex_board_jtag_scan_dr_41_idle(const uint8_t a[6], uint8_t b[6], uint32_t i, uint32_t h, uint32_t z) { (void)a; (void)b; (void)i; (void)h; (void)z; return false; }
bool probex_board_jtag_bind_dmi_stream_backend(uint32_t hz, jtag_dmi_stream_backend_t *b) { (void)hz; (void)b; return false; }
bool probex_wire_jtag_prepare(uint32_t hz) { (void)hz; return false; }
bool probex_wire_jtag_execute(const uint8_t *c, uint8_t *t, size_t n, uint32_t hz) { (void)c; (void)t; (void)n; (void)hz; return false; }
bool probex_wire_jtag_dmi_full(const uint8_t a[6], uint8_t b[6], uint32_t i) { (void)a; (void)b; (void)i; return false; }
uint64_t probex_wire_jtag_dmi_data(uint32_t a, uint32_t b, uint32_t i) { (void)a; (void)b; (void)i; return 0U; }
uint32_t probex_wire_jtag_dmi_status(uint32_t a, uint32_t b, uint32_t i) { (void)a; (void)b; (void)i; return 0U; }
uint32_t probex_wire_jtag_dmi_status_word(const uint8_t *d, uint32_t h, uint32_t i) { (void)d; (void)h; (void)i; return 0U; }
uint32_t probex_wire_jtag_rtt_read(const struct debug_transport_dmi_stream *s, uint8_t *d, size_t n) { (void)s; (void)d; (void)n; return 0U; }
uint32_t probex_wire_jtag_periodic_batch(const struct debug_transport_dmi_stream *s, const struct debug_dmi_sample_region *r, uint8_t rc, uint16_t w, uint8_t wi, uint8_t *rec, uint32_t st, uint16_t c, uint32_t i, uint32_t p, bool *late) { (void)s; (void)r; (void)rc; (void)w; (void)wi; (void)rec; (void)st; (void)c; (void)i; (void)p; (void)late; return 0U; }
uint64_t probex_wire_jtag_sba_burst(const uint8_t *w, uint8_t *r, size_t c, uint32_t h, uint32_t i, const struct debug_transport_dmi_stream *s, const _Atomic uint32_t *ag, uint32_t ep) { (void)w; (void)r; (void)c; (void)h; (void)i; (void)s; (void)ag; (void)ep; return 0U; }
bool probex_board_swd_prepare_clock(uint32_t hz) { (void)hz; return true; }
bool probex_swd_rate_supported(uint32_t hz) { return hz > 0U; }
bool probex_swd_start(uint32_t hz) { (void)hz; return true; }
bool probex_swd_start_sequence(uint32_t hz) { (void)hz; return true; }
void probex_swd_stop(void) {}
bool probex_swd_exchange(uint8_t r, uint32_t *d, uint8_t *a) { (void)r; (void)d; (void)a; return false; }
bool probex_swd_sequence(unsigned bits, bool drive, uint64_t tx, uint64_t *rx) { (void)bits; (void)drive; (void)tx; (void)rx; return false; }
bool probex_swd_transfer(uint32_t hz, bool s, uint8_t r, uint32_t *d, uint8_t *a) { (void)hz; (void)s; (void)r; (void)d; (void)a; return false; }
bool probex_swd_mem_ap_burst(unsigned w, const uint8_t *wd, uint8_t *rd) { (void)w; (void)wd; (void)rd; return false; }
bool probex_wire_arm_jtag_active(void) { return false; }
bool probex_wire_arm_jtag_start(uint32_t hz) { (void)hz; return false; }
void probex_wire_arm_jtag_stop(void) {}
unsigned probex_wire_arm_jtag_mem_batch(bool b, unsigned w, const uint8_t *wr, uint8_t *rd, unsigned id, uint8_t *ack) { (void)b; (void)w; (void)wr; (void)rd; (void)id; (void)ack; return 0U; }
bool probex_wire_arm_jtag_execute(const uint8_t *c, uint8_t *t, size_t n) { (void)c; (void)t; (void)n; return false; }
bool probex_arm_jtag_scan(uint64_t r, bool b, bool c, uint64_t *resp) { (void)r; (void)b; (void)c; (void)resp; return false; }
EOF

    OBJS=()
    for f in "${CORE_SRCS[@]}" ports/cortex_m7/imxrt1011_pal.c ports/cortex_m7/imxrt1011_usb_dcd.c ports/cortex_m7/imxrt1011_cdc_uart.c "${WORK}/cm7_rt_stub.c"; do
        b="$(basename "$f" .c)"
        "${ARM_BIN}/cc1" -quiet -std=c11 -Os -ffunction-sections -fdata-sections \
            -mcpu=cortex-m7 -mthumb -mfloat-abi=soft \
            -DPROBEX_USE_SCAN_OVERLAY=0 -DPROBEX_CM7_RAMFUNC_ITCM=0 \
            -DPROBEX_ENABLE_CJTAG=0 -DPROBEX_ENABLE_WCH=0 \
            -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
            -Wall -Wextra -Werror \
            "${CORE_INCS[@]}" -I "${FW_DIR}/ports/cortex_m7" -I "${WORK}" "${USB_INCS[@]}" -isystem "${ARM_SYSINC}" \
            "$f" -o "${CM7_OUT}/${b}.s"
        "${ARM_BIN}/as" -mcpu=cortex-m7 -mthumb "${CM7_OUT}/${b}.s" -o "${CM7_OUT}/${b}.o"
        OBJS+=("${CM7_OUT}/${b}.o")
    done
    for f in "${CHERRYUSB_DIR}/core/usbd_core.c" "${CHERRYUSB_DIR}/class/cdc/usbd_cdc_acm.c"; do
        b="$(basename "$f" .c)"
        "${ARM_BIN}/cc1" -quiet -std=c11 -Os -ffunction-sections -fdata-sections \
            -mcpu=cortex-m7 -mthumb -mfloat-abi=soft \
            -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
            -Wall -Wextra \
            "${CORE_INCS[@]}" -I "${FW_DIR}/ports/cortex_m7" -I "${WORK}" "${USB_INCS[@]}" -isystem "${ARM_SYSINC}" \
            "$f" -o "${CM7_OUT}/${b}.s"
        "${ARM_BIN}/as" -mcpu=cortex-m7 -mthumb "${CM7_OUT}/${b}.s" -o "${CM7_OUT}/${b}.o"
        OBJS+=("${CM7_OUT}/${b}.o")
    done
    "${ARM_BIN}/ld" -T "${FW_DIR}/ports/cortex_m7/mimxrt1011.ld" --gc-sections -o "${CM7_OUT}/probex_cm7.elf" "${OBJS[@]}"
    "${ARM_BIN}/arm-none-eabi-size" "${CM7_OUT}/probex_cm7.elf"

    echo "[4/5] ARM Cortex-M7 full link-isolation checks (ARM-only & RISC-V-only omitting disabled sources)..."
    link_subset() {
        local tag="$1"
        local defs="$2"
        local skip_regex="$3"
        local out_dir="${WORK}/${tag}"
        mkdir -p "${out_dir}"
        local sub_objs=()
        for f in "${CORE_SRCS[@]}" ports/cortex_m7/imxrt1011_pal.c ports/cortex_m7/imxrt1011_usb_dcd.c ports/cortex_m7/imxrt1011_cdc_uart.c "${WORK}/cm7_rt_stub.c"; do
            if [[ -n "${skip_regex}" && "$f" =~ ${skip_regex} ]]; then
                continue
            fi
            b="$(basename "$f" .c)"
            # shellcheck disable=SC2086
            "${ARM_BIN}/cc1" -quiet -std=c11 -Os -ffunction-sections -fdata-sections \
                -mcpu=cortex-m7 -mthumb -mfloat-abi=soft \
                -DPROBEX_USE_SCAN_OVERLAY=0 -DPROBEX_CM7_RAMFUNC_ITCM=0 \
                ${defs} -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
                -Wall -Wextra -Werror \
                "${CORE_INCS[@]}" -I "${FW_DIR}/ports/cortex_m7" -I "${WORK}" "${USB_INCS[@]}" -isystem "${ARM_SYSINC}" \
                "$f" -o "${out_dir}/${b}.s"
            "${ARM_BIN}/as" -mcpu=cortex-m7 -mthumb "${out_dir}/${b}.s" -o "${out_dir}/${b}.o"
            sub_objs+=("${out_dir}/${b}.o")
        done
        for c in usbd_core.o usbd_cdc_acm.o; do
            sub_objs+=("${CM7_OUT}/${c}")
        done
        "${ARM_BIN}/ld" -T "${FW_DIR}/ports/cortex_m7/mimxrt1011.ld" --gc-sections -o "${out_dir}/probex_${tag}.elf" "${sub_objs[@]}"
        echo -n "  [${tag}] "
        "${ARM_BIN}/arm-none-eabi-size" "${out_dir}/probex_${tag}.elf" | tail -n 1
    }

    link_subset "riscv_only" \
        "-DPROBEX_ENABLE_ARM=0 -DPROBEX_ENABLE_RISCV=1 -DPROBEX_ENABLE_CJTAG=0 -DPROBEX_ENABLE_WCH=0" \
        "(tunnel_arm|arm_dap|arm_jtag|wch_|tunnel_wch)"
    link_subset "arm_only" \
        "-DPROBEX_ENABLE_ARM=1 -DPROBEX_ENABLE_RISCV=0 -DPROBEX_ENABLE_CJTAG=0 -DPROBEX_ENABLE_WCH=0" \
        "(tunnel_riscv|riscv_|wch_|tunnel_wch)"
    link_subset "minimal_control_jtag" \
        "-DPROBEX_ENABLE_ARM=0 -DPROBEX_ENABLE_RISCV=0 -DPROBEX_ENABLE_CJTAG=0 -DPROBEX_ENABLE_WCH=0 -DPROBER_MAX_WIRE_PAYLOAD=2044 -DPROBER_USB_RX_QUEUE_BUFFER_COUNT=2 -DPROBER_VENDOR_TX_SLOT_COUNT=2" \
        "(tunnel_arm|arm_dap|arm_jtag|tunnel_riscv|riscv_|wch_|tunnel_wch)"
else
    echo "[3-4/5] Skipped ARM ELF check (ARM toolchain or CherryUSB not found)."
fi

echo "[5/5] Scheduler, wire vectors, RISC-V JTAG and RTT, and SPI tests..."
mkdir -p "${WORK}/sched_pal"
printf '%s\n' 'uint32_t probex_pal_cycles32_now(void);' > "${WORK}/sched_pal/probex_pal_port.h"
gcc -std=c11 -Wall -Wextra -Werror -I "${WORK}/sched_pal" \
    -I "${FW_DIR}/src/core" -I "${FW_DIR}/src/pal" \
    src/core/probex_sched.c tests/probex_sched_test.c -o "${WORK}/probex_sched_test"
gcc -std=c11 -Wall -Wextra -Werror "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${FW_DIR}/ports/hpm" \
    src/core/probex_stream.c ports/hpm/probex_paced_engine.c tests/probex_stream_test.c -o "${WORK}/probex_stream_test"
"${WORK}/probex_stream_test"
"${WORK}/probex_sched_test"
gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" tests/reset_transaction_test.c \
    src/target/reset_transaction.c src/target/riscv/riscv_debug_reset.c -o "${WORK}/reset_transaction_test"
"${WORK}/reset_transaction_test"
# Run the board state machine with host registers and no device I/O fences.
sed -e '/^#include "board.h"/d' -e '/^#include "hpm_/d' -e '/^#include "probex_isr_context.h"/d' \
    -e '/__asm__ volatile("fence iorw, iorw"/d' boards/common/gpio_tunnel_evk.c > "${WORK}/gpio_tunnel_evk.inc"
gcc -std=c11 -Wall -Wextra -Werror -DPROBEX_ENABLE_ARM=0 -DPROBEX_ENABLE_RISCV=0 \
    "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${FW_DIR}/boards/common" -I "${WORK}" \
    tests/gpio_lease_test.c -o "${WORK}/gpio_lease_test"
"${WORK}/gpio_lease_test"
for slots in 2 3 4 130; do
    gcc -std=c11 -Wall -Wextra -Werror -DPROBER_USB_RX_QUEUE_BUFFER_COUNT=${slots} \
        "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" \
        src/usb/probex_usb_rx_queue.c tests/probex_usb_rx_queue_test.c -o "${WORK}/probex_usb_rx_queue_test"
    "${WORK}/probex_usb_rx_queue_test"
done
mkdir -p "${WORK}/scan_overlay"
printf '%s\n' '#include <stdbool.h>' 'bool probex_hpm_sampling_irq_active(void);' > "${WORK}/scan_overlay/hpm_board_hw.h"
printf '%s\n' 'SCAN_IMAGE(SCAN_OVERLAY_SWD, 6, scan_arm_swd_6)' \
    'SCAN_IMAGE(SCAN_OVERLAY_SWD, 9, scan_arm_swd_9)' \
    'SCAN_IMAGE(SCAN_OVERLAY_ARM_JTAG, 9, scan_arm_jtag_9)' > "${WORK}/scan_overlay/evk_scan_images.inc"
for mode in PROBEX_USE_SCAN_OVERLAY; do
    overlay_flags=("-D${mode}=1")
    gcc -std=c11 -Wall -Wextra -Werror "${overlay_flags[@]}" -DPROBEX_SCAN_OVERLAY_ENABLED=1 \
        -I "${WORK}/scan_overlay" "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" \
        boards/common/scan_overlay.c tests/scan_overlay_test.c -o "${WORK}/scan_overlay_test"
    "${WORK}/scan_overlay_test"
done
if [[ -d "${CHERRYUSB_DIR}" ]]; then
    gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
        -DPROBEX_ENABLE_ARM=1 -DPROBEX_ENABLE_ARM_NATIVE_DEBUG=1 -DPROBEX_ENABLE_RV32_NATIVE_DEBUG=1 -DPROBEX_USE_SCAN_OVERLAY=0 \
        -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
        "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${WORK}" "${USB_INCS[@]}" \
        src/protocol/tunnel_arm_native.c src/protocol/riscv/tunnel_rv32_native.c \
        tests/native_debug_caps_test.c -o "${WORK}/native_debug_caps_test"
    "${WORK}/native_debug_caps_test"
    gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
        -DPROBEX_ENABLE_ARM=0 -DPROBEX_ENABLE_WCH=0 -DPROBEX_ENABLE_CJTAG=1 -DPROBEX_ENABLE_RISCV=1 \
        -DPROBEX_ENABLE_RV32_NATIVE_DEBUG=1 -DPROBEX_USE_SCAN_OVERLAY=0 \
        -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
        "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${WORK}" "${USB_INCS[@]}" \
        src/target/debug_transport.c src/protocol/riscv/tunnel_rv32_native.c \
        tests/ob_native_caps_test.c -o "${WORK}/ob_native_caps_test"
    "${WORK}/ob_native_caps_test"
    gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
        -DPROBEX_ENABLE_ARM=1 -DPROBEX_ENABLE_ARM_NATIVE_DEBUG=1 -DPROBEX_ENABLE_RV32_NATIVE_DEBUG=1 -DPROBEX_USE_SCAN_OVERLAY=0 \
        -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
        "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${WORK}" "${USB_INCS[@]}" \
        tests/arm_native_budget_test.c -o "${WORK}/arm_native_budget_test"
    "${WORK}/arm_native_budget_test"
    gcc -std=c11 -DPROBEX_ARM_WORKER=1 -Wall -Wextra -Werror -DPROBEX_ENABLE_ARM_STRICT_DUMP=1 -DPROBEX_ENABLE_ARM=1 \
        -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
        "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${WORK}" "${USB_INCS[@]}" \
        src/core/probex_memory.c src/usb/probex_vendor_tx_slots.c tests/probex_vendor_tx_slots_test.c -o "${WORK}/probex_vendor_tx_slots_test"
    "${WORK}/probex_vendor_tx_slots_test"
    gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
        -DPROBEX_ENABLE_ARM=0 -DPROBEX_ENABLE_CJTAG=0 -DPROBEX_ENABLE_WCH=0 -DPROBEX_ENABLE_GPIO_TUNNEL=1 \
        -DPROBEX_JTAG_SBA_WRITE_CONTINUATION=1 -DPROBEX_JTAG_SBA_READ_CONTINUATION=1 \
        -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
        "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${WORK}" "${USB_INCS[@]}" \
        tests/tunnel_dispatch_test.c src/protocol/tunnel_frame.c src/usb/probex_vendor_tx_slots.c \
        src/core/probex_memory.c src/core/probex_stream.c -o "${WORK}/tunnel_dispatch_test"
    "${WORK}/tunnel_dispatch_test"
    gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
        -DPROBEX_ENABLE_ARM=0 -DPROBEX_USE_SCAN_OVERLAY=0 \
        -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
        "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${WORK}" "${USB_INCS[@]}" \
        tests/riscv_rtt_layout_test.c src/protocol/riscv/tunnel_riscv_memory.c src/core/probex_memory.c \
        -o "${WORK}/riscv_rtt_layout_test"
    "${WORK}/riscv_rtt_layout_test"
    for mode in standard frame_dma; do
        write_flags=()
        if [[ "${mode}" != standard ]]; then
            write_flags=(-DPROBEX_JTAG_SBA_READ_CONTINUATION=1 -DPROBEX_JTAG_SBA_WRITE_CONTINUATION=1)
            write_flags+=(-DPROBEX_JTAG_FRAME_DMA=1 -DPROBEX_JTAG_SBA_DIRECT_TX=1)
            gcc -std=c11 -Wall -Wextra -Werror -fsyntax-only -DPROBEX_JTAG_FIXED_WORD_CAPTURE=1 \
                -DPROBEX_ENABLE_ARM=0 -DPROBEX_USE_SCAN_OVERLAY=0 "${write_flags[@]}" \
                -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
                "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${WORK}" "${USB_INCS[@]}" \
                src/target/riscv/riscv_debug.c src/protocol/riscv/tunnel_riscv_monitor.c
        fi
        gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
            -DPROBEX_ENABLE_ARM=0 -DPROBEX_USE_SCAN_OVERLAY=0 "${write_flags[@]}" \
            -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
            "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${WORK}" "${USB_INCS[@]}" \
            tests/riscv_memory_write_test.c src/protocol/riscv/tunnel_riscv_memory.c \
            src/protocol/riscv/tunnel_riscv_monitor.c src/target/riscv/riscv_debug_sba.c src/core/probex_memory.c \
            -o "${WORK}/riscv_memory_write_test"
        "${WORK}/riscv_memory_write_test"
    done
    gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
        -DPROBEX_USB_PORT_CONFIG_HEADER=\"probex_usb_port_config.h\" \
        "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -I "${WORK}" "${USB_INCS[@]}" \
        tests/probex_watchdog_test.c -o "${WORK}/probex_watchdog_test"
    "${WORK}/probex_watchdog_test"
fi
gcc -std=c11 -Wall -Wextra -Werror "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" \
    tests/akalink_vtref_test.c -o "${WORK}/akalink_vtref_test"
"${WORK}/akalink_vtref_test"
gcc -std=c11 -Wall -Wextra -Werror -I "${FW_DIR}/boards" \
    tests/hslink_revision_test.c -o "${WORK}/hslink_revision_test"
"${WORK}/hslink_revision_test"
gcc -std=c11 -Wall -Wextra -Werror "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" \
    tests/akalink_led_test.c -o "${WORK}/akalink_led_test"
"${WORK}/akalink_led_test"
gcc -std=c11 -Wall -Wextra -Werror -I "${FW_DIR}/boards/common/fgpio" \
    tests/fgpio_timing_test.c -o "${WORK}/fgpio_timing_test"
"${WORK}/fgpio_timing_test"
gcc -std=c11 -Wall -Wextra -Werror "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" \
    -I "${FW_DIR}/boards/common" boards/common/swd_wire.c tests/swd_wire_sequence_test.c -o "${WORK}/swd_wire_sequence_test"
"${WORK}/swd_wire_sequence_test"
gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -DPROBEX_ARM_MEM_PIPELINE=1 "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" tests/arm_dfp_batch_test.c src/target/arm_dap.c \
    src/jtag/jtag_tap.c -o "${WORK}/arm_dfp_batch_test"
"${WORK}/arm_dfp_batch_test"
gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -DPROBEX_ARM_MEM_PIPELINE=1 -DPROBEX_ENABLE_ARM_NATIVE_DEBUG=1 "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" \
    tests/arm_dfp_batch_test.c src/target/arm_dap.c src/protocol/tunnel_arm_native.c src/jtag/jtag_tap.c -o "${WORK}/arm_core_apv2_test"
"${WORK}/arm_core_apv2_test"
gcc -DPROBEX_ENABLE_ARM=1 -DPROBEX_ENABLE_ARM_NATIVE_DEBUG=1 -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" tests/arm_native_dwt_test.c -o "${WORK}/arm_native_dwt_test"
"${WORK}/arm_native_dwt_test"
gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -DPROBEX_ARM_MEM_PIPELINE=1 "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" tests/arm_jtag_batch_state_test.c src/target/arm_jtag.c \
    src/jtag/jtag_tap.c -o "${WORK}/arm_jtag_batch_state_test"
"${WORK}/arm_jtag_batch_state_test"
gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" tests/riscv_dtm_chain_test.c \
    src/target/riscv/riscv_dtm.c src/core/probex_memory.c -o "${WORK}/riscv_dtm_chain_test"
"${WORK}/riscv_dtm_chain_test"
gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -DPROBEX_CJTAG_FRAME_SCAN=1 \
    tests/riscv_cjtag_progbuf_test.c -o "${WORK}/riscv_cjtag_progbuf_test"
"${WORK}/riscv_cjtag_progbuf_test"
gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -DPROBEX_DM_CAPTURE_PIPELINE=1 \
    tests/riscv_dm_capture_test.c src/target/riscv/riscv_debug.c -o "${WORK}/riscv_dm_capture_test"
"${WORK}/riscv_dm_capture_test"
gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -DPROBEX_SBA_REGION_INCREMENT=1 \
    tests/riscv_region_increment_test.c src/target/riscv/riscv_debug.c -o "${WORK}/riscv_region_increment_test"
"${WORK}/riscv_region_increment_test"
gcc -std=c11 -Wall -Wextra -Werror "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" \
    tests/riscv_wch_sram_test.c -o "${WORK}/riscv_wch_sram_test"
"${WORK}/riscv_wch_sram_test"
gcc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" -DPROBEX_ENABLE_WCH=1 -DPROBEX_WCH_RVSWD_BURST=1 \
    tests/riscv_rvswd_burst_test.c src/target/riscv/riscv_dtm_batch.c -o "${WORK}/riscv_rvswd_burst_test"
"${WORK}/riscv_rvswd_burst_test"
gcc -std=c11 -Wall -Wextra -Werror tests/pico2_rvswd_pack_test.c -o "${WORK}/pico2_rvswd_pack_test"
"${WORK}/pico2_rvswd_pack_test"
gcc -std=c11 -Wall -Wextra -Werror -DPROBEX_AG32_HOST_TEST=1 \
    -I "${FW_DIR}/boards/ag32_fpga" -I "${FW_DIR}/src" \
    tests/ag32_fpga_stream_test.c boards/ag32_fpga/ag32_dbg_fpga.c -o "${WORK}/ag32_fpga_stream_test"
"${WORK}/ag32_fpga_stream_test"
gcc -std=c11 -Wall -Wextra -Werror "${CORE_INCS[@]}" -I "${FW_DIR}/ports/template" \
    -I "${FW_DIR}/boards/common" tests/spi_instance_test.c src/protocol/tunnel_spi.c -o "${WORK}/spi_instance_test"
"${WORK}/spi_instance_test"
echo "Portability checks PASSED."
