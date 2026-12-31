//#define LOG_FAX_AUDIO
/*
 * SpanDSP - a series of DSP components for telephony
 *
 * fax.c - Analogue line ITU T.30 FAX transfer processing
 *
 * Written by Steve Underwood <steveu@coppice.org>
 *
 * Copyright (C) 2003, 2005, 2006 Steve Underwood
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

#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#include <inttypes.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#if defined(HAVE_TGMATH_H)
#include <tgmath.h>
#endif
#if defined(HAVE_MATH_H)
#include <math.h>
#endif
#if defined(HAVE_STDBOOL_H)
#include <stdbool.h>
#else
#include "spandsp/stdbool.h"
#endif
#include "floating_fudge.h"
#include <assert.h>
#include <fcntl.h>
#include <time.h>
#if defined(LOG_FAX_AUDIO)
#include <unistd.h>
#endif
#include <tiffio.h>

#include "spandsp/telephony.h"
#include "spandsp/alloc.h"
#include "spandsp/logging.h"
#include "spandsp/queue.h"
#include "spandsp/dc_restore.h"
#include "spandsp/vector_int.h"
#include "spandsp/power_meter.h"
#include "spandsp/complex.h"
#include "spandsp/tone_detect.h"
#include "spandsp/tone_generate.h"
#include "spandsp/modem_echo.h"
#include "spandsp/async.h"
#include "spandsp/hdlc.h"
#include "spandsp/ssl_fax.h"
#include "spandsp/silence_gen.h"
#include "spandsp/super_tone_rx.h"
#include "spandsp/fsk.h"
#include "spandsp/modem_connect_tones.h"
#include "spandsp/v8.h"
#include "spandsp/godard.h"
#include "spandsp/v29tx.h"
#include "spandsp/v29rx.h"
#include "spandsp/v27ter_tx.h"
#include "spandsp/v27ter_rx.h"
#include "spandsp/v17tx.h"
#include "spandsp/v17rx.h"
#if defined(SPANDSP_SUPPORT_V34)
#include "spandsp/bitstream.h"
#include "spandsp/v34.h"
#endif
#include "spandsp/timezone.h"
#include "spandsp/t4_rx.h"
#include "spandsp/t4_tx.h"
#include "spandsp/image_translate.h"
#include "spandsp/t81_t82_arith_coding.h"
#include "spandsp/t85.h"
#include "spandsp/t42.h"
#include "spandsp/t43.h"
#include "spandsp/t4_t6_decode.h"
#include "spandsp/t4_t6_encode.h"

#include "spandsp/t30_fcf.h"
#include "spandsp/t35.h"
#include "spandsp/t30.h"
#include "spandsp/t30_api.h"
#include "spandsp/t30_logging.h"

#include "spandsp/fax_modems.h"
#include "spandsp/fax.h"

#include "spandsp/private/logging.h"
#include "spandsp/private/ssl_fax.h"
#include "spandsp/private/silence_gen.h"
#include "spandsp/private/power_meter.h"
#include "spandsp/private/modem_echo.h"
#include "spandsp/private/fsk.h"
#include "spandsp/private/modem_connect_tones.h"
#include "spandsp/private/v8.h"
#include "spandsp/private/godard.h"
#if defined(SPANDSP_SUPPORT_V34)
#include "spandsp/private/bitstream.h"
#include "spandsp/private/v34.h"
#include "v34_local.h"
#endif
#include "spandsp/private/v17tx.h"
#include "spandsp/private/v17rx.h"
#include "spandsp/private/v27ter_tx.h"
#include "spandsp/private/v27ter_rx.h"
#include "spandsp/private/v29tx.h"
#include "spandsp/private/v29rx.h"
#include "spandsp/private/hdlc.h"
#include "spandsp/private/fax_modems.h"
#include "spandsp/private/timezone.h"
#include "spandsp/private/t81_t82_arith_coding.h"
#include "spandsp/private/t85.h"
#include "spandsp/private/t42.h"
#include "spandsp/private/t43.h"
#include "spandsp/private/t4_t6_decode.h"
#include "spandsp/private/t4_t6_encode.h"
#include "spandsp/private/image_translate.h"
#include "spandsp/private/t4_rx.h"
#include "spandsp/private/t4_tx.h"
#include "spandsp/private/t30.h"
#include "spandsp/private/fax.h"

#define HDLC_FRAMING_OK_THRESHOLD       8

static void tone_detected(void *user_data, int tone, int level, int delay)
{
    t30_state_t *s;

    s = (t30_state_t *) user_data;
    span_log(&s->logging, SPAN_LOG_FLOW, "%s detected (%ddBm0)\n", modem_connect_tone_to_str(tone), level);
}
/*- End of function --------------------------------------------------------*/

#if defined(SPANDSP_SUPPORT_V34)
/* Where a FAX with V.34 support is in its start up */
enum
{
    /* No V.34. T.30 drives the V.21, V.27ter, V.29 and V.17 modems as usual. */
    FAX_V34_OFF = 0,
    /* V.8 will start when the line is first used */
    FAX_V34_V8_PENDING,
    /* V.8 is running */
    FAX_V34_V8,
    /* V.34 half-duplex is running, and carries all T.30 traffic (T.30 Annex F) */
    FAX_V34_ACTIVE
};

static void fax_set_rx_type(void *user_data, int type, int bit_rate, int short_train, int use_hdlc);
static void fax_set_tx_type(void *user_data, int type, int bit_rate, int short_train, int use_hdlc);
static void v8_begin(fax_state_t *s, bool send_ci);
static void v8_ci_listen_start(fax_state_t *s);

static void v34_fallback(fax_state_t *s)
{
    /* V.8 did not lead to V.34, so carry on as an ordinary FAX, with whatever T.30
       last asked for */
    span_log(&s->logging, SPAN_LOG_FLOW, "No V.34. Continuing with the V.17, V.29 and V.27ter modems\n");
    s->v34_phase = FAX_V34_OFF;
    t30_set_v34_mode(&s->t30, false);
    if (s->v8.got_cm_jm)
    {
        /* V.8 itself worked (CM or JM was heard), but it did not lead to V.34. A CI
           would only do the same again. */
        s->v8_ci_tried = true;
        s->v8_ci_answered = true;
    }
    /*endif*/
    if (!s->t30.calling_party  &&  !s->v8_ci_answered)
    {
        /* T.30 6.1.3 and 6.1.4: after the ANSam time-out the answerer carries on at
           300bit/s, with the V.8 bit set in DIS, and a CI from the caller restarts V.8.
           V.8 may be calling us from inside itself, so restart it from fax_rx. */
        t30_set_v8_offered(&s->t30, true);
        span_log(&s->logging, SPAN_LOG_FLOW, "DIS keeps the V.8 bit. Listening for CI\n");
        s->v8_ci_listen = true;
        s->v8_ci_event = V8_STATUS_FAILED;
    }
    else
    {
        /* V.8 has failed or been skipped, so DIS must not invite a CI */
        t30_set_v8_offered(&s->t30, false);
    }
    /*endif*/
    s->modems.current_tx_type = -1;
    if (s->v8_v21_listen  &&  s->last_rx_type[0] == T30_MODEM_V21)
    {
        /* The V.21 receiver is already running. Restarting it could lose a frame. */
        s->modems.current_rx_type = T30_MODEM_V21;
    }
    else
    {
        s->modems.current_rx_type = -1;
        fax_set_rx_type(s, s->last_rx_type[0], s->last_rx_type[1], s->last_rx_type[2], s->last_rx_type[3]);
    }
    /*endif*/
    s->v8_v21_listen = false;
    if (s->last_tx_type[0] == T30_MODEM_CED)
    {
        /* ANSam has already served as CED */
        fax_set_tx_type(s, T30_MODEM_NONE, 0, false, false);
        t30_front_end_status(&s->t30, T30_FRONT_END_SEND_STEP_COMPLETE);
    }
    else
    {
        fax_set_tx_type(s, s->last_tx_type[0], s->last_tx_type[1], s->last_tx_type[2], s->last_tx_type[3]);
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/


static int v34_cc_rate(v34_state_t *v)
{
    /* The control channel runs at 2400bps only when both MPh sequences ask for it */
    return (v->rx.local_mph.control_channel_2400  &&  v->rx.mph.control_channel_2400)  ?  2400  :  1200;
}
/*- End of function --------------------------------------------------------*/

static void v34_note_rates(fax_state_t *s, int bit_rate)
{
    if (bit_rate > 0)
        s->v34_data_rate = bit_rate;
    /*endif*/
    s->v34_control_rate = v34_cc_rate(&s->modems.fast_modems.v34);
}
/*- End of function --------------------------------------------------------*/

static int v34_hdlc_end(fax_state_t *s)
{
    /* T.30 has shut down the HDLC transmitter. With V.21 the modem would stop now, and
       that would tell T.30 the step is complete. Here the control channel, or the
       primary channel, keeps going with flags until told otherwise. The HDLC transmitter
       has nothing useful to say until it is restarted. Set this up before telling T.30,
       as T.30 may start its next transmission straight away. */
    s->v34_hdlc_ended = true;
    /* Send one whole flag, starting with this 0 */
    s->v34_preamble_bits = 7;
    t30_front_end_status(&s->t30, T30_FRONT_END_SEND_STEP_COMPLETE);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void v34_hdlc_restart(fax_state_t *s)
{
    /* As with the other modems, T.30 starts each transmission with a fresh HDLC transmitter */
    hdlc_tx_restart(&s->modems.hdlc_tx);
    s->v34_last8 = 0x7E;
    s->v34_hdlc_ended = false;
    if (s->modems.fast_modems.v34.tx.stage == V34_TX_STAGE_HDX_CC_DATA)
    {
        /* The control channel is running, so this cuts the stream. Close whatever was in
           progress with an abort, and send some flags before the first frame. */
        s->v34_abort_bits = 8;
        s->v34_preamble_bits = 8*3;
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static int v34_get_bit(void *user_data)
{
    fax_state_t *s;
    v34_state_t *v;
    int bit;

    s = (fax_state_t *) user_data;
    v = &s->modems.fast_modems.v34;
    if (v->tx.stage != s->v34_last_tx_stage)
    {
        /* The start of control channel or primary channel data. T.30 Annex F asks for at
           least 2 flags before the first frame on the control channel. Start the primary
           channel with flags too. */
        s->v34_last_tx_stage = v->tx.stage;
        if (v->tx.stage == V34_TX_STAGE_DATA)
            v34_note_rates(s, v->tx.parms.bit_rate);
        /*endif*/
        s->v34_preamble_bits = 8*((v->tx.stage == V34_TX_STAGE_HDX_CC_DATA)  ?  4  :  20);
        s->v34_abort_bits = 0;
        if (v->tx.stage == V34_TX_STAGE_HDX_CC_DATA  ||  v->tx.stage == V34_TX_STAGE_DATA)
            s->v34_hold_hdlc = false;
        /*endif*/
    }
    /*endif*/
    if ((s->v34_hold_hdlc  ||  (s->v34_send_ones  &&  v->tx.stage == V34_TX_STAGE_HDX_CC_DATA))
        &&
        !s->v34_hdlc_ended
        &&
        (s->v34_last8 & 0xFF) != 0x7E)
    {
        /* Carry on until the end of a flag, so the HDLC stream breaks only between flags */
        if ((bit = hdlc_tx_get_bit(&s->modems.hdlc_tx)) == SIG_STATUS_END_OF_DATA)
            bit = v34_hdlc_end(s);
        /*endif*/
        s->v34_last8 = (s->v34_last8 << 1) | bit;
        return bit;
    }
    /*endif*/
    if (s->v34_hold_hdlc)
    {
        /* The primary channel finishes its mapping frame before it turns off. Fill it with
           ones, and keep T.30's next frame for the control channel. */
        return 1;
    }
    /*endif*/
    if (s->v34_send_ones  &&  v->tx.stage == V34_TX_STAGE_HDX_CC_DATA)
    {
        /* T.30 Annex F: ones on the control channel, until the recipient is quiet, and
           we have sent at least 40 */
        s->v34_ones_sent++;
        if ((s->v34_far_quiet  &&  s->v34_ones_sent >= 40)  ||  s->v34_ones_sent >= 4000)
        {
            /* On a noisy line the recipient's control channel may never be seen to stop.
               It stops within a second or so of hearing our ones, so after a few seconds
               go on anyway. */
            span_log(&s->logging,
                     SPAN_LOG_FLOW,
                     (s->v34_far_quiet)  ?  "V.34 recipient quiet after %d ones. Starting the primary channel\n"  :  "V.34 recipient not heard to stop after %d ones. Starting the primary channel anyway\n",
                     s->v34_ones_sent);
            s->v34_send_ones = false;
            /* Nothing more goes on the control channel. T.30's image frames wait for the
               primary channel. */
            s->v34_hold_hdlc = true;
            v34_half_duplex_change_mode(v, V34_HALF_DUPLEX_PRIMARY_CHANNEL);
        }
        /*endif*/
        return 1;
    }
    /*endif*/
    if (s->v34_abort_bits > 0)
    {
        s->v34_abort_bits--;
        s->v34_last8 = (s->v34_last8 << 1) | 1;
        return 1;
    }
    /*endif*/
    if (s->v34_preamble_bits > 0)
    {
        /* Whole flags, 0x7E, so the last bit before the frame is a 0 */
        s->v34_preamble_bits--;
        bit = (0x7E >> (s->v34_preamble_bits & 7)) & 1;
        s->v34_last8 = (s->v34_last8 << 1) | bit;
        return bit;
    }
    /*endif*/
    if (s->v34_hdlc_ended)
    {
        /* Idle with flags until T.30 starts something new */
        s->v34_preamble_bits = 7;
        s->v34_last8 <<= 1;
        return 0;
    }
    /*endif*/
    if ((bit = hdlc_tx_get_bit(&s->modems.hdlc_tx)) == SIG_STATUS_END_OF_DATA)
        bit = v34_hdlc_end(s);
    /*endif*/
    s->v34_last8 = (s->v34_last8 << 1) | bit;
    return bit;
}
/*- End of function --------------------------------------------------------*/

static int v34_pps_policy(void *user_data, int bad, int frames)
{
    fax_state_t *s;
    v34_state_t *v;
    int sent;
    int rate;
    int floor;
    float lost;

    /* T.30 is about to answer a PPS. Lower the primary channel rate on what the page
       showed, and end the call with DCN if pages cannot get through at the floor. */
    s = (fax_state_t *) user_data;
    v = &s->modems.fast_modems.v34;
    if (s->v34_phase != FAX_V34_ACTIVE  ||  s->v34_source)
        return 0;
    /*endif*/
    if (bad <= 0)
    {
        /* MCF: the block is complete */
        s->v34_prev_bad = -1;
        s->v34_floor_fails = 0;
        s->v34_floor_pprs = 0;
        s->v34_b1_retry_used = false;
        return 0;
    }
    /*endif*/
    /* The part of the last burst that did not get through */
    sent = (s->v34_prev_bad > 0)  ?  s->v34_prev_bad  :  frames;
    if (sent < bad)
        sent = bad;
    /*endif*/
    lost = (float) bad/(float) sent;
    s->v34_prev_bad = bad;
    rate = v->rx.hdx_rate_in_use;
    floor = v34_hdx_rate_floor(v->rx.baud_rate);
    span_log(&s->logging,
             SPAN_LOG_FLOW,
             "V.34 PPR: %d of %d frames lost (%.0f%% of the burst) at %dbps%s\n",
             bad,
             frames,
             100.0f*lost,
             2400*rate,
             (v->rx.b1_failed)  ?  ", B1 failed"  :  "");
    if (rate > 0  &&  rate <= floor)
    {
        s->v34_floor_pprs++;
        if (lost >= 0.5f)
            s->v34_floor_fails++;
        /*endif*/
        /* Two bursts mostly lost at the floor, or four tries at it without the block
           completing: the line cannot carry V.34 here. End cleanly, so the sender
           redials (and then gets V.17). */
        if (s->v34_floor_fails >= 2  ||  s->v34_floor_pprs >= 4)
        {
            s->v34_end_reason = "primary_floor";
            return 1;
        }
        /*endif*/
        return 0;
    }
    /*endif*/
    if (v->rx.b1_failed  &&  !s->v34_b1_retry_used)
    {
        /* The receiver did not lock on to this page. That says nothing about the rate,
           so try the same rate once more. */
        s->v34_b1_retry_used = true;
        span_log(&s->logging, SPAN_LOG_FLOW, "V.34 PPR: B1 failed, so the same rate again\n");
        return 0;
    }
    /*endif*/
    if (lost >= 0.5f  ||  v->rx.b1_failed)
        v34_hdx_rate_lower(v, 3, "PPR, most of the page lost");
    else if (lost >= 0.1f)
        v34_hdx_rate_lower(v, 1, "PPR, part of the page lost");
    /*endif*/
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void v34_put_bit(void *user_data, int bit)
{
    fax_state_t *s;
    v34_state_t *v;

    s = (fax_state_t *) user_data;
    v = &s->modems.fast_modems.v34;
    if (bit < 0)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "V.34 rx status is %s (%d)\n", signal_status_to_str(bit), bit);
        switch (bit)
        {
        case SIG_STATUS_CARRIER_UP:
            /* The control channel is up (E seen) */
            s->v34_far_quiet = false;
            if (!s->v34_cc_up)
            {
                s->v34_cc_up = true;
                span_log(&s->logging, SPAN_LOG_FLOW, "V.34 control channel up. Starting T.30\n");
                /* The answering side sends DIS once the control channel is up. CED has
                   no place here, so tell T.30 it is done. */
                if (s->last_tx_type[0] == T30_MODEM_CED)
                    t30_front_end_status(&s->t30, T30_FRONT_END_SEND_STEP_COMPLETE);
                /*endif*/
            }
            /*endif*/
            break;
        case SIG_STATUS_TRAINING_SUCCEEDED:
            /* B1 received: the primary channel data starts at the rate the MPh pair chose */
            if (v->rx.current_demodulator == V34_MODULATION_V34)
                v34_note_rates(s, v->rx.parms.bit_rate);
            /*endif*/
            break;
        case SIG_STATUS_CARRIER_DOWN:
            if (v->rx.current_demodulator == V34_MODULATION_CC)
            {
                /* The far end's control channel has gone quiet */
                s->v34_far_quiet = true;
            }
            /*endif*/
            break;
        case SIG_STATUS_TRAINING_FAILED:
            /* V.34 gave up on the line: the control channel could not be brought back, so
               no DCN can reach the far end. End the call now rather than wait minutes for
               T.30's timers. */
            if (s->v34_phase == FAX_V34_ACTIVE)
            {
                s->v34_end_reason = "control_channel_lost";
                hdlc_rx_put_bit(&s->modems.hdlc_rx, bit);
                t30_v34_abandon(&s->t30, T30_ERR_RETRYDCN);
                return;
            }
            /*endif*/
            break;
        }
        /*endswitch*/
        hdlc_rx_put_bit(&s->modems.hdlc_rx, bit);
        return;
    }
    /*endif*/
    if (s->v34_wait_ones  &&  v->rx.current_demodulator == V34_MODULATION_CC)
    {
        s->v34_ones_run = (bit)  ?  s->v34_ones_run + 1  :  0;
        if (s->v34_ones_run >= 40)
        {
            /* T.30 Annex F: the source is ready to send the image */
            span_log(&s->logging, SPAN_LOG_FLOW, "V.34 control channel ones seen. Going quiet for the primary channel\n");
            s->v34_wait_ones = false;
            v34_half_duplex_change_mode(v, V34_HALF_DUPLEX_PRIMARY_CHANNEL);
            return;
        }
        /*endif*/
    }
    /*endif*/
    hdlc_rx_put_bit(&s->modems.hdlc_rx, bit);
}
/*- End of function --------------------------------------------------------*/

static void v34_start(fax_state_t *s, bool source)
{
    v34_state_t *v;
    int baud_rate;
    int bit_rate;

    /* Offer the highest rates. The MPh exchange settles the rate actually used. */
    baud_rate = 3429;
    bit_rate = 33600;
    span_log(&s->logging, SPAN_LOG_FLOW, "Starting V.34 half-duplex as the %s, up to %d baud, %dbps\n", (source)  ?  "source"  :  "recipient", baud_rate, bit_rate);
    v = &s->modems.fast_modems.v34;
    v34_init(v, baud_rate, bit_rate, s->t30.calling_party, false, v34_get_bit, s, v34_put_bit, s);
    span_log_set_level(v34_get_logging_state(v), span_log_get_level(&s->logging));
    span_log_set_tag(v34_get_logging_state(v), (source)  ?  "V.34 source"  :  "V.34 recipient");
    span_log_set_message_handler(v34_get_logging_state(v), s->logging.span_message, s->logging.user_data);
    v34_half_duplex_change_mode(v, (source)  ?  V34_HALF_DUPLEX_SOURCE  :  V34_HALF_DUPLEX_RECIPIENT);
    s->modems.fast_modem = -1;
    s->v34_source = source;
    s->v8_v21_listen = false;
    s->v34_cc_up = false;
    s->v34_send_ones = false;
    s->v34_hold_hdlc = false;
    s->v34_last8 = 0x7E;
    s->v34_abort_bits = 0;
    s->v34_pause_samples = 0;
    s->v34_hdlc_ended = false;
    s->v34_wait_ones = false;
    s->v34_far_quiet = false;
    s->v34_last_tx_stage = -1;
    s->v34_preamble_bits = 0;
    hdlc_rx_init(&s->modems.hdlc_rx, false, true, 2, fax_modems_hdlc_accept, &s->modems);
    s->v34_phase = FAX_V34_ACTIVE;
    /* The modem runs from now on, whether or not T.30 has anything to send. After a CI
       (T.30 6.1.4) T.30 is waiting for a frame, and has no transmitter running. */
    s->modems.transmit = true;
    t30_set_v34_mode(&s->t30, true);
}
/*- End of function --------------------------------------------------------*/
#endif

#if defined(SPANDSP_SUPPORT_V34)
static void fax_hdlc_accept(void *user_data, const uint8_t *msg, int len, int ok)
{
    fax_state_t *s;

    s = span_container_of((t30_state_t *) user_data, fax_state_t, t30);
    if (s->v34_phase == FAX_V34_V8
        &&
        s->v8_v21_listen
        &&
        (len >= 0  ||  len == SIG_STATUS_FRAMING_OK))
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "V.21 HDLC heard during V.8\n");
        v34_fallback(s);
    }
    /*endif*/
    if (s->v34_phase == FAX_V34_OFF  &&  len >= 3  &&  ok)
    {
        if (s->v8_ci_listen)
        {
            /* The caller has answered our DIS at 300bit/s, so V.8 will not happen now */
            span_log(&s->logging, SPAN_LOG_FLOW, "No CI. Stopped listening for it\n");
            s->v8_ci_listen = false;
        }
        else if (s->t30.calling_party
                 &&
                 !s->v8_ci_tried
                 &&
                 s->v8_ci_on_dis
                 &&
                 (s->t30.supported_modems & T30_SUPPORT_V34HDX)
                 &&
                 s->t30.ecm_allowed
                 &&
                 len >= 4
                 &&
                 msg[2] == T30_DIS
                 &&
                 (msg[3] & 0x20))
        {
            /* T.30 6.1.4: a DIS with bit 6 (V.8 capabilities) set, while we are at
               300bit/s. Send CI to start V.8 again, and keep this DIS from T.30. If no
               ANSam comes, the answerer sends DIS again, and T.30 answers that one. */
            span_log(&s->logging, SPAN_LOG_FLOW, "DIS has the V.8 bit. Sending CI to start V.8 (T.30 6.1.4)\n");
            s->v8_ci_tried = true;
            v8_begin(s, true);
            return;
        }
        /*endif*/
    }
    /*endif*/
    t30_hdlc_accept(user_data, msg, len, ok);
}
/*- End of function --------------------------------------------------------*/
#endif

static void v8_handler(void *user_data, v8_parms_t *result)
{
    fax_state_t *s;

    s = (fax_state_t *) user_data;
    span_log(&s->logging, SPAN_LOG_FLOW, "V.8 report received - %d\n", result->status);
#if defined(SPANDSP_SUPPORT_V34)
    if (s->v34_phase == FAX_V34_OFF  &&  s->v8_ci_listen)
    {
        /* Acted on in fax_rx, once V.8 has returned */
        s->v8_ci_event = result->status;
        return;
    }
    /*endif*/
    if (s->v34_phase != FAX_V34_V8)
        return;
    /*endif*/
    switch (result->status)
    {
    case V8_STATUS_V8_OFFERED:
        /* Accept only what we can do */
        result->jm_cm.modulations &= (V8_MOD_V21 | V8_MOD_V27TER | V8_MOD_V29 | V8_MOD_V17 | V8_MOD_V34HDX);
        break;
    case V8_STATUS_V8_CALL:
        if ((result->jm_cm.modulations & V8_MOD_V34HDX)
            &&
            (result->jm_cm.call_function == V8_CALL_T30_TX  ||  result->jm_cm.call_function == V8_CALL_T30_RX))
        {
            /* The call function is the calling terminal's. If it will send, it is the source. */
            v34_start(s, (result->jm_cm.call_function == V8_CALL_T30_TX) == s->t30.calling_party);
        }
        else
        {
            v34_fallback(s);
        }
        /*endif*/
        break;
    case V8_STATUS_FAX_CNG_TONE_RECEIVED:
        /* A V.34 FAX machine sends CNG, and then CM once it hears ANSam (T.30 Annex F).
           V.8 keeps listening for CM, and times out if this is a FAX machine without V.8. */
        span_log(&s->logging, SPAN_LOG_FLOW, "CNG heard. Waiting for CM\n");
        break;
    case V8_STATUS_NON_V8_CALL:
    case V8_STATUS_FAILED:
        v34_fallback(s);
        break;
    }
    /*endswitch*/
#endif
}
/*- End of function --------------------------------------------------------*/

#if defined(SPANDSP_SUPPORT_V34)
static void v8_begin(fax_state_t *s, bool send_ci)
{
    v8_parms_t v8_parms;

    /* V.34 fax needs ECM (T.30 Annex F) */
    if (!(s->t30.supported_modems & T30_SUPPORT_V34HDX)  ||  !s->t30.ecm_allowed)
    {
        s->v34_phase = FAX_V34_OFF;
        return;
    }
    /*endif*/
    t30_set_v8_offered(&s->t30, true);
    /* The calling side says whether it will send or receive. It sends if it has a
       document to send. */
    memset(&v8_parms, 0, sizeof(v8_parms));
    v8_parms.modem_connect_tone = MODEM_CONNECT_TONES_ANSAM_PR;
    v8_parms.send_ci = send_ci;
    v8_parms.jm_cm.call_function = (s->t30.tx_file[0])  ?  V8_CALL_T30_TX  :  V8_CALL_T30_RX;
    v8_parms.jm_cm.modulations = V8_MOD_V21 | V8_MOD_V34HDX;
    if (s->t30.supported_modems & T30_SUPPORT_V27TER)
        v8_parms.jm_cm.modulations |= V8_MOD_V27TER;
    /*endif*/
    if (s->t30.supported_modems & T30_SUPPORT_V29)
        v8_parms.jm_cm.modulations |= V8_MOD_V29;
    /*endif*/
    if (s->t30.supported_modems & T30_SUPPORT_V17)
        v8_parms.jm_cm.modulations |= V8_MOD_V17;
    /*endif*/
    v8_parms.jm_cm.protocols = V8_PROTOCOL_NONE;
    v8_parms.jm_cm.pcm_modem_availability = 0;
    v8_parms.jm_cm.pstn_access = 0;
    v8_parms.jm_cm.nsf = -1;
    v8_parms.jm_cm.t66 = -1;
    /* No V.92 sequence before CM. A FAX answerer does not expect one. */
    v8_parms.v92 = -1;
    v8_restart(&s->v8, s->t30.calling_party, &v8_parms);
    span_log_set_level(v8_get_logging_state(&s->v8), span_log_get_level(&s->logging));
    span_log_set_message_handler(v8_get_logging_state(&s->v8), s->logging.span_message, s->logging.user_data);
    s->v8_tx_done = false;
    s->v34_phase = FAX_V34_V8;
    s->v8_wait_samples = 0;
    s->v8_v21_listen = false;
    if (s->t30.calling_party)
    {
        /* Recognise ANSam quickly and use the minimum Te, so CM starts while a short FAX
           ANSam is still on. */
        v8_set_fast_answer_tone(&s->v8, true, s->v8_cm_on_ans);
        hdlc_rx_init(&s->modems.hdlc_rx, false, true, HDLC_FRAMING_OK_THRESHOLD, fax_modems_hdlc_accept, &s->modems);
        fax_modems_start_slow_modem(&s->modems, FAX_MODEM_V21_RX);
        s->v8_v21_listen = true;
    }
    /*endif*/
    span_log(&s->logging, SPAN_LOG_FLOW, "Starting V.8%s, offering V.34 half-duplex\n", (send_ci)  ?  " with CI"  :  "");
}
/*- End of function --------------------------------------------------------*/

static void v8_ci_listen_start(fax_state_t *s)
{
    v8_parms_t v8_parms;

    /* Run V.8 as an answerer, but only its receiver, to spot a CI. Nothing is sent
       until one comes. DIS already has the V.8 bit: rebuilding DIS here would lose the
       bits T.30 has edited in since (such as ready to receive). */
    memset(&v8_parms, 0, sizeof(v8_parms));
    v8_parms.modem_connect_tone = MODEM_CONNECT_TONES_ANSAM_PR;
    v8_parms.jm_cm.call_function = V8_CALL_T30_RX;
    v8_parms.jm_cm.modulations = V8_MOD_V21 | V8_MOD_V34HDX;
    v8_parms.jm_cm.protocols = V8_PROTOCOL_NONE;
    v8_parms.jm_cm.nsf = -1;
    v8_parms.jm_cm.t66 = -1;
    v8_parms.v92 = -1;
    v8_restart(&s->v8, false, &v8_parms);
    s->v8_ci_listen = true;
    s->v8_ci_event = -1;
}
/*- End of function --------------------------------------------------------*/

static void v8_ci_listen_rx(fax_state_t *s, const int16_t amp[], int len)
{
    if (s->v8_ci_event != V8_STATUS_FAILED)
        v8_rx(&s->v8, amp, len);
    /*endif*/
    switch (s->v8_ci_event)
    {
    case -1:
        break;
    case V8_STATUS_CALL_FUNCTION_RECEIVED:
        /* T.30 6.1.4: CI while we wait for an answer to DIS. Send ANSam again, and
           do V.8. */
        span_log(&s->logging, SPAN_LOG_FLOW, "CI heard. Starting V.8 again with ANSam (T.30 6.1.4)\n");
        s->v8_ci_listen = false;
        s->v8_ci_answered = true;
        v8_begin(s, false);
        t30_v8_answer_again(&s->t30);
        break;
    case V8_STATUS_FAILED:
    case V8_STATUS_NON_V8_CALL:
        /* V.8's own CM time-out. Keep listening. */
        v8_ci_listen_start(s);
        break;
    default:
        s->v8_ci_event = -1;
        break;
    }
    /*endswitch*/
}
/*- End of function --------------------------------------------------------*/
#endif


static void hdlc_underflow_handler(void *user_data)
{
    t30_state_t *s;

    s = (t30_state_t *) user_data;
    t30_front_end_status(s, T30_FRONT_END_SEND_STEP_COMPLETE);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) fax_rx(fax_state_t *s, int16_t *amp, int len)
{
    int i;

#if defined(LOG_FAX_AUDIO)
    if (s->modems.audio_rx_log >= 0)
        write(s->modems.audio_rx_log, amp, len*sizeof(int16_t));
    /*endif*/
#endif
    for (i = 0;  i < len;  i++)
        amp[i] = dc_restore(&s->modems.dc_restore, amp[i]);
    /*endfor*/
#if defined(SPANDSP_SUPPORT_V34)
    if (s->v34_phase == FAX_V34_V8_PENDING)
        v8_begin(s, false);
    /*endif*/
    if (s->v34_phase == FAX_V34_OFF  &&  s->v8_ci_listen)
        v8_ci_listen_rx(s, amp, len);
    /*endif*/
    if (s->v34_phase == FAX_V34_V8  ||  (s->v34_phase == FAX_V34_ACTIVE  &&  !s->v8_tx_done))
    {
        if (s->v34_phase == FAX_V34_V8
            &&
            s->v8_v21_listen
            &&
            (s->v8.result.modem_connect_tone == MODEM_CONNECT_TONES_NONE  ||  s->v8.fast_answer_tone))
        {
            /* The calling side also listens for V.21, in case the far end is a FAX machine
               whose CED we missed. HDLC from it makes us drop V.8. */
            s->modems.rx_handler(s->modems.rx_user_data, amp, len);
            if (s->v34_phase != FAX_V34_V8)
            {
                t30_timer_update(&s->t30, len);
                return 0;
            }
            /*endif*/
        }
        /*endif*/
        v8_rx(&s->v8, amp, len);
        if (s->v34_phase == FAX_V34_V8
            &&
            s->t30.calling_party
            &&
            s->v8.result.modem_connect_tone == MODEM_CONNECT_TONES_NONE
            &&
            (s->v8_wait_samples += len) >= milliseconds_to_samples(6000))
        {
            /* No answer tone was heard. A V.8 answerer gives up on CM by now, and sends
               DIS with V.21. So does a FAX machine whose CED we missed. Listen for it. */
            span_log(&s->logging, SPAN_LOG_FLOW, "No V.8 answer tone heard\n");
            v34_fallback(s);
        }
        /*endif*/
        t30_timer_update(&s->t30, len);
        return 0;
    }
    /*endif*/
    if (s->v34_phase == FAX_V34_ACTIVE)
    {
        v34_rx(&s->modems.fast_modems.v34, amp, len);
        t30_timer_update(&s->t30, len);
        return 0;
    }
    /*endif*/
#endif
    if (s->modems.rx_handler)
        s->modems.rx_handler(s->modems.rx_user_data, amp, len);
    /*endif*/
    t30_timer_update(&s->t30, len);
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) fax_rx_fillin(fax_state_t *s, int len)
{
    /* To mitigate the effect of lost packets on a packet network we should
       try to sustain the status quo. If there is no receive modem running, keep
       things that way. If there is a receive modem running, try to sustain its
       operation, without causing a phase hop, or letting its adaptive functions
       diverge. */
#if defined(LOG_FAX_AUDIO)
    if (s->modems.audio_rx_log >= 0)
    {
        int i;
#if defined(_MSC_VER)
        int16_t *amp = (int16_t *) _alloca(sizeof(int16_t)*len);
#else
        int16_t amp[len];
#endif

        vec_zeroi16(amp, len);
        write(s->modems.audio_rx_log, amp, len*sizeof(int16_t));
    }
    /*endif*/
#endif
#if defined(SPANDSP_SUPPORT_V34)
    /* The V.34 receiver is not the rx handler, so the handler left there is stale. A fill-in
       gives V.34 nothing: for a late packet, whose samples all come later, that is right,
       and on the control channel a lost 20ms is a whole number of symbols. */
    if (s->v34_phase == FAX_V34_ACTIVE)
    {
        t30_timer_update(&s->t30, len);
        return 0;
    }
    /*endif*/
#endif
    /* Call the fillin function of the current modem (if there is one). */
    if (s->modems.rx_fillin_handler)
        s->modems.rx_fillin_handler(s->modems.rx_fillin_user_data, len);
    /*endif*/
    t30_timer_update(&s->t30, len);
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) fax_tx(fax_state_t *s, int16_t *amp, int max_len)
{
    int len;
#if defined(LOG_FAX_AUDIO)
    int required_len;

    required_len = max_len;
#endif
    len = 0;
#if defined(SPANDSP_SUPPORT_V34)
    if (s->v34_phase == FAX_V34_V8_PENDING)
        v8_begin(s, false);
    /*endif*/
    if (s->v34_phase == FAX_V34_V8  ||  (s->v34_phase == FAX_V34_ACTIVE  &&  !s->v8_tx_done))
    {
        if ((len = v8_tx(&s->v8, amp, max_len)) < max_len)
            s->v8_tx_done = true;
        /*endif*/
    }
    /*endif*/
    if (s->v34_phase == FAX_V34_ACTIVE  &&  s->v34_pause_samples > 0)
    {
        if ((s->v34_pause_samples -= max_len) <= 0)
        {
            s->v34_pause_samples = 0;
            t30_front_end_status(&s->t30, T30_FRONT_END_SEND_STEP_COMPLETE);
        }
        /*endif*/
    }
    /*endif*/
    if (s->v34_phase == FAX_V34_ACTIVE  &&  s->v8_tx_done)
    {
        if (s->modems.transmit)
            len += v34_tx(&s->modems.fast_modems.v34, &amp[len], max_len - len);
        /*endif*/
    }
    /*endif*/
    if (s->v34_phase == FAX_V34_V8  ||  s->v34_phase == FAX_V34_ACTIVE)
    {
        if (len < max_len)
        {
            memset(&amp[len], 0, (max_len - len)*sizeof(int16_t));
            len = max_len;
        }
        /*endif*/
#if defined(LOG_FAX_AUDIO)
        if (s->modems.audio_tx_log >= 0)
            write(s->modems.audio_tx_log, amp, len*sizeof(int16_t));
        /*endif*/
#endif
        return len;
    }
    /*endif*/
#endif
    while (s->modems.transmit  &&  (len += s->modems.tx_handler(s->modems.tx_user_data, &amp[len], max_len - len)) < max_len)
    {
        /* Allow for a change of tx handler within a block */
        if (fax_modems_set_next_tx_type(&s->modems)  &&  s->modems.current_tx_type != T30_MODEM_NONE  &&  s->modems.current_tx_type != T30_MODEM_DONE)
            t30_front_end_status(&s->t30, T30_FRONT_END_SEND_STEP_COMPLETE);
        /*endif*/
    }
    /*endwhile*/
    if (s->modems.transmit_on_idle)
    {
        /* Pad to the requested length with silence */
        memset(&amp[len], 0, (max_len - len)*sizeof(int16_t));
        len = max_len;
    }
    /*endif*/
#if defined(LOG_FAX_AUDIO)
    if (s->modems.audio_tx_log >= 0)
    {
        if (len < required_len)
            memset(&amp[len], 0, (required_len - len)*sizeof(int16_t));
        /*endif*/
        write(s->modems.audio_tx_log, amp, required_len*sizeof(int16_t));
    }
    /*endif*/
#endif
    return len;
}
/*- End of function --------------------------------------------------------*/

#if defined(SPANDSP_SUPPORT_SSLFAX)
static int fax_get_phase(void *user_data)
{
    t30_state_t *s = user_data;

    return s->phase;
}
/*- End of function --------------------------------------------------------*/
#endif

static void fax_set_rx_type(void *user_data, int type, int bit_rate, int short_train, int use_hdlc)
{
    fax_state_t *s;
    fax_modems_state_t *t;

    s = (fax_state_t *) user_data;
    t = &s->modems;
#if defined(SPANDSP_SUPPORT_SSLFAX)
    if (s->t30.sslfax.server  &&  type != T30_MODEM_DONE)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "Set fallback rx type %d%s\n", type, use_hdlc ? " (HDLC)" : "");
        fax_modems_set_rx_handler(t, (span_rx_handler_t) &sslfax_rx, &s->t30.sslfax, (span_rx_fillin_handler_t) NULL, &s->t30.sslfax);
        sslfax_setup(&s->t30.sslfax, t30_non_ecm_put, t30_non_ecm_get, t30_hdlc_accept, hdlc_underflow_handler, s->t30.sslfax.tx_use_hdlc, use_hdlc, fax_get_phase, &s->t30);
        t->rx_bit_rate = bit_rate;
        t->current_rx_type = type;
        if (use_hdlc)
        {
            t30_hdlc_accept(&s->t30, NULL, SIG_STATUS_CARRIER_UP, true);
            t30_hdlc_accept(&s->t30, NULL, SIG_STATUS_FRAMING_OK, true);
        }
        /*endif*/
        return;
    }
    /*endif*/
#endif
    span_log(&s->logging, SPAN_LOG_FLOW, "Set rx type %s (%d)\n", t30_modem_to_str(type), type);
#if defined(SPANDSP_SUPPORT_V34)
    if (s->v34_phase != FAX_V34_OFF)
    {
        s->last_rx_type[0] = type;
        s->last_rx_type[1] = bit_rate;
        s->last_rx_type[2] = short_train;
        s->last_rx_type[3] = use_hdlc;
        if (s->v34_phase == FAX_V34_V8_PENDING)
            goto not_v34;
        /*endif*/
        if (s->v34_phase == FAX_V34_ACTIVE)
        {
            switch (type)
            {
            case T30_MODEM_V17:
            case T30_MODEM_V27TER:
            case T30_MODEM_V29:
            case T30_MODEM_V34HDX:
                /* An image is to come. Wait for the source's ones on the control channel. */
                if (!s->v34_source)
                {
                    s->v34_wait_ones = true;
                    s->v34_ones_run = 0;
                }
                /*endif*/
                break;
            case T30_MODEM_DONE:
                span_log(&s->logging, SPAN_LOG_FLOW, "FAX exchange complete\n");
                break;
            }
            /*endswitch*/
        }
        /*endif*/
        return;
    }
    /*endif*/
not_v34:
#endif
    if (t->current_rx_type == type)
        return;
    /*endif*/
    t->current_rx_type = type;
    t->rx_bit_rate = bit_rate;
    hdlc_rx_init(&t->hdlc_rx, false, true, HDLC_FRAMING_OK_THRESHOLD, fax_modems_hdlc_accept, t);

    switch (type)
    {
    case T30_MODEM_V21:
        fax_modems_start_slow_modem(t, FAX_MODEM_V21_RX);
        break;
    case T30_MODEM_V17:
        fax_modems_start_fast_modem(t, FAX_MODEM_V17_RX, bit_rate, short_train, use_hdlc);
        break;
    case T30_MODEM_V27TER:
        fax_modems_start_fast_modem(t, FAX_MODEM_V27TER_RX, bit_rate, short_train, use_hdlc);
        break;
    case T30_MODEM_V29:
        fax_modems_start_fast_modem(t, FAX_MODEM_V29_RX, bit_rate, short_train, use_hdlc);
        break;
    case T30_MODEM_DONE:
        span_log(&s->logging, SPAN_LOG_FLOW, "FAX exchange complete\n");
        /* Fall through */
    default:
        fax_modems_set_rx_handler(t, (span_rx_handler_t) &span_dummy_rx, s, (span_rx_fillin_handler_t) &span_dummy_rx_fillin, s);
        break;
    }
    /*endswitch*/
}
/*- End of function --------------------------------------------------------*/

static void fax_set_tx_type(void *user_data, int type, int bit_rate, int short_train, int use_hdlc)
{
    fax_state_t *s;
    fax_modems_state_t *t;
    int tone;

    s = (fax_state_t *) user_data;
    t = &s->modems;
#if defined(SPANDSP_SUPPORT_SSLFAX)
    if (s->t30.sslfax.server  &&  type != T30_MODEM_DONE)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "Set fallback tx type %d%s\n", type, use_hdlc  ?  " (HDLC)"  :  "");
        fax_modems_set_tx_handler(t, (span_tx_handler_t) &sslfax_tx, &s->t30.sslfax);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) &sslfax_tx, &s->t30.sslfax);
        sslfax_setup(&s->t30.sslfax, t30_non_ecm_put, t30_non_ecm_get, t30_hdlc_accept, hdlc_underflow_handler, use_hdlc, s->t30.sslfax.rx_use_hdlc, fax_get_phase, &s->t30);
        t->transmit = true;
        t->tx_bit_rate = bit_rate;
        t->current_tx_type = type;
        return;
    }
    /*endif*/
#endif
    span_log(&s->logging, SPAN_LOG_FLOW, "Set tx type %s (%d)\n", t30_modem_to_str(type), type);
#if defined(SPANDSP_SUPPORT_V34)
    if (s->v34_phase != FAX_V34_OFF)
    {
        s->last_tx_type[0] = type;
        s->last_tx_type[1] = bit_rate;
        s->last_tx_type[2] = short_train;
        s->last_tx_type[3] = use_hdlc;
        if (s->v34_phase == FAX_V34_V8_PENDING)
            goto not_v34;
        /*endif*/
        if (s->v34_phase == FAX_V34_ACTIVE)
        {
            switch (type)
            {
            case T30_MODEM_V21:
                /* T.30 frames go on the control channel. If we are sending an image on the
                   primary channel, turn it off and go back to the control channel. As with
                   the other modems, start the HDLC transmitter afresh. */
                v34_hdlc_restart(s);
                t->transmit = true;
                s->v34_send_ones = false;
                if (s->v34_source  &&  s->modems.fast_modems.v34.tx.stage == V34_TX_STAGE_DATA)
                {
                    if (v34_half_duplex_change_mode(&s->modems.fast_modems.v34, V34_HALF_DUPLEX_CONTROL_CHANNEL) == 0)
                        s->v34_hold_hdlc = true;
                    /*endif*/
                }
                else if (!s->v34_source  &&  s->v34_cc_up)
                {
                    /* If the recipient is quiet, waiting for a primary channel which has
                       not come, this retrains the control channel so the frame can go.
                       Before the control channel has first come up (after a CI, T.30
                       may repeat DIS while phase 2 and 3 are still running) the frame
                       simply waits for it. */
                    v34_half_duplex_change_mode(&s->modems.fast_modems.v34, V34_HALF_DUPLEX_CONTROL_CHANNEL);
                }
                /*endif*/
                break;
            case T30_MODEM_V17:
            case T30_MODEM_V27TER:
            case T30_MODEM_V29:
            case T30_MODEM_V34HDX:
                /* Send an image. First send ones on the control channel, until the recipient
                   goes quiet (T.30 Annex F). */
                v34_hdlc_restart(s);
                t->transmit = true;
                if (s->v34_source)
                {
                    if (!use_hdlc)
                        span_log(&s->logging, SPAN_LOG_WARNING, "V.34 image without ECM\n");
                    /*endif*/
                    s->v34_send_ones = true;
                    s->v34_ones_sent = 0;
                    s->v34_far_quiet = false;
                }
                /*endif*/
                break;
            case T30_MODEM_PAUSE:
                /* The modem carries on, but T.30 needs to know when the pause is over */
                s->v34_pause_samples = milliseconds_to_samples(short_train);
                if (s->v34_pause_samples <= 0)
                    s->v34_pause_samples = 1;
                /*endif*/
                break;
            case T30_MODEM_DONE:
                span_log(&s->logging, SPAN_LOG_FLOW, "FAX exchange complete\n");
                t->transmit = false;
                break;
            default:
                /* The control channel keeps going between messages */
                break;
            }
            /*endswitch*/
        }
        /*endif*/
        return;
    }
    /*endif*/
not_v34:
#endif
    if (t->current_tx_type == type)
        return;
    /*endif*/
    switch (type)
    {
    case T30_MODEM_PAUSE:
        silence_gen_alter(&t->silence_gen, milliseconds_to_samples(short_train));
        fax_modems_set_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) NULL, NULL);
        t->transmit = true;
        break;
    case T30_MODEM_CED:
    case T30_MODEM_CNG:
        tone = (type == T30_MODEM_CED)  ?  FAX_MODEM_CED_TONE_TX  :  FAX_MODEM_CNG_TONE_TX;
        fax_modems_start_slow_modem(t, tone);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) NULL, NULL);
        t->transmit = true;
        break;
    case T30_MODEM_V21:
        fax_modems_start_slow_modem(t, FAX_MODEM_V21_TX);
        /* The spec says 1s +-15% of preamble. So, the minimum is 32 octets. */
        fax_modems_hdlc_tx_flags(t, 32);
        /* Pause before switching from phase C, as per T.30 5.3.2.2. If we omit this, the receiver
           might not see the carrier fall between the high speed and low speed sections. In practice,
           a 75ms gap before any V.21 transmission is harmless, adds little to the overall length of
           a call, and ensures the receiving end is ready. */
        silence_gen_alter(&t->silence_gen, milliseconds_to_samples(75));
        fax_modems_set_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) &fsk_tx, &t->v21_tx);
        t->transmit = true;
        break;
    case T30_MODEM_V17:
        silence_gen_alter(&t->silence_gen, milliseconds_to_samples(75));
        /* For any fast modem, set 200ms of preamble flags */
        fax_modems_hdlc_tx_flags(t, bit_rate/(8*5));
        fax_modems_start_fast_modem(t, FAX_MODEM_V17_TX, bit_rate, short_train, use_hdlc);
        fax_modems_set_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) &v17_tx, &t->fast_modems.v17_tx);
        t->transmit = true;
        break;
    case T30_MODEM_V27TER:
        silence_gen_alter(&t->silence_gen, milliseconds_to_samples(75));
        /* For any fast modem, set 200ms of preamble flags */
        fax_modems_hdlc_tx_flags(t, bit_rate/(8*5));
        fax_modems_start_fast_modem(t, FAX_MODEM_V27TER_TX, bit_rate, short_train, use_hdlc);
        fax_modems_set_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) &v27ter_tx, &t->fast_modems.v27ter_tx);
        t->transmit = true;
        break;
    case T30_MODEM_V29:
        silence_gen_alter(&t->silence_gen, milliseconds_to_samples(75));
        /* For any fast modem, set 200ms of preamble flags */
        fax_modems_hdlc_tx_flags(t, bit_rate/(8*5));
        fax_modems_start_fast_modem(t, FAX_MODEM_V29_TX, bit_rate, short_train, use_hdlc);
        fax_modems_set_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) &v29_tx, &t->fast_modems.v29_tx);
        t->transmit = true;
        break;
    case T30_MODEM_DONE:
        span_log(&s->logging, SPAN_LOG_FLOW, "FAX exchange complete\n");
        /* Fall through */
    default:
        silence_gen_alter(&t->silence_gen, 0);
        fax_modems_set_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) NULL, NULL);
        t->transmit = false;
        break;
    }
    /*endswitch*/
    t->tx_bit_rate = bit_rate;
    t->current_tx_type = type;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) fax_set_v8_cm_on_answer_tone(fax_state_t *s, bool on)
{
#if defined(SPANDSP_SUPPORT_V34)
    s->v8_cm_on_ans = on;
#else
    (void) s;
    (void) on;
#endif
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) fax_set_v8_ci_on_dis(fax_state_t *s, bool on)
{
#if defined(SPANDSP_SUPPORT_V34)
    s->v8_ci_on_dis = on;
#else
    (void) s;
    (void) on;
#endif
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) fax_set_transmit_on_idle(fax_state_t *s, int transmit_on_idle)
{
    s->modems.transmit_on_idle = transmit_on_idle;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) fax_set_tep_mode(fax_state_t *s, int use_tep)
{
    fax_modems_set_tep_mode(&s->modems, use_tep);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(t30_state_t *) fax_get_t30_state(fax_state_t *s)
{
    return &s->t30;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(logging_state_t *) fax_get_logging_state(fax_state_t *s)
{
    return &s->logging;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) fax_restart(fax_state_t *s, bool calling_party)
{
    v8_parms_t v8_parms;

    fax_modems_restart(&s->modems);
    v8_parms.modem_connect_tone = MODEM_CONNECT_TONES_ANSAM_PR;
    v8_parms.jm_cm.call_function = V8_CALL_T30_RX;
    v8_parms.jm_cm.modulations = V8_MOD_V21;
    if (s->t30.supported_modems & T30_SUPPORT_V27TER)
        v8_parms.jm_cm.modulations |= V8_MOD_V27TER;
    /*endif*/
    if (s->t30.supported_modems & T30_SUPPORT_V29)
        v8_parms.jm_cm.modulations |= V8_MOD_V29;
    /*endif*/
    if (s->t30.supported_modems & T30_SUPPORT_V17)
        v8_parms.jm_cm.modulations |= V8_MOD_V17;
    /*endif*/
    if (s->t30.supported_modems & T30_SUPPORT_V34HDX)
        v8_parms.jm_cm.modulations |= V8_MOD_V34HDX;
    /*endif*/
    v8_parms.jm_cm.protocols = V8_PROTOCOL_NONE;
    v8_parms.jm_cm.pcm_modem_availability = 0;
    v8_parms.jm_cm.pstn_access = 0;
    v8_parms.jm_cm.nsf = -1;
    v8_parms.jm_cm.t66 = -1;
    /* No V.92 sequence before CM. A FAX answerer does not expect one. */
    v8_parms.v92 = -1;
    v8_restart(&s->v8, calling_party, &v8_parms);
#if defined(SPANDSP_SUPPORT_V34)
    /* With V.34 support, V.8 starts when the line is first used, as the call function
       depends on whether there is a document to send */
    s->v34_phase = FAX_V34_V8_PENDING;
    s->v34_data_rate = 0;
    s->v34_control_rate = 0;
    s->v34_prev_bad = -1;
    s->v34_floor_fails = 0;
    s->v34_floor_pprs = 0;
    s->v34_b1_retry_used = false;
    s->v34_end_reason = NULL;
    s->v8_tx_done = false;
    s->v8_ci_tried = false;
    s->v8_ci_listen = false;
    s->v8_ci_answered = false;
    s->v8_ci_event = -1;
    t30_set_v34_mode(&s->t30, false);
#endif
    t30_restart(&s->t30, calling_party);
#if defined(LOG_FAX_AUDIO)
    {
        char buf[100 + 1];
        struct tm *tm;
        time_t now;

        time(&now);
        tm = localtime(&now);
        sprintf(buf,
                "/tmp/fax-rx-audio-%p-%02d%02d%02d%02d%02d%02d",
                s,
                tm->tm_year%100,
                tm->tm_mon + 1,
                tm->tm_mday,
                tm->tm_hour,
                tm->tm_min,
                tm->tm_sec);
        s->modems.audio_rx_log = open(buf, O_CREAT | O_TRUNC | O_WRONLY, 0666);
        sprintf(buf,
                "/tmp/fax-tx-audio-%p-%02d%02d%02d%02d%02d%02d",
                s,
                tm->tm_year%100,
                tm->tm_mon + 1,
                tm->tm_mday,
                tm->tm_hour,
                tm->tm_min,
                tm->tm_sec);
        s->modems.audio_tx_log = open(buf, O_CREAT | O_TRUNC | O_WRONLY, 0666);
    }
#endif
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(const char *) fax_get_v34_end_reason(fax_state_t *s)
{
#if defined(SPANDSP_SUPPORT_V34)
    return s->v34_end_reason;
#else
    return NULL;
#endif
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(bool) fax_get_v34_rates(fax_state_t *s, int *data_rate, int *control_rate)
{
    int data;
    int control;

    data = 0;
    control = 0;
#if defined(SPANDSP_SUPPORT_V34)
    data = s->v34_data_rate;
    control = s->v34_control_rate;
    if (data == 0  &&  s->v34_phase == FAX_V34_ACTIVE)
    {
        v34_state_t *v;

        /* No page yet: the rate the MPh exchange chose, once both MPh are known */
        v = &s->modems.fast_modems.v34;
        if (v->rx.mph.max_data_rate > 0  &&  v->rx.local_mph.max_data_rate > 0)
        {
            data = 2400*v34_choose_hdx_rate(&v->rx.local_mph, &v->rx.mph);
            control = v34_cc_rate(v);
        }
        /*endif*/
    }
    /*endif*/
#else
    (void) s;
#endif
    if (data_rate)
        *data_rate = data;
    /*endif*/
    if (control_rate)
        *control_rate = control;
    /*endif*/
    return data > 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(size_t) fax_state_size(void)
{
    return sizeof(fax_state_t);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(fax_state_t *) fax_init(fax_state_t *s, bool calling_party)
{
    v8_parms_t v8_parms;

    if (s == NULL)
    {
        if ((s = (fax_state_t *) span_alloc(sizeof(*s))) == NULL)
            return NULL;
        /*endif*/
    }
    /*endif*/
    memset(s, 0, sizeof(*s));
    span_log_init(&s->logging, SPAN_LOG_NONE, NULL);
    span_log_set_protocol(&s->logging, "FAX");
    fax_modems_init(&s->modems,
                    false,
#if defined(SPANDSP_SUPPORT_V34)
                    fax_hdlc_accept,
#else
                    t30_hdlc_accept,
#endif
                    hdlc_underflow_handler,
                    t30_non_ecm_put_bit,
                    t30_non_ecm_get_bit,
                    tone_detected,
                    &s->t30);
    t30_init(&s->t30,
             calling_party,
             fax_set_rx_type,
             (void *) s,
             fax_set_tx_type,
             (void *) s,
             fax_modems_hdlc_tx_frame,
             (void *) &s->modems);
    t30_set_supported_modems(&s->t30, T30_SUPPORT_V27TER | T30_SUPPORT_V29 | T30_SUPPORT_V17);
    v8_parms.modem_connect_tone = MODEM_CONNECT_TONES_ANSAM_PR;
    v8_parms.jm_cm.call_function = V8_CALL_T30_RX;
    v8_parms.jm_cm.modulations = V8_MOD_V21;
    if (s->t30.supported_modems & T30_SUPPORT_V27TER)
        v8_parms.jm_cm.modulations |= V8_MOD_V27TER;
    /*endif*/
    if (s->t30.supported_modems & T30_SUPPORT_V29)
        v8_parms.jm_cm.modulations |= V8_MOD_V29;
    /*endif*/
    if (s->t30.supported_modems & T30_SUPPORT_V17)
        v8_parms.jm_cm.modulations |= V8_MOD_V17;
    /*endif*/
    if (s->t30.supported_modems & T30_SUPPORT_V34HDX)
        v8_parms.jm_cm.modulations |= V8_MOD_V34HDX;
    /*endif*/
    v8_parms.jm_cm.protocols = V8_PROTOCOL_NONE;
    v8_parms.jm_cm.pcm_modem_availability = 0;
    v8_parms.jm_cm.pstn_access = 0;
    v8_parms.jm_cm.nsf = -1;
    v8_parms.jm_cm.t66 = -1;
    /* No V.92 sequence before CM. A FAX answerer does not expect one. */
    v8_parms.v92 = -1;
    v8_init(&s->v8, calling_party, &v8_parms, v8_handler, s);
#if defined(SPANDSP_SUPPORT_V34)
    t30_set_v34_pps_handler(&s->t30, v34_pps_policy, s);
#endif
    fax_restart(s, calling_party);
    return s;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) fax_release(fax_state_t *s)
{
    t30_release(&s->t30);
    v8_release(&s->v8);
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) fax_free(fax_state_t *s)
{
    fax_release(s);
    span_free(s);
    return 0;
}
/*- End of function --------------------------------------------------------*/
/*- End of file ------------------------------------------------------------*/
