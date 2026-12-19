/**************************************************************************/
/*                                                                        */
/*       Copyright (c) Microsoft Corporation. All rights reserved.        */
/*                                                                        */
/*       This software is licensed under the Microsoft Software License   */
/*       Terms for Microsoft Azure RTOS. Full text of the license can be  */
/*       found in the LICENSE file at https://aka.ms/AzureRTOS_EULA       */
/*       and in the root directory of this software.                      */
/*                                                                        */
/**************************************************************************/


/**************************************************************************/
/**************************************************************************/
/**                                                                       */
/** USBX Component                                                        */
/**                                                                       */
/**   STM32 Controller Driver                                             */
/**                                                                       */
/**************************************************************************/
/**************************************************************************/


/**************************************************************************/
/*                                                                        */
/*  COMPONENT DEFINITION                                   RELEASE        */
/*                                                                        */
/*    ux_hcd_stm32.h                                      PORTABLE C      */
/*                                                           6.0          */
/*  AUTHOR                                                                */
/*                                                                        */
/*    Chaoqiong Xiao, Microsoft Corporation                               */
/*                                                                        */
/*  DESCRIPTION                                                           */
/*                                                                        */
/*    This file contains all the header and extern functions used by the  */
/*    USBX host STM32 Controller.                                         */
/*                                                                        */
/*  RELEASE HISTORY                                                       */
/*                                                                        */
/*    DATE              NAME                      DESCRIPTION             */
/*                                                                        */
/*  05-19-2020     Chaoqiong Xiao           Initial Version 6.0           */
/*                                                                        */
/**************************************************************************/

#ifndef UX_HCD_STM32_H
#define UX_HCD_STM32_H

#include "ux_stm32_config.h"

/* Define STM32 HCD generic definitions.  */


#define UX_HCD_STM32_CONTROLLER                                 6
#ifndef UX_HCD_STM32_MAX_NB_CHANNELS
#define UX_HCD_STM32_MAX_NB_CHANNELS                            12
#endif /* UX_HCD_STM32_MAX_NB_CHANNELS */
#define UX_HCD_STM32_NB_ROOT_PORTS                              1
#define UX_HCD_STM32_NO_CHANNEL_ASSIGNED                        0xff
#define UX_HCD_STM32_CONTROLLER_FLAG_DEVICE_ATTACHED            0x01
#define UX_HCD_STM32_CONTROLLER_FLAG_DEVICE_DETACHED            0x02
#define UX_HCD_STM32_CONTROLLER_FLAG_SOF                        0x04
#define UX_HCD_STM32_CONTROLLER_FLAG_TRANSFER_DONE              0x08
#define UX_HCD_STM32_CONTROLLER_FLAG_TRANSFER_ERROR             0x10
#define UX_HCD_STM32_CONTROLLER_LOW_SPEED_DEVICE                0x20
#define UX_HCD_STM32_CONTROLLER_FULL_SPEED_DEVICE               0x40
#define UX_HCD_STM32_CONTROLLER_HIGH_SPEED_DEVICE               0x80
#define UX_HCD_STM32_MAX_PACKET_COUNT                           256

#define UX_HCD_STM32_ED_STATUS_FREE                             0x00
#define UX_HCD_STM32_ED_STATUS_ALLOCATED                        0x01
#define UX_HCD_STM32_ED_STATUS_ABORTED                          0x02
#define UX_HCD_STM32_ED_STATUS_CONTROL_SETUP                    0x03
#define UX_HCD_STM32_ED_STATUS_CONTROL_DATA_IN                  0x04
#define UX_HCD_STM32_ED_STATUS_CONTROL_DATA_OUT                 0x05
#define UX_HCD_STM32_ED_STATUS_CONTROL_STATUS_IN                0x06
#define UX_HCD_STM32_ED_STATUS_CONTROL_STATUS_OUT               0x07
#define UX_HCD_STM32_ED_STATUS_BULK_IN                          0x08
#define UX_HCD_STM32_ED_STATUS_BULK_OUT                         0x09
#define UX_HCD_STM32_ED_STATUS_PERIODIC_TRANSFER                0x0A


/* Define STM32 static definition.  */

#define UX_HCD_STM32_AVAILABLE_BANDWIDTH                        6000


/* Define STM32 structure.  */

typedef struct UX_HCD_STM32_STRUCT
{

    struct UX_HCD_STRUCT                *ux_hcd_stm32_hcd_owner;
    struct UX_HCD_STM32_ED_STRUCT       *ux_hcd_stm32_ed_list;
    struct UX_HCD_STM32_ED_STRUCT       *ux_hcd_stm32_channels_ed[UX_HCD_STM32_MAX_NB_CHANNELS];
    ULONG                               ux_hcd_stm32_nb_channels;
    UINT                                ux_hcd_stm32_queue_empty;
    UINT                                ux_hcd_stm32_periodic_scheduler_active;
    ULONG                               ux_hcd_stm32_controller_flag;
    HCD_HandleTypeDef                   *hcd_handle;
    struct UX_HCD_STM32_ED_STRUCT       *ux_hcd_stm32_periodic_ed_head;
} UX_HCD_STM32;


/* Define STM32 ED structure.  */

typedef struct UX_HCD_STM32_ED_STRUCT
{

    struct UX_HCD_STM32_ED_STRUCT       *ux_stm32_ed_next_ed;
    struct UX_ENDPOINT_STRUCT           *ux_stm32_ed_endpoint;
    struct UX_TRANSFER_STRUCT           *ux_stm32_ed_transfer_request;
    UCHAR                               ux_stm32_ed_status;
    UCHAR                               ux_stm32_ed_channel;
    UCHAR                               ux_stm32_ed_interval_mask;
    UCHAR                               ux_stm32_ed_interval_position;
    /* Tonnere: frame (or microframe on a high-speed root) of the last
       periodic submit, so a slot missed by the HCD thread is caught up.  */
    USHORT                              ux_stm32_ed_last_frame;
} UX_HCD_STM32_ED;

/* HFNUM.FRNUM wraps after 0x3FFF in both FS and HS host mode.  */
#define UX_HCD_STM32_FRNUM_MASK                   0x3FFFU

/* Tonnere: per-controller event counters for bring-up logging, index 0 = FS,
   1 = HS. Written from the OTG IRQ, read by the app's USB diag thread.  */
typedef struct
{
    volatile ULONG  connect;
    volatile ULONG  disconnect;

    volatile ULONG  periodic_submit;
    volatile ULONG  urb_done;
    volatile ULONG  urb_notready;
    volatile ULONG  urb_error;
    volatile ULONG  urb_stall;
    volatile ULONG  rearm;
} UX_HCD_STM32_DIAG;
extern UX_HCD_STM32_DIAG ux_hcd_stm32_diag[2];
#define UX_HCD_STM32_DIAG_IDX(h)  (((h) -> Instance == USB_OTG_FS) ? 0 : 1)

/* Tonnere: a channel HAL believes is armed (state idle, URB idle, set by
   SubmitRequest) but which the core has disabled with nothing pending.  */
static inline UINT _ux_hcd_stm32_channel_lost(UX_HCD_STM32 *hcd_stm32, UINT ch)
{
HCD_HandleTypeDef *h = hcd_stm32 -> hcd_handle;
USB_OTG_HostChannelTypeDef *hc = (USB_OTG_HostChannelTypeDef *)
        ((uint32_t) h -> Instance + USB_OTG_HOST_CHANNEL_BASE + ch * USB_OTG_HOST_CHANNEL_SIZE);

    return((h -> hc[ch].state == HC_IDLE) && (h -> hc[ch].urb_state == URB_IDLE) &&
           ((hc -> HCCHAR & USB_OTG_HCCHAR_CHENA) == 0U) && (hc -> HCINT == 0U));
}

static inline VOID _ux_hcd_stm32_channel_rearm(UX_HCD_STM32 *hcd_stm32, UINT ch)
{
HCD_HandleTypeDef *h = hcd_stm32 -> hcd_handle;

    ux_hcd_stm32_diag[UX_HCD_STM32_DIAG_IDX(h)].rearm++;
    (void) USB_HC_StartXfer(h -> Instance, &h -> hc[ch], (uint8_t) h -> Init.dma_enable);
}


#define USBH_PID_SETUP                            0U
#define USBH_PID_DATA                             1U


/* Define STM32 function prototypes.  */

UINT                _ux_hcd_stm32_controller_disable(UX_HCD_STM32 *hcd_stm32);
UX_HCD_STM32_ED *   _ux_hcd_stm32_ed_obtain(UX_HCD_STM32 *hcd_stm32);
UINT                _ux_hcd_stm32_endpoint_create(UX_HCD_STM32 *hcd_stm32, UX_ENDPOINT *endpoint);
UINT                _ux_hcd_stm32_endpoint_destroy(UX_HCD_STM32 *hcd_stm32, UX_ENDPOINT *endpoint);
UINT                _ux_hcd_stm32_endpoint_reset(UX_HCD_STM32 *hcd_stm32, UX_ENDPOINT *endpoint);
UINT                _ux_hcd_stm32_entry(UX_HCD *hcd, UINT function, VOID *parameter);
UINT                _ux_hcd_stm32_frame_number_get(UX_HCD_STM32 *hcd_stm32, ULONG *frame_number);
UINT                _ux_hcd_stm32_initialize(UX_HCD *hcd);
VOID                _ux_hcd_stm32_interrupt_handler(VOID);
UINT                _ux_hcd_stm32_least_traffic_list_get(UX_HCD_STM32 *hcd_stm32);
UINT                _ux_hcd_stm32_periodic_schedule(UX_HCD_STM32 *hcd_stm32);
UINT                _ux_hcd_stm32_port_disable(UX_HCD_STM32 *hcd_stm32, ULONG port_index);
UINT                _ux_hcd_stm32_port_enable(UX_HCD_STM32 *hcd_stm32, ULONG port_index);
UINT                _ux_hcd_stm32_port_reset(UX_HCD_STM32 *hcd_stm32, ULONG port_index);
UINT                _ux_hcd_stm32_port_resume(UX_HCD_STM32 *hcd_stm32, UINT port_index);
ULONG               _ux_hcd_stm32_port_status_get(UX_HCD_STM32 *hcd_stm32, ULONG port_index);
UINT                _ux_hcd_stm32_port_suspend(UX_HCD_STM32 *hcd_stm32, ULONG port_index);
UINT                _ux_hcd_stm32_power_down_port(UX_HCD_STM32 *hcd_stm32, ULONG port_index);
UINT                _ux_hcd_stm32_power_on_port(UX_HCD_STM32 *hcd_stm32, ULONG port_index);
UINT                _ux_hcd_stm32_request_bulk_transfer(UX_HCD_STM32 *hcd_stm32, UX_TRANSFER *transfer_request);
UINT                _ux_hcd_stm32_request_control_transfer(UX_HCD_STM32 *hcd_stm32, UX_TRANSFER *transfer_request);
UINT                _ux_hcd_stm32_request_periodic_transfer(UX_HCD_STM32 *hcd_stm32, UX_TRANSFER *transfer_request);
UINT                _ux_hcd_stm32_request_transfer(UX_HCD_STM32 *hcd_stm32, UX_TRANSFER *transfer_request);
UINT                _ux_hcd_stm32_transfer_abort(UX_HCD_STM32 *hcd_stm32, UX_TRANSFER *transfer_request);

#define ux_hcd_stm32_initialize                      _ux_hcd_stm32_initialize
#define ux_hcd_stm32_interrupt_handler               _ux_hcd_stm32_interrupt_handler


/* Tonnere: split-transaction (TT) support for LS/FS devices behind a
   high-speed hub on a high-speed root port (OTG_HS + ULPI PHY + USB2514).
   Must be called after every HAL_HCD_HC_Init for a channel. It finds the
   nearest high-speed hub above the device and hands its address and port to
   HAL, which then issues SSPLIT/CSPLIT. For every other topology it clears
   the hub info, so the full-speed core behaves exactly as before.  */
static inline VOID _ux_hcd_stm32_hc_hub_info_set(UX_HCD_STM32 *hcd_stm32, UINT channel, UX_DEVICE *device)
{
#if UX_MAX_DEVICES > 1
UX_DEVICE   *child = device;
UX_DEVICE   *parent;

    if (device -> ux_device_speed != UX_HIGH_SPEED_DEVICE &&
        HAL_HCD_GetCurrentSpeed(hcd_stm32 -> hcd_handle) == HCD_DEVICE_SPEED_HIGH)
    {
        parent = device -> ux_device_parent;
        while (parent != UX_NULL && parent -> ux_device_speed != UX_HIGH_SPEED_DEVICE)
        {
            child = parent;
            parent = parent -> ux_device_parent;
        }
        if (parent != UX_NULL)
        {
            /* A reused channel may still carry the split state of its
               previous user (e.g. an interrupt endpoint destroyed mid
               complete-split on unplug); SetHubInfo does not reset it, and a
               stale do_csplit turns the next SETUP into a complete-split.  */
            hcd_stm32 -> hcd_handle -> hc[channel].do_csplit = 0U;
            hcd_stm32 -> hcd_handle -> hc[channel].NyetErrCnt = 0U;
            hcd_stm32 -> hcd_handle -> hc[channel].ErrCnt = 0U;
            HAL_HCD_HC_SetHubInfo(hcd_stm32 -> hcd_handle, (uint8_t)channel,
                                  (uint8_t)parent -> ux_device_address,
                                  (uint8_t)child -> ux_device_port_location);
            return;
        }
    }
#else
    UX_PARAMETER_NOT_USED(device);
#endif
    HAL_HCD_HC_ClearHubInfo(hcd_stm32 -> hcd_handle, (uint8_t)channel);
}

#endif

