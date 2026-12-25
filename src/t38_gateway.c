//#define LOG_FAX_AUDIO
/*
 * SpanDSP - a series of DSP components for telephony
 *
 * t38_gateway.c - A T.38 gateway, less the packet exchange part
 *
 * Written by Steve Underwood <steveu@coppice.org>
 *
 * Copyright (C) 2005, 2006, 2007, 2008 Steve Underwood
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
#include <fcntl.h>
#include <time.h>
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
#if defined(LOG_FAX_AUDIO)
#include <unistd.h>
#endif
#include <tiffio.h>

#include "spandsp/telephony.h"
#include "spandsp/alloc.h"
#include "spandsp/logging.h"
#include "spandsp/queue.h"
#include "spandsp/vector_int.h"
#include "spandsp/dc_restore.h"
#include "spandsp/bit_operations.h"
#include "spandsp/power_meter.h"
#include "spandsp/complex.h"
#include "spandsp/modem_echo.h"
#include "spandsp/tone_detect.h"
#include "spandsp/tone_generate.h"
#include "spandsp/async.h"
#include "spandsp/crc.h"
#include "spandsp/hdlc.h"
#include "spandsp/ssl_fax.h"
#include "spandsp/silence_gen.h"
#include "spandsp/fsk.h"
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
#include "spandsp/v8.h"
#include "spandsp/super_tone_rx.h"
#include "spandsp/modem_connect_tones.h"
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
#include "spandsp/t30_logging.h"
#include "spandsp/fax_modems.h"
#include "spandsp/t38_core.h"
#include "spandsp/t38_non_ecm_buffer.h"
#include "spandsp/t38_gateway.h"

#include "spandsp/private/logging.h"
#include "spandsp/private/ssl_fax.h"
#include "spandsp/private/modem_echo.h"
#include "spandsp/private/silence_gen.h"
#include "spandsp/private/power_meter.h"
#include "spandsp/private/fsk.h"
#include "spandsp/private/godard.h"
#if defined(SPANDSP_SUPPORT_V34)
#include "spandsp/private/bitstream.h"
#include "spandsp/private/v34.h"
#endif
#include "spandsp/private/v17tx.h"
#include "spandsp/private/v17rx.h"
#include "spandsp/private/v27ter_tx.h"
#include "spandsp/private/v27ter_rx.h"
#include "spandsp/private/v29tx.h"
#include "spandsp/private/v29rx.h"
#include "spandsp/private/modem_connect_tones.h"
#include "spandsp/private/v8.h"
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
#include "spandsp/private/t38_core.h"
#include "spandsp/private/t38_non_ecm_buffer.h"
#include "spandsp/private/t38_gateway.h"

#if defined(SPANDSP_SUPPORT_V34)
#include "v34_local.h"
#endif

/*! The number of bytes which must be in the audio to T.38 HDLC buffer before we start
    outputting them as IFP messages. */
#define HDLC_START_BUFFER_LEVEL                 8

/*! The number of transmissions of indicator IFP packets */
#define INDICATOR_TX_COUNT                      3
/*! The number of transmissions of data IFP packets */
#define DATA_TX_COUNT                           1
/*! The number of transmissions of terminating data IFP packets */
#define DATA_END_TX_COUNT                       3

/*! The number of consecutive flags to declare HDLC framing is OK. */
#define HDLC_FRAMING_OK_THRESHOLD               5

#define HDLC_TRAMISSION_LAG_OCTETS              2

enum
{
    DISBIT1 = 0x01,
    DISBIT2 = 0x02,
    DISBIT3 = 0x04,
    DISBIT4 = 0x08,
    DISBIT5 = 0x10,
    DISBIT6 = 0x20,
    DISBIT7 = 0x40,
    DISBIT8 = 0x80
};

enum
{
    HDLC_FLAG_FINISHED = 0x01,
    HDLC_FLAG_CORRUPT_CRC = 0x02,
    HDLC_FLAG_PROCEED_WITH_OUTPUT = 0x04,
    HDLC_FLAG_MISSING_DATA = 0x08
};

enum
{
    FLAG_INDICATOR = 0x100,
    FLAG_DATA = 0x200
};

enum
{
    TIMED_MODE_STARTUP = 0,
    TIMED_MODE_IDLE,
    TIMED_MODE_TCF_PREDICTABLE_MODEM_START_FAST_MODEM_ANNOUNCED,
    TIMED_MODE_TCF_PREDICTABLE_MODEM_START_FAST_MODEM_SEEN,
    TIMED_MODE_TCF_PREDICTABLE_MODEM_START_PAST_V21_MODEM,
    TIMED_MODE_TCF_PREDICTABLE_MODEM_START_BEGIN,
};

static int restart_rx_modem(t38_gateway_state_t *s);
static int process_rx_indicator(t38_core_state_t *t, void *user_data, int indicator);
static void hdlc_underflow_handler(void *user_data);
static void to_t38_buffer_init(t38_gateway_to_t38_state_t *s);
static void t38_hdlc_rx_put_bit(hdlc_rx_state_t *t, int new_bit);
static void non_ecm_put_bit(void *user_data, int bit);
static void non_ecm_remove_fill_and_put_bit(void *user_data, int bit);
static void non_ecm_push_residue(t38_gateway_state_t *s);
static void tone_detected(void *user_data, int tone, int level, int delay);
static void set_octets_per_data_packet(t38_gateway_state_t *s, int bit_rate);

#if defined(SPANDSP_SUPPORT_V34)
/* V.8 and V.34 half-duplex relay (T.38 version 3, clause 10, and T.30 Annex F).

   On the audio side the gateway runs V.8, and then the V.34 half-duplex modem: the control
   channel carries the T.30 frames, and the primary channel the ECM image frames. On the
   T.38 side, V.8 goes as cm-message and jm-message, the control channel as v34-CC-1200 data
   and the primary channel as v34-pri-ch data, each announced by its indicator. The primary
   channel rate goes as v34-pri-rate.

   The audio V.34 modem never runs faster than the T.38 side announced. Our own audio rate
   goes to the T.38 side whenever it is known or changes (with a v34-CC-retrain indicator
   for a change), so a T.38 source never outruns the audio side.

   If either side cannot do V.34 (T.38 version below 3, no V.34 or no ECM here, no CM or JM,
   or a JM without V.34), the call carries on through the ordinary V.17/V.29/V.27ter relay. */
enum
{
    GW_V34_UNCHECKED = 0,
    /* No V.8 or V.34 relay on this call */
    GW_V34_OFF,
    /* A V.8 calling side listens for ANSam on the audio side */
    GW_V34_WATCH,
    /* ANSam heard. The V.8 caller waits for the T.38 side's CM, then sends CM */
    GW_V34_V8_CALLER,
    /* The T.38 side sent ANSam. The V.8 answerer sends ANSam, and answers CM once the T.38
       side's JM is in */
    GW_V34_V8_ANSWERER,
    /* V.34 half-duplex runs on the audio side */
    GW_V34_ACTIVE
};

enum
{
    GW_PENDING_NONE = 0,
    /* Image frames from T.38 wait. Ones on the control channel first. */
    GW_PENDING_ONES,
    /* A control frame from T.38 waits. The primary channel ends first. */
    GW_PENDING_CC
};

enum
{
    GW_CH_CC = 0,
    GW_CH_PRI = 1
};

#define GW_V34_WATCH_TIME_MS        15000
#define GW_V34_CM_WAIT_MS           4000
#define GW_V34_JM_WAIT_MS           3000
#define GW_V34_ONES_FOR_PRIMARY     40
#define GW_V34_REPEAT_UNANSWERED_MS 3500
#define GW_V34_REPEAT_AFTER_ANSWER_MS   2000

static bool v34_relay_possible(t38_gateway_state_t *s)
{
    return ((s->core.supported_modems & T30_SUPPORT_V34HDX)
            &&
            s->core.ecm_allowed
            &&
            s->t38x.t38.t38_version >= 3);
}
/*- End of function --------------------------------------------------------*/

static int v34_gw_modulations(t38_gateway_state_t *s)
{
    int mods;

    mods = V8_MOD_V21 | V8_MOD_V34HDX;
    if ((s->core.supported_modems & T30_SUPPORT_V27TER))
        mods |= V8_MOD_V27TER;
    /*endif*/
    if ((s->core.supported_modems & T30_SUPPORT_V29))
        mods |= V8_MOD_V29;
    /*endif*/
    if ((s->core.supported_modems & T30_SUPPORT_V17))
        mods |= V8_MOD_V17;
    /*endif*/
    return mods;
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_v8_handler(void *user_data, v8_parms_t *result);

static void v34_gw_v8_restart(t38_gateway_state_t *s, bool calling)
{
    t38_gateway_v34_state_t *g;
    v8_parms_t parms;

    g = &s->core.v34;
    memset(&parms, 0, sizeof(parms));
    parms.gateway_mode = true;
    parms.modem_connect_tone = MODEM_CONNECT_TONES_ANSAM_PR;
    parms.send_ci = false;
    parms.v92 = -1;
    parms.jm_cm.call_function = V8_CALL_T30_TX;
    parms.jm_cm.modulations = v34_gw_modulations(s);
    parms.jm_cm.protocols = V8_PROTOCOL_NONE;
    parms.jm_cm.pcm_modem_availability = 0;
    parms.jm_cm.pstn_access = 0;
    parms.jm_cm.nsf = -1;
    parms.jm_cm.t66 = -1;
    v8_init(&g->v8, calling, &parms, v34_gw_v8_handler, s);
    span_log_set_level(v8_get_logging_state(&g->v8), span_log_get_level(&s->logging));
    span_log_set_message_handler(v8_get_logging_state(&g->v8), s->logging.span_message, s->logging.user_data);
    g->calling = calling;
    g->v8_tx_done = false;
    g->v8_waiting = false;
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_check(t38_gateway_state_t *s)
{
    t38_gateway_v34_state_t *g;

    g = &s->core.v34;
    if (g->phase != GW_V34_UNCHECKED)
        return;
    /*endif*/
    if (!v34_relay_possible(s))
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "No V.34 relay (T.38 version %d, V.34 %s, ECM %s)\n",
                 s->t38x.t38.t38_version,
                 (s->core.supported_modems & T30_SUPPORT_V34HDX)  ?  "on"  :  "off",
                 (s->core.ecm_allowed)  ?  "on"  :  "off");
        g->phase = GW_V34_OFF;
        return;
    }
    /*endif*/
    /* Listen for ANSam, in case we are calling a V.8 answerer. If the T.38 side sends ANSam
       instead, we become the answerer. */
    v34_gw_v8_restart(s, true);
    g->phase = GW_V34_WATCH;
    g->watch_timer = milliseconds_to_samples(GW_V34_WATCH_TIME_MS);
    span_log(&s->logging, SPAN_LOG_FLOW, "V.34 relay possible. Listening for ANSam\n");
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_send_v8(t38_gateway_state_t *s, int field_type, const char *msg)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: %s %s to T.38\n", (field_type == T38_FIELD_CM_MESSAGE)  ?  "cm-message"  :  "jm-message", msg);
    if (t38_core_send_data(&s->t38x.t38, T38_DATA_V8, field_type, (const uint8_t *) msg, strlen(msg), T38_PACKET_CATEGORY_CONTROL_DATA_END) < 0)
        span_log(&s->logging, SPAN_LOG_WARNING, "T.38 send failed\n");
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_announce_rate(t38_gateway_state_t *s, int bit_rate, bool retrain)
{
    t38_gateway_v34_state_t *g;
    char buf[12];

    g = &s->core.v34;
    if (bit_rate <= 0  ||  bit_rate == g->announced_rate)
        return;
    /*endif*/
    if (retrain)
    {
        /* A rate change: the control channel retrained (T.38 10.3.6) */
        t38_core_send_indicator(&s->t38x.t38, T38_IND_V34_CC_RETRAIN);
        g->t38_tx_indicator = T38_IND_V34_CC_RETRAIN;
    }
    /*endif*/
    /* v34-pri-rate: three IA5 digits, in units of 100 bits/s */
    snprintf(buf, sizeof(buf), "%03d", bit_rate/100);
    span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: v34-pri-rate %dbps to T.38%s\n", bit_rate, (retrain)  ?  " (retrain)"  :  "");
    if (t38_core_send_data(&s->t38x.t38, T38_DATA_V34_PRI_RATE, T38_FIELD_V34RATE, (const uint8_t *) buf, 3, T38_PACKET_CATEGORY_CONTROL_DATA_END) < 0)
        span_log(&s->logging, SPAN_LOG_WARNING, "T.38 send failed\n");
    /*endif*/
    g->announced_rate = bit_rate;
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_t38_channel(t38_gateway_state_t *s, int data_type)
{
    t38_gateway_v34_state_t *g;
    int ind;

    /* Announce the channel the next data belongs to, if it changes */
    g = &s->core.v34;
    ind = (data_type == T38_DATA_V34_PRI_CH)  ?  T38_IND_V34_PRI_CHANNEL  :  T38_IND_V34_CNTL_CHANNEL_1200;
    if (g->t38_tx_indicator != ind)
    {
        t38_core_send_indicator(&s->t38x.t38, ind);
        g->t38_tx_indicator = ind;
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static int v34_gw_audio_rate(t38_gateway_state_t *s)
{
    v34_state_t *v;

    /* The half-duplex primary channel rate both ends' MPh agreed */
    v = &s->audio.modems.fast_modems.v34;
    if (v->rx.hdx_rate_in_use > 0)
        return 2400*v->rx.hdx_rate_in_use;
    /*endif*/
    /* Before the primary channel starts, both MPh sequences say what it will be */
    if (v->rx.local_mph.max_data_rate > 0  &&  v->rx.mph.max_data_rate > 0)
        return 2400*v34_choose_hdx_rate(&v->rx.local_mph, &v->rx.mph);
    /*endif*/
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_apply_t38_rate(t38_gateway_state_t *s)
{
    t38_gateway_v34_state_t *g;
    v34_state_t *v;
    int n;

    /* Never let the audio side run faster than the T.38 side can take. While V.34 runs, a lower
       rate applies at the next primary channel resync (the recipient asks for it with PPh). */
    g = &s->core.v34;
    if (g->phase != GW_V34_ACTIVE  ||  g->t38_rate <= 0)
        return;
    /*endif*/
    v = &s->audio.modems.fast_modems.v34;
    n = g->t38_rate/2400;
    if (n < 1)
        n = 1;
    /*endif*/
    if (v->rx.hdx_rate_limit <= 0  ||  n < v->rx.hdx_rate_limit)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: audio primary channel limited to %dbps by the T.38 side\n", 2400*n);
        v->rx.hdx_rate_limit = n;
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_purge_queue(t38_gateway_state_t *s)
{
    t38_gateway_hdlc_state_t *u;
    int i;
    int dt;

    /* Drop any V.34 frames or indicators still queued for the audio side */
    u = &s->core.hdlc_to_modem;
    for (i = u->out;  i != u->in;  i = (i + 1)%T38_TX_HDLC_BUFS)
    {
        dt = u->buf[i].contents & 0xFF;
        if (((u->buf[i].contents & FLAG_DATA)  &&  (dt == T38_DATA_V34_CC_1200  ||  dt == T38_DATA_V34_PRI_CH))
            ||
            ((u->buf[i].contents & FLAG_INDICATOR)  &&  (dt == T38_IND_V34_CNTL_CHANNEL_1200  ||  dt == T38_IND_V34_PRI_CHANNEL  ||  dt == T38_IND_V34_CC_RETRAIN)))
        {
            /* Make it a harmless no-signal indicator */
            u->buf[i].contents = (T38_IND_NO_SIGNAL | FLAG_INDICATOR);
            u->buf[i].len = 0;
            u->buf[i].flags = 0;
        }
        /*endif*/
    }
    /*endfor*/
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_fallback(t38_gateway_state_t *s, const char *why)
{
    t38_gateway_v34_state_t *g;
    int prev;

    g = &s->core.v34;
    prev = g->phase;
    span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: no V.34 relay (%s). Carrying on with the V.17, V.29 and V.27ter relay\n", why);
    g->phase = GW_V34_OFF;
    g->v8_timer = 0;
    g->v8_waiting = false;
    v34_gw_purge_queue(s);
    if (prev == GW_V34_V8_ANSWERER  ||  prev == GW_V34_ACTIVE)
    {
        /* The audio receiver was ours. Go back to the ordinary one. */
        restart_rx_modem(s);
    }
    /*endif*/
    if (prev == GW_V34_V8_ANSWERER  ||  (prev == GW_V34_V8_CALLER  &&  g->v8.proceed))
    {
        /* Our V.8 transmission stops. Let whatever the T.38 side queued go out. */
        silence_gen_set(&s->audio.modems.silence_gen, 0);
        fax_modems_set_tx_handler(&s->audio.modems, (span_tx_handler_t) &silence_gen, &s->audio.modems.silence_gen);
        fax_modems_set_next_tx_handler(&s->audio.modems, (span_tx_handler_t) NULL, NULL);
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_set_rx_channel(t38_gateway_state_t *s, int channel)
{
    t38_gateway_v34_state_t *g;
    hdlc_rx_state_t *t;

    g = &s->core.v34;
    t = &s->audio.modems.hdlc_rx;
    /* A fresh HDLC receiver for each channel. A frame cut off at the change is lost, as it
       would be at any carrier change. */
    t->raw_bit_stream = 0;
    t->len = 0;
    t->num_bits = 0;
    t->flags_seen = 0;
    t->framing_ok_announced = false;
    to_t38_buffer_init(&s->core.to_t38);
    s->core.to_t38.crc = 0xFFFF;
    g->rx_channel = channel;
    if (channel == GW_CH_PRI)
    {
        s->t38x.current_tx_data_type = T38_DATA_V34_PRI_CH;
        set_octets_per_data_packet(s, (v34_gw_audio_rate(s) > 0)  ?  v34_gw_audio_rate(s)  :  33600);
    }
    else
    {
        s->t38x.current_tx_data_type = T38_DATA_V34_CC_1200;
        set_octets_per_data_packet(s, 1200);
    }
    /*endif*/
    g->ones_run = 0;
}
/*- End of function --------------------------------------------------------*/

/* Take the next whole frame for the audio side, consuming indicators on the way */
static t38_gateway_hdlc_buf_t *v34_gw_peek_frame(t38_gateway_state_t *s, int *channel)
{
    t38_gateway_hdlc_state_t *u;
    t38_gateway_hdlc_buf_t *b;
    int dt;

    u = &s->core.hdlc_to_modem;
    while (u->out != u->in)
    {
        b = &u->buf[u->out];
        dt = b->contents & 0xFF;
        if ((b->contents & FLAG_DATA)  &&  (b->flags & HDLC_FLAG_FINISHED)  &&  (dt == T38_DATA_V34_CC_1200  ||  dt == T38_DATA_V34_PRI_CH))
        {
            *channel = (dt == T38_DATA_V34_PRI_CH)  ?  GW_CH_PRI  :  GW_CH_CC;
            return b;
        }
        /*endif*/
        if ((b->contents & FLAG_DATA)  &&  !(b->flags & HDLC_FLAG_FINISHED))
            return NULL;
        /*endif*/
        /* An indicator, or something which is not V.34. The channel follows from the data. */
        b->len = 0;
        b->flags = 0;
        b->contents = 0;
        if (++u->out >= T38_TX_HDLC_BUFS)
            u->out = 0;
        /*endif*/
    }
    /*endwhile*/
    return NULL;
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_consume_frame(t38_gateway_state_t *s)
{
    t38_gateway_hdlc_state_t *u;

    u = &s->core.hdlc_to_modem;
    u->buf[u->out].len = 0;
    u->buf[u->out].flags = 0;
    u->buf[u->out].contents = 0;
    if (++u->out >= T38_TX_HDLC_BUFS)
        u->out = 0;
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_tidy_queue(t38_gateway_state_t *s)
{
    t38_gateway_hdlc_state_t *u;
    int i;
    int last_final;
    int prev_final;
    int dt;
    int dropped;

    /* The audio control channel is starting for the first time. The T.38 side may have
       repeated a message (e.g. DIS) while the audio modems trained. Keep only the most
       recent whole message, or the audio side would hear several answers to one question. */
    u = &s->core.hdlc_to_modem;
    last_final = -1;
    prev_final = -1;
    for (i = u->out;  i != u->in;  i = (i + 1)%T38_TX_HDLC_BUFS)
    {
        dt = u->buf[i].contents & 0xFF;
        if ((u->buf[i].contents & FLAG_DATA)
            &&
            dt == T38_DATA_V34_CC_1200
            &&
            (u->buf[i].flags & HDLC_FLAG_FINISHED)
            &&
            u->buf[i].len >= 2
            &&
            (u->buf[i].buf[1] & 0x10))
        {
            prev_final = last_final;
            last_final = i;
        }
        /*endif*/
    }
    /*endfor*/
    if (prev_final < 0)
        return;
    /*endif*/
    dropped = 0;
    while (u->out != prev_final)
    {
        v34_gw_consume_frame(s);
        dropped++;
    }
    /*endwhile*/
    v34_gw_consume_frame(s);
    dropped++;
    span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: dropped %d queued entries repeated by the T.38 side while the audio side trained\n", dropped);
}
/*- End of function --------------------------------------------------------*/

static bool v34_gw_drop_repeat(t38_gateway_state_t *s, t38_gateway_hdlc_buf_t *b)
{
    t38_gateway_v34_state_t *g;
    bool final;

    /* The T.38 side repeats a command when its T4 runs out. Through the gateway the audio
       side's answer can take longer than that: the audio modems turn the line around, and
       at a lower audio rate the image backs up. The V.34 control channel is full duplex, so
       a repeat reaches the audio side after it has answered, or while it is answering, and
       it answers twice. The T.38 side then sees an answer it does not expect. Drop a
       message which starts like the last one, if the audio side has sent nothing since that
       one went (it is still working on it), or if it is a phase B message the audio side has
       only just answered. A repeat after that goes through, in case the first was really
       lost. */
    g = &s->core.v34;
    final = (b->len >= 2  &&  (b->buf[1] & 0x10));
    if (g->dropping)
    {
        /* The rest of a repeated message */
        if (final)
            g->dropping = false;
        /*endif*/
        v34_gw_consume_frame(s);
        return true;
    }
    /*endif*/
    /* Too short to be a T.30 message. Let it through. */
    if (b->len < 3)
        return false;
    /*endif*/
    if (g->last_first_len <= 0  ||  b->len != g->last_first_len  ||  memcmp(b->buf, g->last_first, b->len) != 0)
        return false;
    /*endif*/
    if (g->answered)
    {
        /* Only the phase B messages (DIS, DTC, DCS and the frames before them) are repeated
           this way. A response (MCF, CFR...), or a PPS after PPR, can rightly be the same
           as the last one. */
        switch (b->buf[2])
        {
        case T30_NSF:
        case T30_CSI:
        case T30_DIS:
        case T30_NSC:
        case T30_CIG:
        case T30_DTC:
        case T30_TSI:
        case T30_TSI | 1:
        case T30_NSS:
        case T30_NSS | 1:
        case T30_DCS:
        case T30_DCS | 1:
            break;
        default:
            return false;
        }
        /*endswitch*/
        if (g->samples - g->answer_time >= milliseconds_to_samples(GW_V34_REPEAT_AFTER_ANSWER_MS))
            return false;
        /*endif*/
    }
    else
    {
        if (g->samples - g->last_first_time >= milliseconds_to_samples(GW_V34_REPEAT_UNANSWERED_MS))
            return false;
        /*endif*/
    }
    /*endif*/
    span_log(&s->logging,
             SPAN_LOG_FLOW,
             "V34GW: dropped a repeated %s message from T.38. The audio side %s\n",
             t30_frametype(b->buf[2]),
             (g->answered)  ?  "has just answered it"  :  "is still answering it");
    g->repeats_dropped++;
    g->dropping = !final;
    v34_gw_consume_frame(s);
    return true;
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_next_frame(t38_gateway_state_t *s)
{
    t38_gateway_v34_state_t *g;
    t38_gateway_hdlc_buf_t *b;
    int channel;

    g = &s->core.v34;
    if ((b = v34_gw_peek_frame(s, &channel)) == NULL)
        return;
    /*endif*/
    if (channel == g->tx_channel)
    {
        if (channel == GW_CH_CC)
        {
            if (!g->in_group)
            {
                if (v34_gw_drop_repeat(s, b))
                    return;
                /*endif*/
                /* The first frame of a message. Remember it, to spot a repeat. */
                memcpy(g->last_first, b->buf, b->len);
                g->last_first_len = b->len;
                g->last_first_time = g->samples;
                g->answered = false;
            }
            /*endif*/
            g->in_group = !(b->len >= 2  &&  (b->buf[1] & 0x10));
        }
        /*endif*/
        hdlc_tx_frame(&g->hdlc_tx, b->buf, b->len);
        if ((b->flags & HDLC_FLAG_CORRUPT_CRC))
            hdlc_tx_corrupt_frame(&g->hdlc_tx);
        /*endif*/
        g->frames[0][channel]++;
        if (channel == GW_CH_CC  &&  b->len >= 3)
            span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: %s to audio on the control channel\n", t30_frametype(b->buf[2]));
        /*endif*/
        v34_gw_consume_frame(s);
        return;
    }
    /*endif*/
    if (channel == GW_CH_PRI)
    {
        if (!g->source)
        {
            span_log(&s->logging, SPAN_LOG_WARNING, "V34GW: primary channel data from T.38, but the audio side sends the image. Dropped\n");
            v34_gw_consume_frame(s);
            return;
        }
        /*endif*/
        /* T.30 Annex F: ones on the control channel until the recipient is quiet, then the
           primary channel */
        g->pending = GW_PENDING_ONES;
        return;
    }
    /*endif*/
    /* A control channel frame, while we send the primary channel. The image is over. */
    g->pending = GW_PENDING_CC;
}
/*- End of function --------------------------------------------------------*/

static int v34_gw_get_bit(void *user_data)
{
    t38_gateway_state_t *s;
    t38_gateway_v34_state_t *g;
    v34_state_t *v;
    int bit;

    s = (t38_gateway_state_t *) user_data;
    g = &s->core.v34;
    v = &s->audio.modems.fast_modems.v34;
    if (v->tx.stage != g->last_tx_stage)
    {
        g->last_tx_stage = v->tx.stage;
        if (v->tx.stage == V34_TX_STAGE_HDX_CC_DATA  ||  v->tx.stage == V34_TX_STAGE_DATA)
        {
            /* The start of control channel or primary channel data. T.30 Annex F asks for at
               least 2 flags before the first frame on the control channel. */
            g->hold_hdlc = false;
            g->cc_requested = false;
            g->pending = GW_PENDING_NONE;
            g->last8 = 0;
            g->tx_channel = (v->tx.stage == V34_TX_STAGE_DATA)  ?  GW_CH_PRI  :  GW_CH_CC;
            hdlc_tx_init(&g->hdlc_tx, false, 2, false, NULL, NULL);
            hdlc_tx_flags(&g->hdlc_tx, (g->tx_channel == GW_CH_CC)  ?  4  :  20);
            if (g->tx_channel == GW_CH_CC  &&  !g->tx_cc_started)
            {
                g->tx_cc_started = true;
                v34_gw_tidy_queue(s);
            }
            /*endif*/
        }
        /*endif*/
    }
    /*endif*/
    if (g->hold_hdlc)
    {
        /* The primary channel finishes its mapping frame before it turns off */
        return 1;
    }
    /*endif*/
    if (v->tx.stage != V34_TX_STAGE_HDX_CC_DATA  &&  v->tx.stage != V34_TX_STAGE_DATA)
        return 1;
    /*endif*/
    if (g->send_ones)
    {
        if (v->tx.stage != V34_TX_STAGE_HDX_CC_DATA)
            return 1;
        /*endif*/
        g->ones_sent++;
        if ((g->far_quiet  &&  g->ones_sent >= GW_V34_ONES_FOR_PRIMARY)  ||  g->ones_sent >= 4000)
        {
            span_log(&s->logging,
                     SPAN_LOG_FLOW,
                     (g->far_quiet)  ?  "V34GW: recipient quiet after %d ones. Starting the primary channel\n"  :  "V34GW: recipient not heard to stop after %d ones. Starting the primary channel anyway\n",
                     g->ones_sent);
            g->send_ones = false;
            g->hold_hdlc = true;
            v34_half_duplex_change_mode(v, V34_HALF_DUPLEX_PRIMARY_CHANNEL);
        }
        /*endif*/
        return 1;
    }
    /*endif*/
    if (g->hdlc_tx.len == 0  &&  g->pending == GW_PENDING_NONE)
        v34_gw_next_frame(s);
    /*endif*/
    if (g->pending != GW_PENDING_NONE  &&  g->hdlc_tx.len == 0  &&  (g->last8 & 0xFF) == 0x7E)
    {
        /* The HDLC stream breaks only at the end of a flag */
        if (g->pending == GW_PENDING_ONES)
        {
            /* T.30 Annex F: ones on the control channel until the recipient is quiet, then
               the primary channel */
            span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: image from T.38. Ones on the control channel\n");
            g->send_ones = true;
            g->ones_sent = 0;
        }
        else
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: control frame from T.38. Ending the primary channel\n");
            if (v34_half_duplex_change_mode(v, V34_HALF_DUPLEX_CONTROL_CHANNEL) == 0)
                g->hold_hdlc = true;
            /*endif*/
        }
        /*endif*/
        g->pending = GW_PENDING_NONE;
        g->last8 = 0;
        return 1;
    }
    /*endif*/
    if ((bit = hdlc_tx_get_bit(&g->hdlc_tx)) < 0)
        bit = 1;
    /*endif*/
    g->last8 = (g->last8 << 1) | bit;
    return bit;
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_put_bit(void *user_data, int bit)
{
    t38_gateway_state_t *s;
    t38_gateway_v34_state_t *g;
    v34_state_t *v;

    s = (t38_gateway_state_t *) user_data;
    g = &s->core.v34;
    v = &s->audio.modems.fast_modems.v34;
    if (bit < 0)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: audio V.34 rx status is %s (%d)\n", signal_status_to_str(bit), bit);
        switch (bit)
        {
        case SIG_STATUS_CARRIER_UP:
            /* The control channel is up (E seen), at the start or after a resync */
            g->far_quiet = false;
            if (!g->cc_up)
                g->cc_up = true;
            /*endif*/
            span_log(&s->logging,
                     SPAN_LOG_FLOW,
                     "V34GW: audio control channel up, primary channel %dbps (in use %d, our MPh %d, far MPh %d)\n",
                     v34_gw_audio_rate(s),
                     2400*v->rx.hdx_rate_in_use,
                     2400*v->rx.local_mph.max_data_rate,
                     2400*v->rx.mph.max_data_rate);
            if (g->rx_pri  ||  g->rx_channel != GW_CH_CC)
            {
                g->rx_pri = false;
                v34_gw_set_rx_channel(s, GW_CH_CC);
            }
            /*endif*/
            /* Tell the T.38 side the audio primary channel rate, so a T.38 source does not send
               faster than the audio side can carry the image */
            v34_gw_announce_rate(s, v34_gw_audio_rate(s), g->announced_rate > 0);
            break;
        case SIG_STATUS_CARRIER_DOWN:
            if (v->rx.current_demodulator == V34_MODULATION_CC)
            {
                /* The far end's control channel has gone quiet */
                g->far_quiet = true;
            }
            else if (g->rx_pri)
            {
                span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: audio primary channel ended\n");
                g->rx_pri = false;
                v34_gw_set_rx_channel(s, GW_CH_CC);
            }
            /*endif*/
            break;
        case SIG_STATUS_TRAINING_SUCCEEDED:
            /* The primary channel is up (B1 received). The image follows. */
            span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: audio primary channel up at %dbps\n", v34_gw_audio_rate(s));
            g->rx_pri = true;
            v34_gw_set_rx_channel(s, GW_CH_PRI);
            v34_gw_t38_channel(s, T38_DATA_V34_PRI_CH);
            v34_gw_announce_rate(s, v34_gw_audio_rate(s), g->announced_rate > 0);
            break;
        case SIG_STATUS_TRAINING_FAILED:
            span_log(&s->logging, SPAN_LOG_WARNING, "V34GW: audio V.34 training failed\n");
            break;
        }
        /*endswitch*/
        return;
    }
    /*endif*/
    if (!g->source  &&  !g->rx_pri  &&  v->rx.current_demodulator == V34_MODULATION_CC)
    {
        /* T.30 Annex F: the source sends ones on the control channel before the image */
        g->ones_run = (bit)  ?  g->ones_run + 1  :  0;
        if (g->ones_run == GW_V34_ONES_FOR_PRIMARY)
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: audio control channel ones seen. Going quiet for the primary channel\n");
            if (v34_half_duplex_change_mode(v, V34_HALF_DUPLEX_PRIMARY_CHANNEL) != 0)
                g->ones_run = 0;
            /*endif*/
            return;
        }
        /*endif*/
    }
    /*endif*/
    t38_hdlc_rx_put_bit(&s->audio.modems.hdlc_rx, bit);
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_start(t38_gateway_state_t *s, bool source)
{
    t38_gateway_v34_state_t *g;
    v34_state_t *v;
    int bit_rate;

    g = &s->core.v34;
    bit_rate = 33600;
    if (g->t38_rate > 0  &&  g->t38_rate < bit_rate)
        bit_rate = g->t38_rate;
    /*endif*/
    bit_rate = (bit_rate/2400)*2400;
    if (bit_rate < 2400)
        bit_rate = 2400;
    /*endif*/
    span_log(&s->logging,
             SPAN_LOG_FLOW,
             "V34GW: starting V.34 half-duplex on the audio side as the %s %s, up to %dbps\n",
             (g->calling)  ?  "calling"  :  "answering",
             (source)  ?  "source"  :  "recipient",
             bit_rate);
    v = &s->audio.modems.fast_modems.v34;
    v34_init(v, 3429, bit_rate, g->calling, false, v34_gw_get_bit, s, v34_gw_put_bit, s);
    span_log_set_level(v34_get_logging_state(v), span_log_get_level(&s->logging));
    span_log_set_tag(v34_get_logging_state(v), (source)  ?  "V.34 GW source"  :  "V.34 GW recipient");
    span_log_set_message_handler(v34_get_logging_state(v), s->logging.span_message, s->logging.user_data);
    v34_half_duplex_change_mode(v, (source)  ?  V34_HALF_DUPLEX_SOURCE  :  V34_HALF_DUPLEX_RECIPIENT);
    g->phase = GW_V34_ACTIVE;
    g->source = source;
    g->cc_up = false;
    g->tx_cc_started = false;
    g->rx_pri = false;
    g->send_ones = false;
    g->hold_hdlc = false;
    g->far_quiet = false;
    g->cc_requested = false;
    g->last_tx_stage = -1;
    g->tx_channel = GW_CH_CC;
    g->t38_tx_indicator = -1;
    g->pending = GW_PENDING_NONE;
    g->last8 = 0;
    g->start_rate = bit_rate;
    hdlc_tx_init(&g->hdlc_tx, false, 2, false, NULL, NULL);
    /* Our own HDLC receiver. The control channel starts with only a couple of flags. */
    hdlc_rx_init(&s->audio.modems.hdlc_rx, false, true, 2, NULL, s);
    v34_gw_set_rx_channel(s, GW_CH_CC);
    s->core.ecm_mode = true;
    s->core.image_data_mode = true;
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_v8_handler(void *user_data, v8_parms_t *result)
{
    t38_gateway_state_t *s;
    t38_gateway_v34_state_t *g;
    int cf;

    s = (t38_gateway_state_t *) user_data;
    g = &s->core.v34;
    span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: V.8 %s\n", v8_status_to_str(result->status));
    cf = result->jm_cm.call_function;
    switch (result->status)
    {
    case V8_STATUS_V8_OFFERED:
        /* CM from the audio side caller. Our answerer waits (gateway mode) for the T.38 side's JM. */
        if (g->phase != GW_V34_V8_ANSWERER)
            break;
        /*endif*/
        v8_log_supported_modulations(&g->v8, result->jm_cm.modulations);
        if ((result->jm_cm.modulations & V8_MOD_V34HDX)  &&  (cf == V8_CALL_T30_TX  ||  cf == V8_CALL_T30_RX))
        {
            /* Profile 3 is a V.34 and G3 sending terminal, 4 a receiving one */
            v34_gw_send_v8(s, T38_FIELD_CM_MESSAGE, (cf == V8_CALL_T30_TX)  ?  "3"  :  "4");
            result->jm_cm.modulations &= v34_gw_modulations(s);
            g->v8_waiting = true;
            g->v8_timer = milliseconds_to_samples(GW_V34_JM_WAIT_MS);
        }
        else
        {
            /* Not V.34 FAX. Answer at once without V.34; the T.38 side times out on CM. */
            result->jm_cm.modulations &= (v34_gw_modulations(s) & ~V8_MOD_V34HDX);
            g->v8.proceed = true;
        }
        /*endif*/
        break;
    case V8_STATUS_V8_CALL:
        if ((result->jm_cm.modulations & V8_MOD_V34HDX)  &&  (cf == V8_CALL_T30_TX  ||  cf == V8_CALL_T30_RX))
        {
            if (g->calling)
            {
                /* JM from the audio answerer. Accept on the T.38 side, with our rate limit. */
                v34_gw_send_v8(s, T38_FIELD_JM_MESSAGE, "A0");
            }
            /*endif*/
            /* The call function is the calling terminal's. If it sends, it is the source. */
            v34_gw_start(s, (cf == V8_CALL_T30_TX) == g->calling);
            if (g->calling)
            {
                /* We answer for the audio side on T.38: the highest rate we will run */
                v34_gw_announce_rate(s, g->start_rate, false);
            }
            /*endif*/
        }
        else
        {
            if (g->calling  &&  g->t38_cm_profile)
                v34_gw_send_v8(s, T38_FIELD_JM_MESSAGE, "N0");
            /*endif*/
            v34_gw_fallback(s, "V.8 agreed no V.34");
        }
        /*endif*/
        break;
    case V8_STATUS_FAX_CNG_TONE_RECEIVED:
        break;
    case V8_STATUS_NON_V8_CALL:
    case V8_STATUS_FAILED:
        if (g->phase == GW_V34_WATCH)
        {
            /* A plain answer tone (CED). Nothing to relay. */
            g->phase = GW_V34_OFF;
            span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: answer tone without V.8\n");
            break;
        }
        /*endif*/
        if (g->calling  &&  g->t38_cm_profile)
            v34_gw_send_v8(s, T38_FIELD_JM_MESSAGE, "N0");
        /*endif*/
        v34_gw_fallback(s, (result->status == V8_STATUS_FAILED)  ?  "V.8 failed"  :  "not a V.8 call");
        break;
    }
    /*endswitch*/
}
/*- End of function --------------------------------------------------------*/

/* The T.38 side sent the v8-ansam indicator. Returns true if we answer with V.8. */
static bool v34_gw_ansam_from_t38(t38_gateway_state_t *s)
{
    t38_gateway_v34_state_t *g;

    g = &s->core.v34;
    v34_gw_check(s);
    if (g->phase != GW_V34_WATCH)
        return false;
    /*endif*/
    span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: v8-ansam from T.38. V.8 answerer on the audio side\n");
    v34_gw_v8_restart(s, false);
    g->phase = GW_V34_V8_ANSWERER;
    return true;
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_rx_v8_message(t38_gateway_state_t *s, int field_type, const uint8_t *buf, int len)
{
    t38_gateway_v34_state_t *g;
    int p;

    g = &s->core.v34;
    switch (field_type)
    {
    case T38_FIELD_CM_MESSAGE:
        if (len < 1  ||  g->phase != GW_V34_V8_CALLER  ||  g->t38_cm_profile)
            break;
        /*endif*/
        p = buf[0];
        g->t38_cm_profile = p;
        g->v8_timer = 0;
        if (p >= '3'  &&  p <= '6')
        {
            /* Send this CM on the audio side. Profiles 3 and 5 send, 4 and 6 receive. */
            g->v8.result.jm_cm.call_function = (p == '3'  ||  p == '5')  ?  V8_CALL_T30_TX  :  V8_CALL_T30_RX;
            g->v8.result.jm_cm.modulations = v34_gw_modulations(s);
            g->v8.proceed = true;
            span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: CM for the audio side (%s)\n", v8_call_function_to_str(g->v8.result.jm_cm.call_function));
        }
        else
        {
            v34_gw_send_v8(s, T38_FIELD_JM_MESSAGE, "N1");
            g->phase = GW_V34_OFF;
            span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: CM profile without V.34. No V.8 on the audio side\n");
        }
        /*endif*/
        break;
    case T38_FIELD_JM_MESSAGE:
        if (len < 1  ||  g->phase != GW_V34_V8_ANSWERER  ||  !g->v8_waiting)
            break;
        /*endif*/
        g->v8_waiting = false;
        g->v8_timer = 0;
        if (buf[0] != 'A')
            g->v8.result.jm_cm.modulations &= ~V8_MOD_V34HDX;
        /*endif*/
        g->v8.proceed = true;
        break;
    }
    /*endswitch*/
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_rx_rate(t38_gateway_state_t *s, int bit_rate)
{
    t38_gateway_v34_state_t *g;

    g = &s->core.v34;
    if (bit_rate <= 0)
        return;
    /*endif*/
    if (g->t38_rate <= 0  ||  bit_rate < g->t38_rate)
        g->t38_rate = bit_rate;
    /*endif*/
    v34_gw_apply_t38_rate(s);
}
/*- End of function --------------------------------------------------------*/

/* A T.38 indicator. Returns true if the V.34 relay has dealt with it. */
static bool v34_gw_rx_indicator(t38_gateway_state_t *s, int indicator)
{
    t38_gateway_v34_state_t *g;

    g = &s->core.v34;
    switch (indicator)
    {
    case T38_IND_V21_PREAMBLE:
        /* The T.38 side went on with V.21. V.8 is over. */
        if (g->phase == GW_V34_V8_ANSWERER  ||  g->phase == GW_V34_V8_CALLER)
            v34_gw_fallback(s, "V.21 from T.38");
        else if (g->phase == GW_V34_WATCH)
            g->phase = GW_V34_OFF;
        /*endif*/
        break;
    case T38_IND_V34_CC_RETRAIN:
        span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: v34-CC-retrain from T.38. A new rate follows\n");
        break;
    }
    /*endswitch*/
    /* While V.34 runs, the relay takes the channel from the data, and has no use for an
       indicator. It must not reach the ordinary modem handling. */
    return (g->phase == GW_V34_ACTIVE);
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_saw_control_frame(t38_gateway_state_t *s)
{
    t38_gateway_v34_state_t *g;

    /* A T.30 frame on V.21. Whatever V.8 was doing, the call is ordinary G3 now. */
    g = &s->core.v34;
    if (g->phase == GW_V34_WATCH)
        g->phase = GW_V34_OFF;
    else if (g->phase == GW_V34_V8_ANSWERER  ||  g->phase == GW_V34_V8_CALLER)
        v34_gw_fallback(s, "T.30 on V.21");
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void v34_gw_timers(t38_gateway_state_t *s, int len)
{
    t38_gateway_v34_state_t *g;

    g = &s->core.v34;
    if (g->phase == GW_V34_WATCH  &&  (g->watch_timer -= len) <= 0)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: no ANSam heard. Stopped listening\n");
        g->phase = GW_V34_OFF;
    }
    /*endif*/
    if (g->v8_timer > 0  &&  (g->v8_timer -= len) <= 0)
    {
        g->v8_timer = 0;
        if (g->phase == GW_V34_V8_ANSWERER  &&  g->v8_waiting)
        {
            /* No JM from the T.38 side. Answer the audio side without V.34. */
            span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: no jm-message from T.38. Answering CM without V.34\n");
            g->v8_waiting = false;
            g->v8.result.jm_cm.modulations &= ~V8_MOD_V34HDX;
            g->v8.proceed = true;
        }
        else if (g->phase == GW_V34_V8_CALLER  &&  !g->v8.proceed)
        {
            /* No CM from the T.38 side. The audio answerer will give up on V.8 by itself. */
            span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: no cm-message from T.38\n");
            g->phase = GW_V34_OFF;
        }
        /*endif*/
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

/* The tone detector only names ANSam/ after three phase reversal cycles. The
   answerer's CM wait starts with its ANSam, and the CM has to come back
   through both sides of the gateway, so we cannot wait that long. 2100Hz
   with the 15Hz AM, lasting through one phase reversal, can only be ANSam or
   ANSam/, and T.38 has one indicator for both. */
static bool v34_gw_early_ansam(const modem_connect_tones_rx_state_t *t)
{
    if (!t->tone_on  ||  t->good_cycles < 2)
        return false;
    /*endif*/
    return (t->am_level*15/256 > t->channel_level  ||  t->am_env_level*15.0f/256.0f > t->nb_level);
}
/*- End of function --------------------------------------------------------*/

/* Returns true if the V.34 relay took the audio */
static bool v34_gw_rx(t38_gateway_state_t *s, int16_t amp[], int len)
{
    t38_gateway_v34_state_t *g;

    g = &s->core.v34;
    v34_gw_check(s);
    v34_gw_timers(s, len);
    switch (g->phase)
    {
    case GW_V34_WATCH:
        v8_rx(&g->v8, amp, len);
        if (g->phase == GW_V34_WATCH
            &&
            !g->ansam_sent
            &&
            (g->v8.result.modem_connect_tone == MODEM_CONNECT_TONES_ANSAM
             ||
             g->v8.result.modem_connect_tone == MODEM_CONNECT_TONES_ANSAM_PR
             ||
             v34_gw_early_ansam(&g->v8.ansam_rx)))
        {
            /* ANSam from the audio side answerer. Pass it on, and wait for the T.38 side's CM. */
            span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: ANSam heard on the audio side. v8-ansam to T.38\n");
            g->ansam_sent = true;
            t38_core_send_indicator(&s->t38x.t38, T38_IND_V8_ANSAM);
            g->phase = GW_V34_V8_CALLER;
            g->v8_timer = milliseconds_to_samples(GW_V34_CM_WAIT_MS);
        }
        /*endif*/
        /* The ordinary receiver carries on too */
        return false;
    case GW_V34_V8_CALLER:
        v8_rx(&g->v8, amp, len);
        /* The answerer might give up on V.8, and send DIS. Keep listening for it. */
        return (g->phase == GW_V34_ACTIVE);
    case GW_V34_V8_ANSWERER:
        v8_rx(&g->v8, amp, len);
        return true;
    case GW_V34_ACTIVE:
        v34_rx(&s->audio.modems.fast_modems.v34, amp, len);
        return true;
    }
    /*endswitch*/
    return false;
}
/*- End of function --------------------------------------------------------*/

static bool v34_gw_rx_fillin(t38_gateway_state_t *s, int len)
{
    t38_gateway_v34_state_t *g;

    g = &s->core.v34;
    v34_gw_timers(s, len);
    if (g->phase == GW_V34_ACTIVE)
    {
        v34_rx_fillin(&s->audio.modems.fast_modems.v34, len);
        return true;
    }
    /*endif*/
    return (g->phase == GW_V34_V8_ANSWERER);
}
/*- End of function --------------------------------------------------------*/

/* Returns true if the V.34 relay made the audio */
static bool v34_gw_tx(t38_gateway_state_t *s, int16_t amp[], int max_len, int *lenp)
{
    t38_gateway_v34_state_t *g;
    v34_state_t *v;
    t38_gateway_hdlc_buf_t *b;
    int len;
    int channel;

    g = &s->core.v34;
    v34_gw_check(s);
    g->samples += max_len;
    len = 0;
    switch (g->phase)
    {
    case GW_V34_V8_CALLER:
        if (!g->v8.proceed)
            return false;
        /*endif*/
        /* Fall through */
    case GW_V34_V8_ANSWERER:
        len = v8_tx(&g->v8, amp, max_len);
        break;
    case GW_V34_ACTIVE:
        v = &s->audio.modems.fast_modems.v34;
        if (!g->v8_tx_done)
        {
            if ((len = v8_tx(&g->v8, amp, max_len)) < max_len)
                g->v8_tx_done = true;
            /*endif*/
        }
        /*endif*/
        if (!g->source
            &&
            g->cc_up
            &&
            !g->rx_pri
            &&
            !g->cc_requested
            &&
            v->tx.current_modulator == V34_MODULATION_SILENCE
            &&
            v->rx.current_demodulator == V34_MODULATION_V34
            &&
            (b = v34_gw_peek_frame(s, &channel))
            &&
            channel == GW_CH_CC)
        {
            /* The recipient went quiet for a primary channel which has not come, and the
               T.38 side has something to say. Retrain the control channel (V.34/12.8). */
            span_log(&s->logging, SPAN_LOG_FLOW, "V34GW: control frame from T.38 while waiting for the primary channel\n");
            g->cc_requested = true;
            v34_half_duplex_change_mode(v, V34_HALF_DUPLEX_CONTROL_CHANNEL);
        }
        /*endif*/
        if (g->v8_tx_done)
            len += v34_tx(v, &amp[len], max_len - len);
        /*endif*/
        break;
    default:
        return false;
    }
    /*endswitch*/
    if (len < max_len)
    {
        vec_zeroi16(&amp[len], max_len - len);
        len = max_len;
    }
    /*endif*/
    *lenp = len;
    return true;
}
/*- End of function --------------------------------------------------------*/
#endif

static __inline__ bool is_control_data_type(int data_type)
{
    return (data_type == T38_DATA_V21  ||  data_type == T38_DATA_V34_CC_1200);
}
/*- End of function --------------------------------------------------------*/

static __inline__ bool is_v34_data_type(int data_type)
{
    return (data_type == T38_DATA_V34_CC_1200  ||  data_type == T38_DATA_V34_PRI_CH);
}
/*- End of function --------------------------------------------------------*/

static void tone_detected(void *user_data, int tone, int level, int delay)
{
    t38_gateway_state_t *s;

    s = (t38_gateway_state_t *) user_data;
    span_log(&s->logging, SPAN_LOG_FLOW, "%s detected (%ddBm0)\n", modem_connect_tone_to_str(tone), level);
}
/*- End of function --------------------------------------------------------*/

static void hdlc_underflow_handler(void *user_data)
{
    t38_gateway_state_t *s;
    t38_gateway_hdlc_state_t *t;

    s = (t38_gateway_state_t *) user_data;
    t = &s->core.hdlc_to_modem;
    span_log(&s->logging, SPAN_LOG_FLOW, "HDLC underflow at %d\n", t->out);
    /* If the current HDLC buffer is not at the HDLC_FLAG_PROCEED_WITH_OUTPUT stage, this
       underflow must be an end of preamble condition. */
    if ((t->buf[t->out].flags & HDLC_FLAG_PROCEED_WITH_OUTPUT))
    {
        t->buf[t->out].len = 0;
        t->buf[t->out].flags = 0;
        t->buf[t->out].contents = 0;
        if (++t->out >= T38_TX_HDLC_BUFS)
            t->out = 0;
        /*endif*/
        span_log(&s->logging, SPAN_LOG_FLOW, "HDLC next is 0x%X\n", t->buf[t->out].contents);
        if ((t->buf[t->out].contents & FLAG_INDICATOR))
        {
            /* The next thing in the queue is an indicator, so we need to stop this modem. */
            span_log(&s->logging, SPAN_LOG_FLOW, "HDLC shutdown\n");
            hdlc_tx_frame(&s->audio.modems.hdlc_tx, NULL, 0);
        }
        else if ((t->buf[t->out].contents & FLAG_DATA))
        {
            /* Check if we should start sending the next frame */
            if ((t->buf[t->out].flags & HDLC_FLAG_PROCEED_WITH_OUTPUT))
            {
                /* This frame is ready to go, and uses the same modem we are running now. So, send
                   whatever we have. This might or might not be an entire frame. */
                span_log(&s->logging, SPAN_LOG_FLOW, "HDLC start next frame\n");
                hdlc_tx_frame(&s->audio.modems.hdlc_tx, t->buf[t->out].buf, t->buf[t->out].len);
                if ((t->buf[t->out].flags & HDLC_FLAG_CORRUPT_CRC))
                    hdlc_tx_corrupt_frame(&s->audio.modems.hdlc_tx);
                /*endif*/
            }
            /*endif*/
        }
        /*endif*/
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static int set_next_tx_type(t38_gateway_state_t *s)
{
    int indicator;
    fax_modems_state_t *t;
    t38_gateway_hdlc_state_t *u;
    bool short_train;
    bool use_hdlc;

    t = &s->audio.modems;
    t38_non_ecm_buffer_report_output_status(&s->core.non_ecm_to_modem, &s->logging);
    if (t->next_tx_handler)
    {
        /* There is a handler queued, so that is the next one. */
        fax_modems_set_tx_handler(t, t->next_tx_handler, t->next_tx_user_data);
        fax_modems_set_next_tx_handler(t, NULL, NULL);
        if (t->tx_handler == (span_tx_handler_t) &silence_gen
            ||
            t->tx_handler == (span_tx_handler_t) &tone_gen)
        {
            fax_modems_set_rx_active(t, true);
        }
        else
        {
            fax_modems_set_rx_active(t, false);
        }
        /*endif*/
        return true;
    }
    /*endif*/
    u = &s->core.hdlc_to_modem;
    if (u->in == u->out)
        return false;
    /*endif*/
    if ((u->buf[u->out].contents & FLAG_INDICATOR) == 0)
        return false;
    /*endif*/
    indicator = (u->buf[u->out].contents & 0xFF);
    u->buf[u->out].len = 0;
    u->buf[u->out].flags = 0;
    u->buf[u->out].contents = 0;
    if (++u->out >= T38_TX_HDLC_BUFS)
        u->out = 0;
    /*endif*/
    span_log(&s->logging, SPAN_LOG_FLOW, "Changing to %s\n", t38_indicator_to_str(indicator));
    if (s->core.image_data_mode  &&  s->core.ecm_mode)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "HDLC mode\n");
        hdlc_tx_init(&t->hdlc_tx, false, 2, true, hdlc_underflow_handler, s);
        fax_modems_set_get_bit(t, (span_get_bit_func_t) hdlc_tx_get_bit, &t->hdlc_tx);
        use_hdlc = true;
    }
    else
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "Non-ECM mode\n");
        fax_modems_set_get_bit(t, (span_get_bit_func_t) t38_non_ecm_buffer_get_bit, &s->core.non_ecm_to_modem);
        use_hdlc = false;
    }
    /*endif*/
    switch (indicator)
    {
    case T38_IND_NO_SIGNAL:
        t->tx_bit_rate = 0;
        /* Impose 75ms minimum on transmitted silence */
        //silence_gen_set(&t->silence_gen, milliseconds_to_samples(75));
        fax_modems_set_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) NULL, NULL);
        fax_modems_set_rx_active(t, true);
        break;
    case T38_IND_CNG:
        t->tx_bit_rate = 0;
        fax_modems_start_slow_modem(t, FAX_MODEM_CNG_TONE_TX);
        silence_gen_set(&t->silence_gen, 0);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
        fax_modems_set_rx_active(t, true);
        break;
    case T38_IND_CED:
        t->tx_bit_rate = 0;
        fax_modems_start_slow_modem(t, FAX_MODEM_CED_TONE_TX);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) NULL, NULL);
        fax_modems_set_rx_active(t, true);
        break;
    case T38_IND_V21_PREAMBLE:
        t->tx_bit_rate = 300;
        hdlc_tx_init(&t->hdlc_tx, false, 2, true, hdlc_underflow_handler, s);
        hdlc_tx_flags(&t->hdlc_tx, 32);
        silence_gen_alter(&t->silence_gen, milliseconds_to_samples(75));
        u->buf[u->in].len = 0;
        fax_modems_start_slow_modem(t, FAX_MODEM_V21_TX);
        fax_modems_set_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) &fsk_tx, &t->v21_tx);
        fax_modems_set_rx_active(t, true);
        break;
    case T38_IND_V27TER_2400_TRAINING:
    case T38_IND_V27TER_4800_TRAINING:
        t->tx_bit_rate = (indicator == T38_IND_V27TER_4800_TRAINING)  ?  4800  :  2400;
        silence_gen_alter(&t->silence_gen, milliseconds_to_samples(75));
        fax_modems_start_fast_modem(t, FAX_MODEM_V27TER_TX, t->tx_bit_rate, s->core.short_train, use_hdlc);
        fax_modems_set_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) &v27ter_tx, &t->fast_modems.v27ter_tx);
        fax_modems_set_rx_active(t, true);
        break;
    case T38_IND_V29_7200_TRAINING:
    case T38_IND_V29_9600_TRAINING:
        t->tx_bit_rate = (indicator == T38_IND_V29_9600_TRAINING)  ?  9600  :  7200;
        silence_gen_alter(&t->silence_gen, milliseconds_to_samples(75));
        fax_modems_start_fast_modem(t, FAX_MODEM_V29_TX, t->tx_bit_rate, s->core.short_train, use_hdlc);
        fax_modems_set_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) &v29_tx, &t->fast_modems.v29_tx);
        fax_modems_set_rx_active(t, true);
        break;
    case T38_IND_V17_7200_SHORT_TRAINING:
    case T38_IND_V17_7200_LONG_TRAINING:
    case T38_IND_V17_9600_SHORT_TRAINING:
    case T38_IND_V17_9600_LONG_TRAINING:
    case T38_IND_V17_12000_SHORT_TRAINING:
    case T38_IND_V17_12000_LONG_TRAINING:
    case T38_IND_V17_14400_SHORT_TRAINING:
    case T38_IND_V17_14400_LONG_TRAINING:
        short_train = false;
        switch (indicator)
        {
        case T38_IND_V17_7200_SHORT_TRAINING:
            short_train = true;
            t->tx_bit_rate = 7200;
            break;
        case T38_IND_V17_7200_LONG_TRAINING:
            t->tx_bit_rate = 7200;
            break;
        case T38_IND_V17_9600_SHORT_TRAINING:
            short_train = true;
            t->tx_bit_rate = 9600;
            break;
        case T38_IND_V17_9600_LONG_TRAINING:
            t->tx_bit_rate = 9600;
            break;
        case T38_IND_V17_12000_SHORT_TRAINING:
            short_train = true;
            t->tx_bit_rate = 12000;
            break;
        case T38_IND_V17_12000_LONG_TRAINING:
            t->tx_bit_rate = 12000;
            break;
        case T38_IND_V17_14400_SHORT_TRAINING:
            short_train = true;
            t->tx_bit_rate = 14400;
            break;
        case T38_IND_V17_14400_LONG_TRAINING:
            t->tx_bit_rate = 14400;
            break;
        default:
            break;
        }
        /*endswitch*/
        silence_gen_alter(&t->silence_gen, milliseconds_to_samples(75));
        fax_modems_start_fast_modem(t, FAX_MODEM_V17_TX, t->tx_bit_rate, short_train, use_hdlc);
        fax_modems_set_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) &v17_tx, &t->fast_modems.v17_tx);
        fax_modems_set_rx_active(t, true);
        break;
    case T38_IND_V8_ANSAM:
#if defined(SPANDSP_SUPPORT_V34)
        if (v34_gw_ansam_from_t38(s))
        {
            /* The V.8 answerer makes the audio from now on */
            t->tx_bit_rate = 0;
            silence_gen_set(&t->silence_gen, 0);
            fax_modems_set_tx_handler(t, (span_tx_handler_t) &silence_gen, &t->silence_gen);
            fax_modems_set_next_tx_handler(t, (span_tx_handler_t) NULL, NULL);
            fax_modems_set_rx_active(t, true);
            break;
        }
        /*endif*/
#endif
        /* No V.8 or V.34 relay on this call. Play CED, so a V.34 caller on the audio side
           goes straight to V.21, rather than sending CM that cannot be answered. */
        span_log(&s->logging, SPAN_LOG_FLOW, "V.8 ANSam indicator. Playing CED (no V.34 relay)\n");
        t->tx_bit_rate = 0;
        fax_modems_start_slow_modem(t, FAX_MODEM_CED_TONE_TX);
        fax_modems_set_next_tx_handler(t, (span_tx_handler_t) NULL, NULL);
        fax_modems_set_rx_active(t, true);
        break;
    case T38_IND_V8_SIGNAL:
        t->tx_bit_rate = 300;
        break;
    case T38_IND_V34_CNTL_CHANNEL_1200:
        t->tx_bit_rate = 1200;
        break;
    case T38_IND_V34_PRI_CHANNEL:
        t->tx_bit_rate = 33600;
        break;
    case T38_IND_V34_CC_RETRAIN:
        t->tx_bit_rate = 0;
        break;
    case T38_IND_V33_12000_TRAINING:
        t->tx_bit_rate = 12000;
        break;
    case T38_IND_V33_14400_TRAINING:
        t->tx_bit_rate = 14400;
        break;
    default:
        break;
    }
    /*endswitch*/
    /* For any fast modem, set 200ms of preamble flags */
    if (t->tx_bit_rate > 300)
        hdlc_tx_flags(&t->hdlc_tx, t->tx_bit_rate/(8*5));
    /*endif*/
    s->t38x.in_progress_rx_indicator = indicator;
    return true;
}
/*- End of function --------------------------------------------------------*/

static void finalise_hdlc_frame(t38_gateway_state_t *s, int good_fcs)
{
    t38_gateway_hdlc_buf_t *hdlc_buf;

    hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
    if (!good_fcs  ||  (hdlc_buf->flags & HDLC_FLAG_MISSING_DATA))
        hdlc_buf->flags |= HDLC_FLAG_CORRUPT_CRC;
    /*endif*/
    if (s->core.hdlc_to_modem.in == s->core.hdlc_to_modem.out  &&  !is_v34_data_type(hdlc_buf->contents & 0xFF))
    {
        /* This is the frame in progress at the output. */
        if ((hdlc_buf->flags & HDLC_FLAG_PROCEED_WITH_OUTPUT) == 0)
        {
            /* Output of this frame has not yet begun. Throw it all out now. */
            hdlc_tx_frame(&s->audio.modems.hdlc_tx, hdlc_buf->buf, hdlc_buf->len);
        }
        /*endif*/
        if ((hdlc_buf->flags & HDLC_FLAG_CORRUPT_CRC))
            hdlc_tx_corrupt_frame(&s->audio.modems.hdlc_tx);
        /*endif*/
    }
    /*endif*/
    hdlc_buf->flags |= (HDLC_FLAG_PROCEED_WITH_OUTPUT | HDLC_FLAG_FINISHED);
    if (++s->core.hdlc_to_modem.in >= T38_TX_HDLC_BUFS)
        s->core.hdlc_to_modem.in = 0;
    /*endif*/
    hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
    hdlc_buf->len = 0;
    hdlc_buf->flags = 0;
    hdlc_buf->contents = 0;
}
/*- End of function --------------------------------------------------------*/

static void edit_control_messages(t38_gateway_state_t *s, bool from_modem, uint8_t *buf, int len)
{
    /* Frames need to be fed to this routine byte by byte as they arrive. It basically just
       edits the last byte received, based on the frame up to that point. */
    if (s->t38x.corrupt_current_frame[(from_modem)  ?  1  :  0])
    {
        /* We simply need to overwrite a section of the message, so it is not recognisable at
           the receiver. This is used for the NSF, NSC, and NSS messages. Several strategies are
           possible for the replacement data. If you have a manufacturer code of your own, the
           sane thing is to overwrite the original data with that. */
        if (len <= s->t38x.suppress_nsx_len[(from_modem)  ?  1  :  0])
            buf[len - 1] = s->t38x.suppress_nsx_string[(from_modem)  ?  1  :  0][len - 1 - 3];
        /*endif*/
        return;
    }
    /*endif*/
    /* Edit the message, if we need to control the communication between the end points. */
    switch (len)
    {
    case 3:
        switch (buf[2])
        {
        case T30_NSF:
        case T30_NSC:
        case T30_NSS:
            if (s->t38x.suppress_nsx_len[(from_modem)  ?  1  :  0])
            {
                /* Corrupt the message, so it will be ignored by the far end. If it were
                   processed, 2 machines which recognise each other might do special things
                   we cannot handle as a middle man. */
                span_log(&s->logging, SPAN_LOG_FLOW, "Corrupting %s message to prevent recognition\n", t30_frametype(buf[2]));
                s->t38x.corrupt_current_frame[(from_modem)  ?  1  :  0] = true;
            }
            /*endif*/
            break;
        default:
            break;
        }
        /*endswitch*/
        break;
    case 4:
        switch (buf[2])
        {
        case T30_DIS:
            /* Make sure the V.8 capability doesn't pass through. If it
               did, two V.34 capable FAX machines might start some
               V.8 re-negotiation. Once V.34 is being relayed, it is
               simply the truth. */
#if defined(SPANDSP_SUPPORT_V34)
            if (s->core.v34.phase == GW_V34_ACTIVE)
                break;
            /*endif*/
#endif
            buf[3] &= ~DISBIT6;
            break;
        default:
            break;
        }
        /*endswitch*/
        break;
    case 5:
        switch (buf[2])
        {
        case T30_DIS:
            /* We may need to adjust the capabilities, so they do not exceed our own */
            span_log(&s->logging, SPAN_LOG_FLOW, "Applying fast modem type constraints.\n");
            switch (buf[4] & (DISBIT6 | DISBIT5 | DISBIT4 | DISBIT3))
            {
            case 0:
            case DISBIT4:
                /* V.27ter only */
                break;
            case DISBIT3:
            case (DISBIT4 | DISBIT3):
                /* V.27ter and V.29 */
                if (!(s->core.supported_modems & T30_SUPPORT_V29))
                    buf[4] &= ~DISBIT3;
                /*endif*/
                break;
            case (DISBIT6 | DISBIT4 | DISBIT3):
                /* V.27ter, V.29 and V.17 */
                if (!(s->core.supported_modems & T30_SUPPORT_V17))
                    buf[4] &= ~DISBIT6;
                /*endif*/
                if (!(s->core.supported_modems & T30_SUPPORT_V29))
                    buf[4] &= ~DISBIT3;
                /*endif*/
                break;
            case (DISBIT5 | DISBIT4):
            case (DISBIT6 | DISBIT4):
            case (DISBIT6 | DISBIT5 | DISBIT4):
            case (DISBIT6 | DISBIT5 | DISBIT4 | DISBIT3):
                /* Reserved */
                buf[4] &= ~(DISBIT6 | DISBIT5);
                buf[4] |= (DISBIT4 | DISBIT3);
                break;
            default:
                /* Not used */
                buf[4] &= ~(DISBIT6 | DISBIT5);
                buf[4] |= (DISBIT4 | DISBIT3);
                break;
            }
            /*endswitch*/
            break;
        default:
            break;
        }
        /*endswitch*/
        break;
    case 7:
        switch (buf[2])
        {
        case T30_DIS:
            if (!s->core.ecm_allowed)
            {
                /* Do not allow ECM or T.6 coding */
                span_log(&s->logging, SPAN_LOG_FLOW, "Inhibiting ECM\n");
                buf[6] &= ~(DISBIT3 | DISBIT7);
            }
            /*endif*/
            break;
        default:
            break;
        }
        /*endswitch*/
        break;
    default:
        break;
    }
    /*endswitch*/
}
/*- End of function --------------------------------------------------------*/

static void monitor_control_messages(t38_gateway_state_t *s,
                                     bool from_modem,
                                     const uint8_t *buf,
                                     int len)
{
    static const struct
    {
        int bit_rate;
        int modem_type;
        uint8_t dcs_code;
    } modem_codes[] =
    {
        {14400, FAX_MODEM_V17_RX,       (DISBIT6                    )},
        {12000, FAX_MODEM_V17_RX,       (DISBIT6 | DISBIT4          )},
        { 9600, FAX_MODEM_V17_RX,       (DISBIT6 |           DISBIT3)},
        { 9600, FAX_MODEM_V29_RX,       (                    DISBIT3)},
        { 7200, FAX_MODEM_V17_RX,       (DISBIT6 | DISBIT4 | DISBIT3)},
        { 7200, FAX_MODEM_V29_RX,       (          DISBIT4 | DISBIT3)},
        { 4800, FAX_MODEM_V27TER_RX,    (          DISBIT4          )},
        { 2400, FAX_MODEM_V27TER_RX,    (0                          )},
        {    0, FAX_MODEM_NONE,         (0                          )}
    };
    static const int minimum_scan_line_times[8] =
    {
        20,  5, 10,  0, 40,  0,  0,  0
    };
    int dcs_code;
    int i;
    int j;

    /* Monitor the control messages, at the point where we have the whole message, so we can
       see what is happening to things like training success/failure. */
    span_log(&s->logging, SPAN_LOG_FLOW, "Monitoring %s\n", t30_frametype(buf[2]));
    if (len < 3)
        return;
    /*endif*/
    s->core.timed_mode = TIMED_MODE_IDLE;
#if defined(SPANDSP_SUPPORT_V34)
    if (s->core.v34.phase == GW_V34_ACTIVE)
    {
        if (from_modem)
        {
            s->core.v34.answered = true;
            s->core.v34.answer_time = s->core.v34.samples;
        }
        /*endif*/
        /* V.34 has no TCF, and its own receiver. Only count the pages. */
        switch (buf[2] & 0xFE)
        {
        case T30_PPS:
        case T30_EOP:
        case T30_PRI_EOP:
        case T30_EOM:
        case T30_PRI_EOM:
        case T30_EOS:
        case T30_MPS:
        case T30_PRI_MPS:
            s->core.count_page_on_mcf = true;
            break;
        case T30_MCF:
            if (s->core.count_page_on_mcf)
            {
                s->core.pages_confirmed++;
                span_log(&s->logging, SPAN_LOG_FLOW, "Pages confirmed = %d\n", s->core.pages_confirmed);
                s->core.count_page_on_mcf = false;
            }
            /*endif*/
            break;
        case T30_DCS:
            s->core.ecm_mode = true;
            s->core.image_data_mode = true;
            break;
        }
        /*endswitch*/
        return;
    }
    /*endif*/
#endif
    switch (buf[2])
    {
    case T30_CFR:
        /* We are changing from TCF exchange to image exchange */
        /* Successful training means we should change to short training */
        s->core.image_data_mode = true;
        s->core.short_train = true;
        span_log(&s->logging, SPAN_LOG_FLOW, "CFR - short train = %d, ECM = %d\n", s->core.short_train, s->core.ecm_mode);
        if (!from_modem)
            restart_rx_modem(s);
        /*endif*/
        break;
    case T30_FTT:
        s->core.image_data_mode = false;
        s->core.short_train = false;
        if (!from_modem)
            s->core.fast_rx_modem = FAX_MODEM_NONE;
        /*endif*/
        break;
    case T30_RTN:
    case T30_RTP:
        /* We are going back to the exchange of fresh TCF */
        s->core.image_data_mode = false;
        s->core.short_train = false;
        break;
    case T30_CTC:
        if (len >= 5)
        {
            /* The table is short, and not searched often, so a brain-dead linear scan seems OK */
            dcs_code = buf[4] & (DISBIT6 | DISBIT5 | DISBIT4 | DISBIT3);
            for (i = 0;  modem_codes[i].bit_rate;  i++)
            {
                if (modem_codes[i].dcs_code == dcs_code)
                    break;
                /*endif*/
            }
            /*endfor*/
            /* If we are processing a message from the modem side, the contents determine the fast
               receive modem we are to use. If it comes from the T.38 side the contents do not. */
            s->core.fast_bit_rate = modem_codes[i].bit_rate;
            if (from_modem)
                s->core.fast_rx_modem = modem_codes[i].modem_type;
            /*endif*/
        }
        /*endif*/
        break;
    case T30_CTR:
        /* T.30 says the first image data after this does full training, yet does not
           return to TCF. This seems to be the sole case of long training for image
           data. */
        s->core.short_train = false;
        break;
    case T30_DTC:
    case T30_DCS:
    case T30_DCS | 1:
        /* We need to check which modem type is about to be used, so we can start the
           correct modem. */
        s->core.fast_bit_rate = 0;
        s->core.fast_rx_modem = FAX_MODEM_NONE;
        s->core.image_data_mode = false;
        s->core.short_train = false;
        if (from_modem)
            s->core.timed_mode = TIMED_MODE_TCF_PREDICTABLE_MODEM_START_BEGIN;
        /*endif*/
        if (len >= 5)
        {
            /* The table is short, and not searched often, so a brain-dead linear scan seems OK */
            dcs_code = buf[4] & (DISBIT6 | DISBIT5 | DISBIT4 | DISBIT3);
            for (i = 0;  modem_codes[i].bit_rate;  i++)
            {
                if (modem_codes[i].dcs_code == dcs_code)
                    break;
                /*endif*/
            }
            /*endfor*/
            /* If we are processing a DCS message from the modem side, the contents determine the fast
               receive modem we are to use. If it comes from the T.38 side the contents do not. For a
               DTC message this is reversed. */
            s->core.fast_bit_rate = modem_codes[i].bit_rate;
            if ((buf[2] == T30_DTC  &&  !from_modem)  ||  (buf[2] != T30_DTC  &&  from_modem))
                s->core.fast_rx_modem = modem_codes[i].modem_type;
            /*endif*/
        }
        /*endif*/
        if (len >= 6)
        {
            j = (buf[5] & (DISBIT7 | DISBIT6 | DISBIT5)) >> 4;
            s->core.min_row_bits = (s->core.fast_bit_rate*minimum_scan_line_times[j])/1000;
        }
        else
        {
            s->core.min_row_bits = 0;
        }
        /*endif*/
        s->core.ecm_mode = (len >= 7)  &&  (buf[6] & DISBIT3);
        span_log(&s->logging, SPAN_LOG_FLOW, "Fast rx modem = %d/%d, ECM = %d, Min bits per row = %d\n", s->core.fast_rx_modem, s->core.fast_bit_rate, s->core.ecm_mode, s->core.min_row_bits);
        break;
    case T30_PPS:
    case T30_PPS | 1:
        switch (buf[3] & 0xFE)
        {
        case T30_EOP:
        case T30_PRI_EOP:
        case T30_EOM:
        case T30_PRI_EOM:
        case T30_EOS:
#if 0
            /* If we are hitting one of these conditions, it will take another DCS/DTC to select
               the fast modem again, so abandon our idea of it. */
            s->core.fast_bit_rate = 0;
            s->core.fast_rx_modem = FAX_MODEM_NONE;
            s->core.image_data_mode = false;
            s->core.short_train = false;
#endif
            /* Fall through */
        case T30_MPS:
        case T30_PRI_MPS:
            s->core.count_page_on_mcf = true;
            break;
        default:
            break;
        }
        /*endswitch*/
        break;
    case T30_EOP:
    case T30_EOP | 1:
    case T30_PRI_EOP:
    case T30_PRI_EOP | 1:
    case T30_EOM:
    case T30_EOM | 1:
    case T30_PRI_EOM:
    case T30_PRI_EOM | 1:
    case T30_EOS:
    case T30_EOS | 1:
#if 0
        /* If we are hitting one of these conditions, it will take another DCS/DTC to select
           the fast modem again, so abandon our idea of it. */
        s->core.fast_bit_rate = 0;
        s->core.fast_rx_modem = FAX_MODEM_NONE;
        s->core.image_data_mode = false;
        s->core.short_train = false;
#endif
        /* Fall through */
    case T30_MPS:
    case T30_MPS | 1:
    case T30_PRI_MPS:
    case T30_PRI_MPS | 1:
        s->core.count_page_on_mcf = true;
        break;
    case T30_MCF:
    case T30_MCF | 1:
        if (s->core.count_page_on_mcf)
        {
            s->core.pages_confirmed++;
            span_log(&s->logging, SPAN_LOG_FLOW, "Pages confirmed = %d\n", s->core.pages_confirmed);
            s->core.count_page_on_mcf = false;
        }
        /*endif*/
        break;
    default:
        break;
    }
    /*endswitch*/
}
/*- End of function --------------------------------------------------------*/

static void queue_missing_indicator(t38_gateway_state_t *s, int data_type)
{
    t38_core_state_t *t;
    int expected;
    int expected_alt;

    t = &s->t38x.t38;
    expected = -1;
    expected_alt = -1;
    /* Missing packets might have lost us the indicator that should have put us in
       the required mode of operation. It might be a bit late to fill in such a gap
       now, but we should try. We may also want to force indicators into the queue,
       such as when the data says 'end of signal'. */
    /* We have an expectation of whether long or short training should occur, but be
       tolerant of either kind of indicator being present. */
    switch (data_type)
    {
    case T38_DATA_NONE:
        expected = T38_IND_NO_SIGNAL;
        break;
    case T38_DATA_V21:
        expected = T38_IND_V21_PREAMBLE;
        break;
    case T38_DATA_V27TER_2400:
        expected = T38_IND_V27TER_2400_TRAINING;
        break;
    case T38_DATA_V27TER_4800:
        expected = T38_IND_V27TER_4800_TRAINING;
        break;
    case T38_DATA_V29_7200:
        expected = T38_IND_V29_7200_TRAINING;
        break;
    case T38_DATA_V29_9600:
        expected = T38_IND_V29_9600_TRAINING;
        break;
    case T38_DATA_V17_7200:
        expected = (s->core.short_train)  ?  T38_IND_V17_7200_SHORT_TRAINING  :  T38_IND_V17_7200_LONG_TRAINING;
        expected_alt = (s->core.short_train)  ?  T38_IND_V17_7200_LONG_TRAINING  :  T38_IND_V17_7200_SHORT_TRAINING;
        break;
    case T38_DATA_V17_9600:
        expected = (s->core.short_train)  ?  T38_IND_V17_9600_SHORT_TRAINING  :  T38_IND_V17_9600_LONG_TRAINING;
        expected_alt = (s->core.short_train)  ?  T38_IND_V17_9600_LONG_TRAINING  :  T38_IND_V17_9600_SHORT_TRAINING;
        break;
    case T38_DATA_V17_12000:
        expected = (s->core.short_train)  ?  T38_IND_V17_12000_SHORT_TRAINING  :  T38_IND_V17_12000_LONG_TRAINING;
        expected_alt = (s->core.short_train)  ?  T38_IND_V17_12000_LONG_TRAINING  :  T38_IND_V17_12000_SHORT_TRAINING;
        break;
    case T38_DATA_V17_14400:
        expected = (s->core.short_train)  ?  T38_IND_V17_14400_SHORT_TRAINING  :  T38_IND_V17_14400_LONG_TRAINING;
        expected_alt = (s->core.short_train)  ?  T38_IND_V17_14400_LONG_TRAINING  :  T38_IND_V17_14400_SHORT_TRAINING;
        break;
    case T38_DATA_V8:
        break;
    case T38_DATA_V34_PRI_RATE:
        break;
    case T38_DATA_V34_CC_1200:
        break;
    case T38_DATA_V34_PRI_CH:
        break;
    case T38_DATA_V33_12000:
        break;
    case T38_DATA_V33_14400:
        break;
    default:
        break;
    }
    /*endswitch*/
    if (expected < 0)
        return;
    /*endif*/
    if (t->current_rx_indicator == expected)
        return;
    /*endif*/
    if (expected_alt >= 0  &&  t->current_rx_indicator == expected_alt)
        return;
    /*endif*/
    span_log(&s->logging,
             SPAN_LOG_FLOW,
             "Queuing missing indicator - %s\n",
             t38_indicator_to_str(expected));
    process_rx_indicator(t, (void *) s, expected);
    /* Force the indicator setting here, as the core won't set in when its missing. */
    t->current_rx_indicator = expected;
}
/*- End of function --------------------------------------------------------*/

static int process_rx_missing(t38_core_state_t *t, void *user_data, int rx_seq_no, int expected_seq_no)
{
    t38_gateway_state_t *s;

    s = (t38_gateway_state_t *) user_data;
    s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in].flags |= HDLC_FLAG_MISSING_DATA;
    return 0;
}
/*- End of function --------------------------------------------------------*/

static int process_rx_indicator(t38_core_state_t *t, void *user_data, int indicator)
{
    t38_gateway_state_t *s;
    t38_gateway_hdlc_state_t *u;
    int immediate;

    s = (t38_gateway_state_t *) user_data;

    t38_non_ecm_buffer_report_input_status(&s->core.non_ecm_to_modem, &s->logging);
    if (t->current_rx_indicator == indicator)
    {
        /* This is probably due to the far end repeating itself. Ignore it. Its harmless */
        return 0;
    }
    /*endif*/

#if defined(SPANDSP_SUPPORT_V34)
    if (v34_gw_rx_indicator(s, indicator))
    {
        s->t38x.current_rx_field_class = T38_FIELD_CLASS_NONE;
        t->current_rx_indicator = indicator;
        return 0;
    }
    /*endif*/
#endif
    u = &s->core.hdlc_to_modem;
    immediate = (u->in == u->out);
    if (u->buf[u->in].contents)
    {
        if (++u->in >= T38_TX_HDLC_BUFS)
            u->in = 0;
        /*endif*/
    }
    /*endif*/
    u->buf[u->in].contents = (indicator | FLAG_INDICATOR);
    if (++u->in >= T38_TX_HDLC_BUFS)
        u->in = 0;
    /*endif*/

    if (immediate)
    {
        span_log(&s->logging,
                 SPAN_LOG_FLOW,
                 "Changing - (%d) %s -> %s\n",
                 silence_gen_remainder(&s->audio.modems.silence_gen),
                 t38_indicator_to_str(t->current_rx_indicator),
                 t38_indicator_to_str(indicator));
        switch (s->t38x.current_rx_field_class)
        {
        case T38_FIELD_CLASS_NONE:
            break;
        case T38_FIELD_CLASS_HDLC:
            span_log(&s->logging, SPAN_LOG_FLOW, "HDLC shutdown\n");
            hdlc_tx_frame(&s->audio.modems.hdlc_tx, NULL, 0);
            break;
        case T38_FIELD_CLASS_NON_ECM:
            break;
        default:
            break;
        }
        /*endswitch*/
    }
    else
    {
        span_log(&s->logging,
                 SPAN_LOG_FLOW,
                 "Queued change - (%d) %s -> %s\n",
                 silence_gen_remainder(&s->audio.modems.silence_gen),
                 t38_indicator_to_str(t->current_rx_indicator),
                 t38_indicator_to_str(indicator));
    }
    /*endif*/
    s->t38x.current_rx_field_class = T38_FIELD_CLASS_NONE;
    /* We need to set this here, since we might have been called as a fake
       indication when the real one was missing */
    t->current_rx_indicator = indicator;
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void process_hdlc_data(t38_gateway_state_t *s, int data_type, const uint8_t *buf, int len)
{
    t38_gateway_hdlc_buf_t *hdlc_buf;
    int i;

    hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
    /* Check if this data would overflow the buffer. */
    if (hdlc_buf->len + len > T38_MAX_HDLC_LEN)
    {
        s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in].flags |= HDLC_FLAG_MISSING_DATA;
        return;
    }
    /*endif*/
    hdlc_buf->contents = (data_type | FLAG_DATA);
    bit_reverse(&hdlc_buf->buf[hdlc_buf->len], buf, len);
    /* We need to send out the control messages as they are arriving. They are
       too slow to capture a whole frame before starting to pass it on.
       For the faster frames, take in the whole frame before sending it out. Also, there
       is no need to monitor, or modify, the contents of the faster frames. */
    if (data_type == T38_DATA_V34_CC_1200)
    {
        /* The V.34 control channel carries the T.30 messages. They go out whole. */
        for (i = 1;  i <= len;  i++)
            edit_control_messages(s, 0, hdlc_buf->buf, hdlc_buf->len + i);
        /*endfor*/
    }
    else if (data_type == T38_DATA_V21)
    {
        for (i = 1;  i <= len;  i++)
            edit_control_messages(s, 0, hdlc_buf->buf, hdlc_buf->len + i);
        /*endfor*/
        /* Don't start pumping data into the actual output stream until there is
           enough backlog to create some elasticity for jitter tolerance. */
        if (hdlc_buf->len + len >= HDLC_START_BUFFER_LEVEL)
        {
            if (s->core.hdlc_to_modem.in == s->core.hdlc_to_modem.out)
            {
                /* Output is not running, so kick it into life. */
                if ((hdlc_buf->flags & HDLC_FLAG_PROCEED_WITH_OUTPUT) == 0)
                    hdlc_tx_frame(&s->audio.modems.hdlc_tx, hdlc_buf->buf, hdlc_buf->len + len);
                else
                    hdlc_tx_frame(&s->audio.modems.hdlc_tx, hdlc_buf->buf + hdlc_buf->len, len);
                /*endif*/
            }
            /*endif*/
            hdlc_buf->flags |= HDLC_FLAG_PROCEED_WITH_OUTPUT;
        }
        /*endif*/
    }
    /*endif*/
    hdlc_buf->len += len;
}
/*- End of function --------------------------------------------------------*/

static int process_rx_data(t38_core_state_t *t, void *user_data, int data_type, int field_type, const uint8_t *buf, int len)
{
    t38_gateway_state_t *s;
    t38_gateway_t38_state_t *xx;
    t38_gateway_hdlc_buf_t *hdlc_buf;

    s = (t38_gateway_state_t *) user_data;
    xx = &s->t38x;
    /* There are a couple of special cases of data type that need their own treatment. */
    switch (data_type)
    {
    case T38_DATA_V8:
        switch (field_type)
        {
        case T38_FIELD_CM_MESSAGE:
            if (len >= 1)
                span_log(&s->logging, SPAN_LOG_FLOW, "CM profile %d - %s\n", buf[0] - '0', t38_cm_profile_to_str(buf[0]));
            else
                span_log(&s->logging, SPAN_LOG_FLOW, "Bad length for CM message - %d\n", len);
            /*endif*/
            break;
        case T38_FIELD_JM_MESSAGE:
            if (len >= 2)
                span_log(&s->logging, SPAN_LOG_FLOW, "JM - %s\n", t38_jm_to_str(buf, len));
            else
                span_log(&s->logging, SPAN_LOG_FLOW, "Bad length for JM message - %d\n", len);
            /*endif*/
            break;
        case T38_FIELD_CI_MESSAGE:
            if (len >= 1)
                span_log(&s->logging, SPAN_LOG_FLOW, "CI 0x%X\n", buf[0]);
            else
                span_log(&s->logging, SPAN_LOG_FLOW, "Bad length for CI message - %d\n", len);
            /*endif*/
            break;
        default:
            break;
        }
        /*endswitch*/
#if defined(SPANDSP_SUPPORT_V34)
        v34_gw_rx_v8_message(s, field_type, buf, len);
#endif
        return 0;
    case T38_DATA_V34_PRI_RATE:
        switch (field_type)
        {
        case T38_FIELD_V34RATE:
            if (len >= 3)
            {
                xx->t38.v34_rate = t38_v34rate_to_bps(buf, len);
                span_log(&s->logging, SPAN_LOG_FLOW, "V.34 rate %d bps\n", xx->t38.v34_rate);
#if defined(SPANDSP_SUPPORT_V34)
                v34_gw_rx_rate(s, xx->t38.v34_rate);
#endif
            }
            else
            {
                span_log(&s->logging, SPAN_LOG_FLOW, "Bad length for V34rate message - %d\n", len);
            }
            /*endif*/
            break;
        default:
            break;
        }
        /*endswitch*/
        return 0;
    default:
        break;
    }
    /*endswitch*/
    switch (field_type)
    {
    case T38_FIELD_HDLC_DATA:
        xx->current_rx_field_class = T38_FIELD_CLASS_HDLC;
        hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
        if (hdlc_buf->contents != (data_type | FLAG_DATA))
        {
            queue_missing_indicator(s, data_type);
            /* All real HDLC messages in the FAX world start with 0xFF. If this one is not starting
               with 0xFF it would appear some octets must have been missed before this one. */
            if (len <= 0  ||  buf[0] != 0xFF)
                s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in].flags |= HDLC_FLAG_MISSING_DATA;
            /*endif*/
        }
        /*endif*/
        if (len > 0)
            process_hdlc_data(s, data_type, buf, len);
        /*endif*/
        break;
    case T38_FIELD_HDLC_FCS_OK:
        xx->current_rx_field_class = T38_FIELD_CLASS_HDLC;
        hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
        if (len > 0)
        {
            span_log(&s->logging, SPAN_LOG_WARNING, "There is data in a T38_FIELD_HDLC_FCS_OK!\n");
            /* The sender has incorrectly included data in this message. Cisco implemented inserting
               HDLC data here and Commetrex followed for compatibility reasons. We should, too. */
            process_hdlc_data(s, data_type, buf, len);
        }
        /*endif*/
        /* Some T.38 implementations send multiple T38_FIELD_HDLC_FCS_OK messages, in IFP packets with
           incrementing sequence numbers, which are actually repeats. They get through to this point because
           of the incrementing sequence numbers. We need to filter them here in a context sensitive manner. */
        if (hdlc_buf->len > 0)
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "HDLC frame type %s - CRC OK\n", t30_frametype(hdlc_buf->buf[2]));
            if (hdlc_buf->contents != (data_type | FLAG_DATA))
            {
                queue_missing_indicator(s, data_type);
                hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
            }
            /*endif*/
#if defined(SPANDSP_SUPPORT_V34)
            if (data_type == T38_DATA_V21)
                v34_gw_saw_control_frame(s);
            /*endif*/
#endif
            if (is_control_data_type(data_type))
            {
                if ((hdlc_buf->flags & HDLC_FLAG_MISSING_DATA) == 0)
                {
                    monitor_control_messages(s, false, hdlc_buf->buf, hdlc_buf->len);
                    if (s->core.real_time_frame_handler)
                        s->core.real_time_frame_handler(s->core.real_time_frame_user_data, false, hdlc_buf->buf, hdlc_buf->len);
                    /*endif*/
                }
                /*endif*/
            }
            else
            {
                /* Make sure we go back to short training if CTC/CTR has kicked us into
                   long training. There has to be more than one value HDLC frame in a
                   chunk of image data, so just setting short training mode here should
                   be enough. */
                s->core.short_train = true;
            }
            /*endif*/
            hdlc_buf->contents = (data_type | FLAG_DATA);
            finalise_hdlc_frame(s, true);
        }
        else
        {
            /* Just restart using the current frame buffer */
            hdlc_buf->contents = 0;
        }
        /*endif*/
        xx->corrupt_current_frame[0] = false;
        break;
    case T38_FIELD_HDLC_FCS_BAD:
        xx->current_rx_field_class = T38_FIELD_CLASS_HDLC;
        hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
        if (len > 0)
        {
            span_log(&s->logging, SPAN_LOG_WARNING, "There is data in a T38_FIELD_HDLC_FCS_BAD!\n");
            /* The sender has incorrectly included data in this message. Cisco implemented inserting
               HDLC data here and Commetrex followed for compatibility reasons. We should, too. */
            process_hdlc_data(s, data_type, buf, len);
        }
        /*endif*/
        /* Some T.38 implementations send multiple T38_FIELD_HDLC_FCS_BAD messages, in IFP packets with
           incrementing sequence numbers, which are actually repeats. They get through to this point because
           of the incrementing sequence numbers. We need to filter them here in a context sensitive manner. */
        if (hdlc_buf->len > 0)
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "HDLC frame type %s - CRC bad\n", t30_frametype(hdlc_buf->buf[2]));
            if (hdlc_buf->contents != (data_type | FLAG_DATA))
            {
                queue_missing_indicator(s, data_type);
                hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
            }
            /*endif*/
            hdlc_buf->contents = (data_type | FLAG_DATA);
            finalise_hdlc_frame(s, false);
        }
        else
        {
            /* Just restart using the current frame buffer */
            hdlc_buf->contents = 0;
        }
        /*endif*/
        xx->corrupt_current_frame[0] = false;
        break;
    case T38_FIELD_HDLC_FCS_OK_SIG_END:
        xx->current_rx_field_class = T38_FIELD_CLASS_HDLC;
        hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
        if (len > 0)
        {
            span_log(&s->logging, SPAN_LOG_WARNING, "There is data in a T38_FIELD_HDLC_FCS_OK_SIG_END!\n");
            /* The sender has incorrectly included data in this message. Cisco implemented inserting
               HDLC data here and Commetrex followed for compatibility reasons. We should, too. */
            process_hdlc_data(s, data_type, buf, len);
        }
        /*endif*/
        /* Some T.38 implementations send multiple T38_FIELD_HDLC_FCS_OK_SIG_END messages, in IFP packets with
           incrementing sequence numbers, which are actually repeats. They get through to this point because
           of the incrementing sequence numbers. We need to filter them here in a context sensitive manner. */
        if (hdlc_buf->len > 0)
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "HDLC frame type %s - CRC OK, sig end\n", t30_frametype(hdlc_buf->buf[2]));
            if (hdlc_buf->contents != (data_type | FLAG_DATA))
            {
                queue_missing_indicator(s, data_type);
                hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
            }
            /*endif*/
#if defined(SPANDSP_SUPPORT_V34)
            if (data_type == T38_DATA_V21)
                v34_gw_saw_control_frame(s);
            /*endif*/
#endif
            if (is_control_data_type(data_type))
            {
                if ((hdlc_buf->flags & HDLC_FLAG_MISSING_DATA) == 0)
                {
                    monitor_control_messages(s, false, hdlc_buf->buf, hdlc_buf->len);
                    if (s->core.real_time_frame_handler)
                        s->core.real_time_frame_handler(s->core.real_time_frame_user_data, false, hdlc_buf->buf, hdlc_buf->len);
                    /*endif*/
                }
                /*endif*/
            }
            else
            {
                /* Make sure we go back to short training if CTC/CTR has kicked us into
                   long training. There has to be more than one value HDLC frame in a
                   chunk of image data, so just setting short training mode here should
                   be enough. */
                s->core.short_train = true;
            }
            /*endif*/
            hdlc_buf->contents = (data_type | FLAG_DATA);
            finalise_hdlc_frame(s, true);
        }
        else
        {
            /* Just restart using the current frame buffer */
            hdlc_buf->contents = 0;
        }
        /*endif*/
        if (t->current_rx_data_type != data_type  ||  t->current_rx_field_type != field_type)
        {
            queue_missing_indicator(s, T38_DATA_NONE);
            xx->current_rx_field_class = T38_FIELD_CLASS_NONE;
        }
        /*endif*/
        xx->corrupt_current_frame[0] = false;
        break;
    case T38_FIELD_HDLC_FCS_BAD_SIG_END:
        xx->current_rx_field_class = T38_FIELD_CLASS_HDLC;
        hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
        if (len > 0)
        {
            span_log(&s->logging, SPAN_LOG_WARNING, "There is data in a T38_FIELD_HDLC_FCS_BAD_SIG_END!\n");
            /* The sender has incorrectly included data in this message. Cisco implemented inserting
               HDLC data here and Commetrex followed for compatibility reasons. We should, too. */
            process_hdlc_data(s, data_type, buf, len);
        }
        /*endif*/
        /* Some T.38 implementations send multiple T38_FIELD_HDLC_FCS_BAD_SIG_END messages, in IFP packets with
           incrementing sequence numbers, which are actually repeats. They get through to this point because
           of the incrementing sequence numbers. We need to filter them here in a context sensitive manner. */
        if (hdlc_buf->len > 0)
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "HDLC frame type %s - CRC bad, sig end\n", t30_frametype(hdlc_buf->buf[2]));
            if (hdlc_buf->contents != (data_type | FLAG_DATA))
            {
                queue_missing_indicator(s, data_type);
                hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
            }
            /*endif*/
            hdlc_buf->contents = (data_type | FLAG_DATA);
            finalise_hdlc_frame(s, false);
        }
        else
        {
            /* Just restart using the current frame buffer */
            hdlc_buf->contents = 0;
        }
        /*endif*/
        if (t->current_rx_data_type != data_type  ||  t->current_rx_field_type != field_type)
        {
            queue_missing_indicator(s, T38_DATA_NONE);
            xx->current_rx_field_class = T38_FIELD_CLASS_NONE;
        }
        /*endif*/
        xx->corrupt_current_frame[0] = false;
        break;
    case T38_FIELD_HDLC_SIG_END:
        hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
        if (len > 0)
        {
            span_log(&s->logging, SPAN_LOG_WARNING, "There is data in a T38_FIELD_HDLC_SIG_END!\n");
            /* The sender has incorrectly included data in this message, but there seems nothing meaningful
               it could be. There could not be an FCS good/bad report beyond this. */
        }
        /*endif*/
        /* Some T.38 implementations send multiple T38_FIELD_HDLC_SIG_END messages, in IFP packets with
           incrementing sequence numbers, which are actually repeats. They get through to this point because
           of the incrementing sequence numbers. We need to filter them here in a context sensitive manner. */
        if (t->current_rx_data_type != data_type  ||  t->current_rx_field_type != field_type)
        {
            if (hdlc_buf->contents != (data_type | FLAG_DATA))
            {
                queue_missing_indicator(s, data_type);
                hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
            }
            /*endif*/
            /* WORKAROUND: At least some Mediatrix boxes have a bug, where they can send this message at the
                           end of non-ECM data. We need to tolerate this. */
            if (xx->current_rx_field_class == T38_FIELD_CLASS_NON_ECM)
            {
                span_log(&s->logging, SPAN_LOG_WARNING, "T38_FIELD_HDLC_SIG_END received at the end of non-ECM data!\n");
                /* Don't flow control the data any more. Just pump out the remainder as fast as we can. */
                t38_non_ecm_buffer_push(&s->core.non_ecm_to_modem);
            }
            else
            {
                /* This message is expected under 2 circumstances. One is as an alternative to T38_FIELD_HDLC_FCS_OK_SIG_END -
                   i.e. they send T38_FIELD_HDLC_FCS_OK, and then T38_FIELD_HDLC_SIG_END when the carrier actually drops.
                   The other is because the HDLC signal drops unexpectedly - i.e. not just after a final frame. In
                   this case we just clear out any partial frame data that might be in the buffer. */
                /* TODO: what if any junk in the buffer has reached the HDLC_FLAG_PROCEED_WITH_OUTPUT stage? */
                hdlc_buf->len = 0;
                hdlc_buf->flags = 0;
                hdlc_buf->contents = 0;
            }
            /*endif*/
            queue_missing_indicator(s, T38_DATA_NONE);
            xx->current_rx_field_class = T38_FIELD_CLASS_NONE;
        }
        /*endif*/
        xx->corrupt_current_frame[0] = false;
        break;
    case T38_FIELD_T4_NON_ECM_DATA:
        if (xx->current_rx_field_class == T38_FIELD_CLASS_NONE)
            t38_non_ecm_buffer_set_mode(&s->core.non_ecm_to_modem, s->core.image_data_mode, s->core.min_row_bits);
        /*endif*/
        xx->current_rx_field_class = T38_FIELD_CLASS_NON_ECM;
        hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
        if (hdlc_buf->contents != (data_type | FLAG_DATA))
            queue_missing_indicator(s, data_type);
        /*endif*/
        if (len > 0)
            t38_non_ecm_buffer_inject(&s->core.non_ecm_to_modem, buf, len);
        /*endif*/
        xx->corrupt_current_frame[0] = false;
        break;
    case T38_FIELD_T4_NON_ECM_SIG_END:
        if (xx->current_rx_field_class == T38_FIELD_CLASS_NONE)
            t38_non_ecm_buffer_set_mode(&s->core.non_ecm_to_modem, s->core.image_data_mode, s->core.min_row_bits);
        /*endif*/
        hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
        /* Some T.38 implementations send multiple T38_FIELD_T4_NON_ECM_SIG_END messages, in IFP packets with
           incrementing sequence numbers, which are actually repeats. They get through to this point because
           of the incrementing sequence numbers. We need to filter them here in a context sensitive manner. */
        if (t->current_rx_data_type != data_type  ||  t->current_rx_field_type != field_type)
        {
            /* WORKAROUND: At least some Mediatrix boxes have a bug, where they can send HDLC signal end where
                           they should send non-ECM signal end. It is possible they also do the opposite.
                           We need to tolerate this. */
            if (xx->current_rx_field_class == T38_FIELD_CLASS_NON_ECM)
            {
                if (len > 0)
                {
                    if (hdlc_buf->contents != (data_type | FLAG_DATA))
                    {
                        queue_missing_indicator(s, data_type);
                        hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
                    }
                    /*endif*/
                    t38_non_ecm_buffer_inject(&s->core.non_ecm_to_modem, buf, len);
                }
                /*endif*/
                if (hdlc_buf->contents != (data_type | FLAG_DATA))
                    queue_missing_indicator(s, data_type);
                /*endif*/
                /* Don't flow control the data any more. Just pump out the remainder as fast as we can. */
                t38_non_ecm_buffer_push(&s->core.non_ecm_to_modem);
            }
            else
            {
                span_log(&s->logging, SPAN_LOG_WARNING, "T38_FIELD_NON_ECM_SIG_END received at the end of HDLC data!\n");
                if (s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in].contents != (data_type | FLAG_DATA))
                {
                    queue_missing_indicator(s, data_type);
                    hdlc_buf = &s->core.hdlc_to_modem.buf[s->core.hdlc_to_modem.in];
                }
                /*endif*/
                /* TODO: what if any junk in the buffer has reached the HDLC_FLAG_PROCEED_WITH_OUTPUT stage? */
                hdlc_buf->len = 0;
                hdlc_buf->flags = 0;
                hdlc_buf->contents = 0;
            }
            /*endif*/
            queue_missing_indicator(s, T38_DATA_NONE);
            xx->current_rx_field_class = T38_FIELD_CLASS_NONE;
        }
        /*endif*/
        xx->corrupt_current_frame[0] = false;
        break;
    default:
        break;
    }
    /*endswitch*/

#if 0
    if (span_log_test(&s->logging, SPAN_LOG_FLOW))
    {
        int i;

        if (len > 0)
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "Data: ");
            for (i = 0;  i < len;  i++)
                span_log(&s->logging, SPAN_LOG_FLOW | SPAN_LOG_SUPPRESS_LABELLING, " %02X", buf[i]);
            /*endfor*/
        }
        /*endif*/
    }
    /*endif*/
    span_log(&s->logging, SPAN_LOG_FLOW | SPAN_LOG_SUPPRESS_LABELLING, "\n");
#endif
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void set_octets_per_data_packet(t38_gateway_state_t *s, int bit_rate)
{
    int octets;

    octets = s->t38x.t38.microseconds_per_tx_chunk*bit_rate/(8*1000*1000);
    if (octets < 1)
        octets = 1;
    /*endif*/
    s->core.to_t38.octets_per_data_packet = octets;
}
/*- End of function --------------------------------------------------------*/

static int set_slow_packetisation(t38_gateway_state_t *s)
{
    set_octets_per_data_packet(s, 300);
    s->t38x.current_tx_data_type = T38_DATA_V21;
    return T38_IND_V21_PREAMBLE;
}
/*- End of function --------------------------------------------------------*/

static int set_fast_packetisation(t38_gateway_state_t *s)
{
    int ind;

    ind = T38_IND_NO_SIGNAL;
    switch (s->core.fast_rx_active)
    {
    case FAX_MODEM_V17_RX:
        set_octets_per_data_packet(s, s->core.fast_bit_rate);
        switch (s->core.fast_bit_rate)
        {
        case 7200:
            ind = (s->core.short_train)  ?  T38_IND_V17_7200_SHORT_TRAINING  :  T38_IND_V17_7200_LONG_TRAINING;
            s->t38x.current_tx_data_type = T38_DATA_V17_7200;
            break;
        case 9600:
            ind = (s->core.short_train)  ?  T38_IND_V17_9600_SHORT_TRAINING  :  T38_IND_V17_9600_LONG_TRAINING;
            s->t38x.current_tx_data_type = T38_DATA_V17_9600;
            break;
        case 12000:
            ind = (s->core.short_train)  ?  T38_IND_V17_12000_SHORT_TRAINING  :  T38_IND_V17_12000_LONG_TRAINING;
            s->t38x.current_tx_data_type = T38_DATA_V17_12000;
            break;
        default:
        case 14400:
            ind = (s->core.short_train)  ?  T38_IND_V17_14400_SHORT_TRAINING  :  T38_IND_V17_14400_LONG_TRAINING;
            s->t38x.current_tx_data_type = T38_DATA_V17_14400;
            break;
        }
        /*endswitch*/
        break;
    case FAX_MODEM_V27TER_RX:
        set_octets_per_data_packet(s, s->core.fast_bit_rate);
        switch (s->core.fast_bit_rate)
        {
        case 2400:
            ind = T38_IND_V27TER_2400_TRAINING;
            s->t38x.current_tx_data_type = T38_DATA_V27TER_2400;
            break;
        default:
        case 4800:
            ind = T38_IND_V27TER_4800_TRAINING;
            s->t38x.current_tx_data_type = T38_DATA_V27TER_4800;
            break;
        }
        /*endswitch*/
        break;
    case FAX_MODEM_V29_RX:
        set_octets_per_data_packet(s, s->core.fast_bit_rate);
        switch (s->core.fast_bit_rate)
        {
        case 7200:
            ind = T38_IND_V29_7200_TRAINING;
            s->t38x.current_tx_data_type = T38_DATA_V29_7200;
            break;
        default:
        case 9600:
            ind = T38_IND_V29_9600_TRAINING;
            s->t38x.current_tx_data_type = T38_DATA_V29_9600;
            break;
        }
        /*endswitch*/
        break;
    }
    /*endswitch*/
    return ind;
}
/*- End of function --------------------------------------------------------*/

static void announce_training(t38_gateway_state_t *s)
{
    t38_core_send_indicator(&s->t38x.t38, set_fast_packetisation(s));
}
/*- End of function --------------------------------------------------------*/

static void non_ecm_rx_status(void *user_data, int status)
{
    t38_gateway_state_t *s;

    s = (t38_gateway_state_t *) user_data;
    span_log(&s->logging, SPAN_LOG_FLOW, "Non-ECM signal status is %s (%d)\n", signal_status_to_str(status), status);
    switch (status)
    {
    case SIG_STATUS_TRAINING_IN_PROGRESS:
        if (s->core.timed_mode == TIMED_MODE_IDLE)
        {
            announce_training(s);
        }
        else
        {
            if (s->core.timed_mode == TIMED_MODE_TCF_PREDICTABLE_MODEM_START_PAST_V21_MODEM)
                s->core.timed_mode = TIMED_MODE_TCF_PREDICTABLE_MODEM_START_FAST_MODEM_SEEN;
            else
                s->core.samples_to_timeout = milliseconds_to_samples(500);
            /*endif*/
            set_fast_packetisation(s);
        }
        /*endif*/
        break;
    case SIG_STATUS_TRAINING_FAILED:
        break;
    case SIG_STATUS_TRAINING_SUCCEEDED:
        /* The modem is now trained */
        s->audio.modems.rx_signal_present = true;
        s->audio.modems.rx_trained = true;
        s->core.timed_mode = TIMED_MODE_IDLE;
        s->core.samples_to_timeout = 0;
        s->core.short_train = true;
        to_t38_buffer_init(&s->core.to_t38);
        break;
    case SIG_STATUS_CARRIER_UP:
        break;
    case SIG_STATUS_CARRIER_DOWN:
        switch (s->t38x.current_tx_data_type)
        {
        case T38_DATA_V17_7200:
        case T38_DATA_V17_9600:
        case T38_DATA_V17_12000:
        case T38_DATA_V17_14400:
        case T38_DATA_V27TER_2400:
        case T38_DATA_V27TER_4800:
        case T38_DATA_V29_7200:
        case T38_DATA_V29_9600:
            if (s->core.timed_mode != TIMED_MODE_TCF_PREDICTABLE_MODEM_START_FAST_MODEM_ANNOUNCED)
            {
                /* TODO: If the carrier really did fall for good during the 500ms TEP blocking timeout, we
                         won't declare the no-signal condition. */
                non_ecm_push_residue(s);
                t38_core_send_indicator(&s->t38x.t38, T38_IND_NO_SIGNAL);
            }
            /*endif*/
            restart_rx_modem(s);
            break;
        default:
            break;
        }
        /*endswitch*/
        break;
    default:
        span_log(&s->logging, SPAN_LOG_WARNING, "Unexpected non-ECM special bit - %d!\n", status);
        break;
    }
    /*endswitch*/
}
/*- End of function --------------------------------------------------------*/

static void to_t38_buffer_init(t38_gateway_to_t38_state_t *s)
{
    s->data_ptr = 0;
    s->bit_stream = 0xFFFF;
    s->bit_no = 0;

    s->in_bits = 0;
    s->out_octets = 0;
}
/*- End of function --------------------------------------------------------*/

static void non_ecm_push_residue(t38_gateway_state_t *t)
{
    t38_gateway_to_t38_state_t *s;

    s = &t->core.to_t38;
    if (s->bit_no)
    {
        /* There is a fractional octet in progress. We might as well send every last bit we can. */
        s->data[s->data_ptr++] = (uint8_t) (s->bit_stream << (8 - s->bit_no));
    }
    /*endif*/
    if (t38_core_send_data(&t->t38x.t38, t->t38x.current_tx_data_type, T38_FIELD_T4_NON_ECM_SIG_END, s->data, s->data_ptr, T38_PACKET_CATEGORY_IMAGE_DATA_END) < 0)
        span_log(&t->logging, SPAN_LOG_WARNING, "T.38 send failed\n");
    /*endif*/
    s->in_bits += s->bits_absorbed;
    s->out_octets += s->data_ptr;
    s->data_ptr = 0;
}
/*- End of function --------------------------------------------------------*/

static void non_ecm_push(t38_gateway_state_t *t)
{
    t38_gateway_to_t38_state_t *s;

    s = &t->core.to_t38;
    if (s->data_ptr)
    {
        if (t38_core_send_data(&t->t38x.t38, t->t38x.current_tx_data_type, T38_FIELD_T4_NON_ECM_DATA, s->data, s->data_ptr, T38_PACKET_CATEGORY_IMAGE_DATA) < 0)
            span_log(&t->logging, SPAN_LOG_WARNING, "T.38 send failed\n");
        /*endif*/
        s->in_bits += s->bits_absorbed;
        s->out_octets += s->data_ptr;
        s->bits_absorbed = 0;
        s->data_ptr = 0;
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void non_ecm_put_bit(void *user_data, int bit)
{
    t38_gateway_state_t *t;
    t38_gateway_to_t38_state_t *s;

    if (bit < 0)
    {
        non_ecm_rx_status(user_data, bit);
        return;
    }
    /*endif*/
    t = (t38_gateway_state_t *) user_data;
    s = &t->core.to_t38;

    s->in_bits++;
    bit &= 1;
    s->bit_stream = (s->bit_stream << 1) | bit;
    if (++s->bit_no >= 8)
    {
        s->data[s->data_ptr++] = (uint8_t) s->bit_stream & 0xFF;
        if (s->data_ptr >= s->octets_per_data_packet)
            non_ecm_push(t);
        /*endif*/
        s->bit_no = 0;
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void non_ecm_remove_fill_and_put_bit(void *user_data, int bit)
{
    t38_gateway_state_t *t;
    t38_gateway_to_t38_state_t *s;

    if (bit < 0)
    {
        non_ecm_rx_status(user_data, bit);
        return;
    }
    /*endif*/
    t = (t38_gateway_state_t *) user_data;
    s = &t->core.to_t38;

    s->bits_absorbed++;
    bit &= 1;
    /* Drop any extra zero bits when we already have enough for an EOL symbol. */
    /* The snag here is that if we just look for 11 bits, a line ending with
       a code that has trailing zero bits will cause problems. The longest run of
       trailing zeros for any code is 3, so we need to look for at least 14 zeros
       if we don't want to actually analyse the compressed data in depth. This means
       we do not strip every fill bit, but we strip most of them. */
    if ((s->bit_stream & 0x3FFF) == 0  &&  bit == 0)
    {
        if (s->bits_absorbed > 2*8*s->octets_per_data_packet)
        {
            /* We need to pump out what we have, even though we have not accumulated a full
               buffer of data. If we don't, we stand to delay rows excessively, so the far
               end gateway (assuming the far end is a gateway) cannot play them out. */
            non_ecm_push(t);
        }
        /*endif*/
        return;
    }
    /*endif*/
    s->bit_stream = (s->bit_stream << 1) | bit;
    if (++s->bit_no >= 8)
    {
        s->data[s->data_ptr++] = (uint8_t) s->bit_stream & 0xFF;
        if (s->data_ptr >= s->octets_per_data_packet)
            non_ecm_push(t);
        /*endif*/
        s->bit_no = 0;
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void hdlc_rx_status(hdlc_rx_state_t *t, int status)
{
    t38_gateway_state_t *s;
    int category;

    s = (t38_gateway_state_t *) t->frame_user_data;
    span_log(&s->logging, SPAN_LOG_FLOW, "HDLC signal status is %s (%d)\n", signal_status_to_str(status), status);
    switch (status)
    {
    case SIG_STATUS_TRAINING_IN_PROGRESS:
        announce_training(s);
        break;
    case SIG_STATUS_TRAINING_FAILED:
        break;
    case SIG_STATUS_TRAINING_SUCCEEDED:
        /* The modem is now trained. */
        s->audio.modems.rx_signal_present = true;
        s->audio.modems.rx_trained = true;
        s->core.short_train = true;
        /* Behave like HDLC preamble has been announced. */
        t->framing_ok_announced = true;
        to_t38_buffer_init(&s->core.to_t38);
        break;
    case SIG_STATUS_CARRIER_UP:
        /* Reset the HDLC receiver. */
        t->raw_bit_stream = 0;
        t->len = 0;
        t->num_bits = 0;
        t->flags_seen = 0;
        t->framing_ok_announced = false;
        to_t38_buffer_init(&s->core.to_t38);
        break;
    case SIG_STATUS_CARRIER_DOWN:
        if (t->framing_ok_announced)
        {
            category = is_control_data_type(s->t38x.current_tx_data_type)  ?  T38_PACKET_CATEGORY_CONTROL_DATA_END  :  T38_PACKET_CATEGORY_IMAGE_DATA_END;
            if (t38_core_send_data(&s->t38x.t38, s->t38x.current_tx_data_type, T38_FIELD_HDLC_SIG_END, NULL, 0, category) < 0)
                span_log(&s->logging, SPAN_LOG_WARNING, "T.38 send failed\n");
            /*endif*/
            t38_core_send_indicator(&s->t38x.t38, T38_IND_NO_SIGNAL);
            t->framing_ok_announced = false;
        }
        /*endif*/
        restart_rx_modem(s);
        if (s->core.timed_mode == TIMED_MODE_TCF_PREDICTABLE_MODEM_START_BEGIN)
        {
            /* If we are doing TCF, we need to announce the fast carrier training very
               quickly, to ensure it starts 75+-20ms after the HDLC carrier ends. Waiting until
               it trains will be too late. We need to announce the fast modem a fixed time after
               the end of the V.21 carrier, in anticipation of its arrival. If we announce it,
               and it doesn't arrive, we will worry about that later. */
            s->core.samples_to_timeout = milliseconds_to_samples(75);
            s->core.timed_mode = TIMED_MODE_TCF_PREDICTABLE_MODEM_START_PAST_V21_MODEM;
        }
        /*endif*/
        break;
    default:
        span_log(&s->logging, SPAN_LOG_WARNING, "Unexpected HDLC special bit - %d!\n", status);
        break;
    }
    /*endswitch*/
}
/*- End of function --------------------------------------------------------*/

static void rx_flag_or_abort(hdlc_rx_state_t *t)
{
    t38_gateway_state_t *s;
    t38_gateway_to_t38_state_t *u;
    int category;

    s = (t38_gateway_state_t *) t->frame_user_data;
    u = &s->core.to_t38;
    if ((t->raw_bit_stream & 0x01))
    {
        /* Hit HDLC abort */
        t->rx_aborts++;
        if (t->flags_seen < t->framing_ok_threshold)
            t->flags_seen = 0;
        else
            t->flags_seen = t->framing_ok_threshold - 1;
        /*endif*/
        if (t->len > 0)
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "HDLC frame aborted at %d\n", t->len);
            /* If we have sent some of this frame we need to treat the abort as though it is a CRC error,
               as reporting a bad CRC is the only way T.38 allows us to scrub a frame in progress. */
            /* It seems some boxes may not like us sending a _SIG_END here, and then another
               when the carrier actually drops. Lets just send T38_FIELD_HDLC_FCS_OK here. */
            if (t->len > 2)
            {
                category = is_control_data_type(s->t38x.current_tx_data_type)  ?  T38_PACKET_CATEGORY_CONTROL_DATA  :  T38_PACKET_CATEGORY_IMAGE_DATA;
                if (t38_core_send_data(&s->t38x.t38, s->t38x.current_tx_data_type, T38_FIELD_HDLC_FCS_BAD, NULL, 0, category) < 0)
                    span_log(&s->logging, SPAN_LOG_WARNING, "T.38 send failed\n");
                /*endif*/
            }
            /*endif*/
        }
        /*endif*/
    }
    else
    {
        /* Hit HDLC flag */
        if (t->flags_seen >= t->framing_ok_threshold)
        {
            category = is_control_data_type(s->t38x.current_tx_data_type)  ?  T38_PACKET_CATEGORY_CONTROL_DATA  :  T38_PACKET_CATEGORY_IMAGE_DATA;
            if (t->len)
            {
                /* This is not back-to-back flags */
                if (t->len >= 2)
                {
                    if (u->data_ptr)
                    {
                        bit_reverse(u->data, t->buffer + t->len - 2 - u->data_ptr, u->data_ptr);
                        if (t38_core_send_data(&s->t38x.t38, s->t38x.current_tx_data_type, T38_FIELD_HDLC_DATA, u->data, u->data_ptr, category) < 0)
                            span_log(&s->logging, SPAN_LOG_WARNING, "T.38 send failed\n");
                        /*endif*/
                    }
                    /*endif*/
                    if (t->num_bits != 7)
                    {
                        t->rx_crc_errors++;
                        span_log(&s->logging, SPAN_LOG_FLOW, "HDLC frame type %s, misaligned terminating flag at %d\n", t30_frametype(t->buffer[2]), t->len);
                        /* It seems some boxes may not like us sending a _SIG_END here, and then another
                           when the carrier actually drops. Lets just send T38_FIELD_HDLC_FCS_OK here. */
                        if (t->len > 2)
                        {
                            if (t38_core_send_data(&s->t38x.t38, s->t38x.current_tx_data_type, T38_FIELD_HDLC_FCS_BAD, NULL, 0, category) < 0)
                                span_log(&s->logging, SPAN_LOG_WARNING, "T.38 send failed\n");
                            /*endif*/
                        }
                        /*endif*/
                    }
                    else if ((u->crc & 0xFFFF) != 0xF0B8)
                    {
                        t->rx_crc_errors++;
                        span_log(&s->logging, SPAN_LOG_FLOW, "HDLC frame type %s, bad CRC at %d\n", t30_frametype(t->buffer[2]), t->len);
                        /* It seems some boxes may not like us sending a _SIG_END here, and then another
                           when the carrier actually drops. Lets just send T38_FIELD_HDLC_FCS_OK here. */
                        if (t->len > 2)
                        {
                            if (t38_core_send_data(&s->t38x.t38, s->t38x.current_tx_data_type, T38_FIELD_HDLC_FCS_BAD, NULL, 0, category) < 0)
                                span_log(&s->logging, SPAN_LOG_WARNING, "T.38 send failed\n");
                            /*endif*/
                        }
                        /*endif*/
                    }
                    else
                    {
                        t->rx_frames++;
                        t->rx_bytes += t->len - 2;
                        span_log(&s->logging, SPAN_LOG_FLOW, "HDLC frame type %s, CRC OK\n", t30_frametype(t->buffer[2]));
#if defined(SPANDSP_SUPPORT_V34)
                        if (s->t38x.current_tx_data_type == T38_DATA_V21)
                            v34_gw_saw_control_frame(s);
                        /*endif*/
#endif
                        if (is_control_data_type(s->t38x.current_tx_data_type))
                        {
                            monitor_control_messages(s, true, t->buffer, t->len - 2);
                            if (s->core.real_time_frame_handler)
                                s->core.real_time_frame_handler(s->core.real_time_frame_user_data, true, t->buffer, t->len - 2);
                            /*endif*/
                        }
                        else
                        {
                            /* Make sure we go back to short training if CTC/CTR has kicked us into
                               long training. Any successful HDLC frame received at a rate other than
                               V.21 is an adequate indication we should change. */
                            s->core.short_train = true;
                        }
                        /*endif*/
                        /* It seems some boxes may not like us sending a _SIG_END here, and then another
                           when the carrier actually drops. Lets just send T38_FIELD_HDLC_FCS_OK here. */
                        if (t38_core_send_data(&s->t38x.t38, s->t38x.current_tx_data_type, T38_FIELD_HDLC_FCS_OK, NULL, 0, category) < 0)
                            span_log(&s->logging, SPAN_LOG_WARNING, "T.38 send failed\n");
                        /*endif*/
                    }
                    /*endif*/
                }
                else
                {
                    /* Frame too short */
                    t->rx_length_errors++;
                }
                /*endif*/
            }
            /*endif*/
        }
        else
        {
            /* Check the flags are back-to-back when testing for valid preamble. This
               greatly reduces the chances of false preamble detection, and anything
               which doesn't send them back-to-back is badly broken. When we are one
               flag away from OK we should not apply the back-to-back consition, as
               between an abort and the following start of frame things might not be
               octet aligned. */
            if (t->flags_seen != t->framing_ok_threshold - 1  &&  t->num_bits != 7)
                t->flags_seen = 0;
            /*endif*/
            if (++t->flags_seen >= t->framing_ok_threshold  &&  !t->framing_ok_announced)
            {
                if (s->t38x.current_tx_data_type == T38_DATA_V21)
                {
                    t38_core_send_indicator(&s->t38x.t38, set_slow_packetisation(s));
                    s->audio.modems.rx_signal_present = true;
                }
#if defined(SPANDSP_SUPPORT_V34)
                else if (is_v34_data_type(s->t38x.current_tx_data_type))
                {
                    /* Say which V.34 channel the frames which follow belong to */
                    v34_gw_t38_channel(s, s->t38x.current_tx_data_type);
                }
#endif
                /*endif*/
                if (s->t38x.in_progress_rx_indicator == T38_IND_CNG  &&  !is_v34_data_type(s->t38x.current_tx_data_type))
                    set_next_tx_type(s);
                /*endif*/
                t->framing_ok_announced = true;
            }
            /*endif*/
        }
        /*endif*/
    }
    /*endif*/
    t->len = 0;
    t->num_bits = 0;
    u->crc = 0xFFFF;
    u->data_ptr = 0;
    s->t38x.corrupt_current_frame[1] = false;
}
/*- End of function --------------------------------------------------------*/

static void t38_hdlc_rx_put_bit(hdlc_rx_state_t *t, int new_bit)
{
    t38_gateway_state_t *s;
    t38_gateway_to_t38_state_t *u;
    int category;

    if (new_bit < 0)
    {
        hdlc_rx_status(t, new_bit);
        return;
    }
    /*endif*/
    t->raw_bit_stream = (t->raw_bit_stream << 1) | (new_bit & 1);
    if ((t->raw_bit_stream & 0x3E) == 0x3E)
    {
        /* There are at least 5 ones in a row. We could be at a:
            - point where stuffing occurs
            - a flag
            - an abort
            - the result of bit errors */
        /* Is this a bit to be skipped for destuffing? */
        if ((t->raw_bit_stream & 0x41) == 0)
            return;
        /*endif*/
        /* Is this a flag or abort? */
        if ((t->raw_bit_stream & 0xFE) == 0x7E)
        {
            rx_flag_or_abort(t);
            return;
        }
        /*endif*/
    }
    /*endif*/
    t->num_bits++;
    if (t->flags_seen < t->framing_ok_threshold)
        return;
    /*endif*/
    t->byte_in_progress = (t->byte_in_progress >> 1) | ((t->raw_bit_stream & 0x01) << 7);
    if (t->num_bits != 8)
        return;
    /*endif*/
    t->num_bits = 0;
    s = (t38_gateway_state_t *) t->frame_user_data;
    u = &s->core.to_t38;
    if (t->len >= (int) sizeof(t->buffer))
    {
        /* This is too long. Abandon the frame, and wait for the next flag octet. */
        if ((t->len + HDLC_TRAMISSION_LAG_OCTETS) >= u->octets_per_data_packet)
        {
            /* We will have sent some of this frame already, so we need to send termination of this bad HDLC frame. */
            category = is_control_data_type(s->t38x.current_tx_data_type)  ?  T38_PACKET_CATEGORY_CONTROL_DATA  :  T38_PACKET_CATEGORY_IMAGE_DATA;
            if (t38_core_send_data(&s->t38x.t38, s->t38x.current_tx_data_type, T38_FIELD_HDLC_FCS_BAD, NULL, 0, category) < 0)
                span_log(&s->logging, SPAN_LOG_WARNING, "T.38 send failed\n");
            /*endif*/
        }
        /*endif*/
        t->rx_length_errors++;
        t->flags_seen = t->framing_ok_threshold - 1;
        t->len = 0;
        return;
    }
    /*endif*/
    t->buffer[t->len] = (uint8_t) t->byte_in_progress;
    if (t->len == 1)
    {
        /* All valid HDLC frames in FAX communication begin 0xFF 0x03 or 0xFF 0x13.
           Anything else is bogus. */
        if (t->buffer[0] != 0xFF  ||  (t->buffer[1] & 0xEF) != 0x03)
        {
            /* Abandon the frame, and wait for the next flag octet. */
            /* If this is a real frame, where one of these first two octets has a bit
               error, we will fail to forward the frame with a CRC error, as we do for
               other bad frames. This will affect the timing of what goes forward.
               Hopefully such timing changes will have less frequent bad effects than
               the consequences of a bad bit stream simulating an HDLC frame start. */
            span_log(&s->logging, SPAN_LOG_FLOW, "Bad HDLC frame header. Abandoning frame.\n");
            t->flags_seen = t->framing_ok_threshold - 1;
            t->len = 0;
            return;
        }
        /*endif*/
    }
    /*endif*/
    /* Calculate the CRC progressively, before we start altering the frame */
    u->crc = crc_itu16_calc(&t->buffer[t->len], 1, u->crc);
    /* Make the transmission lag by two octets, so we do not send the CRC, and
       do not report the CRC result too late. */
    if (++t->len <= HDLC_TRAMISSION_LAG_OCTETS)
        return;
    /*endif*/
    if (is_control_data_type(s->t38x.current_tx_data_type))
    {
        /* The V.21 control messages need to be monitored, and possibly corrupted, to manage the
           man-in-the-middle role of T.38 */
        edit_control_messages(s, 1, t->buffer, t->len);
    }
    /*endif*/
    if (++u->data_ptr >= u->octets_per_data_packet)
    {
        bit_reverse(u->data, &t->buffer[t->len - HDLC_TRAMISSION_LAG_OCTETS - u->data_ptr], u->data_ptr);
        category = is_control_data_type(s->t38x.current_tx_data_type)  ?  T38_PACKET_CATEGORY_CONTROL_DATA  :  T38_PACKET_CATEGORY_IMAGE_DATA;
        if (t38_core_send_data(&s->t38x.t38, s->t38x.current_tx_data_type, T38_FIELD_HDLC_DATA, u->data, u->data_ptr, category) < 0)
            span_log(&s->logging, SPAN_LOG_WARNING, "T.38 send failed\n");
        /*endif*/
        /* Since we delay transmission by 2 octets, we should now have sent the last of the data octets when
           we have just received the last of the CRC octets. */
        u->data_ptr = 0;
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static int restart_rx_modem(t38_gateway_state_t *s)
{
    fax_modems_state_t *t;

    if (s->core.to_t38.in_bits  ||  s->core.to_t38.out_octets)
    {
        span_log(&s->logging,
                 SPAN_LOG_FLOW,
                 "%d incoming audio bits.  %d outgoing T.38 octets\n",
                 s->core.to_t38.in_bits,
                 s->core.to_t38.out_octets);
        s->core.to_t38.in_bits = 0;
        s->core.to_t38.out_octets = 0;
    }
    /*endif*/
    span_log(&s->logging,
             SPAN_LOG_FLOW,
             "Restart rx modem - modem = %d, short train = %d, ECM = %d\n",
             s->core.fast_rx_modem,
             s->core.short_train,
             s->core.ecm_mode);

    t = &s->audio.modems;
    t->rx_signal_present = false;
    t->rx_trained = false;
    /* Default to the transmit data being V.21, unless a faster modem pops up trained. */
    s->t38x.current_tx_data_type = T38_DATA_V21;
    //fax_modems_start_slow_modem(t, FAX_MODEM_V21_RX);
    fsk_rx_init(&t->v21_rx, &preset_fsk_specs[FSK_V21CH2], FSK_FRAME_MODE_SYNC, (span_put_bit_func_t) t38_hdlc_rx_put_bit, &t->hdlc_rx);
    hdlc_rx_init(&t->hdlc_rx, false, true, HDLC_FRAMING_OK_THRESHOLD, NULL, s);
#if 0
    fsk_rx_set_signal_cutoff(&t->v21_rx, -39.09f);
#endif
    if (s->core.image_data_mode  &&  s->core.ecm_mode)
    {
        fax_modems_set_put_bit(t, (span_put_bit_func_t) t38_hdlc_rx_put_bit, &t->hdlc_rx);
    }
    else
    {
        if (s->core.image_data_mode  &&  s->core.to_t38.fill_bit_removal)
            fax_modems_set_put_bit(t, (span_put_bit_func_t) non_ecm_remove_fill_and_put_bit, s);
        else
            fax_modems_set_put_bit(t, (span_put_bit_func_t) non_ecm_put_bit, s);
        /*endif*/
    }
    /*endif*/
    to_t38_buffer_init(&s->core.to_t38);
    s->core.to_t38.octets_per_data_packet = 1;
    t->deferred_rx_handler_updates = true;
    switch (s->core.fast_rx_modem)
    {
    case FAX_MODEM_V27TER_RX:
    case FAX_MODEM_V29_RX:
    case FAX_MODEM_V17_RX:
        fax_modems_start_fast_modem(t, s->core.fast_rx_modem, s->core.fast_bit_rate, s->core.short_train, false);
        s->core.fast_rx_active = s->core.fast_rx_modem;
        break;
    case FAX_MODEM_V21_RX:
    default:
        //fax_modems_start_slow_modem(t, FAX_MODEM_V21_RX);
        fax_modems_set_rx_handler(t, (span_rx_handler_t) &fsk_rx, &t->v21_rx, (span_rx_fillin_handler_t) &fsk_rx_fillin, &t->v21_rx);
        s->core.fast_rx_active = FAX_MODEM_NONE;
        break;
    }
    /*endswitch*/
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void update_rx_timing(t38_gateway_state_t *s, int len)
{
    if (s->core.samples_to_timeout > 0)
    {
        if ((s->core.samples_to_timeout -= len) <= 0)
        {
            switch (s->core.timed_mode)
            {
            case TIMED_MODE_TCF_PREDICTABLE_MODEM_START_PAST_V21_MODEM:
                /* Timed announcement of training, 75ms after the DCS carrier fell. */
                announce_training(s);
                s->core.timed_mode = TIMED_MODE_TCF_PREDICTABLE_MODEM_START_FAST_MODEM_ANNOUNCED;
                break;
            case TIMED_MODE_TCF_PREDICTABLE_MODEM_START_FAST_MODEM_SEEN:
                /* Timed announcement of training, 75ms after the DCS carrier fell. */
                announce_training(s);
                /* Use a timeout to ride over TEP, if it is present */
                s->core.samples_to_timeout = milliseconds_to_samples(500);
                s->core.timed_mode = TIMED_MODE_TCF_PREDICTABLE_MODEM_START_FAST_MODEM_ANNOUNCED;
                break;
            case TIMED_MODE_TCF_PREDICTABLE_MODEM_START_FAST_MODEM_ANNOUNCED:
                s->core.timed_mode = TIMED_MODE_IDLE;
                span_log(&s->logging, SPAN_LOG_FLOW, "TEP jamming expired\n");
                break;
            case TIMED_MODE_STARTUP:
                /* Ensure a no-signal condition goes out the moment the received audio starts */
                t38_core_send_indicator(&s->t38x.t38, T38_IND_NO_SIGNAL);
                s->core.timed_mode = TIMED_MODE_IDLE;
                break;
            default:
                break;
            }
            /*endswitch*/
        }
        /*endif*/
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) t38_gateway_rx(t38_gateway_state_t *s, int16_t amp[], int len)
{
    int i;

#if defined(LOG_FAX_AUDIO)
    if (s->audio.modems.audio_rx_log >= 0)
        write(s->audio.modems.audio_rx_log, amp, len*sizeof(int16_t));
    /*endif*/
#endif
    update_rx_timing(s, len);
    for (i = 0;  i < len;  i++)
        amp[i] = dc_restore(&s->audio.modems.dc_restore, amp[i]);
    /*endfor*/
#if defined(SPANDSP_SUPPORT_V34)
    if (v34_gw_rx(s, amp, len))
        return 0;
    /*endif*/
#endif
    if (s->audio.modems.rx_handler)
        s->audio.modems.rx_handler(s->audio.modems.rx_user_data, amp, len);
    /*endif*/
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) t38_gateway_rx_fillin(t38_gateway_state_t *s, int len)
{
    /* To mitigate the effect of lost packets on a packet network we should
       try to sustain the status quo. If there is no receive modem running, keep
       things that way. If there is a receive modem running, try to sustain its
       operation, without causing a phase hop, or letting its adaptive functions
       diverge. */
#if defined(LOG_FAX_AUDIO)
    if (s->audio.modems.audio_rx_log >= 0)
    {
        int i;
#if defined(_MSC_VER)
        int16_t *amp = (int16_t *) _alloca(sizeof(int16_t)*len);
#else
        int16_t amp[len];
#endif

        vec_zeroi16(amp, len);
        write(s->audio.modems.audio_rx_log, amp, len*sizeof(int16_t));
    }
    /*endif*/
#endif
    update_rx_timing(s, len);
#if defined(SPANDSP_SUPPORT_V34)
    if (v34_gw_rx_fillin(s, len))
        return 0;
    /*endif*/
#endif
    /* TODO: handle the modems properly */
    s->audio.modems.rx_fillin_handler(s->audio.modems.rx_fillin_user_data, len);
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) t38_gateway_tx(t38_gateway_state_t *s, int16_t amp[], int max_len)
{
    int len;
#if defined(LOG_FAX_AUDIO)
    int required_len;

    required_len = max_len;
#endif
#if defined(SPANDSP_SUPPORT_V34)
    if (v34_gw_tx(s, amp, max_len, &len))
    {
#if defined(LOG_FAX_AUDIO)
        if (s->audio.modems.audio_tx_log >= 0)
            write(s->audio.modems.audio_tx_log, amp, len*sizeof(int16_t));
        /*endif*/
#endif
        return len;
    }
    /*endif*/
#endif
    if ((len = s->audio.modems.tx_handler(s->audio.modems.tx_user_data, amp, max_len)) < max_len)
    {
        if (set_next_tx_type(s))
        {
            /* Give the new handler a chance to file the remaining buffer space */
            len += s->audio.modems.tx_handler(s->audio.modems.tx_user_data, &amp[len], max_len - len);
            if (len < max_len)
            {
                silence_gen_set(&s->audio.modems.silence_gen, 0);
                set_next_tx_type(s);
            }
            /*endif*/
        }
        /*endif*/
    }
    /*endif*/
    if (s->audio.modems.transmit_on_idle)
    {
        /* Pad to the requested length with silence */
        vec_zeroi16(&amp[len], max_len - len);
        len = max_len;
    }
    /*endif*/
#if defined(LOG_FAX_AUDIO)
    if (s->audio.modems.audio_tx_log >= 0)
    {
        if (len < required_len)
            vec_zeroi16(&amp[len], required_len - len);
        /*endif*/
        write(s->audio.modems.audio_tx_log, amp, required_len*sizeof(int16_t));
    }
    /*endif*/
#endif
    return len;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) t38_gateway_get_transfer_statistics(t38_gateway_state_t *s, t38_stats_t *t)
{
    memset(t, 0, sizeof(*t));
    t->bit_rate = s->core.fast_bit_rate;
#if defined(SPANDSP_SUPPORT_V34)
    if (s->core.v34.phase == GW_V34_ACTIVE)
    {
        t->bit_rate = v34_gw_audio_rate(s);
        if (t->bit_rate <= 0)
            t->bit_rate = s->core.v34.start_rate;
        /*endif*/
    }
    /*endif*/
#endif
    t->error_correcting_mode = s->core.ecm_mode;
    t->pages_transferred = s->core.pages_confirmed;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(t38_core_state_t *) t38_gateway_get_t38_core_state(t38_gateway_state_t *s)
{
    return &s->t38x.t38;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(logging_state_t *) t38_gateway_get_logging_state(t38_gateway_state_t *s)
{
    return &s->logging;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) t38_gateway_set_ecm_capability(t38_gateway_state_t *s, bool ecm_allowed)
{
    s->core.ecm_allowed = ecm_allowed;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) t38_gateway_set_transmit_on_idle(t38_gateway_state_t *s, bool transmit_on_idle)
{
    s->audio.modems.transmit_on_idle = transmit_on_idle;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) t38_gateway_set_supported_modems(t38_gateway_state_t *s, int supported_modems)
{
    s->core.supported_modems = supported_modems;
    if ((s->core.supported_modems & T30_SUPPORT_V17))
        t38_set_fastest_image_data_rate(&s->t38x.t38, 14400);
    else if ((s->core.supported_modems & T30_SUPPORT_V29))
        t38_set_fastest_image_data_rate(&s->t38x.t38, 9600);
    else
        t38_set_fastest_image_data_rate(&s->t38x.t38, 4800);
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) t38_gateway_set_nsx_suppression(t38_gateway_state_t *s,
                                                   const uint8_t *from_t38,
                                                   int from_t38_len,
                                                   const uint8_t *from_modem,
                                                   int from_modem_len)
{
    if (from_t38_len >= 0)
        s->t38x.suppress_nsx_len[0] = ((from_t38_len < MAX_NSX_SUPPRESSION)  ?  from_t38_len  :  MAX_NSX_SUPPRESSION) + 3;
    /*endif*/
    if (from_t38)
        memcpy(s->t38x.suppress_nsx_string[0], from_t38, s->t38x.suppress_nsx_len[0]);
    /*endif*/
    if (from_modem_len >= 0)
        s->t38x.suppress_nsx_len[1] = ((from_modem_len < MAX_NSX_SUPPRESSION)  ?  from_modem_len  :  MAX_NSX_SUPPRESSION) + 3;
    /*endif*/
    if (from_modem)
        memcpy(s->t38x.suppress_nsx_string[1], from_modem, s->t38x.suppress_nsx_len[1]);
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) t38_gateway_set_tep_mode(t38_gateway_state_t *s, bool use_tep)
{
    fax_modems_set_tep_mode(&s->audio.modems, use_tep);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) t38_gateway_set_fill_bit_removal(t38_gateway_state_t *s, bool remove)
{
    s->core.to_t38.fill_bit_removal = remove;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) t38_gateway_set_real_time_frame_handler(t38_gateway_state_t *s,
                                                           t38_gateway_real_time_frame_handler_t handler,
                                                           void *user_data)
{
    s->core.real_time_frame_handler = handler;
    s->core.real_time_frame_user_data = user_data;
}
/*- End of function --------------------------------------------------------*/

static int t38_gateway_audio_init(t38_gateway_state_t *s)
{
    fax_modems_init(&s->audio.modems,
                    false,
                    NULL,
                    hdlc_underflow_handler,
                    non_ecm_put_bit,
                    t38_non_ecm_buffer_get_bit,
                    tone_detected,
                    s);
    /* We need to use progressive HDLC transmit, and a special HDLC receiver, which is different
       from the other uses of FAX modems. */
    hdlc_tx_init(&s->audio.modems.hdlc_tx, false, 2, true, hdlc_underflow_handler, s);
    fsk_rx_set_put_bit(&s->audio.modems.v21_rx, (span_put_bit_func_t) t38_hdlc_rx_put_bit, &s->audio.modems.hdlc_rx);
    /* TODO: Don't use the very low cutoff levels we would like to. We get some quirks if we do.
       We need to sort this out. */
    fsk_rx_set_signal_cutoff(&s->audio.modems.v21_rx, -30.0f);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static int t38_gateway_t38_init(t38_gateway_state_t *t,
                                t38_tx_packet_handler_t tx_packet_handler,
                                void *tx_packet_user_data)
{
    t38_gateway_t38_state_t *s;

    s = &t->t38x;
    t38_core_init(&s->t38,
                  process_rx_indicator,
                  process_rx_data,
                  process_rx_missing,
                  (void *) t,
                  tx_packet_handler,
                  tx_packet_user_data);
    t38_set_redundancy_control(&s->t38, T38_PACKET_CATEGORY_INDICATOR, INDICATOR_TX_COUNT);
    t38_set_redundancy_control(&s->t38, T38_PACKET_CATEGORY_CONTROL_DATA, DATA_TX_COUNT);
    t38_set_redundancy_control(&s->t38, T38_PACKET_CATEGORY_CONTROL_DATA_END, DATA_END_TX_COUNT);
    t38_set_redundancy_control(&s->t38, T38_PACKET_CATEGORY_IMAGE_DATA, DATA_TX_COUNT);
    t38_set_redundancy_control(&s->t38, T38_PACKET_CATEGORY_IMAGE_DATA_END, DATA_END_TX_COUNT);
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(size_t) t38_gateway_state_size(void)
{
    return sizeof(t38_gateway_state_t);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(t38_gateway_state_t *) t38_gateway_init(t38_gateway_state_t *s,
                                                     t38_tx_packet_handler_t tx_packet_handler,
                                                     void *tx_packet_user_data)
{
    if (tx_packet_handler == NULL)
        return NULL;
    /*endif*/
    if (s == NULL)
    {
        if ((s = (t38_gateway_state_t *) span_alloc(sizeof(*s))) == NULL)
            return NULL;
        /*endif*/
    }
    /*endif*/
    memset(s, 0, sizeof(*s));
    span_log_init(&s->logging, SPAN_LOG_NONE, NULL);
    span_log_set_protocol(&s->logging, "T.38G");

    t38_gateway_audio_init(s);
    t38_gateway_t38_init(s, tx_packet_handler, tx_packet_user_data);

    fax_modems_set_rx_active(&s->audio.modems, true);
    t38_gateway_set_supported_modems(s, T30_SUPPORT_V27TER | T30_SUPPORT_V29 | T30_SUPPORT_V17);
    t38_gateway_set_nsx_suppression(s, (const uint8_t *) "\xFF\x00\x00", 3, (const uint8_t *) "\xFF\x00\x00", 3);

    s->core.to_t38.octets_per_data_packet = 1;
    s->core.ecm_allowed = true;
    t38_non_ecm_buffer_init(&s->core.non_ecm_to_modem, false, 0);
    restart_rx_modem(s);
    s->core.timed_mode = TIMED_MODE_STARTUP;
    s->core.samples_to_timeout = 1;
#if defined(LOG_FAX_AUDIO)
    {
        char buf[100 + 1];
        struct tm *tm;
        time_t now;

        time(&now);
        tm = localtime(&now);
        sprintf(buf,
                "/tmp/t38-rx-audio-%p-%02d%02d%02d%02d%02d%02d",
                s,
                tm->tm_year%100,
                tm->tm_mon + 1,
                tm->tm_mday,
                tm->tm_hour,
                tm->tm_min,
                tm->tm_sec);
        s->audio.modems.audio_rx_log = open(buf, O_CREAT | O_TRUNC | O_WRONLY, 0666);
        sprintf(buf,
                "/tmp/t38-tx-audio-%p-%02d%02d%02d%02d%02d%02d",
                s,
                tm->tm_year%100,
                tm->tm_mon + 1,
                tm->tm_mday,
                tm->tm_hour,
                tm->tm_min,
                tm->tm_sec);
        s->audio.modems.audio_tx_log = open(buf, O_CREAT | O_TRUNC | O_WRONLY, 0666);
    }
#endif
    return s;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) t38_gateway_release(t38_gateway_state_t *s)
{
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) t38_gateway_free(t38_gateway_state_t *s)
{
    span_free(s);
    return 0;
}
/*- End of function --------------------------------------------------------*/
/*- End of file ------------------------------------------------------------*/
