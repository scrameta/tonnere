/* USER CODE BEGIN Header */
/**
  ******************************************************************************
  * @file    app_usbx_host.c
  * @author  MCD Application Team
  * @brief   USBX host applicative file
  ******************************************************************************
  * @attention
  *
  * Copyright (c) 2021 STMicroelectronics.
  * All rights reserved.
  *
  * This software is licensed under terms that can be found in the LICENSE file
  * in the root directory of this software component.
  * If no LICENSE file comes with this software, it is provided AS-IS.
  *
  ******************************************************************************
  */
/* USER CODE END Header */

/* Includes ------------------------------------------------------------------*/
#include "app_usbx_host.h"
#include "app_threads.h"

/* Private includes ----------------------------------------------------------*/
/* USER CODE BEGIN Includes */
#include "ux_host_class_hub.h"
#include "ux_host_class_hid.h"
#include "ux_host_class_hid_keyboard.h"
#include "ux_host_class_hid_mouse.h"
#include "ux_host_hid_joystick.h"
#include "ux_host_xbox360.h"
//#include "ux_dcd_stm32.h"            /* not needed for host, ignore if missing */
#include "ux_hcd_stm32.h"
#include "stm32f4xx_hal.h"
#include "logger.h"
#include <string.h>
#include "board.h"                          /* BOARD_HAS_USB_HS, hhcd_USB_OTG_HS */
extern HCD_HandleTypeDef hhcd_USB_OTG_FS;   /* declared in usbh_conf or main */

/* USER CODE END Includes */

/* Private typedef -----------------------------------------------------------*/
/* USER CODE BEGIN PTD */

/* USER CODE END PTD */

/* Private define ------------------------------------------------------------*/
/* USER CODE BEGIN PD */
#define USBX_HOST_MEMORY_STACK_SIZE   (48 * 1024)

/* USER CODE END PD */

/* Private macro -------------------------------------------------------------*/
/* USER CODE BEGIN PM */

/* USER CODE END PM */

/* Private variables ---------------------------------------------------------*/
/* USER CODE BEGIN PV */
TX_SEMAPHORE              hid_keyboard_semaphore;
UX_HOST_CLASS_HID_KEYBOARD *current_keyboard;
volatile UCHAR             keyboard_attached;

/* USER CODE END PV */

/* Private function prototypes -----------------------------------------------*/
/* USER CODE BEGIN PFP */
static UINT usb_host_change_cb(ULONG event, UX_HOST_CLASS *host_class, VOID *instance);
void  hid_keyboard_thread_entry(ULONG arg);
static void usb_error_cb(UINT system_level, UINT system_context, UINT error_code);
static void usb_diag_thread_entry(ULONG arg);

/* USER CODE END PFP */
/**
  * @brief  Application USBX Host Initialization.
  * @param memory_ptr: memory pointer
  * @retval int
  */
UINT MX_USBX_Host_Init(VOID *memory_ptr)
{
  UINT ret = UX_SUCCESS;
  TX_BYTE_POOL *byte_pool = (TX_BYTE_POOL*)memory_ptr;
  log_printf("USB: host init\r\n");

  /* USER CODE BEGIN MX_USBX_Host_MEM_POOL */
    (void)byte_pool;
  /* USER CODE END MX_USBX_Host_MEM_POOL */

  /* USER CODE BEGIN MX_USBX_Host_Init */
  {

        VOID *stack_pool;

    /* Allocate the USBX memory pool out of the byte pool. */
    if (tx_byte_allocate(byte_pool, &stack_pool,
                         USBX_HOST_MEMORY_STACK_SIZE,
                         TX_NO_WAIT) != TX_SUCCESS) {
        return TX_POOL_ERROR;
    }

    /* Initialise USBX system memory. F407 has no D-cache so cache pool is 0. */
    if (ux_system_initialize(stack_pool, USBX_HOST_MEMORY_STACK_SIZE,
                             UX_NULL, 0) != UX_SUCCESS) {
        return UX_ERROR;
    }

    /* Initialise the USBX host stack with the change callback. */
    /* USBX errors are only recorded here (may run in IRQ context); the
     * usb_diag thread prints them. */
    ux_utility_error_callback_register(usb_error_cb);

    if (ux_host_stack_initialize(usb_host_change_cb) != UX_SUCCESS) {
        return UX_ERROR;
    }

    /* Register HID class. */
    if (ux_host_stack_class_register(_ux_system_host_class_hub_name,
                                     ux_host_class_hub_entry) != UX_SUCCESS) {
        return UX_ERROR;
    }

    /* Register HID class. */
    if (ux_host_stack_class_register(_ux_system_host_class_hid_name,
                                     ux_host_class_hid_entry) != UX_SUCCESS) {
        return UX_ERROR;
    }

    /* Register wired Xbox 360 / XInput class (0xFF / 0x5D / 0x01). */
    if (ux_host_stack_class_register(ux_host_class_xbox360_name,
                                     ux_host_xbox360_entry) != UX_SUCCESS) {
        return UX_ERROR;
    }

    /* Register HID keyboard, mouse, and joystick/gamepad clients. */
    if (ux_host_class_hid_client_register(_ux_system_host_class_hid_client_keyboard_name,
                                          ux_host_class_hid_keyboard_entry) != UX_SUCCESS) {
        return UX_ERROR;
    }
    if (ux_host_class_hid_client_register(_ux_system_host_class_hid_client_mouse_name,
                                          ux_host_class_hid_mouse_entry) != UX_SUCCESS) {
        return UX_ERROR;
    }
    if (ux_host_class_hid_client_register(ux_host_class_hid_client_joystick_name,
                                          ux_host_hid_joystick_entry) != UX_SUCCESS) {
        return UX_ERROR;
    }

    if (tx_semaphore_create(&hid_keyboard_semaphore, "hid_kb_sem", 0) != TX_SUCCESS) {
        return UX_ERROR;
    }

    /* Register the STM32 OTG host controller driver. */
    UINT s = ux_host_stack_hcd_register(_ux_system_host_hcd_stm32_name,
                                   _ux_hcd_stm32_initialize,
				   USB_OTG_FS_PERIPH_BASE,
                                   (ULONG)&hhcd_USB_OTG_FS);
    if (s != UX_SUCCESS) return UX_ERROR;

#if BOARD_HAS_USB_HS
    /* Board 0.61: second host controller, OTG_HS through the USB3300 ULPI
     * PHY. SW2 decides whether it is on the rear port or the internal hub,
     * so both controllers are always hosts and a device works on either. */
    if (board_usb_hs_ok) {
        s = ux_host_stack_hcd_register(_ux_system_host_hcd_stm32_name,
                                       _ux_hcd_stm32_initialize,
                                       USB_OTG_HS_PERIPH_BASE,
                                       (ULONG)&hhcd_USB_OTG_HS);
        if (s != UX_SUCCESS) {
            log_printf("USB: HS HCD register failed (%u), FS only\r\n", (unsigned)s);
            board_usb_hs_ok = 0;
        }
    } else {
        log_printf("USB: HS (ULPI) init failed - no PHY clock? FS only\r\n");
    }
#endif

    {
        static TX_THREAD hid_keyboard_thread;
        VOID *kb_stack;
        if (tx_byte_allocate(byte_pool, &kb_stack, 1024, TX_NO_WAIT) != TX_SUCCESS)
            return UX_ERROR;
        if (tx_thread_create(&hid_keyboard_thread, "hid_kb",
                             hid_keyboard_thread_entry, 0,
                             kb_stack, 1024,
                             PRIO_USBIN, PRIO_USBIN, TX_NO_TIME_SLICE, TX_AUTO_START) != TX_SUCCESS)
            return UX_ERROR;
    }

    {
        /* Bring-up aid: prints USB controller counters and USBX errors to
         * the debug UART whenever they change. */
        static TX_THREAD usb_diag_thread;
        VOID *diag_stack;
        /* Not fatal: USB works without it. */
        if (tx_byte_allocate(byte_pool, &diag_stack, 1024, TX_NO_WAIT) != TX_SUCCESS ||
            tx_thread_create(&usb_diag_thread, "usb_diag",
                             usb_diag_thread_entry, 0,
                             diag_stack, 1024,
                             PRIO_MENU, PRIO_MENU, TX_NO_TIME_SLICE, TX_AUTO_START) != TX_SUCCESS)
            log_printf("USB: diag thread not started (no memory)\r\n");
    }

    /* Bring up the OTG FS hardware via HAL. */
    log_printf("USB: host HCD start\r\n");
    HAL_HCD_Start(&hhcd_USB_OTG_FS);
#if BOARD_HAS_USB_HS
    if (board_usb_hs_ok) {
        log_printf("USB: HS (ULPI) host HCD start\r\n");
        HAL_HCD_Start(&hhcd_USB_OTG_HS);
    }
#endif
  }

  /* USER CODE END MX_USBX_Host_Init */

  log_printf("USB: host init done\r\n");
  return ret;
}

/* USER CODE BEGIN 1 */
static UINT usb_host_change_cb(ULONG event, UX_HOST_CLASS *host_class, VOID *instance)
{
    (void)host_class;

    if ((event == UX_DEVICE_CONNECTION || event == UX_DEVICE_DISCONNECTION) && instance != UX_NULL) {
        UX_DEVICE *dev = (UX_DEVICE *)instance;
        UX_HCD    *hcd = UX_DEVICE_HCD_GET(dev);
        static const char *const spd[] = { "?", "LS", "FS", "HS" };
        ULONG s = dev->ux_device_speed;
        log_printf("USB: %s %s on %s: addr=%lu %s vid=%04X pid=%04X class=%02X "
                   "parent=%lu port=%lu\r\n",
                   event == UX_DEVICE_CONNECTION ? "connect" : "disconnect",
                   (s == UX_LOW_SPEED_DEVICE) ? spd[1] : (s == UX_FULL_SPEED_DEVICE) ? spd[2] :
                   (s == UX_HIGH_SPEED_DEVICE) ? spd[3] : spd[0],
                   (hcd != UX_NULL && hcd->ux_hcd_io == USB_OTG_FS_PERIPH_BASE) ? "FS" : "HS",
                   dev->ux_device_address,
                   (dev->ux_device_descriptor.bDeviceClass == 0x09) ? "(hub)" : "",
                   (unsigned)dev->ux_device_descriptor.idVendor,
                   (unsigned)dev->ux_device_descriptor.idProduct,
                   (unsigned)dev->ux_device_descriptor.bDeviceClass,
                   dev->ux_device_parent ? dev->ux_device_parent->ux_device_address : 0UL,
                   dev->ux_device_port_location);
    }

    if (event == UX_DEVICE_INSERTION) {
        log_printf("USB: device attached (pool free=%lu)\r\n",
                   _ux_system->ux_system_memory_byte_pool[UX_MEMORY_BYTE_POOL_REGULAR]->ux_byte_pool_available);
    } else if (event == UX_DEVICE_REMOVAL) {
        log_printf("USB: device removed (pool free=%lu)\r\n",
                   _ux_system->ux_system_memory_byte_pool[UX_MEMORY_BYTE_POOL_REGULAR]->ux_byte_pool_available);
    }

    if (event == UX_HID_CLIENT_INSERTION && instance != UX_NULL) {
        UX_HOST_CLASS_HID_CLIENT *client = (UX_HOST_CLASS_HID_CLIENT *)instance;
        if (strcmp((const char *)client->ux_host_class_hid_client_name,
                   (const char *)_ux_system_host_class_hid_client_keyboard_name) == 0) {
            current_keyboard = (UX_HOST_CLASS_HID_KEYBOARD *)
                               client->ux_host_class_hid_client_local_instance;
            keyboard_attached = UX_TRUE;
            tx_semaphore_put(&hid_keyboard_semaphore);
        }
    } else if (event == UX_HID_CLIENT_REMOVAL && instance != UX_NULL) {
        UX_HOST_CLASS_HID_CLIENT *client = (UX_HOST_CLASS_HID_CLIENT *)instance;
        if (strcmp((const char *)client->ux_host_class_hid_client_name,
                   (const char *)_ux_system_host_class_hid_client_keyboard_name) == 0) {
            keyboard_attached = UX_FALSE;
            current_keyboard = UX_NULL;
        }
    }

    return UX_SUCCESS;
}

/* ---- USB bring-up diagnostics ------------------------------------------ */
/* USBX error codes recorded by usb_error_cb, printed by usb_diag_thread. */
#define USB_ERR_RING 16u
static struct { UINT level, context, code; } usb_err_ring[USB_ERR_RING];
static volatile ULONG usb_err_head;

static void usb_error_cb(UINT system_level, UINT system_context, UINT error_code)
{
    ULONG i = usb_err_head;
    usb_err_ring[i % USB_ERR_RING].level   = system_level;
    usb_err_ring[i % USB_ERR_RING].context = system_context;
    usb_err_ring[i % USB_ERR_RING].code    = error_code;
    usb_err_head = i + 1u;
}

/* Hub interrupt-endpoint completions, counted in the USBX hub class. */
extern int transfer_complete_count;
extern volatile int tc_last_completion_code;

/* Root-port error recovery. The OTG core disables its root port on a port
 * babble/transaction error while the device stays connected (seen on OTG_HS
 * with the USB2514 hub when devices are moved between hub ports: HPRT went
 * 0x1005 -> 0x1401). Neither HAL nor the ST USBX glue handles that, so every
 * later transfer sat until the control timeout. Report the root device as
 * disconnected, then (from the diag thread, after the glue's debounce) as
 * connected again, so USBX resets the port and re-enumerates the hub and
 * everything behind it. Runs in the OTG IRQ. */
static HCD_HandleTypeDef *volatile usb_recover_hcd[2];
static volatile ULONG usb_recover_count;

void HAL_HCD_PortDisabled_Callback(HCD_HandleTypeDef *hhcd)
{
    uint32_t hprt = *(volatile uint32_t *)((uint32_t)hhcd->Instance + USB_OTG_HOST_PORT_BASE);
    if ((hprt & USB_OTG_HPRT_PCSTS) == 0u)
        return;                              /* real unplug: disconnect handles it */
    usb_recover_hcd[(hhcd->Instance == USB_OTG_FS) ? 0 : 1] = hhcd;
    usb_recover_count++;
    HAL_HCD_Disconnect_Callback(hhcd);
}

static void usb_recover_poll(void)
{
    for (int c = 0; c < 2; c++) {
        HCD_HandleTypeDef *h = usb_recover_hcd[c];
        if (h == NULL)
            continue;
        usb_recover_hcd[c] = NULL;
        uint32_t hprt = *(volatile uint32_t *)((uint32_t)h->Instance + USB_OTG_HOST_PORT_BASE);
        log_printf("USB: %s root port disabled by an error (hprt=%08lX, #%lu); re-enumerating\r\n",
                   c ? "HS" : "FS", hprt, usb_recover_count);
        if (hprt & USB_OTG_HPRT_PCSTS)
            HAL_HCD_Connect_Callback(h);
    }
}

static void usb_diag_thread_entry(ULONG arg)
{
    (void)arg;
    UX_HCD_STM32_DIAG last[2];
    int   last_hub = -1;
    ULONG err_tail = 0;
    memset(last, 0, sizeof last);

    for (ULONG tick = 0;; tick++) {
        tx_thread_sleep(TX_TIMER_TICKS_PER_SECOND / 2u);
        board_hang_beat++;
        usb_recover_poll();

        while (err_tail != usb_err_head) {
            if (usb_err_head - err_tail > USB_ERR_RING)
                err_tail = usb_err_head - USB_ERR_RING;
            log_printf("USB: error level=%u context=%u code=0x%02X\r\n",
                       usb_err_ring[err_tail % USB_ERR_RING].level,
                       usb_err_ring[err_tail % USB_ERR_RING].context,
                       usb_err_ring[err_tail % USB_ERR_RING].code);
            err_tail++;
        }

        /* Polling (periodic submits / NAKs) changes the counters every few
         * ms, so only print for the first 30 s after boot, or on a
         * connect/disconnect/error/stall change after that. */
        for (int c = 0; c < 2; c++) {
            UX_HCD_STM32_DIAG now = ux_hcd_stm32_diag[c];
            int event = now.connect != last[c].connect || now.disconnect != last[c].disconnect ||
                        now.urb_error != last[c].urb_error || now.urb_stall != last[c].urb_stall ||
                        now.rearm != last[c].rearm;
            int busy  = memcmp(&now, &last[c], sizeof now) != 0;
            if (event || (busy && tick < 60u)) {
                ULONG hprt = 0;
#if BOARD_HAS_USB_HS
                if (c == 1 && board_usb_hs_ok)
                    hprt = *(volatile uint32_t *)(USB_OTG_HS_PERIPH_BASE + USB_OTG_HOST_PORT_BASE);
#endif
                if (c == 0)
                    hprt = *(volatile uint32_t *)(USB_OTG_FS_PERIPH_BASE + USB_OTG_HOST_PORT_BASE);
                log_printf("USBdiag %s: hprt=%08lX conn=%lu disc=%lu per=%lu done=%lu "
                           "nrdy=%lu err=%lu stall=%lu rearm=%lu\r\n",
                           c ? "HS" : "FS", hprt, now.connect, now.disconnect,
                           now.periodic_submit, now.urb_done, now.urb_notready,
                           now.urb_error, now.urb_stall, now.rearm);
                last[c] = now;
            }
        }
        if (transfer_complete_count != last_hub) {
            log_printf("USBdiag hub-irq: count=%d last_cc=0x%02X\r\n",
                       transfer_complete_count, (unsigned)tc_last_completion_code);
            last_hub = transfer_complete_count;
        }
    }
}

/* USER CODE END 1 */
