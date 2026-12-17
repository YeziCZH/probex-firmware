// SPDX-License-Identifier: BSD-3-Clause
// Register model for the EVK GPIO foreground state machine and lease timer.
#include <assert.h>
#include "tunnel_gpio.h"

static uint64_t now, compare;
static unsigned outputs;
static struct {
    struct { uint32_t VALUE, SET, CLEAR; } OE[1], IE[1], IF[1], DO[1];
} gpio;
static struct {
    struct { uint32_t PAD_CTL, FUNC_CTL; } PAD[32];
} ioc;

#define HPM_GPIO0 (&gpio)
#define HPM_IOC (&ioc)
#define GPIO_DI_GPIOA 0
#define IOC_PAD_PA00 0
#define IOC_PAD_PAD_CTL_HYS_SET(x) (x)
#define IOC_PAD_PAD_CTL_DS_SET(x) (x)
#define IOC_PAD_PAD_CTL_OD_SET(x) (x)
#define IOC_PAD_PAD_CTL_PE_SET(x) (x)
#define IOC_PAD_PAD_CTL_PS_SET(x) (x)
#define IOC_PAD_FUNC_CTL_LOOP_BACK_MASK 0
#define gpio_read_port(...) 0U
#define gpio_set_pin_input(...) ((void)0)
#define gpio_set_pin_output_with_initial(dev, port, pin, value) ((void)(value), ++outputs)
#define gpiom_set_pin_controller(...) ((void)0)
#define gpio_config_pin_interrupt(...) ((void)0)
#define probex_hpm_mask_irq(...) 0U
#define read_csr(...) 0U
#define CSR_MIE_MTIE_MASK 1U
#define clear_csr(...) ((void)0)
#define set_csr(...) ((void)0)
#define intc_set_irq_priority(...) ((void)0)
#define intc_m_enable_irq(...) ((void)0)
#define clock_add_to_group(...) ((void)0)
#define disable_mchtmr_irq() (compare = 0)
#define enable_mchtmr_irq() ((void)0)
#define mchtmr_set_compare_value(timer, tick) (compare = (tick))
#define SDK_DECLARE_MCHTMR_ISR(name)
#define PROBEX_DECLARE_ISR_M(irq, name)

#include "gpio_tunnel_evk.inc"

uint64_t probex_pal_timer_ticks(void) { return now; }
uint32_t probex_pal_timer_hz(void) { return 1000000U; }
uint8_t probex_spi_count(void) { return 0; }
bool probex_spi_selected(uint8_t id) { (void)id; return false; }
uint32_t probex_spi_clock_hz(uint8_t id) { (void)id; return 0; }
void probex_spi_close(uint8_t id) { (void)id; assert(0); }
void probex_spi_transfer_cancel(void) { assert(0); }
void probex_spi_transfer_reap(void) { assert(0); }
bool probex_spi_transfer_done(probex_status_t *status) { (void)status; assert(0); }
probex_status_t probex_spi_transfer_start(uint8_t id, bool begin, bool end, bool duplex,
                                         const uint8_t *tx, uint16_t len, uint8_t *rx, uint16_t size)
{
    (void)id; (void)begin; (void)end; (void)duplex;
    (void)tx; (void)len; (void)rx; (void)size;
    assert(0);
}

static tunnel_reply_t reply;
static probex_status_t command(uint8_t line, uint8_t opcode, uint8_t *body, uint16_t length)
{
    probex_session_t session = { .hello_complete = true };
    tunnel_frame_t frame = { .instance = line, .opcode = opcode, .body = body, .body_length = length };
    return tunnel_gpio_handle(&session, &frame, &reply);
}

int main(void)
{
    uint8_t lease[12] = { 1, [4] = 2, [8] = 1 };
    uint8_t job[RUN_HEADER + STEP_SIZE] = { 1, [4] = 1, [24] = 1, [RUN_HEADER] = DELAY };
    probex_store_le32(job + 8, 500U);
    probex_store_le32(job + RUN_HEADER + 12, 200U);
    assert(command(0, ACQUIRE, lease, sizeof(lease)) == PROBER_STATUS_OK);
    now = 100;
    assert(command(0, ACQUIRE, lease, sizeof(lease)) == PROBER_STATUS_OK);
    assert(outputs == 1 && compare == 2000);
    assert(command(1, ACQUIRE, lease, sizeof(lease)) == PROBER_STATUS_OK);
    assert(g_probex_gpio_leased == 3U && compare == 2000);
    assert(command(1, RUN, job, sizeof(job)) == PROBER_STATUS_OK);
    tunnel_gpio_poll();
    assert(command(1, RELEASE, lease, 4) == PROBER_STATUS_BUSY);
    assert(command(1, CANCEL, job + 4, 4) == PROBER_STATUS_OK);
    tunnel_gpio_poll();
    assert(instances[1].job.status == PROBER_STATUS_CANCELLED);
    assert(g_probex_gpio_leased == 1U && g_probex_gpio_running == 0U);
    assert(command(1, RELEASE, lease, 4) == PROBER_STATUS_OK);
    assert(command(1, ACQUIRE, lease, sizeof(lease)) == PROBER_STATUS_INVALID_STATE);
    lease[0] = job[0] = job[4] = 2;
    assert(command(1, ACQUIRE, lease, sizeof(lease)) == PROBER_STATUS_OK);
    assert(command(1, RUN, job, sizeof(job)) == PROBER_STATUS_OK);
    now = 600;
    tunnel_gpio_poll();
    assert(instances[1].job.status == PROBER_STATUS_TIMEOUT);
    assert(g_probex_gpio_leased == 1U);
    assert(command(1, ACQUIRE, (uint8_t[12]){3, [4] = 3}, 12) == PROBER_STATUS_OK);
    now = 2000;
    gpio_lease_expiry_isr();
    assert(gpio.OE[0].CLEAR == (1U << lines[0].pin) && compare == 3600);
    tunnel_gpio_poll();
    assert(g_probex_gpio_leased == 2U);
    tunnel_gpio_reset();
    assert(!g_probex_gpio_leased && !compare);
    lease[0] = 1;
    assert(command(0, ACQUIRE, lease, sizeof(lease)) == PROBER_STATUS_OK);
    return 0;
}
