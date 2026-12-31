/*
 * SpanDSP - a series of DSP components for telephony
 *
 * v34_local.h - ITU V.34 modem
 *
 * Written by Steve Underwood <steveu@coppice.org>
 *
 * Copyright (C) 2009 Steve Underwood
 *
 * All rights reserved.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU Lesser General Public License version 2.1,
 * as published by the Free Software Foundation.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Lesser General Public License for more details.
 *
 * You should have received a copy of the GNU Lesser General Public
 * License along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

/* Raw sample/symbol tracing used while developing the modem. Define V34_DEBUG to get it. */
#if defined(V34_DEBUG)
#define V34_DEBUG_PRINTF(...) printf(__VA_ARGS__)
#else
#define V34_DEBUG_PRINTF(...) do { } while (0)
#endif

void log_info0(logging_state_t *log, bool tx, const v34_capabilities_t *cap, int info0_acknowledgement);
void log_info1c(logging_state_t *log, bool tx, const info1c_t *info1c);
void log_info1a(logging_state_t *log, bool tx, const info1a_t *info1a);
void log_infoh(logging_state_t *log, bool tx, const infoh_t *infoh);

void log_mp(logging_state_t *log, bool tx, const mp_t *mp);
void log_mph(logging_state_t *log, bool tx, const mph_t *mph);

void v34_rx_primary_channel_start(v34_rx_state_t *s, int baud_rate, int high_carrier);
void v34_rx_cc_start(v34_rx_state_t *s);
void v34_tx_cc_pph_detected(v34_state_t *s);
void v34_tx_cc_sh_detected(v34_state_t *s);
void v34_tx_cc_ac_detected(v34_state_t *s);

void v34_tx_cc_far_alt_after_mph(v34_state_t *s);

int v34_hdx_rate_floor(int baud_rate);

int v34_hdx_rate_lower(v34_state_t *s, int steps, const char *why);
void v34_tx_cc_retrain(v34_state_t *s, const char *why);
void v34_tx_hdx_phase3_restart(v34_state_t *s);
void v34_tx_hdx_recipient_retry(v34_state_t *s, const char *why);
int v34_hdx_rate_from_snr(int baud_rate, float snr_db);
void v34_rx_cc_resync(v34_rx_state_t *s);
void v34_rx_cc_listen_for_pph(v34_rx_state_t *s);
void v34_rx_cc_off(v34_rx_state_t *s);
void v34_rx_primary_resync_start(v34_rx_state_t *s);
void v34_mph_to_mp(const mph_t *mph, mp_t *mp);
int v34_choose_hdx_rate(const mph_t *local, const mph_t *remote);

/* What the control channel receiver is looking for */
enum
{
    V34_CC_RX_OFF = 0,
    V34_CC_RX_WAIT_PPH,
    V34_CC_RX_WAIT_SH,
    V34_CC_RX_RUN,
    /* The far end's control channel has stopped. Watch for AC (a retrain). */
    V34_CC_RX_QUIET
};
int v34_rx_restart(v34_state_t *s, int baud_rate, int bit_rate, int high_carrier);
void v34_set_working_parameters(v34_parameters_t *s, int baud_rate, int bit_rate, int expanded);
SPAN_DECLARE(int) v34_get_mapping_frame(v34_tx_state_t *s, int16_t bits[16]);
SPAN_DECLARE(void) v34_put_mapping_frame(v34_rx_state_t *s, int16_t bits[16]);
float v34_data_constellation_power(const v34_parameters_t *parms);
void v34_choose_data_rates(const mp_t *local, const mp_t *remote, bool calling_party, int *tx_code, int *rx_code);

/*- End of file ------------------------------------------------------------*/
