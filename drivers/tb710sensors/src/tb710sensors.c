/* SPDX-License-Identifier: MIT
 * tb710sensors.c — Lenovo TB710FU (SM8650) WoA WDM HID Minidriver for Sensors
 *
 * Exposes 4 HID Sensor Top-Level Collections directly via HIDCLASS.SYS
 * (no VHF / no KMDF), bound automatically by inbox SensorsHidClassDriver.dll:
 *   - Report ID 1: 3D Accelerometer (Usage Page 0x20, Usage 0x73) -> Windows.Devices.Sensors.Accelerometer + Auto-Rotate
 *   - Report ID 2: 3D Gyrometer     (Usage Page 0x20, Usage 0x76) -> Windows.Devices.Sensors.Gyrometer
 *   - Report ID 3: Custom Sensor    (Usage Page 0x20, Usage 0xE1) -> Windows.Devices.Sensors.Custom.CustomSensor (Hall)
 *   - Report ID 4: Ambient Light    (Usage Page 0x20, Usage 0x41) -> Windows.Devices.Sensors.LightSensor + Auto-Brightness
 *
 * Also runs the FastRPC sensors_pd reverse tunnel (tb710sensors_frpc.h) over \??\TB710ADSP
 * serving C:\TB710_DRIVERS\tb710sensors\fs\ so ADSP SSC registers BMI3x0 accel/gyro and ALS SUIDs.
 */
#include <ntifs.h>
#include <hidport.h>
#include <ntstrsafe.h>
#include <stdarg.h>
#include <stdint.h>

#include "tb710sensors_frpc.h"

#define SNS_POOL_TAG         'snST'
#define REPORT_ID_ACCEL      1U
#define REPORT_ID_GYRO       2U
#define REPORT_ID_HALL       3U
#define REPORT_ID_ALS        4U

/* HID Array selectors are 1-based in HidP_GetUsages/HidP_SetUsages (0 = none). */
#define SNS_CONN_INTEGRATED        1U /* 0x0830 PC Integrated */
#define SNS_REP_NO_EVENTS          1U /* 0x0840 Report No Events */
#define SNS_REP_ALL_EVENTS         2U /* 0x0841 Report All Events */
#define SNS_REP_THRESHOLD_EVENTS   3U /* 0x0842 Report Threshold Events */
#define SNS_REP_WAKE_ALL_EVENTS    5U /* 0x0844 Wake On All Events */
#define SNS_REP_WAKE_THRESH_EVENTS 6U /* 0x0845 Wake On Threshold Events */
#define SNS_PWR_D0_FULL            2U /* 0x0851 D0 Full Power */
#define SNS_STATE_READY            2U /* 0x0801 Ready */
#define SNS_EVENT_DATA_UPDATED     4U /* 0x0813 Data Updated */
#define SNS_EVENT_POLL_RESPONSE    5U /* 0x0814 Poll Response */

static __inline BOOLEAN IsReportingActive(UCHAR s) {
    return (s == SNS_REP_ALL_EVENTS || s == SNS_REP_THRESHOLD_EVENTS ||
            s == SNS_REP_WAKE_ALL_EVENTS || s == SNS_REP_WAKE_THRESH_EVENTS) ? TRUE : FALSE;
}
#define DEFAULT_POLL_MS      20U
#define IDLE_POLL_MS         50U
#define TLMM_BASE_PA         0x0F100000ULL
#define DEFAULT_HALL_GPIO    66U

#define MAX_PENDING_IRPS     16U
#define MAX_QUEUED_REPORTS   32U
#define MAX_REPORT_BYTES     16U

/* ---- Multi-TLC HID Sensor Report Descriptor (Accel 0x73 + Gyro 0x76 + Custom Hall 0xE1) ---- */
static const UCHAR g_SensorsHidDescriptor[] = {
    /* ===================== TLC #1: 3D Accelerometer (ID 1) ===================== */
    0x05, 0x20,                   /* Usage Page (Sensor) */
    0x09, 0x73,                   /* Usage (Motion: Accelerometer 3D) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, REPORT_ID_ACCEL,        /*   Report ID (1) */

    /* Feature Report (15 B incl. ID) */
    0x05, 0x20,
    0x0A, 0x09, 0x03,             /*   Connection Type */
    0x15, 0x01, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x30, 0x08, 0x0A, 0x31, 0x08, 0x0A, 0x32, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x16, 0x03,             /*   Reporting State */
    0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x40, 0x08, 0x0A, 0x41, 0x08, 0x0A, 0x42, 0x08,
    0x0A, 0x43, 0x08, 0x0A, 0x44, 0x08, 0x0A, 0x45, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x19, 0x03,             /*   Power State */
    0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x50, 0x08, 0x0A, 0x51, 0x08, 0x0A, 0x52, 0x08,
    0x0A, 0x53, 0x08, 0x0A, 0x54, 0x08, 0x0A, 0x55, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x01, 0x02,             /*   Sensor State */
    0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08, 0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x0E, 0x03,             /*   Report Interval (ms, uint32) */
    0x15, 0x00, 0x27, 0xFF, 0xFF, 0xFF, 0x7F, 0x75, 0x20, 0x95, 0x01, 0x55, 0x00,
    0xB1, 0x02,

    0x0A, 0x52, 0x14,             /*   Accel Change Sensitivity Abs (0.001 G) */
    0x15, 0x00, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x01, 0x55, 0x0D,
    0xB1, 0x02,

    0x0A, 0x52, 0x24,             /*   Accel Max (0.001 G) */
    0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x01, 0x55, 0x0D,
    0xB1, 0x02,

    0x0A, 0x52, 0x34,             /*   Accel Min (0.001 G) */
    0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x01, 0x55, 0x0D,
    0xB1, 0x02,

    /* Input Report (9 B incl. ID) */
    0x0A, 0x01, 0x02,             /*   Sensor State */
    0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08, 0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
    0x81, 0x00,
    0xC0,

    0x0A, 0x02, 0x02,             /*   Sensor Event */
    0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x10, 0x08, 0x0A, 0x11, 0x08, 0x0A, 0x12, 0x08,
    0x0A, 0x13, 0x08, 0x0A, 0x14, 0x08, 0x0A, 0x15, 0x08,
    0x81, 0x00,
    0xC0,

    0x0A, 0x53, 0x04,             /*   Accel X */
    0x0A, 0x54, 0x04,             /*   Accel Y */
    0x0A, 0x55, 0x04,             /*   Accel Z */
    0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x03, 0x55, 0x0D,
    0x81, 0x02,
    0xC0,

    /* ===================== TLC #2: 3D Gyrometer (ID 2) ===================== */
    0x05, 0x20,                   /* Usage Page (Sensor) */
    0x09, 0x76,                   /* Usage (Motion: Gyrometer 3D) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, REPORT_ID_GYRO,         /*   Report ID (2) */

    /* Feature Report (15 B incl. ID) */
    0x05, 0x20,
    0x0A, 0x09, 0x03,
    0x15, 0x01, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x30, 0x08, 0x0A, 0x31, 0x08, 0x0A, 0x32, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x16, 0x03,
    0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x40, 0x08, 0x0A, 0x41, 0x08, 0x0A, 0x42, 0x08,
    0x0A, 0x43, 0x08, 0x0A, 0x44, 0x08, 0x0A, 0x45, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x19, 0x03,
    0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x50, 0x08, 0x0A, 0x51, 0x08, 0x0A, 0x52, 0x08,
    0x0A, 0x53, 0x08, 0x0A, 0x54, 0x08, 0x0A, 0x55, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x01, 0x02,
    0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08, 0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x0E, 0x03,
    0x15, 0x00, 0x27, 0xFF, 0xFF, 0xFF, 0x7F, 0x75, 0x20, 0x95, 0x01, 0x55, 0x00,
    0xB1, 0x02,

    0x0A, 0x56, 0x14,             /*   Angular Velocity Change Sensitivity Abs (0.1 deg/s) */
    0x15, 0x00, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x01, 0x55, 0x0F,
    0xB1, 0x02,

    0x0A, 0x56, 0x24,             /*   Angular Velocity Max (0.1 deg/s) */
    0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x01, 0x55, 0x0F,
    0xB1, 0x02,

    0x0A, 0x56, 0x34,             /*   Angular Velocity Min (0.1 deg/s) */
    0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x01, 0x55, 0x0F,
    0xB1, 0x02,

    /* Input Report (9 B incl. ID) */
    0x0A, 0x01, 0x02,
    0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08, 0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
    0x81, 0x00,
    0xC0,

    0x0A, 0x02, 0x02,
    0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x10, 0x08, 0x0A, 0x11, 0x08, 0x0A, 0x12, 0x08,
    0x0A, 0x13, 0x08, 0x0A, 0x14, 0x08, 0x0A, 0x15, 0x08,
    0x81, 0x00,
    0xC0,

    0x0A, 0x57, 0x04,             /*   Angular Velocity About X */
    0x0A, 0x58, 0x04,             /*   Angular Velocity About Y */
    0x0A, 0x59, 0x04,             /*   Angular Velocity About Z */
    0x16, 0x01, 0x80, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x03, 0x55, 0x0F,
    0x81, 0x02,
    0xC0,

    /* ===================== TLC #3: Custom Sensor — Hall Lid (ID 3) ===================== */
    0x05, 0x20,                   /* Usage Page (Sensor) */
    0x09, 0xE1,                   /* Usage (Other: Custom) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, REPORT_ID_HALL,         /*   Report ID (3) */

    /* Feature Report (11 B incl. ID) */
    0x05, 0x20,
    0x0A, 0x09, 0x03,
    0x15, 0x01, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x30, 0x08, 0x0A, 0x31, 0x08, 0x0A, 0x32, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x16, 0x03,
    0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x40, 0x08, 0x0A, 0x41, 0x08, 0x0A, 0x42, 0x08,
    0x0A, 0x43, 0x08, 0x0A, 0x44, 0x08, 0x0A, 0x45, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x19, 0x03,
    0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x50, 0x08, 0x0A, 0x51, 0x08, 0x0A, 0x52, 0x08,
    0x0A, 0x53, 0x08, 0x0A, 0x54, 0x08, 0x0A, 0x55, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x01, 0x02,
    0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08, 0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x0E, 0x03,
    0x15, 0x00, 0x27, 0xFF, 0xFF, 0xFF, 0x7F, 0x75, 0x20, 0x95, 0x01, 0x55, 0x00,
    0xB1, 0x02,

    /* Custom Usage (0x0541): which custom data field this sensor reports.
     * Without it SensorsHidClassDriver publishes an empty CustomSensor Properties map. */
    0x0A, 0x41, 0x05,
    0x15, 0x00, 0x26, 0xFF, 0xFF, 0x75, 0x10, 0x95, 0x01, 0x55, 0x00,
    0xB1, 0x02,

    0x0A, 0x43, 0x15,             /*   Custom Value Change Sensitivity Abs */
    0x15, 0x00, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x01, 0x55, 0x00,
    0xB1, 0x02,

    /* Input Report (5 B incl. ID) */
    0x0A, 0x01, 0x02,
    0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08, 0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
    0x81, 0x00,
    0xC0,

    0x0A, 0x02, 0x02,
    0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x10, 0x08, 0x0A, 0x11, 0x08, 0x0A, 0x12, 0x08,
    0x0A, 0x13, 0x08, 0x0A, 0x14, 0x08, 0x0A, 0x15, 0x08,
    0x81, 0x00,
    0xC0,

    0x0A, 0x44, 0x05,             /*   Custom Value 1: HallClosed (0=Open, 1=Closed) */
    0x0A, 0x45, 0x05,             /*   Custom Value 2: Raw GPIO level (0 or 1) */
    0x15, 0x00, 0x25, 0x01, 0x75, 0x08, 0x95, 0x02, 0x55, 0x00,
    0x81, 0x02,
    0xC0,

    /* ===================== TLC #4: Ambient Light Sensor (ID 4) ===================== */
    0x05, 0x20,                   /* Usage Page (Sensor) */
    0x09, 0x41,                   /* Usage (Light: Ambient Light) */
    0xA1, 0x01,                   /* Collection (Application) */
    0x85, REPORT_ID_ALS,          /*   Report ID (4) */

    /* Feature Report (22 B incl. ID) */
    0x05, 0x20,
    0x0A, 0x09, 0x03,             /*   Connection Type */
    0x15, 0x01, 0x25, 0x03, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x30, 0x08, 0x0A, 0x31, 0x08, 0x0A, 0x32, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x16, 0x03,             /*   Reporting State */
    0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x40, 0x08, 0x0A, 0x41, 0x08, 0x0A, 0x42, 0x08,
    0x0A, 0x43, 0x08, 0x0A, 0x44, 0x08, 0x0A, 0x45, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x19, 0x03,             /*   Power State */
    0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x50, 0x08, 0x0A, 0x51, 0x08, 0x0A, 0x52, 0x08,
    0x0A, 0x53, 0x08, 0x0A, 0x54, 0x08, 0x0A, 0x55, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x01, 0x02,             /*   Sensor State */
    0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08, 0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
    0xB1, 0x00,
    0xC0,

    0x0A, 0x0E, 0x03,             /*   Report Interval (ms, uint32) */
    0x15, 0x00, 0x27, 0xFF, 0xFF, 0xFF, 0x7F, 0x75, 0x20, 0x95, 0x01, 0x55, 0x00,
    0xB1, 0x02,

    0x0A, 0xD1, 0xE4,             /*   Illuminance Change Sensitivity Rel Pct (0.01 %, 0..10000) */
    0x15, 0x00, 0x26, 0x10, 0x27, 0x75, 0x10, 0x95, 0x01, 0x55, 0x0E,
    0xB1, 0x02,

    0x0A, 0xD1, 0x14,             /*   Illuminance Change Sensitivity Abs (1 Lux) */
    0x15, 0x00, 0x26, 0xFF, 0x7F, 0x75, 0x10, 0x95, 0x01, 0x55, 0x00,
    0xB1, 0x02,

    0x0A, 0xD1, 0x24,             /*   Illuminance Max (Lux) */
    0x15, 0x00, 0x27, 0xA0, 0x86, 0x01, 0x00, 0x75, 0x20, 0x95, 0x01, 0x55, 0x00,
    0xB1, 0x02,

    0x0A, 0xD1, 0x34,             /*   Illuminance Min (Lux) */
    0x15, 0x00, 0x27, 0xA0, 0x86, 0x01, 0x00, 0x75, 0x20, 0x95, 0x01, 0x55, 0x00,
    0xB1, 0x02,

    0x0A, 0xE2, 0x04,             /*   Auto Brightness Preferred (Boolean) */
    0x15, 0x00, 0x25, 0x01, 0x75, 0x08, 0x95, 0x01, 0x55, 0x00,
    0xB1, 0x02,

    /* Input Report (7 B incl. ID) */
    0x0A, 0x01, 0x02,             /*   Sensor State */
    0x15, 0x01, 0x25, 0x07, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x00, 0x08, 0x0A, 0x01, 0x08, 0x0A, 0x02, 0x08,
    0x0A, 0x03, 0x08, 0x0A, 0x04, 0x08, 0x0A, 0x05, 0x08, 0x0A, 0x06, 0x08,
    0x81, 0x00,
    0xC0,

    0x0A, 0x02, 0x02,             /*   Sensor Event */
    0x15, 0x01, 0x25, 0x06, 0x75, 0x08, 0x95, 0x01,
    0xA1, 0x02,
    0x0A, 0x10, 0x08, 0x0A, 0x11, 0x08, 0x0A, 0x12, 0x08,
    0x0A, 0x13, 0x08, 0x0A, 0x14, 0x08, 0x0A, 0x15, 0x08,
    0x81, 0x00,
    0xC0,

    0x0A, 0xD1, 0x04,             /*   Data Field: Light Illuminance (Lux) */
    0x15, 0x00, 0x27, 0xA0, 0x86, 0x01, 0x00, 0x75, 0x20, 0x95, 0x01, 0x55, 0x00,
    0x81, 0x02,
    0xC0
};

#pragma pack(push, 1)
typedef struct _ACCEL_FEATURE_REPORT {
    UCHAR  ReportId;
    UCHAR  ConnType;
    UCHAR  ReportingState;
    UCHAR  PowerState;
    UCHAR  SensorState;
    ULONG  ReportIntervalMs;
    USHORT Sensitivity;
    SHORT  MaxVal;
    SHORT  MinVal;
} ACCEL_FEATURE_REPORT;

typedef struct _GYRO_FEATURE_REPORT {
    UCHAR  ReportId;
    UCHAR  ConnType;
    UCHAR  ReportingState;
    UCHAR  PowerState;
    UCHAR  SensorState;
    ULONG  ReportIntervalMs;
    USHORT Sensitivity;
    SHORT  MaxVal;
    SHORT  MinVal;
} GYRO_FEATURE_REPORT;

typedef struct _HALL_FEATURE_REPORT {
    UCHAR  ReportId;
    UCHAR  ConnType;
    UCHAR  ReportingState;
    UCHAR  PowerState;
    UCHAR  SensorState;
    ULONG  ReportIntervalMs;
    USHORT CustomUsage;   /* 0x0541: usage of the custom data field being reported */
    USHORT Sensitivity;
} HALL_FEATURE_REPORT;

typedef struct _AXIS3_INPUT_REPORT {
    UCHAR  ReportId;
    UCHAR  SensorState;
    UCHAR  SensorEvent;
    SHORT  X;
    SHORT  Y;
    SHORT  Z;
} AXIS3_INPUT_REPORT;

typedef struct _HALL_INPUT_REPORT {
    UCHAR  ReportId;
    UCHAR  SensorState;
    UCHAR  SensorEvent;
    UCHAR  HallClosed;
    UCHAR  RawLevel;
} HALL_INPUT_REPORT;

typedef struct _ALS_FEATURE_REPORT {
    UCHAR  ReportId;
    UCHAR  ConnType;
    UCHAR  ReportingState;
    UCHAR  PowerState;
    UCHAR  SensorState;
    ULONG  ReportIntervalMs;
    USHORT SensitivityPct;
    USHORT SensitivityAbs;
    ULONG  MaxVal;
    ULONG  MinVal;
    UCHAR  AutoBrightnessPreferred;
} ALS_FEATURE_REPORT;

typedef struct _ALS_INPUT_REPORT {
    UCHAR  ReportId;
    UCHAR  SensorState;
    UCHAR  SensorEvent;
    ULONG  IlluminanceLux;
} ALS_INPUT_REPORT;
#pragma pack(pop)

_Static_assert(sizeof(ACCEL_FEATURE_REPORT) == 15, "ACCEL_FEATURE_REPORT size");
_Static_assert(sizeof(GYRO_FEATURE_REPORT)  == 15, "GYRO_FEATURE_REPORT size");
_Static_assert(sizeof(HALL_FEATURE_REPORT)  == 13, "HALL_FEATURE_REPORT size");
_Static_assert(sizeof(ALS_FEATURE_REPORT)   == 22, "ALS_FEATURE_REPORT size");
_Static_assert(sizeof(AXIS3_INPUT_REPORT)   == 9,  "AXIS3_INPUT_REPORT size");
_Static_assert(sizeof(HALL_INPUT_REPORT)    == 5,  "HALL_INPUT_REPORT size");
_Static_assert(sizeof(ALS_INPUT_REPORT)     == 7,  "ALS_INPUT_REPORT size");

typedef struct _QUEUED_REPORT {
    UCHAR Len;
    UCHAR Data[MAX_REPORT_BYTES];
} QUEUED_REPORT;

typedef struct _SNS_EXT {
    PDEVICE_OBJECT  Fdo;
    PDEVICE_OBJECT  NextDo;

    KSPIN_LOCK      QueueLock;
    PIRP            PendingIrps[MAX_PENDING_IRPS];
    ULONG           PendingCount;
    QUEUED_REPORT   QueuedReports[MAX_QUEUED_REPORTS];
    ULONG           QueueHead;
    ULONG           QueueCount;

    /* Registry-configurable parameters */
    ULONG           HallGpio;
    ULONG           AxisMap;
    ULONG           SignMap;
    ULONG           EnableFastRpc;

    /* Accel state */
    UCHAR           AccelRepState;
    UCHAR           AccelPwrState;
    ULONG           AccelIntervalMs;
    USHORT          AccelSens;
    SHORT           Ax, Ay, Az;
    ULONG           AccelSeq;
    BOOLEAN         AccelValid;

    /* Gyro state */
    UCHAR           GyroRepState;
    UCHAR           GyroPwrState;
    ULONG           GyroIntervalMs;
    USHORT          GyroSens;
    SHORT           Gx, Gy, Gz;
    ULONG           GyroSeq;
    BOOLEAN         GyroValid;

    /* Hall state */
    volatile UCHAR *HallMmio;
    UCHAR           HallRepState;
    UCHAR           HallPwrState;
    ULONG           HallIntervalMs;
    USHORT          HallSens;
    UCHAR           HallRawLevel;
    UCHAR           HallPendingRaw;
    UCHAR           HallDebounceCnt;
    BOOLEAN         HallClosed;
    BOOLEAN         HallInitialSent;

    /* ALS state */
    UCHAR           AlsRepState;
    UCHAR           AlsPwrState;
    ULONG           AlsIntervalMs;
    USHORT          AlsSensPct;
    USHORT          AlsSensAbs;
    ULONG           AlsLux;
    ULONG           AlsSeq;
    BOOLEAN         AlsValid;

    /* Power state & worker threads */
    PVOID           PowerCbReg;
    KEVENT          WakeEvent;
    KEVENT          FrpcWakeEvent;
    volatile LONG   DisplayOff;
    volatile LONG   Stopping;
    PKTHREAD        PollThreadObj;
    PKTHREAD        FrpcThreadObj;
    FRPC_CTX        Frpc;
    ULONG           PollTicks;
} SNS_EXT, *PSNS_EXT;

static const GUID kSnsGuidConsoleDisplayState = {
    0x6FE69556u, 0x704Au, 0x47A0u, { 0x8Fu, 0x24u, 0xC2u, 0x8Du, 0x93u, 0x6Fu, 0xDAu, 0x47u }
};

static NTSTATUS SensorsPowerSettingCb(LPCGUID SettingGuid, PVOID Value, ULONG ValueLength, PVOID Context) {
    UNREFERENCED_PARAMETER(SettingGuid);
    PSNS_EXT c = (PSNS_EXT)Context;
    if (c && Value && ValueLength >= sizeof(ULONG)) {
        LONG off = (*(const ULONG *)Value == 0U) ? 1 : 0;
        if (InterlockedExchange(&c->DisplayOff, off) != off) {
            KeSetEvent(&c->WakeEvent, IO_NO_INCREMENT, FALSE);
            KeSetEvent(&c->FrpcWakeEvent, IO_NO_INCREMENT, FALSE);
        }
    }
    return STATUS_SUCCESS;
}

static __inline PSNS_EXT GetMiniExt(PDEVICE_OBJECT Fdo) {
    return (PSNS_EXT)((PHID_DEVICE_EXTENSION)Fdo->DeviceExtension)->MiniDeviceExtension;
}

static __inline PDEVICE_OBJECT GetNextDo(PDEVICE_OBJECT Fdo) {
    return ((PHID_DEVICE_EXTENSION)Fdo->DeviceExtension)->NextDeviceObject;
}

/* ---- Minimal File Logger (\??\C:\Windows\tb710sensors.log) ----
 * Must use KMUTEX (PASSIVE_LEVEL), NEVER FAST_MUTEX (APC_LEVEL deadlocks ZwCreateFile/ZwClose). */
static KMUTEX  g_LogMutex;
static BOOLEAN g_LogReady = FALSE;

VOID TbSnsLogFmt(const char *fmt, ...) {
    if (!g_LogReady || KeGetCurrentIrql() != PASSIVE_LEVEL || KeAreAllApcsDisabled()) return;
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    NTSTATUS st = RtlStringCbVPrintfA(line, sizeof(line), fmt, ap);
    va_end(ap);
    if (!NT_SUCCESS(st)) return;

    SIZE_T len = 0;
    while (len < sizeof(line) && line[len] != '\0') len++;
    if (len == 0) return;

    KeWaitForSingleObject(&g_LogMutex, Executive, KernelMode, FALSE, NULL);
    UNICODE_STRING u;
    OBJECT_ATTRIBUTES oa;
    IO_STATUS_BLOCK iosb;
    HANDLE h = NULL;
    RtlInitUnicodeString(&u, L"\\??\\C:\\Windows\\tb710sensors.log");
    InitializeObjectAttributes(&oa, &u, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    st = ZwCreateFile(&h, FILE_APPEND_DATA | SYNCHRONIZE, &oa, &iosb, NULL,
                      FILE_ATTRIBUTE_NORMAL, FILE_SHARE_READ | FILE_SHARE_WRITE,
                      FILE_OPEN_IF, FILE_SYNCHRONOUS_IO_NONALERT, NULL, 0);
    if (NT_SUCCESS(st) && h) {
        LARGE_INTEGER eof;
        eof.LowPart = FILE_WRITE_TO_END_OF_FILE;
        eof.HighPart = -1;
        ZwWriteFile(h, NULL, NULL, NULL, &iosb, line, (ULONG)len, &eof, NULL);
        ZwClose(h);
    }
    KeReleaseMutex(&g_LogMutex, FALSE);
}

static ULONG ReadRegDword(PCWSTR valName, ULONG defVal) {
    UNICODE_STRING keyPath, vName;
    OBJECT_ATTRIBUTES oa;
    HANDLE hKey = NULL;
    ULONG out = defVal;
    RtlInitUnicodeString(&keyPath, L"\\Registry\\Machine\\SYSTEM\\CurrentControlSet\\Services\\tb710sensors\\Parameters");
    InitializeObjectAttributes(&oa, &keyPath, OBJ_CASE_INSENSITIVE | OBJ_KERNEL_HANDLE, NULL, NULL);
    if (NT_SUCCESS(ZwOpenKey(&hKey, KEY_READ, &oa))) {
        UCHAR buf[sizeof(KEY_VALUE_PARTIAL_INFORMATION) + sizeof(ULONG)];
        ULONG rlen = 0;
        RtlInitUnicodeString(&vName, valName);
        if (NT_SUCCESS(ZwQueryValueKey(hKey, &vName, KeyValuePartialInformation, buf, sizeof(buf), &rlen))) {
            PKEY_VALUE_PARTIAL_INFORMATION pi = (PKEY_VALUE_PARTIAL_INFORMATION)buf;
            if (pi->Type == REG_DWORD && pi->DataLength == sizeof(ULONG)) {
                out = *(const ULONG *)pi->Data;
            }
        }
        ZwClose(hKey);
    }
    return out;
}

static SHORT ClampI16(int32_t v) {
    if (v > 32767) return 32767;
    if (v < -32767) return -32767;
    return (SHORT)v;
}

static VOID MapAxes(const SNS_EXT *c, int32_t raw0, int32_t raw1, int32_t raw2,
                    int32_t *ox, int32_t *oy, int32_t *oz) {
    int32_t r[3] = { raw0, raw1, raw2 };
    uint32_t ix = (c->AxisMap >> 0) & 3U;
    uint32_t iy = (c->AxisMap >> 8) & 3U;
    uint32_t iz = (c->AxisMap >> 16) & 3U;
    if (ix > 2U) ix = 0U;
    if (iy > 2U) iy = 1U;
    if (iz > 2U) iz = 2U;
    *ox = (c->SignMap & 1U) ? -r[ix] : r[ix];
    *oy = (c->SignMap & 2U) ? -r[iy] : r[iy];
    *oz = (c->SignMap & 4U) ? -r[iz] : r[iz];
}

/* ---- Pending IOCTL_HID_READ_REPORT Queue ---- */
static VOID SensorsCancelReadIrp(PDEVICE_OBJECT DevObj, PIRP Irp) {
    PSNS_EXT ext = GetMiniExt(DevObj);
    KIRQL qIrql = KeAcquireSpinLockRaiseToDpc(&ext->QueueLock);
    for (ULONG i = 0; i < ext->PendingCount; i++) {
        if (ext->PendingIrps[i] == Irp) {
            for (ULONG j = i + 1; j < ext->PendingCount; j++) {
                ext->PendingIrps[j - 1] = ext->PendingIrps[j];
            }
            ext->PendingCount--;
            break;
        }
    }
    KeReleaseSpinLock(&ext->QueueLock, qIrql);
    IoReleaseCancelSpinLock(Irp->CancelIrql);
    Irp->IoStatus.Status = STATUS_CANCELLED;
    Irp->IoStatus.Information = 0;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
}

static VOID SensorsFlushPendingIrps(PSNS_EXT ext) {
    PIRP toCancel[MAX_PENDING_IRPS];
    ULONG n = 0;
    KIRQL cancelIrql, qIrql;
    IoAcquireCancelSpinLock(&cancelIrql);
    qIrql = KeAcquireSpinLockRaiseToDpc(&ext->QueueLock);
    while (ext->PendingCount > 0 && n < MAX_PENDING_IRPS) {
        PIRP irp = ext->PendingIrps[--ext->PendingCount];
        if (IoSetCancelRoutine(irp, NULL) != NULL) {
            toCancel[n++] = irp;
        }
    }
    ext->QueueHead = 0;
    ext->QueueCount = 0;
    KeReleaseSpinLock(&ext->QueueLock, qIrql);
    IoReleaseCancelSpinLock(cancelIrql);
    for (ULONG i = 0; i < n; i++) {
        toCancel[i]->IoStatus.Status = STATUS_DEVICE_NOT_CONNECTED;
        toCancel[i]->IoStatus.Information = 0;
        IoCompleteRequest(toCancel[i], IO_NO_INCREMENT);
    }
}

static VOID SensorsSubmitReport(PSNS_EXT ext, const UCHAR *data, UCHAR len) {
    if (!data || len == 0 || len > MAX_REPORT_BYTES) return;
    PIRP irp = NULL;
    KIRQL cancelIrql, qIrql;
    IoAcquireCancelSpinLock(&cancelIrql);
    qIrql = KeAcquireSpinLockRaiseToDpc(&ext->QueueLock);
    while (ext->PendingCount > 0) {
        PIRP cand = ext->PendingIrps[0];
        for (ULONG i = 1; i < ext->PendingCount; i++) {
            ext->PendingIrps[i - 1] = ext->PendingIrps[i];
        }
        ext->PendingCount--;
        if (IoSetCancelRoutine(cand, NULL) != NULL) {
            irp = cand;
            break;
        }
    }
    if (!irp) {
        ULONG slot = (ext->QueueHead + ext->QueueCount) % MAX_QUEUED_REPORTS;
        if (ext->QueueCount == MAX_QUEUED_REPORTS) {
            ext->QueueHead = (ext->QueueHead + 1U) % MAX_QUEUED_REPORTS;
        } else {
            ext->QueueCount++;
        }
        ext->QueuedReports[slot].Len = len;
        RtlCopyMemory(ext->QueuedReports[slot].Data, data, len);
    }
    KeReleaseSpinLock(&ext->QueueLock, qIrql);
    IoReleaseCancelSpinLock(cancelIrql);

    if (irp) {
        PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(irp);
        ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
        if (irp->UserBuffer && outLen >= len) {
            RtlCopyMemory(irp->UserBuffer, data, len);
            irp->IoStatus.Status = STATUS_SUCCESS;
            irp->IoStatus.Information = len;
        } else {
            irp->IoStatus.Status = STATUS_BUFFER_TOO_SMALL;
            irp->IoStatus.Information = 0;
        }
        IoCompleteRequest(irp, IO_NO_INCREMENT);
    }
}

/* ---- Hall GPIO66 polling ---- */
static UCHAR ReadHallRaw(const SNS_EXT *c) {
    if (!c->HallMmio) return 1U;
    return (UCHAR)(READ_REGISTER_ULONG((volatile ULONG *)(c->HallMmio + 0x04U)) & 1U);
}

static VOID EmitHallReport(PSNS_EXT c, UCHAR ev) {
    if (!IsReportingActive(c->HallRepState)) return;
    HALL_INPUT_REPORT rep;
    rep.ReportId    = REPORT_ID_HALL;
    rep.SensorState = SNS_STATE_READY;
    rep.SensorEvent = ev;
    rep.HallClosed  = c->HallClosed ? 1U : 0U;
    rep.RawLevel    = c->HallRawLevel;
    SensorsSubmitReport(c, (const UCHAR *)&rep, sizeof(rep));
}

static VOID PollHall(PSNS_EXT c) {
    UCHAR lvl = ReadHallRaw(c);
    if (!c->HallInitialSent && IsReportingActive(c->HallRepState)) {
        c->HallInitialSent = TRUE;
        EmitHallReport(c, SNS_EVENT_DATA_UPDATED);
    }
    if (lvl != c->HallRawLevel) {
        if (lvl == c->HallPendingRaw) {
            c->HallDebounceCnt++;
        } else {
            c->HallPendingRaw = lvl;
            c->HallDebounceCnt = 1U;
        }
        if (c->HallDebounceCnt >= 2U) {
            c->HallRawLevel = lvl;
            c->HallDebounceCnt = 0U;
            BOOLEAN closed = (lvl == 0U) ? TRUE : FALSE;
            if (closed != c->HallClosed) {
                c->HallClosed = closed;
                TbSnsLogFmt("[HALL] gpio%u raw=%u -> lid=%s\r\n",
                            c->HallGpio, lvl, closed ? "CLOSED" : "OPEN");
                EmitHallReport(c, SNS_EVENT_DATA_UPDATED);
            }
        }
    } else {
        c->HallDebounceCnt = 0U;
    }
}

/* ---- IMU Snapshot Poll from \Device\TB710ADSP ---- */
static VOID PollAdspImu(PSNS_EXT c) {
    if (!IsReportingActive(c->AccelRepState) && !IsReportingActive(c->GyroRepState) &&
        !IsReportingActive(c->AlsRepState) && c->AccelValid && c->GyroValid && c->AlsValid) {
        return;
    }
    UNICODE_STRING adspName;
    PFILE_OBJECT fileObj = NULL;
    PDEVICE_OBJECT devObj = NULL;
    RtlInitUnicodeString(&adspName, L"\\Device\\TB710ADSP");
    NTSTATUS st = IoGetDeviceObjectPointer(&adspName, FILE_READ_DATA, &fileObj, &devObj);
    if (!NT_SUCCESS(st) || !devObj) return;

    TB710_IMU_SNAPSHOT *snap = (TB710_IMU_SNAPSHOT *)ExAllocatePool2(POOL_FLAG_NON_PAGED, sizeof(*snap), SNS_POOL_TAG);
    if (!snap) { ObDereferenceObject(fileObj); return; }

    KEVENT ev;
    IO_STATUS_BLOCK iosb;
    KeInitializeEvent(&ev, NotificationEvent, FALSE);
    RtlZeroMemory(&iosb, sizeof(iosb));
    PIRP irp = IoBuildDeviceIoControlRequest(TB710_IOCTL_IMU_SNAPSHOT, devObj, NULL, 0,
                                             snap, sizeof(*snap), FALSE, &ev, &iosb);
    if (irp) {
        st = IoCallDriver(devObj, irp);
        if (st == STATUS_PENDING) {
            KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
            st = iosb.Status;
        }
    } else {
        st = STATUS_INSUFFICIENT_RESOURCES;
    }
    ObDereferenceObject(fileObj);

    if (NT_SUCCESS(st) && snap->Magic == TB710_IMU_MAGIC && snap->Version == TB710_IMU_VERSION) {
        if (snap->AccelValid && snap->AccelSeq != c->AccelSeq) {
            int32_t mx, my, mz;
            MapAxes(c, snap->AxMilliG, snap->AyMilliG, snap->AzMilliG, &mx, &my, &mz);
            BOOLEAN first = !c->AccelValid;
            c->AccelSeq = snap->AccelSeq;
            c->Ax = ClampI16(mx);
            c->Ay = ClampI16(my);
            c->Az = ClampI16(mz);
            c->AccelValid = TRUE;
            if (first) {
                TbSnsLogFmt("[IMU] first accel sample: (%d,%d,%d) mG\r\n", c->Ax, c->Ay, c->Az);
            }
            if (IsReportingActive(c->AccelRepState)) {
                AXIS3_INPUT_REPORT rep;
                rep.ReportId    = REPORT_ID_ACCEL;
                rep.SensorState = SNS_STATE_READY;
                rep.SensorEvent = SNS_EVENT_DATA_UPDATED;
                rep.X = c->Ax; rep.Y = c->Ay; rep.Z = c->Az;
                SensorsSubmitReport(c, (const UCHAR *)&rep, sizeof(rep));
            }
        }
        if (snap->GyroValid && snap->GyroSeq != c->GyroSeq) {
            int32_t mx, my, mz;
            MapAxes(c, snap->GxMdegS / 100, snap->GyMdegS / 100, snap->GzMdegS / 100, &mx, &my, &mz);
            BOOLEAN first = !c->GyroValid;
            c->GyroSeq = snap->GyroSeq;
            c->Gx = ClampI16(mx);
            c->Gy = ClampI16(my);
            c->Gz = ClampI16(mz);
            c->GyroValid = TRUE;
            if (first) {
                TbSnsLogFmt("[IMU] first gyro sample: (%d,%d,%d) 0.1deg/s\r\n", c->Gx, c->Gy, c->Gz);
            }
            if (IsReportingActive(c->GyroRepState)) {
                AXIS3_INPUT_REPORT rep;
                rep.ReportId    = REPORT_ID_GYRO;
                rep.SensorState = SNS_STATE_READY;
                rep.SensorEvent = SNS_EVENT_DATA_UPDATED;
                rep.X = c->Gx; rep.Y = c->Gy; rep.Z = c->Gz;
                SensorsSubmitReport(c, (const UCHAR *)&rep, sizeof(rep));
            }
        }
        if (snap->Size >= sizeof(TB710_IMU_SNAPSHOT) && snap->AlsValid && snap->AlsSeq != c->AlsSeq) {
            BOOLEAN first = !c->AlsValid;
            c->AlsSeq = snap->AlsSeq;
            c->AlsLux = (snap->AlsLux <= 100000U) ? snap->AlsLux : 100000U;
            c->AlsValid = TRUE;
            if (first) {
                TbSnsLogFmt("[ALS] first sample: %u lux (acc=%u)\r\n", c->AlsLux, snap->AlsAccuracy);
            }
            if (IsReportingActive(c->AlsRepState)) {
                ALS_INPUT_REPORT rep;
                rep.ReportId       = REPORT_ID_ALS;
                rep.SensorState    = SNS_STATE_READY;
                rep.SensorEvent    = SNS_EVENT_DATA_UPDATED;
                rep.IlluminanceLux = c->AlsLux;
                SensorsSubmitReport(c, (const UCHAR *)&rep, sizeof(rep));
            }
        }
    }
    ExFreePoolWithTag(snap, SNS_POOL_TAG);
}

static VOID SensorsPollThread(PVOID Ctx) {
    PSNS_EXT c = (PSNS_EXT)Ctx;
    TbSnsLogFmt("[POLL] worker started\r\n");
    while (InterlockedCompareExchange(&c->Stopping, 0, 0) == 0) {
        if (InterlockedCompareExchange(&c->DisplayOff, 0, 0) != 0) {
            KeClearEvent(&c->WakeEvent);
            if (InterlockedCompareExchange(&c->Stopping, 0, 0) != 0) break;
            if (InterlockedCompareExchange(&c->DisplayOff, 0, 0) != 0) {
                /* Screen off: sleep indefinitely with 0 timer wakeups (tb710lid owns wake lid switch). */
                KeWaitForSingleObject(&c->WakeEvent, Executive, KernelMode, FALSE, NULL);
            }
            if (InterlockedCompareExchange(&c->DisplayOff, 0, 0) == 0) {
                /* Force fresh HID sensor reports immediately on wake (auto-brightness / auto-rotate). */
                c->AccelSeq = 0U;
                c->GyroSeq  = 0U;
                c->AlsSeq   = 0U;
            }
            continue;
        }
        c->PollTicks++;
        PollHall(c);
        PollAdspImu(c);
        ULONG ms = IDLE_POLL_MS;
        if (IsReportingActive(c->AccelRepState) || IsReportingActive(c->GyroRepState) || IsReportingActive(c->AlsRepState)) {
            ULONG a = (IsReportingActive(c->AccelRepState) && c->AccelIntervalMs >= 20U) ? c->AccelIntervalMs : 1000U;
            ULONG g = (IsReportingActive(c->GyroRepState) && c->GyroIntervalMs >= 20U) ? c->GyroIntervalMs : 1000U;
            ULONG l = (IsReportingActive(c->AlsRepState) && c->AlsIntervalMs >= 20U) ? c->AlsIntervalMs : 1000U;
            ms = (a < g) ? a : g;
            if (l < ms) ms = l;
            if (ms < DEFAULT_POLL_MS) ms = DEFAULT_POLL_MS;
            if (ms > IDLE_POLL_MS) ms = IDLE_POLL_MS;
        }
        KeClearEvent(&c->WakeEvent);
        if (InterlockedCompareExchange(&c->Stopping, 0, 0) != 0) break;
        if (InterlockedCompareExchange(&c->DisplayOff, 0, 0) != 0) continue;
        LARGE_INTEGER d;
        d.QuadPart = -((LONGLONG)ms * 10000LL);
        KeWaitForSingleObject(&c->WakeEvent, Executive, KernelMode, FALSE, &d);
    }
    TbSnsLogFmt("[POLL] worker stopped\r\n");
    PsTerminateSystemThread(STATUS_SUCCESS);
}

static VOID FrpcWorkerThread(PVOID Ctx) {
    PSNS_EXT c = (PSNS_EXT)Ctx;
    RtlZeroMemory(&c->Frpc, sizeof(c->Frpc));
    c->Frpc.stopping = &c->Stopping;
    c->Frpc.displayOff = &c->DisplayOff;
    c->Frpc.wakeEvent = &c->FrpcWakeEvent;
    c->Frpc.nextCtxId = 1U;
    FrpcRunLoop(&c->Frpc);
    PsTerminateSystemThread(STATUS_SUCCESS);
}

/* ---- HIDCLASS Internal IOCTL Dispatch ---- */
static NTSTATUS SensorsInternalIoctl(PDEVICE_OBJECT Fdo, PIRP Irp) {
    PSNS_EXT c = GetMiniExt(Fdo);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    ULONG code = sp->Parameters.DeviceIoControl.IoControlCode;
    ULONG outLen = sp->Parameters.DeviceIoControl.OutputBufferLength;
    NTSTATUS st = STATUS_NOT_SUPPORTED;
    ULONG_PTR info = 0;

    switch (code) {
    case IOCTL_HID_GET_DEVICE_DESCRIPTOR:
        if (Irp->UserBuffer && outLen >= sizeof(HID_DESCRIPTOR)) {
            PHID_DESCRIPTOR hd = (PHID_DESCRIPTOR)Irp->UserBuffer;
            RtlZeroMemory(hd, sizeof(*hd));
            hd->bLength                         = sizeof(HID_DESCRIPTOR);
            hd->bDescriptorType                 = HID_HID_DESCRIPTOR_TYPE;
            hd->bcdHID                          = 0x0111;
            hd->bCountry                        = 0;
            hd->bNumDescriptors                 = 1;
            hd->DescriptorList[0].bReportType   = HID_REPORT_DESCRIPTOR_TYPE;
            hd->DescriptorList[0].wReportLength = (USHORT)sizeof(g_SensorsHidDescriptor);
            info = sizeof(HID_DESCRIPTOR);
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
        break;

    case IOCTL_HID_GET_REPORT_DESCRIPTOR:
        if (Irp->UserBuffer && outLen >= sizeof(g_SensorsHidDescriptor)) {
            RtlCopyMemory(Irp->UserBuffer, g_SensorsHidDescriptor, sizeof(g_SensorsHidDescriptor));
            info = sizeof(g_SensorsHidDescriptor);
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
        break;

    case IOCTL_HID_GET_DEVICE_ATTRIBUTES:
        if (Irp->UserBuffer && outLen >= sizeof(HID_DEVICE_ATTRIBUTES)) {
            PHID_DEVICE_ATTRIBUTES attr = (PHID_DEVICE_ATTRIBUTES)Irp->UserBuffer;
            RtlZeroMemory(attr, sizeof(*attr));
            attr->Size          = sizeof(HID_DEVICE_ATTRIBUTES);
            attr->VendorID      = 0x17EF; /* Lenovo */
            attr->ProductID     = 0x710F; /* TB710FU */
            attr->VersionNumber = 0x0100;
            info = sizeof(HID_DEVICE_ATTRIBUTES);
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
        break;

    case IOCTL_HID_GET_STRING: {
        ULONG strId = (ULONG)((ULONG_PTR)sp->Parameters.DeviceIoControl.Type3InputBuffer & 0xFFFFU);
        const WCHAR *ws = NULL;
        if (strId == HID_STRING_ID_IMANUFACTURER)      ws = L"Lenovo";
        else if (strId == HID_STRING_ID_IPRODUCT)      ws = L"TB710FU Sensors";
        else if (strId == HID_STRING_ID_ISERIALNUMBER) ws = L"TB710FU-SNS-01";
        if (!ws) {
            st = STATUS_INVALID_PARAMETER;
        } else {
            ULONG bytes = (ULONG)((wcslen(ws) + 1) * sizeof(WCHAR));
            if (Irp->UserBuffer && outLen >= bytes) {
                RtlCopyMemory(Irp->UserBuffer, ws, bytes);
                info = bytes;
                st = STATUS_SUCCESS;
            } else {
                st = STATUS_BUFFER_TOO_SMALL;
            }
        }
        break;
    }

    case IOCTL_HID_GET_FEATURE: {
        PHID_XFER_PACKET pkt = (PHID_XFER_PACKET)Irp->UserBuffer;
        if (!pkt || !pkt->reportBuffer) {
            st = STATUS_INVALID_PARAMETER;
        } else if (pkt->reportId == REPORT_ID_ACCEL && pkt->reportBufferLen >= sizeof(ACCEL_FEATURE_REPORT)) {
            ACCEL_FEATURE_REPORT *f = (ACCEL_FEATURE_REPORT *)pkt->reportBuffer;
            f->ReportId         = REPORT_ID_ACCEL;
            f->ConnType         = SNS_CONN_INTEGRATED;
            f->ReportingState   = c->AccelRepState;
            f->PowerState       = c->AccelPwrState;
            f->SensorState      = SNS_STATE_READY;
            f->ReportIntervalMs = c->AccelIntervalMs;
            f->Sensitivity      = c->AccelSens;
            f->MaxVal           = 4000;
            f->MinVal           = -4000;
            info = sizeof(ACCEL_FEATURE_REPORT);
            st = STATUS_SUCCESS;
        } else if (pkt->reportId == REPORT_ID_GYRO && pkt->reportBufferLen >= sizeof(GYRO_FEATURE_REPORT)) {
            GYRO_FEATURE_REPORT *f = (GYRO_FEATURE_REPORT *)pkt->reportBuffer;
            f->ReportId         = REPORT_ID_GYRO;
            f->ConnType         = SNS_CONN_INTEGRATED;
            f->ReportingState   = c->GyroRepState;
            f->PowerState       = c->GyroPwrState;
            f->SensorState      = SNS_STATE_READY;
            f->ReportIntervalMs = c->GyroIntervalMs;
            f->Sensitivity      = c->GyroSens;
            f->MaxVal           = 20000;
            f->MinVal           = -20000;
            info = sizeof(GYRO_FEATURE_REPORT);
            st = STATUS_SUCCESS;
        } else if (pkt->reportId == REPORT_ID_HALL && pkt->reportBufferLen >= sizeof(HALL_FEATURE_REPORT)) {
            HALL_FEATURE_REPORT *f = (HALL_FEATURE_REPORT *)pkt->reportBuffer;
            f->ReportId         = REPORT_ID_HALL;
            f->ConnType         = SNS_CONN_INTEGRATED;
            f->ReportingState   = c->HallRepState;
            f->PowerState       = c->HallPwrState;
            f->SensorState      = SNS_STATE_READY;
            f->ReportIntervalMs = c->HallIntervalMs;
            f->CustomUsage      = 0x0544U; /* Custom Value 1 */
            f->Sensitivity      = c->HallSens;
            info = sizeof(HALL_FEATURE_REPORT);
            st = STATUS_SUCCESS;
        } else if (pkt->reportId == REPORT_ID_ALS && pkt->reportBufferLen >= sizeof(ALS_FEATURE_REPORT)) {
            ALS_FEATURE_REPORT *f = (ALS_FEATURE_REPORT *)pkt->reportBuffer;
            f->ReportId                = REPORT_ID_ALS;
            f->ConnType                = SNS_CONN_INTEGRATED;
            f->ReportingState          = c->AlsRepState;
            f->PowerState              = c->AlsPwrState;
            f->SensorState             = SNS_STATE_READY;
            f->ReportIntervalMs        = c->AlsIntervalMs;
            f->SensitivityPct          = c->AlsSensPct;
            f->SensitivityAbs          = c->AlsSensAbs;
            f->MaxVal                  = 100000U;
            f->MinVal                  = 0U;
            f->AutoBrightnessPreferred = 1U;
            info = sizeof(ALS_FEATURE_REPORT);
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
        break;
    }

    case IOCTL_HID_SET_FEATURE: {
        PHID_XFER_PACKET pkt = (PHID_XFER_PACKET)Irp->UserBuffer;
        if (!pkt || !pkt->reportBuffer) {
            st = STATUS_INVALID_PARAMETER;
        } else if (pkt->reportId == REPORT_ID_ACCEL && pkt->reportBufferLen >= sizeof(ACCEL_FEATURE_REPORT)) {
            const ACCEL_FEATURE_REPORT *f = (const ACCEL_FEATURE_REPORT *)pkt->reportBuffer;
            BOOLEAN wasActive  = IsReportingActive(c->AccelRepState);
            c->AccelRepState   = f->ReportingState;
            c->AccelPwrState   = f->PowerState;
            c->AccelIntervalMs = (f->ReportIntervalMs >= 20U && f->ReportIntervalMs <= 5000U) ? f->ReportIntervalMs : 50U;
            c->AccelSens       = f->Sensitivity;
            if (!wasActive && IsReportingActive(c->AccelRepState)) c->AccelSeq = 0U;
            info = sizeof(ACCEL_FEATURE_REPORT);
            st = STATUS_SUCCESS;
        } else if (pkt->reportId == REPORT_ID_GYRO && pkt->reportBufferLen >= sizeof(GYRO_FEATURE_REPORT)) {
            const GYRO_FEATURE_REPORT *f = (const GYRO_FEATURE_REPORT *)pkt->reportBuffer;
            BOOLEAN wasActive = IsReportingActive(c->GyroRepState);
            c->GyroRepState   = f->ReportingState;
            c->GyroPwrState   = f->PowerState;
            c->GyroIntervalMs = (f->ReportIntervalMs >= 20U && f->ReportIntervalMs <= 5000U) ? f->ReportIntervalMs : 50U;
            c->GyroSens       = f->Sensitivity;
            if (!wasActive && IsReportingActive(c->GyroRepState)) c->GyroSeq = 0U;
            info = sizeof(GYRO_FEATURE_REPORT);
            st = STATUS_SUCCESS;
        } else if (pkt->reportId == REPORT_ID_HALL && pkt->reportBufferLen >= sizeof(HALL_FEATURE_REPORT)) {
            const HALL_FEATURE_REPORT *f = (const HALL_FEATURE_REPORT *)pkt->reportBuffer;
            c->HallRepState   = f->ReportingState;
            c->HallPwrState   = f->PowerState;
            c->HallIntervalMs = (f->ReportIntervalMs >= 20U && f->ReportIntervalMs <= 5000U) ? f->ReportIntervalMs : 50U;
            c->HallSens       = f->Sensitivity;
            if (IsReportingActive(c->HallRepState)) c->HallInitialSent = FALSE;
            info = sizeof(HALL_FEATURE_REPORT);
            st = STATUS_SUCCESS;
        } else if (pkt->reportId == REPORT_ID_ALS && pkt->reportBufferLen >= sizeof(ALS_FEATURE_REPORT)) {
            const ALS_FEATURE_REPORT *f = (const ALS_FEATURE_REPORT *)pkt->reportBuffer;
            BOOLEAN wasActive = IsReportingActive(c->AlsRepState);
            c->AlsRepState   = f->ReportingState;
            c->AlsPwrState   = f->PowerState;
            c->AlsIntervalMs = (f->ReportIntervalMs >= 20U && f->ReportIntervalMs <= 5000U) ? f->ReportIntervalMs : 250U;
            c->AlsSensPct    = f->SensitivityPct;
            c->AlsSensAbs    = f->SensitivityAbs;
            if (!wasActive && IsReportingActive(c->AlsRepState)) c->AlsSeq = 0U;
            info = sizeof(ALS_FEATURE_REPORT);
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_INVALID_PARAMETER;
        }
        break;
    }

    case IOCTL_HID_GET_INPUT_REPORT: {
        PHID_XFER_PACKET pkt = (PHID_XFER_PACKET)Irp->UserBuffer;
        if (!pkt || !pkt->reportBuffer) {
            st = STATUS_INVALID_PARAMETER;
        } else if (pkt->reportId == REPORT_ID_ACCEL && pkt->reportBufferLen >= sizeof(AXIS3_INPUT_REPORT)) {
            AXIS3_INPUT_REPORT *r = (AXIS3_INPUT_REPORT *)pkt->reportBuffer;
            r->ReportId    = REPORT_ID_ACCEL;
            r->SensorState = SNS_STATE_READY;
            r->SensorEvent = SNS_EVENT_POLL_RESPONSE;
            r->X = c->AccelValid ? c->Ax : 0;
            r->Y = c->AccelValid ? c->Ay : 0;
            r->Z = c->AccelValid ? c->Az : -1000;
            info = sizeof(AXIS3_INPUT_REPORT);
            st = STATUS_SUCCESS;
        } else if (pkt->reportId == REPORT_ID_GYRO && pkt->reportBufferLen >= sizeof(AXIS3_INPUT_REPORT)) {
            AXIS3_INPUT_REPORT *r = (AXIS3_INPUT_REPORT *)pkt->reportBuffer;
            r->ReportId    = REPORT_ID_GYRO;
            r->SensorState = SNS_STATE_READY;
            r->SensorEvent = SNS_EVENT_POLL_RESPONSE;
            r->X = c->GyroValid ? c->Gx : 0;
            r->Y = c->GyroValid ? c->Gy : 0;
            r->Z = c->GyroValid ? c->Gz : 0;
            info = sizeof(AXIS3_INPUT_REPORT);
            st = STATUS_SUCCESS;
        } else if (pkt->reportId == REPORT_ID_HALL && pkt->reportBufferLen >= sizeof(HALL_INPUT_REPORT)) {
            HALL_INPUT_REPORT *r = (HALL_INPUT_REPORT *)pkt->reportBuffer;
            r->ReportId    = REPORT_ID_HALL;
            r->SensorState = SNS_STATE_READY;
            r->SensorEvent = SNS_EVENT_POLL_RESPONSE;
            r->HallClosed  = c->HallClosed ? 1U : 0U;
            r->RawLevel    = c->HallRawLevel;
            info = sizeof(HALL_INPUT_REPORT);
            st = STATUS_SUCCESS;
        } else if (pkt->reportId == REPORT_ID_ALS && pkt->reportBufferLen >= sizeof(ALS_INPUT_REPORT)) {
            ALS_INPUT_REPORT *r = (ALS_INPUT_REPORT *)pkt->reportBuffer;
            r->ReportId       = REPORT_ID_ALS;
            r->SensorState    = SNS_STATE_READY;
            r->SensorEvent    = SNS_EVENT_POLL_RESPONSE;
            r->IlluminanceLux = c->AlsValid ? c->AlsLux : 0U;
            info = sizeof(ALS_INPUT_REPORT);
            st = STATUS_SUCCESS;
        } else {
            st = STATUS_BUFFER_TOO_SMALL;
        }
        break;
    }

    case IOCTL_HID_READ_REPORT: {
        if (InterlockedCompareExchange(&c->Stopping, 0, 0) != 0) {
            st = STATUS_DEVICE_NOT_CONNECTED;
            break;
        }
        KIRQL cancelIrql, qIrql;
        IoAcquireCancelSpinLock(&cancelIrql);
        if (Irp->Cancel) {
            IoReleaseCancelSpinLock(cancelIrql);
            st = STATUS_CANCELLED;
            break;
        }
        qIrql = KeAcquireSpinLockRaiseToDpc(&c->QueueLock);
        if (InterlockedCompareExchange(&c->Stopping, 0, 0) != 0) {
            KeReleaseSpinLock(&c->QueueLock, qIrql);
            IoReleaseCancelSpinLock(cancelIrql);
            st = STATUS_DEVICE_NOT_CONNECTED;
            break;
        }
        if (c->QueueCount > 0) {
            QUEUED_REPORT qr = c->QueuedReports[c->QueueHead];
            c->QueueHead = (c->QueueHead + 1U) % MAX_QUEUED_REPORTS;
            c->QueueCount--;
            KeReleaseSpinLock(&c->QueueLock, qIrql);
            IoReleaseCancelSpinLock(cancelIrql);
            if (Irp->UserBuffer && outLen >= qr.Len) {
                RtlCopyMemory(Irp->UserBuffer, qr.Data, qr.Len);
                info = qr.Len;
                st = STATUS_SUCCESS;
            } else {
                st = STATUS_BUFFER_TOO_SMALL;
            }
            break;
        }
        if (c->PendingCount < MAX_PENDING_IRPS) {
            IoSetCancelRoutine(Irp, SensorsCancelReadIrp);
            IoMarkIrpPending(Irp);
            c->PendingIrps[c->PendingCount++] = Irp;
            KeReleaseSpinLock(&c->QueueLock, qIrql);
            IoReleaseCancelSpinLock(cancelIrql);
            return STATUS_PENDING;
        }
        KeReleaseSpinLock(&c->QueueLock, qIrql);
        IoReleaseCancelSpinLock(cancelIrql);
        st = STATUS_INSUFFICIENT_RESOURCES;
        break;
    }

    case IOCTL_HID_ACTIVATE_DEVICE:
    case IOCTL_HID_DEACTIVATE_DEVICE:
        st = STATUS_SUCCESS;
        break;

    default:
        st = STATUS_NOT_SUPPORTED;
        break;
    }

    Irp->IoStatus.Status = st;
    Irp->IoStatus.Information = info;
    IoCompleteRequest(Irp, IO_NO_INCREMENT);
    return st;
}

/* ---- PnP / Power / WMI ---- */
static NTSTATUS SensorsSyncCompletion(PDEVICE_OBJECT DevObj, PIRP Irp, PVOID Ctx) {
    UNREFERENCED_PARAMETER(DevObj);
    UNREFERENCED_PARAMETER(Irp);
    KeSetEvent((PKEVENT)Ctx, IO_NO_INCREMENT, FALSE);
    return STATUS_MORE_PROCESSING_REQUIRED;
}

static VOID SensorsStopHw(PSNS_EXT c) {
    if (c->PowerCbReg) {
        (VOID)PoUnregisterPowerSettingCallback(c->PowerCbReg);
        c->PowerCbReg = NULL;
    }
    InterlockedExchange(&c->Stopping, 1);
    KeSetEvent(&c->WakeEvent, IO_NO_INCREMENT, FALSE);
    KeSetEvent(&c->FrpcWakeEvent, IO_NO_INCREMENT, FALSE);
    SensorsFlushPendingIrps(c);
    if (c->PollThreadObj) {
        KeWaitForSingleObject(c->PollThreadObj, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(c->PollThreadObj);
        c->PollThreadObj = NULL;
    }
    if (c->FrpcThreadObj) {
        KeWaitForSingleObject(c->FrpcThreadObj, Executive, KernelMode, FALSE, NULL);
        ObDereferenceObject(c->FrpcThreadObj);
        c->FrpcThreadObj = NULL;
    }
    if (c->HallMmio) {
        MmUnmapIoSpace((PVOID)c->HallMmio, 0x1000);
        c->HallMmio = NULL;
    }
}

static NTSTATUS SensorsStartHw(PSNS_EXT c) {
    InterlockedExchange(&c->Stopping, 0);
    c->HallGpio      = ReadRegDword(L"HallGpio", DEFAULT_HALL_GPIO);
    /* BMI3x0 sits 90 deg off the chassis: its +X is the panel's "up" when the tablet is held
       landscape. out=(rawY,-rawX,rawZ) is the same -90 deg Z rotation Linux uses
       (ACCEL_MOUNT_MATRIX 0,1,0;-1,0,0;0,0,1). Without it Windows sees |X| dominant in a
       landscape hold and flips the desktop to portrait. AxisMap = source axis index per
       output axis (byte 0 = X, byte 1 = Y, byte 2 = Z); SignMap bit N negates output axis N. */
    c->AxisMap       = ReadRegDword(L"AxisMap", 0x00020001U);
    c->SignMap       = ReadRegDword(L"SignMap", 0x00000002U);
    c->EnableFastRpc = ReadRegDword(L"EnableFastRpc", 1U);
    c->AccelRepState = SNS_REP_ALL_EVENTS; c->AccelPwrState = SNS_PWR_D0_FULL; c->AccelIntervalMs = 50U;  c->AccelSens = 20U;
    c->GyroRepState  = SNS_REP_ALL_EVENTS; c->GyroPwrState  = SNS_PWR_D0_FULL; c->GyroIntervalMs  = 50U;  c->GyroSens  = 10U;
    c->HallRepState  = SNS_REP_ALL_EVENTS; c->HallPwrState  = SNS_PWR_D0_FULL; c->HallIntervalMs  = 50U;  c->HallSens  = 1U;
    c->AlsRepState   = SNS_REP_ALL_EVENTS; c->AlsPwrState   = SNS_PWR_D0_FULL; c->AlsIntervalMs   = 250U; c->AlsSensPct = 500U; c->AlsSensAbs = 1U;

    if (!c->HallMmio) {
        PHYSICAL_ADDRESS hallPa;
        hallPa.QuadPart = (LONGLONG)(TLMM_BASE_PA + (uint64_t)c->HallGpio * 0x1000ULL);
        c->HallMmio = (volatile UCHAR *)MmMapIoSpaceEx(hallPa, 0x1000, PAGE_READWRITE | PAGE_NOCACHE);
    }
    c->HallRawLevel   = ReadHallRaw(c);
    c->HallPendingRaw = c->HallRawLevel;
    c->HallClosed     = (c->HallRawLevel == 0U) ? TRUE : FALSE;

    TbSnsLogFmt("[INIT] tb710sensors v2.0.0.11 WDM-HID StartHw hallGpio=%u raw=%u lid=%s frpc=%u\r\n",
                c->HallGpio, c->HallRawLevel, c->HallClosed ? "CLOSED" : "OPEN", c->EnableFastRpc);

    if (!c->PowerCbReg) {
        (VOID)PoRegisterPowerSettingCallback(NULL, &kSnsGuidConsoleDisplayState, SensorsPowerSettingCb, c, &c->PowerCbReg);
    }
    if (!c->PollThreadObj) {
        HANDLE th = NULL;
        NTSTATUS st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, SensorsPollThread, c);
        if (NT_SUCCESS(st) && th) {
            ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&c->PollThreadObj, NULL);
            ZwClose(th);
        }
    }
    if (c->EnableFastRpc && !c->FrpcThreadObj) {
        HANDLE th = NULL;
        NTSTATUS st = PsCreateSystemThread(&th, THREAD_ALL_ACCESS, NULL, NULL, NULL, FrpcWorkerThread, c);
        if (NT_SUCCESS(st) && th) {
            ObReferenceObjectByHandle(th, THREAD_ALL_ACCESS, *PsThreadType, KernelMode, (PVOID *)&c->FrpcThreadObj, NULL);
            ZwClose(th);
        }
    }
    return STATUS_SUCCESS;
}

static NTSTATUS SensorsAddDevice(PDRIVER_OBJECT Drv, PDEVICE_OBJECT Fdo) {
    UNREFERENCED_PARAMETER(Drv);
    PSNS_EXT c = GetMiniExt(Fdo);
    RtlZeroMemory(c, sizeof(*c));
    c->Fdo = Fdo;
    c->NextDo = GetNextDo(Fdo);
    KeInitializeSpinLock(&c->QueueLock);
    KeInitializeEvent(&c->WakeEvent, NotificationEvent, FALSE);
    KeInitializeEvent(&c->FrpcWakeEvent, NotificationEvent, FALSE);
    Fdo->Flags &= ~DO_DEVICE_INITIALIZING;
    TbSnsLogFmt("[INIT] tb710sensors v2.0.0.11 WDM-HID AddDevice OK\r\n");
    return STATUS_SUCCESS;
}

static NTSTATUS SensorsPnp(PDEVICE_OBJECT Fdo, PIRP Irp) {
    PSNS_EXT c = GetMiniExt(Fdo);
    PIO_STACK_LOCATION sp = IoGetCurrentIrpStackLocation(Irp);
    UCHAR mn = sp->MinorFunction;

    if (mn == IRP_MN_START_DEVICE) {
        KEVENT ev;
        KeInitializeEvent(&ev, NotificationEvent, FALSE);
        IoCopyCurrentIrpStackLocationToNext(Irp);
        IoSetCompletionRoutine(Irp, SensorsSyncCompletion, &ev, TRUE, TRUE, TRUE);
        NTSTATUS st = IoCallDriver(c->NextDo, Irp);
        if (st == STATUS_PENDING) {
            KeWaitForSingleObject(&ev, Executive, KernelMode, FALSE, NULL);
            st = Irp->IoStatus.Status;
        }
        if (NT_SUCCESS(st)) {
            st = SensorsStartHw(c);
        }
        Irp->IoStatus.Status = st;
        IoCompleteRequest(Irp, IO_NO_INCREMENT);
        return st;
    }

    if (mn == IRP_MN_STOP_DEVICE || mn == IRP_MN_SURPRISE_REMOVAL || mn == IRP_MN_REMOVE_DEVICE) {
        SensorsStopHw(c);
        Irp->IoStatus.Status = STATUS_SUCCESS;
        IoSkipCurrentIrpStackLocation(Irp);
        return IoCallDriver(c->NextDo, Irp);
    }

    if (mn == IRP_MN_QUERY_STOP_DEVICE || mn == IRP_MN_QUERY_REMOVE_DEVICE ||
        mn == IRP_MN_CANCEL_STOP_DEVICE || mn == IRP_MN_CANCEL_REMOVE_DEVICE) {
        Irp->IoStatus.Status = STATUS_SUCCESS;
    }

    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(c->NextDo, Irp);
}

static NTSTATUS SensorsPower(PDEVICE_OBJECT Fdo, PIRP Irp) {
    PoStartNextPowerIrp(Irp);
    IoSkipCurrentIrpStackLocation(Irp);
    return PoCallDriver(GetNextDo(Fdo), Irp);
}

static NTSTATUS SensorsSysCtrl(PDEVICE_OBJECT Fdo, PIRP Irp) {
    IoSkipCurrentIrpStackLocation(Irp);
    return IoCallDriver(GetNextDo(Fdo), Irp);
}

static VOID SensorsUnload(PDRIVER_OBJECT Drv) {
    UNREFERENCED_PARAMETER(Drv);
    TbSnsLogFmt("[INIT] tb710sensors Unload\r\n");
}

NTSTATUS DriverEntry(PDRIVER_OBJECT DriverObject, PUNICODE_STRING RegistryPath) {
    KeInitializeMutex(&g_LogMutex, 0);
    g_LogReady = TRUE;
    TbSnsLogFmt("[INIT] tb710sensors v2.0.0.11 WDM-HID DriverEntry\r\n");

    DriverObject->DriverExtension->AddDevice                    = SensorsAddDevice;
    DriverObject->DriverUnload                                  = SensorsUnload;
    DriverObject->MajorFunction[IRP_MJ_INTERNAL_DEVICE_CONTROL] = SensorsInternalIoctl;
    DriverObject->MajorFunction[IRP_MJ_PNP]                     = SensorsPnp;
    DriverObject->MajorFunction[IRP_MJ_POWER]                   = SensorsPower;
    DriverObject->MajorFunction[IRP_MJ_SYSTEM_CONTROL]          = SensorsSysCtrl;

    HID_MINIDRIVER_REGISTRATION reg;
    RtlZeroMemory(&reg, sizeof(reg));
    reg.Revision            = HID_REVISION;
    reg.DriverObject        = DriverObject;
    reg.RegistryPath        = RegistryPath;
    reg.DeviceExtensionSize = sizeof(SNS_EXT);
    reg.DevicesArePolled    = FALSE;

    NTSTATUS st = HidRegisterMinidriver(&reg);
    TbSnsLogFmt("[INIT] HidRegisterMinidriver st=0x%08x desc=%u B\r\n",
                st, (ULONG)sizeof(g_SensorsHidDescriptor));
    return st;
}
