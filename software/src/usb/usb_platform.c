/* SPDX-License-Identifier: GPL-2.0-or-later */
/**
 * @file usb_platform.c
 * @brief MUSB controller platform glue for the board.
 *
 * Covers the clocks, the PHY, the device role wiring, the interrupt, and the cache and log
 * functions the device stack expects from its platform.
 */

#define LOG_MODULE "usb"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>

#include <console.h>
#include <hal/cache.h>
#include <hal/delay.h>
#include <hal/io.h>
#include <hal/kernel.h>
#include <init.h>
#include <log.h>

#include "arch/arch.h"
#include "board/cardsight_board.h"
#include "drivers/drivers.h"
#include "usb_config.h"

/** @brief Base address of the MUSB controller. */
#define OTG_BASE   0x04100000UL
/** @brief The PHY glue registers next to the controller. */
#define OTG_GLUE   0x04100400UL /* the PHY glue next to the controller */
/** @brief Sunxi MUSB power control register offset. */
#define OTG_POWER  0x40U
/** @brief Soft-connect bit in OTG_POWER (controls the D+ pull-up). */
#define POWER_SOFTCONN (1U << 6)
/** @brief Vendor register holding the FIFO access mode. */
#define OTG_VEND0  0x43U
/** @brief CCU USB0 PHY clock gate (bit 31) and reset (bit 30). */
#define CCU_USB0_CLK (SUNXI_CCU_BASE + 0x0a70U)
/** @brief CCU USB bus gate (bit 8) and OTG reset (bit 24). */
#define CCU_USB_BGR  (SUNXI_CCU_BASE + 0x0a8cU)
/** @brief Minimum detach hold time so upstream hubs observe a real SE0 disconnect. */
#define USB_DETACH_HOLD_MS 50U

/** @brief Glue interrupt and status control register. */
#define GLUE_ISCR     0x00U
/** @brief Glue PHY control register. */
#define GLUE_PHYCTRL  0x10U
/** @brief Glue PHY role select register. */
#define GLUE_PHYSEL   0x20U

/** @brief Enable the D+/D- pull-ups. */
#define ISCR_DPDM_PULLUP_EN  (1U << 16)
/** @brief Enable the ID pin pull-up. */
#define ISCR_ID_PULLUP_EN    (1U << 17)
/** @brief Force the ID comparator to report a B device. */
#define ISCR_FORCE_ID_HIGH   (3U << 14)
/** @brief Force the VBUS comparator to report valid VBUS. */
#define ISCR_FORCE_VBUS_HIGH (3U << 12)
/** @brief The edge-change status bits cleared before the role is forced. */
#define ISCR_CHANGE_FLAGS    ((1U << 6) | (1U << 5) | (1U << 4))
/** @brief PHY analog/BIST bit cleared when bringing the PHY out of reset. */
#define PHYCTRL_BIST_CLR      (1U << 1)
/** @brief PHY suspend; clearing it powers the PHY up. */
#define PHYCTRL_SIDDQ	      (1U << 3)
/** @brief External VBUS valid indicator required by the sunxi USB2 PHY after reset. */
#define PHYCTRL_VBUSVLDEXT    (1U << 5)
/** @brief Select the OTG PHY. */
#define PHYSEL_OTG	      (1U << 0)
/** @brief Put the controller's endpoint FIFOs in PIO mode. */
#define VEND0_PIO	      (1U << 0)

/* the device peripheral is CLIC 45 in the SoC tables, PLIC 29 here */
/** @brief Interrupt line of the OTG controller (PLIC 29 here). */
#define USB_OTG_IRQ 29U

#ifndef CONFIG_USB_MUSB_SUNXI
#error the CherryUSB MUSB port needs its sunxi glue
#endif

/**
 * @brief Controller interrupt entry point provided by the device stack.
 *
 * @param[in] busid Controller index.
 */
void USBD_IRQHandler(uint8_t busid);

/** @brief Count of USB OTG interrupts observed since boot. */
static volatile uint32_t usb_irq_count;

/**
 * @brief Interrupt handler that forwards the controller interrupt to the stack.
 *
 * @param[in] argument Unused.
 */
static void usb_otg_isr(void *argument)
{
	(void)argument;
	usb_irq_count++;
	USBD_IRQHandler(0U);
}

/**
 * @brief Print USB CCU, PHY glue, MUSB status registers and IRQ count for diagnostics.
 */
void usb_platform_dump_status(void)
{
	uint32_t usb0_clk = readl(CCU_USB0_CLK);
	uint32_t usb_bgr = readl(CCU_USB_BGR);

	printf("usb ccu: clk=0x%08lx bgr=0x%08lx irqs=%lu\n", (unsigned long)usb0_clk,
		(unsigned long)usb_bgr, (unsigned long)usb_irq_count);
	if ((usb_bgr & ((1U << 8) | (1U << 24))) == ((1U << 8) | (1U << 24))) {
		printf("usb glue: iscr=0x%08lx phyctrl=0x%08lx physel=0x%08lx\n",
			(unsigned long)readl(OTG_GLUE + GLUE_ISCR),
			(unsigned long)readl(OTG_GLUE + GLUE_PHYCTRL),
			(unsigned long)readl(OTG_GLUE + GLUE_PHYSEL));
		printf("usb musb: power=0x%02x devctl=0x%02x faddr=0x%02x ie=0x%02x txie=0x%04x rxie=0x%04x\n",
			(unsigned int)readb(OTG_BASE + OTG_POWER),
			(unsigned int)readb(OTG_BASE + 0x41U),
			(unsigned int)readb(OTG_BASE + 0x98U),
			(unsigned int)readb(OTG_BASE + 0x50U),
			(unsigned int)(*(const volatile uint16_t *)(OTG_BASE + 0x48U)),
			(unsigned int)(*(const volatile uint16_t *)(OTG_BASE + 0x4aU)));
	}
}

/**
 * @brief Detach D+, suspend the PHY and hold the USB OTG/PHY blocks in reset.
 *
 * When the board boots from FEL, the Boot ROM leaves USB OTG active with D+ pulled up while the
 * E907 parks in WFI. Dropping SOFTCONN, suspending the PHY and asserting both CCU resets forces a
 * real bus disconnect (SE0) so the upstream hub re-enumerates the device cleanly on the next start.
 */
static void usb_otg_force_detach(void)
{
	uint32_t bgr = readl(CCU_USB_BGR);

	cs_irq_disable(USB_OTG_IRQ);
	if ((bgr & ((1U << 8) | (1U << 24))) == ((1U << 8) | (1U << 24))) {
		writeb(readb(OTG_BASE + OTG_POWER) & (uint8_t)~POWER_SOFTCONN, OTG_BASE + OTG_POWER);
		clrbits32(OTG_GLUE + GLUE_ISCR, ISCR_DPDM_PULLUP_EN);
		setbits32(OTG_GLUE + GLUE_PHYCTRL, PHYCTRL_SIDDQ);
	}
	clrbits32(CCU_USB_BGR, 1U << 24);
	clrbits32(CCU_USB0_CLK, 1U << 30);
}

/**
 * @brief Early init call that detaches any stale FEL USB session right after C907 boot.
 *
 * @return Always 0.
 */
static int usb_otg_boot_detach(void)
{
	usb_otg_force_detach();
	return 0;
}
INITCALL(1, 35, usb_otg_boot_detach);

/**
 * @brief Bring up the controller's clocks, PHY and interrupt.
 *
 * @param[in] busid Controller index; only bus 0 exists.
 *
 * Forces a timed detach/reset hold first so an upstream USB hub always observes a disconnect
 * (even after FEL boot or rapid stop/start cycles), then enables the PHY and controller clocks,
 * forces the B-device role with VBUS valid, wakes the PHY, puts the endpoint FIFOs into PIO mode,
 * and finally connects and enables the controller interrupt.
 */
void usb_dc_low_level_init(uint8_t busid)
{
	(void)busid;
	usb_otg_force_detach();
	msleep(USB_DETACH_HOLD_MS);

	/* the PHY block and the controller: gates on, resets released */
	sunxi_ccu_enable(CCU_USB0_CLK, 31U, CCU_USB0_CLK, 30U);
	sunxi_ccu_enable(CCU_USB_BGR, 8U, CCU_USB_BGR, 24U);

	/* device role without the ID and VBUS comparators: a B device with VBUS valid */
	writel((readl(OTG_GLUE + GLUE_ISCR) & ~ISCR_CHANGE_FLAGS) | ISCR_DPDM_PULLUP_EN |
			ISCR_ID_PULLUP_EN | ISCR_FORCE_ID_HIGH | ISCR_FORCE_VBUS_HIGH,
		OTG_GLUE + GLUE_ISCR);
	clrbits32(OTG_GLUE + GLUE_PHYCTRL, PHYCTRL_BIST_CLR | PHYCTRL_SIDDQ);
	setbits32(OTG_GLUE + GLUE_PHYCTRL, PHYCTRL_VBUSVLDEXT);
	setbits32(OTG_GLUE + GLUE_PHYSEL, PHYSEL_OTG);
	msleep(1U);
	/* the controller's endpoint FIFOs are PIO accesses */
	writeb(VEND0_PIO, OTG_BASE + OTG_VEND0);

	(void)cs_irq_connect(USB_OTG_IRQ, usb_otg_isr, NULL);
	cs_irq_enable(USB_OTG_IRQ);
}

/**
 * @brief Shut the controller's interrupt and PHY down.
 *
 * @param[in] busid Controller index; only bus 0 exists.
 *
 * Disables the interrupt line, drops the D+/D- pull-up, and returns the PHY to suspend.
 */
void usb_dc_low_level_deinit(uint8_t busid)
{
	(void)busid;
	cs_irq_disable(USB_OTG_IRQ);
	clrbits32(OTG_GLUE + GLUE_ISCR, ISCR_DPDM_PULLUP_EN);
	setbits32(OTG_GLUE + GLUE_PHYCTRL, PHYCTRL_SIDDQ);
}

/* ---- what the device stack asks of its platform ---- */

/**
 * @brief Clean a range of the data cache.
 *
 * @param[in] address Start address.
 * @param[in] length  Length in bytes.
 */
void usb_dcache_clean(uintptr_t address, size_t length)
{
	dcache_clean_range((const void *)address, length);
}

/**
 * @brief Invalidate a range of the data cache.
 *
 * @param[in] address Start address.
 * @param[in] length  Length in bytes.
 */
void usb_dcache_invalidate(uintptr_t address, size_t length)
{
	dcache_invalidate_range((const void *)address, length);
}

/**
 * @brief Clean and invalidate a range of the data cache.
 *
 * @param[in] address Start address.
 * @param[in] length  Length in bytes.
 */
void usb_dcache_flush(uintptr_t address, size_t length)
{
	dcache_clean_range((const void *)address, length);
	dcache_invalidate_range((const void *)address, length);
}

/**
 * @brief Formatted output for the device stack.
 *
 * @param[in] format printf-style format string.
 * @param[in] ...    Format arguments.
 *
 * Formats into a 160-byte stack buffer and writes the result to the console. A longer message is
 * truncated; output that does not fit is never written past the buffer.
 */
void usb_printf(const char *format, ...)
{
	char message[160];
	va_list arguments;
	int length;

	va_start(arguments, format);
	length = vsnprintf(message, sizeof(message), format, arguments);
	va_end(arguments);
	if (length > 0) {
		console_write(message, (size_t)length < sizeof(message) ? (size_t)length : sizeof(message) - 1U);
	}
}
