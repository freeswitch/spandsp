/*
 * SpanDSP - a series of DSP components for telephony
 *
 * private/fax.h - private definitions for analogue line ITU T.30 fax processing
 *
 * Written by Steve Underwood <steveu@coppice.org>
 *
 * Copyright (C) 2005 Steve Underwood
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

/*! \file */

#if !defined(_SPANDSP_PRIVATE_FAX_H_)
#define _SPANDSP_PRIVATE_FAX_H_

/*!
    Analogue line T.30 FAX channel descriptor. This defines the state of a single working
    instance of an analogue line soft-FAX machine.
*/
struct fax_state_s
{
    /*! \brief The T.30 back-end */
    t30_state_t t30;

    /*! \brief The analogue modem front-end */
    fax_modems_state_t modems;
    /*! \brief V.8 */
    v8_state_t v8;
#if defined(SPANDSP_SUPPORT_V34)
    /*! \brief Where we are with V.8 and V.34 (FAX_V34_xxx) */
    int v34_phase;
    /*! \brief True once V.8 has finished sending */
    bool v8_tx_done;
    /*! \brief Samples the calling side has waited in V.8 for the answer tone */
    int v8_wait_samples;
    /*! \brief True while the calling side listens for V.21 during V.8 */
    bool v8_v21_listen;
    /*! \brief True if we are the V.34 half-duplex source, which sends the image */
    bool v34_source;
    /*! \brief True once the control channel has first come up */
    bool v34_cc_up;
    /*! \brief The source sends ones on the control channel before the primary channel
               (T.30 Annex F), and counts them */
    bool v34_send_ones;
    /*! \brief True from asking for the primary channel to turn off, until control channel
               data starts. Frames T.30 queues meanwhile wait. */
    bool v34_hold_hdlc;
    /*! \brief The last 8 HDLC bits sent, to find the end of a flag */
    int v34_last8;
    /*! \brief Ones still to send, to close a broken flag with an abort */
    int v34_abort_bits;
    /*! \brief Samples left in a pause T.30 asked for */
    int v34_pause_samples;
    /*! \brief True once T.30 has shut down the HDLC transmitter. Flags follow until the
               next restart. */
    bool v34_hdlc_ended;
    int v34_ones_sent;
    /*! \brief True once the far end's control channel has gone quiet */
    bool v34_far_quiet;
    /*! \brief The recipient waits for 40 ones on the control channel, before it goes
               quiet and receives the primary channel (T.30 Annex F) */
    bool v34_wait_ones;
    int v34_ones_run;
    /*! \brief The V.34 transmit stage at the last bit taken, to spot the start of data */
    int v34_last_tx_stage;
    /*! \brief Bits of preamble flags still to send */
    int v34_preamble_bits;
    /*! \brief V.34: the primary channel data rate of the last page sent or received, in bps
               (0 until one has been), and the control channel rate (1200 or 2400) */
    int v34_data_rate;
    int v34_control_rate;
    /*! \brief The last modem types T.30 asked for, to replay if V.8 does not lead to V.34 */
    int last_rx_type[4];
    int last_tx_type[4];
    /*! \brief True to send CM after plain ANS too (V.34 first) */
    bool v8_cm_on_ans;
    /*! \brief Calling side: true to send CI when a DIS has the V.8 bit (T.30 6.1.4) */
    bool v8_ci_on_dis;
    /*! \brief Calling side: CI has been tried in this call */
    bool v8_ci_tried;
    /*! \brief Answering side: V.8 fell back, DIS still has the V.8 bit, and V.8 listens
               for CI, which restarts it with ANSam (T.30 6.1.3 and 6.1.4) */
    bool v8_ci_listen;
    /*! \brief V.34 graceful downgrade: frames missing after the last PPR of this block, or -1 */
    int v34_prev_bad;
    /*! \brief Bursts mostly lost at the lowest rate, in this block */
    int v34_floor_fails;
    /*! \brief PPRs at the lowest rate, in this block */
    int v34_floor_pprs;
    /*! \brief True once a failed B1 has had its retry at the same rate */
    bool v34_b1_retry_used;
    /*! \brief Why this end ended a V.34 call, or NULL */
    const char *v34_end_reason;
    /*! \brief Answering side: what V.8 reported while listening for CI, acted on once
               it has returned */
    int v8_ci_event;
    /*! \brief Answering side: V.8 has been restarted by a CI */
    bool v8_ci_answered;
#endif

    /*! \brief Error and flow logging control */
    logging_state_t logging;
};

#endif
/*- End of file ------------------------------------------------------------*/
