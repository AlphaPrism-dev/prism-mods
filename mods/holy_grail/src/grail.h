/* SPDX-License-Identifier: AGPL-3.0-only
 * Time Lapse Overdrive. Single sequence, synchronous, host owns the camera and clock.
 * All commands and callbacks must run serially. Units are milliseconds and EV.
 */
#ifndef GRAIL_H
#define GRAIL_H
#include <stdint.h>
enum Phase { OFF, ARMED, READY, PENDING, DONE, FAULT };
enum Error { BAD_MENU=1, BAD_CAMERA, UNSAFE_FIRST, BAD_TIME, WRONG_FRAME,
             BAD_METER, IO_ERROR, CHANGED_SETUP, BAD_READBACK, OVERDUE,
             CAPTURE_TIMEOUT, METER_UNAVAILABLE };
enum Field { PHASE, ERROR_CODE, COUNT, GOAL, SHUTTER, ISO, APERTURE3, DUE,
             INTERVAL, RAMP, ACTUAL, TARGET, RATE, PROTECT, LUMINANCE,
             MIN_EV, MAX_EV, LIMITED, GAP, HISTORY, OFFSET, WAIT_LIMIT,
             SHUTTER_CAP_US, SKIPPED_METERS, TREND };
/* MLV2 lifecycle. Up to eight setting indices, in menu.json order. */
void hg_on(int on);
void hg_off(int on);
void hg_cfg_changed(int reason);
/* The last option is the write reserve on host builds and shutter cap in SMOD. */
int hg_setup(int mode,int day,int night,int frames,int iso,int shade,int clip,int last_option);
/* Optional overrides after arming and before hg_begin. Delay is in whole
 * seconds (0..99:59:59), frame count is 1..9999. DUE includes the delay. */
int hg_start_delay(int seconds);
int hg_frame_count(int count);
int hg_shutter_limit(int option);
/* Modes follow the VIEW Ramp Params menu order.
 * Aperture limits are Av * 3, smaller numbers give wider openings. */
enum RampParams { SI, SI_BALANCED, SAI, SAI_BALANCED };
int hg_ramp_params(int mode, int min_av, int max_av);
int hg_begin(int shutter_index,int iso_index,int aperture_thirds);
/* Check the run-relative monotonic clock in READY and PENDING, including
 * immediately before delivering a completion. No call sleeps or performs I/O. */
int hg_check_time(uint32_t elapsed_ms);
/* Positive tickets identify captures across runs. They are not frame numbers. */
int hg_claim(uint32_t elapsed_ms, int shutter_index,int iso_index,int aperture_thirds,int manual);
int hg_observe(uint32_t ticket,double lum_ev,double bin254,double bin255);
uint32_t *hg_bins(void);
int hg_meter(uint32_t ticket);
int hg_hold_meter(uint32_t ticket);
int hg_capture_failed(uint32_t ticket);
int hg_fail(void);
double hg_get(int field);
int hg_iso(int index);
int hg_us(int index);
int hg_state_bytes(void);
#endif
