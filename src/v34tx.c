/*
 * SpanDSP - a series of DSP components for telephony
 *
 * v34tx.c - ITU V.34 modem, transmit part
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

/*! \file */

/* THIS IS A WORK IN PROGRESS - NOT YET FUNCTIONAL! */

#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#include <stdlib.h>
#include <inttypes.h>
#include <string.h>
#include <stdio.h>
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

#include "spandsp/telephony.h"
#include "spandsp/alloc.h"
#include "spandsp/fast_convert.h"
#include "spandsp/saturated.h"
#include "spandsp/logging.h"
#include "spandsp/bit_operations.h"
#include "spandsp/bitstream.h"
#include "spandsp/complex.h"
#include "spandsp/vector_float.h"
#include "spandsp/complex_vector_float.h"
#include "spandsp/vector_int.h"
#include "spandsp/complex_vector_int.h"
#include "spandsp/modem_echo.h"
#include "spandsp/async.h"
#include "spandsp/power_meter.h"
#include "spandsp/arctan2.h"
#include "spandsp/dds.h"
#include "spandsp/crc.h"
#include "spandsp/complex_filters.h"

#include "spandsp/v29rx.h"
#include "spandsp/v34.h"

#include "spandsp/private/bitstream.h"
#include "spandsp/private/logging.h"
#include "spandsp/private/power_meter.h"
#include "spandsp/private/modem_echo.h"
#include "spandsp/private/v34.h"

#include "v22bis_tx_rrc.h"

#include "v34_tx_2400_rrc.h"
#include "v34_tx_2743_rrc.h"
#include "v34_tx_2800_rrc.h"
#include "v34_tx_3000_rrc.h"
#include "v34_tx_3200_rrc.h"
#include "v34_tx_3429_rrc.h"

#include "v34_local.h"
#include "v34_tables.h"
#include "v34_superconstellation_map.h"
#include "v34_convolutional_coders.h"
#include "v34_probe_signals.h"
#include "v34_shell_map.h"
#include "v34_tx_pre_emphasis_filters.h"

#if defined(SPANDSP_USE_FIXED_POINT)
#define complex_sig_set(re,im) complex_seti16(re,im)
#define complex_sig_t complexi16_t
#else
#define complex_sig_set(re,im) complex_setf(re,im)
#define complex_sig_t complexf_t
#endif

#define FP_Q9_7_TO_F(x)                 ((float) x/128.0f)

#define EQUALIZER_DELTA                 0.21f
#define EQUALIZER_SLOW_ADAPT_RATIO      0.1f

#define V34_TRAINING_SEG_1              0
#define V34_TRAINING_SEG_4              0
#define V34_TRAINING_END                0
#define V34_TRAINING_SHUTDOWN_END       0

#define INFO_FILL_AND_SYNC_BITS         0x4EF

#if defined(SPANDSP_USE_FIXED_POINT)
#define TRAINING_SCALE(x)               ((int16_t) (32767.0f*x + ((x >= 0.0)  ?  0.5  :  -0.5)))
#else
#define TRAINING_SCALE(x)               (x)
#endif

#define TRAINING_AMP                    10.0f

enum
{
    TRAINING_TX_STAGE_NORMAL_OPERATION_V34 = 0,
    TRAINING_TX_STAGE_NORMAL_OPERATION_CC = 1,
    TRAINING_TX_STAGE_PARKED
};

#if defined(SPANDSP_USE_FIXED_POINT)
typedef int16_t tx_shaper_t[V34_TX_FILTER_STEPS];
#else
typedef float tx_shaper_t[V34_TX_FILTER_STEPS];
#endif

static const tx_shaper_t *v34_tx_shapers[] =
{
    tx_pulseshaper_2400,
    tx_pulseshaper_2743,
    tx_pulseshaper_2800,
    tx_pulseshaper_3000,
    tx_pulseshaper_3200,
    tx_pulseshaper_3429
};

static const complex_sig_t zero = {TRAINING_SCALE(0.0f), TRAINING_SCALE(0.0f)};

/* Point 0 of the quarter superconstellation (Figure 5/V.34), rotated clockwise by index*90 degrees.
   This is the 4 point mapping used for TRN, J, J', MP and E (V.34/10.1.3.3 and 10.1.3.8). */
static const complex_sig_t training_constellation_4[4] =
{
    {TRAINING_SCALE( 0.7071068f*TRAINING_AMP), TRAINING_SCALE( 0.7071068f*TRAINING_AMP)},   /*  45 degrees */
    {TRAINING_SCALE( 0.7071068f*TRAINING_AMP), TRAINING_SCALE(-0.7071068f*TRAINING_AMP)},   /* 315 degrees */
    {TRAINING_SCALE(-0.7071068f*TRAINING_AMP), TRAINING_SCALE(-0.7071068f*TRAINING_AMP)},   /* 225 degrees */
    {TRAINING_SCALE(-0.7071068f*TRAINING_AMP), TRAINING_SCALE( 0.7071068f*TRAINING_AMP)}    /* 135 degrees */
};

static const complex_sig_t training_constellation_16[16] =
{
    {TRAINING_SCALE(-1.0f*TRAINING_AMP), TRAINING_SCALE(-1.0f*TRAINING_AMP)},
    {TRAINING_SCALE(-1.0f*TRAINING_AMP), TRAINING_SCALE( 1.0f*TRAINING_AMP)},
    {TRAINING_SCALE( 1.0f*TRAINING_AMP), TRAINING_SCALE( 1.0f*TRAINING_AMP)},
    {TRAINING_SCALE( 1.0f*TRAINING_AMP), TRAINING_SCALE(-1.0f*TRAINING_AMP)},

    {TRAINING_SCALE( 3.0f*TRAINING_AMP), TRAINING_SCALE(-1.0f*TRAINING_AMP)},
    {TRAINING_SCALE(-1.0f*TRAINING_AMP), TRAINING_SCALE(-3.0f*TRAINING_AMP)},
    {TRAINING_SCALE(-3.0f*TRAINING_AMP), TRAINING_SCALE( 1.0f*TRAINING_AMP)},
    {TRAINING_SCALE( 1.0f*TRAINING_AMP), TRAINING_SCALE( 3.0f*TRAINING_AMP)},

    {TRAINING_SCALE(-1.0f*TRAINING_AMP), TRAINING_SCALE( 3.0f*TRAINING_AMP)},
    {TRAINING_SCALE( 3.0f*TRAINING_AMP), TRAINING_SCALE( 1.0f*TRAINING_AMP)},
    {TRAINING_SCALE( 1.0f*TRAINING_AMP), TRAINING_SCALE(-3.0f*TRAINING_AMP)},
    {TRAINING_SCALE(-3.0f*TRAINING_AMP), TRAINING_SCALE(-1.0f*TRAINING_AMP)},

    {TRAINING_SCALE( 3.0f*TRAINING_AMP), TRAINING_SCALE( 3.0f*TRAINING_AMP)},
    {TRAINING_SCALE( 3.0f*TRAINING_AMP), TRAINING_SCALE(-3.0f*TRAINING_AMP)},
    {TRAINING_SCALE(-3.0f*TRAINING_AMP), TRAINING_SCALE(-3.0f*TRAINING_AMP)},
    {TRAINING_SCALE(-3.0f*TRAINING_AMP), TRAINING_SCALE( 3.0f*TRAINING_AMP)}
};

/*
DUPLEX OPERATION
----------------

Duplex caller
-------------
V.8 sequence   | INFO0c |   B   |!B|                   |   B   |!B|L1|   L2   | INFO1c |                                        |S|!S|  MD  |S|!S| PP | TRN |  J  |J'|  TRN |MP |MP |MP'|MP'|E| B1 | Data
---------------|XXXXXXXX|XXXXXXX|XX|-------------------|XXXXXXX|XX|XX|XXXXXXXX|XXXXXXXX|----------------------------------------|X|XX|XXXXXX|X|XX|XXXX|XXXXX|XXXXX|XX|XXXXXX|XXX|XXX|XXX|XXX|X|XXXX|XXXXXXXXXXXXX

Duplex answerer
---------------
V.8 sequence    | INFO0a  | A |  !A  | A |L1|   L2   | A |!A|               |     A    | INFO1a |  | S |!S| MD | S |!S| PP | TRN | J |                       | S |!S|  TRN |MP |MP |MP'|MP'|E| B1 |   Data
----------------|XXXXXXXXX|XXX|XXXXXX|XXX|XX|XXXXXXXX|XXX|XX|---------------|XXXXXXXXXX|XXXXXXXX|--|XXX|XX|XXXX|XXX|XX|XXXX|XXXXX|XXX|-----------------------|XXX|XX|XXXXXX|XXX|XXX|XXX|XXX|X|XXXX|XXXXXXXXXXXXXXX

J       Repetitions of 0x8990 for a 4 point constellation, or 0x89B0 for a 16 point constellation.
J'      A single transmission of 0x899F.
MD      Manufacturer specific training sequence
PP      Preliminary training sequence. 8 symbols, repeated 4 times.
S       90 degree alternations
!S      180 degree shift from S
TRN     Training sequence 4 or 16 symbols scrambled by the scrambler
MP      Modulation parameter sequence
MP'     Modulation parameter sequence with the acknowledgement bit set
A       1200Hz
!A      Phase reversed 1200Hz
B       2400Hz
!B      Phase reversed 2400Hz
ALT
E
*/

/*
HALF-DUPLEX OPERATION
---------------------

Half duplex caller, when caller is source
-----------------------------------------
V.8 sequence  silence  INFO0c  B  !B  L1  L2  B  silence  S  !S  PP  TRN  silence

Half duplex answerer, when caller is source
-------------------------------------------
V.8 sequence silence INFO0a  A  !A  silence  A  INFOh  silence

Half duplex caller, when answerer is source
-------------------------------------------
V.8 sequence  silence  INFO0c  B  !B  silence  B INFOh  silence

Half duplex answerer, when answerer is source
---------------------------------------------
V.8 sequence silence INFO0a  A  !A  L1  L2  A  silence  S  !S  PP  TRN  silence


High speed training sequences:

Caller
------
S  !S  MD  S  !S  PP  TRN  J  J'  TRN  MP  MP'  E  B1  Data

Answer
------
S  !S  MD  S  !S  PP  TRN  J  [wait]  S  !S  TRN  MP  MP'  E  B1  Data

Control channel training sequences:

PPh  ALT  MPh  MPh  E  Data

or

Sh  !Sh  ALT  PPh  ALT  MPh  MPh  E  Data


J       Repetitions of 0x8990 for a 4 point constellation, or 0x89B0 for a 16 point constellation.
J'      A single transmission of 0x899F.
MD      Manufacturer specific training sequence
PP      Preliminary training sequence. 8 symbols, repeated 4 times.
S       90 degree alternations
!S      180 degree shift from S
Sh      90 degree alternations
!Sh     180 degree shift from S
TRN     Training sequence 4 or 16 symbols scrambled by the scrambler
MP      Modulation parameter sequence
MP'     Modulation parameter sequence with the acknowledgement bit set
MPh     Modulation parameter sequence
A       1200Hz
!A      Phase reversed 1200Hz
B       2400Hz
!B      Phase reversed 2400Hz
ALT
E
*/

/*
Power is -16.328760dBm0 V.8

Power is -16.416633dBm0 info0
Power is -16.359079dBm0 tone
Power is -11.280243dBm0 L1
Power is -17.304279dBm0 L2
Power is -16.403152dBm0 tone


Power is -18.137333dBm0 S


Power is -17.194252dBm0 CC

Phase 1 is all nominal

A is 2400Hz 1dB below nominal + guard at nominal

B is 1200Hz at nominal

INFO is 2400Hz at 1dB below nominal + guard 7dB below nominal

INFO is 1200Hz at nominal

L1 is 6dB above nominal

L2 is nominal

CC is 2400Hz at 1dB below nominal + guard 7dB below nominal

CC is 1200Hz at nominal
*/

/*
    Framing terminology:
        2 symbols makes a 4D symbol (k = 0, 1)
        4 4D symbols makes a mapping frame (j = 0, 1, 2, 3)
        P mapping frames makes a data frame (35 or 40ms) (P = 12, 14, 15 or 16)
        J data frames makes a super frame (280ms) (J = 7 or 8)
*/

static void tx_silence_init(v34_state_t *s, int duration);
static void transmission_preamble_init(v34_state_t *s);
static void info0_baud_init(v34_state_t *s);
static bool fdx_info0_again(v34_state_t *s);
static void initial_ab_not_ab_baud_init(v34_state_t *s);
static void l1_l2_signal_init(v34_state_t *s);
static void second_a_baud_init(v34_state_t *s);
static void hdx_post_l2_tone_init(v34_state_t *s);
static void info1_baud_init(v34_state_t *s);
static void infoh_baud_init(v34_state_t *s);
static void s_not_s_baud_init(v34_state_t *s);
static void pp_baud_init(v34_state_t *s);
static void trn_baud_init(v34_state_t *s);
static void b1_baud_init(v34_state_t *s);
static void mp_or_mph_baud_init(v34_state_t *s);
static void e_baud_init(v34_state_t *s);
static void cc_data_baud_init(v34_state_t *s);
static void cc_turn_off_init(v34_state_t *s);
static void pri_turn_off_init(v34_state_t *s);
static void sh_baud_init_v(void *user_data);
static complex_sig_t get_drain_baud(v34_state_t *s);
static complex_sig_t get_hold_baud(v34_state_t *s);
static void v34_tx_give_up(v34_state_t *s);
static void pph_baud_init_v(void *user_data);

/* 6s periods of AC with no answer, before giving up */
#define V34_HDX_MAX_AC_PERIODS      20
/* Times phase 3 may be started again because the recipient asked (V.34/12.3.3) */
#define V34_HDX_MAX_P3_RETRIES      5
/* Control channel retrains (V.34/12.8) allowed before V.34 gives up on the line */
#define V34_HDX_MAX_RETRAINS        5
/* Half-duplex phase 2: INFO0 repeats, and probing restarts or INFOh waits, before
   giving up, as for full-duplex INFO0 */
#define V34_HDX_MAX_INFO0_REPEATS   10
#define V34_HDX_MAX_RESTARTS        10
/* V.34/12.6: 3s at 600 baud */
#define V34_HDX_CC_TIMEOUT          (3*600)
/* V.34/12.4.2.3, 12.6.1.4, 12.6.2.2 and 12.8.1: ALT before MPh or E is at least 16T and at
   most 120T. Some FAX machines need more than 16T of our ALT to train on before E. Send
   close to the most allowed, leaving room for the pulse shaping delay. */
#define V34_HDX_ALT_SYMBOLS         112
/* V.34/12.8.2: the initiator of a retrain sends AC until it hears our PPh. Allow it this
   long (1s) after our PPh before deciding it missed the PPh and sending it again. */
#define V34_HDX_PPH_AGAIN_SYMBOLS   600
/* MPh sent again when the far end goes back to ALT after its MPh, per control channel start */
#define V34_HDX_MAX_MPH_AGAIN       3

/* Enough zero symbols to empty each pulse shaping filter */
#define V34_TX_DRAIN_BAUDS          (V34_TX_FILTER_STEPS/2 + 1)
#define V34_CC_TX_DRAIN_BAUDS       (V34_INFO_TX_FILTER_STEPS/2 + 1)
static void prepare_mph(v34_state_t *s);

/* Control channel startup routines */
static void pph_baud_init(v34_state_t *s);
static void first_alt_baud_init(v34_state_t *s);
static void second_alt_baud_init(v34_state_t *s);
static void sh_baud_init(v34_state_t *s);

static __inline__ int scramble(v34_tx_state_t *s, int in_bit)
{
    int out_bit;

    /* One of the scrambler taps is a variable, so it can be adjusted for caller or answerer operation. */
    out_bit = (in_bit ^ (s->scramble_reg >> s->scrambler_tap) ^ (s->scramble_reg >> (23 - 1))) & 1;
    s->scramble_reg = (s->scramble_reg << 1) | out_bit;
    return out_bit;
}
/*- End of function --------------------------------------------------------*/

static uint16_t crc_bit_block(const uint8_t buf[], int first_bit, int last_bit, uint16_t crc)
{
    int pre;
    int post;

    /* Calculate the CRC between first_bit and last_bit, inclusive, of buf */
    last_bit++;
    pre = first_bit & 0x7;
    first_bit >>= 3;
    if (pre)
    {
        crc = crc_itu16_bits(buf[first_bit] >> pre, (8 - pre), crc);
        first_bit++;
    }
    /*endif*/
    post = last_bit & 0x7;
    last_bit >>= 3;
    if ((last_bit - first_bit) != 0)
        crc = crc_itu16_calc(buf + first_bit, last_bit - first_bit, crc);
    /*endif*/
    if (post)
        crc = crc_itu16_bits(buf[last_bit], post, crc);
    /*endif*/
    return crc;
}
/*- End of function --------------------------------------------------------*/

static int info0_sequence_tx(v34_tx_state_t *s)
{
    uint8_t *t;
    uint16_t crc;
    bitstream_state_t bs;

    log_info0(s->logging, true, &v34_capabilities, s->info0_acknowledgement);
    bitstream_init(&bs, true);
    t = s->txbuf;
    /* 0:3      Fill bits: 1111. */
    /* 4:11     Frame sync: 01110010, where the left-most bit is first in time. */
    bitstream_put(&bs, &t, INFO_FILL_AND_SYNC_BITS, 12);
    /* 12       Set to 1 indicates symbol rate 2743 is supported. */
    bitstream_put(&bs, &t, (v34_capabilities.support_baud_rate_low_carrier[V34_BAUD_RATE_2743])  ?  1  :  0, 1);
    /* 13       Set to 1 indicates symbol rate 2800 is supported. */
    bitstream_put(&bs, &t, (v34_capabilities.support_baud_rate_low_carrier[V34_BAUD_RATE_2800])  ?  1  :  0, 1);
    /* 14       Set to 1 indicates symbol rate 3429 is supported. */
    bitstream_put(&bs, &t, (v34_capabilities.support_baud_rate_low_carrier[V34_BAUD_RATE_3429])  ?  1  :  0, 1);
    /* 15       Set to 1 indicates the ability to transmit at the low carrier frequency with a symbol rate of 3000. */
    bitstream_put(&bs, &t, (v34_capabilities.support_baud_rate_low_carrier[V34_BAUD_RATE_3000])  ?  1  :  0, 1);
    /* 16       Set to 1 indicates the ability to transmit at the high carrier frequency with a symbol rate of 3000. */
    bitstream_put(&bs, &t, (v34_capabilities.support_baud_rate_high_carrier[V34_BAUD_RATE_3000])  ?  1  :  0, 1);
    /* 17       Set to 1 indicates the ability to transmit at the low carrier frequency with a symbol rate of 3200. */
    bitstream_put(&bs, &t, (v34_capabilities.support_baud_rate_low_carrier[V34_BAUD_RATE_3200])  ?  1  :  0, 1);
    /* 18       Set to 1 indicates the ability to transmit at the high carrier frequency with a symbol rate of 3200. */
    bitstream_put(&bs, &t, (v34_capabilities.support_baud_rate_high_carrier[V34_BAUD_RATE_3200])  ?  1  :  0, 1);
    /* 19       Set to 0 indicates that transmission with a symbol rate of 3429 is disallowed. */
    bitstream_put(&bs, &t, (v34_capabilities.rate_3429_allowed)  ?  1  :  0, 1);
    /* 20       Set to 1 indicates the ability to reduce transmit power to a value lower than the nominal setting. */
    bitstream_put(&bs, &t, (v34_capabilities.support_power_reduction)  ?  1  :  0, 1);
    /* 21:23    Maximum allowed difference in symbol rates in the transmit and receive directions. With the symbol rates
                labelled in increasing order, where 0 represents 2400 and 5 represents 3429, an integer between 0 and 5
                indicates the difference allowed in number of symbol rate steps. */
    bitstream_put(&bs, &t, v34_capabilities.max_baud_rate_difference, 3);
    /* 24       Set to 1 in an INFO0 sequence transmitted from a CME modem. */
    bitstream_put(&bs, &t, v34_capabilities.from_cme_modem, 1);
    /* 25       Set to 1 indicates the ability to support up to 1664-point signal constellations. */
    bitstream_put(&bs, &t, (v34_capabilities.support_1664_point_constellation)  ?  1  :  0, 1);
    /* 26:27    Transmit clock source: 0 = internal; 1 = synchronized to receive timing; 2 = external; 3 = reserved for ITU-T. */
    bitstream_put(&bs, &t, v34_capabilities.tx_clock_source, 2);
    /* 28       Set to 1 to acknowledge correct reception of an INFO0 frame during error recovery. */
    bitstream_put(&bs, &t, s->info0_acknowledgement, 1);
    bitstream_emit(&bs, &t);
    crc = crc_bit_block(s->txbuf, 12, 28, 0xFFFF);
    /* 29:44    CRC. */
    bitstream_put(&bs, &t, crc, 16);
    /* 45:48    Fill bits: 1111. */
    bitstream_put(&bs, &t, 0xF, 4);
    /* Add some extra postamble, so we have a whole number of bytes to work with. */
    bitstream_put(&bs, &t, 0, 8);
    bitstream_flush(&bs, &t);
    return 49;
}
/*- End of function --------------------------------------------------------*/

static void prepare_info1c(v34_state_t *s)
{
    int i;

    s->tx.info1c.power_reduction = 0;
    s->tx.info1c.additional_power_reduction = 0;
    s->tx.info1c.md = 0;
    s->tx.info1c.freq_offset = 0;

    for (i = 0;  i <= V34_BAUD_RATE_3429;  i++)
    {
        s->tx.info1c.rate_data[i].use_high_carrier = false;
        s->tx.info1c.rate_data[i].pre_emphasis = 6;
        s->tx.info1c.rate_data[i].max_bit_rate = (s->tx.baud_rate >= i)  ?  ((s->tx.parms.max_bit_rate_code >> 1) + 1)  :  0;
        s->rx.pri_high_carrier_table[i] = s->tx.info1c.rate_data[i].use_high_carrier;
    }
}
/*- End of function --------------------------------------------------------*/

static void prepare_info1a(v34_state_t *s)
{
    s->tx.info1a.power_reduction = 0;
    s->tx.info1a.additional_power_reduction = 0;
    s->tx.info1a.md = 0;
    s->tx.info1a.freq_offset = 0;

    s->tx.info1a.use_high_carrier = false;
    s->tx.info1a.preemphasis_filter = 6;
    s->tx.info1a.max_data_rate = (s->tx.parms.max_bit_rate_code >> 1) + 1;

    s->tx.info1a.baud_rate_a_to_c = s->tx.baud_rate;
    s->tx.info1a.baud_rate_c_to_a = s->tx.baud_rate;
}
/*- End of function --------------------------------------------------------*/

static void prepare_infoh(v34_state_t *s)
{
    s->tx.infoh.power_reduction = 0;
    /* In 35ms steps. 20 gives 700ms of TRN. */
    s->tx.infoh.length_of_trn = 20;
    s->tx.infoh.use_high_carrier = 0;
    s->tx.infoh.preemphasis_filter = 0;
    /* TODO: choose the symbol rate from the line probing results */
    s->tx.infoh.baud_rate = s->tx.baud_rate;
    if (s->tx.hdx_p3_retries >= 2)
    {
        static const int lower[] = {V34_BAUD_RATE_3200, V34_BAUD_RATE_3000, V34_BAUD_RATE_2400};
        int i;

        /* Phase 3 has failed more than once (V.34/12.3.3). Ask for a lower symbol rate
           each time, one the source says it can do, in case the line cannot carry this
           one. */
        for (i = (s->tx.hdx_p3_retries - 2 < 2)  ?  s->tx.hdx_p3_retries - 2  :  2;  i < 3;  i++)
        {
            if (lower[i] < s->tx.baud_rate  &&  s->rx.far_capabilities.support_baud_rate_low_carrier[lower[i]])
            {
                s->tx.infoh.baud_rate = lower[i];
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - phase 3 failed %d times, asking for %d baud\n", s->tx.hdx_p3_retries, baud_rate_parameters[lower[i]].baud_rate);
                break;
            }
            /*endif*/
        }
        /*endfor*/
    }
    /*endif*/
    s->tx.infoh.trn16 = s->tx.infoh_request_trn16;
}
/*- End of function --------------------------------------------------------*/

static int info1c_sequence_tx(v34_tx_state_t *s, info1c_t *info1c)
{
    uint8_t *t;
    uint16_t crc;
    bitstream_state_t bs;
    int i;

    log_info1c(s->logging, true, info1c);
    bitstream_init(&bs, true);
    t = s->txbuf;
    /* 0:3      Fill bits: 1111. */
    /* 4:11     Frame sync: 01110010, where the left-most bit is first in time. */
    bitstream_put(&bs, &t, INFO_FILL_AND_SYNC_BITS, 12);
    /* 12:14    Minimum power reduction to be implemented by the answer modem transmitter. An integer between 0 and 7
                gives the recommended power reduction in dB. These bits shall indicate 0 if INFO0a indicated that the answer
                modem transmitter cannot reduce its power. */
    bitstream_put(&bs, &t, info1c->power_reduction, 3);
    /* 15:17    Additional power reduction, below that indicated by bits 12-14, which can be tolerated by the call modem
                receiver. An integer between 0 and 7 gives the additional power reduction in dB. These bits shall indicate 0 if
                INFO0a indicated that the answer modem transmitter cannot reduce its power. */
    bitstream_put(&bs, &t, info1c->additional_power_reduction, 3);
    /* 18:24    Length of MD to be transmitted by the call modem during Phase 3. An integer between 0 and 127 gives the
                length of this sequence in 35 ms increments. */
    bitstream_put(&bs, &t, info1c->md, 7);
    /* 25       Set to 1 indicates that the high carrier frequency is to be used in transmitting from the answer modem to the call
                modem for a symbol rate of 2400. */
    /* 26:29    Pre-emphasis filter to be used in transmitting from the answer modem to the call modem for a symbol
                rate of 2400. These bits form an integer between 0 and 10 which represents the pre-emphasis filter index
                (see Tables 3 and 4). */
    /* 30:33    Projected maximum data rate for a symbol rate of 2400. These bits form an integer between 0 and 14 which
                gives the projected data rate as a multiple of 2400 bits/s. A 0 indicates the symbol rate cannot be used. */

    /* 34:42    Probing results pertaining to a final symbol rate selection of 2743 symbols per second. The coding of these
                9 bits is identical to that for bits 25-33. */

    /* 43:51    Probing results pertaining to a final symbol rate selection of 2800 symbols per second. The coding of these
                9 bits is identical to that for bits 25-33. */

    /* 52:60    Probing results pertaining to a final symbol rate selection of 3000 symbols per second. The coding of these
                9 bits is identical to that for bits 25-33. Information in this field shall be consistent with the answer modem
                capabilities indicated in INFO0a. */

    /* 61:69    Probing results pertaining to a final symbol rate selection of 3200 symbols per second. The coding of these
                9 bits is identical to that for bits 25-33. Information in this field shall be consistent with the answer modem
                capabilities indicated in INFO0a. */

    /* 70:78    Probing results pertaining to a final symbol rate selection of 3429 symbols per second. The coding of these
                9 bits is identical to that for bits 25-33. Information in this field shall be consistent with the answer modem
                capabilities indicated in INFO0a. */
    for (i = 0;  i <= 5;  i++)
    {
        bitstream_put(&bs, &t, info1c->rate_data[i].use_high_carrier, 1);
        bitstream_put(&bs, &t, info1c->rate_data[i].pre_emphasis, 4);
        bitstream_put(&bs, &t, info1c->rate_data[i].max_bit_rate, 4);
    }
    /*endfor*/
    /* 79:88    Frequency offset of the probing tones as measured by the call modem receiver. The frequency offset number
                shall be the difference between the nominal 1050 Hz line probing signal tone received and the 1050 Hz tone
                transmitted, f(received) and f(transmitted). A two's complement signed integer between -511 and 511 gives the
                measured offset in 0.02 Hz increments. Bit 88 is the sign bit of this integer. The frequency offset measurement
                shall be accurate to 0.25 Hz. Under conditions where this accuracy cannot be achieved, the integer shall be set
                to -512 indicating that this field is to be ignored. */
    bitstream_put(&bs, &t, info1c->freq_offset, 10);
    bitstream_emit(&bs, &t);
    crc = crc_bit_block(s->txbuf, 12, 88, 0xFFFF);
    /* 89:104   CRC. */
    bitstream_put(&bs, &t, crc, 16);
    /* 105:108  Fill bits: 1111. */
    bitstream_put(&bs, &t, 0xF, 4);
    /* Add some extra postamble, so we have a whole number of bytes to work with. */
    bitstream_put(&bs, &t, 0, 8);
    bitstream_flush(&bs, &t);
    return 109;
}
/*- End of function --------------------------------------------------------*/

static int info1a_sequence_tx(v34_tx_state_t *s, info1a_t *info1a)
{
    uint8_t *t;
    uint16_t crc;
    bitstream_state_t bs;

    log_info1a(s->logging, true, info1a);
    bitstream_init(&bs, true);
    t = s->txbuf;
    /* 0:3      Fill bits: 1111. */
    /* 4:11     Frame sync: 01110010, where the left-most bit is first in time. */
    bitstream_put(&bs, &t, INFO_FILL_AND_SYNC_BITS, 12);
    /* 12:14    Minimum power reduction to be implemented by the call modem transmitter. An integer between 0 and 7 gives
                the recommended power reduction in dB. These bits shall indicate 0 if INFO0c indicated that the call modem
                transmitter cannot reduce its power. */
    bitstream_put(&bs, &t, info1a->power_reduction, 3);
    /* 15:17    Additional power reduction, below that indicated by bits 12:14, which can be tolerated by the answer modem
                receiver. An integer between 0 and 7 gives the additional power reduction in dB. These bits shall indicate 0 if
                INFO0c indicated that the call modem transmitter cannot reduce its power. */
    bitstream_put(&bs, &t, info1a->additional_power_reduction, 3);
    /* 18:24    Length of MD to be transmitted by the answer modem during Phase 3. An integer between 0 and 127 gives the
                length of this sequence in 35 ms increments. */
    bitstream_put(&bs, &t, info1a->md, 7);
    /* 25       Set to 1 indicates that the high carrier frequency is to be used in transmitting from the call modem to the answer
                modem. This shall be consistent with the capabilities of the call modem indicated in INFO0c. */
    bitstream_put(&bs, &t, info1a->use_high_carrier, 1);
    /* 26:29    Pre-emphasis filter to be used in transmitting from the call modem to the answer modem. These bits form an
                integer between 0 and 10 which represents the pre-emphasis filter index (see Tables 3 and 4). */
    bitstream_put(&bs, &t, info1a->preemphasis_filter, 4);
    /* 30:33    Projected maximum data rate for the selected symbol rate from the call modem to the answer modem. These bits
                form an integer between 0 and 14 which gives the projected data rate as a multiple of 2400 bits/s. */
    bitstream_put(&bs, &t, info1a->max_data_rate, 4);
    /* 34:36    Symbol rate to be used in transmitting from the answer modem to the call modem. An integer between 0 and 5
                gives the symbol rate, where 0 represents 2400 and a 5 represents 3429. The symbol rate selected shall be
                consistent with information in INFO1c and consistent with the symbol rate asymmetry allowed as indicated in
                INFO0a and INFO0c. The carrier frequency and pre-emphasis filter to be used are those already indicated for
                this symbol rate in INFO1c. */
    bitstream_put(&bs, &t, info1a->baud_rate_a_to_c, 3);
    /* 37:39    Symbol rate to be used in transmitting from the call modem to the answer modem. An integer between 0 and 5
                gives the symbol rate, where 0 represents 2400 and a 5 represents 3429. The symbol rate selected shall be
                consistent with the capabilities indicated in INFO0a and consistent with the symbol rate asymmetry allowed as
                indicated in INFO0a and INFO0c. */
    bitstream_put(&bs, &t, info1a->baud_rate_c_to_a, 3);
    /* 40:49    Frequency offset of the probing tones as measured by the answer modem receiver. The frequency offset number
                shall be the difference between the nominal 1050 Hz line probing signal tone received and the 1050 Hz tone
                transmitted, f(received) and f(transmitted). A two's complement signed integer between -511 and 511 gives the
                measured offset in 0.02 Hz increments. Bit 49 is the sign bit of this integer. The frequency offset measurement
                shall be accurate to 0.25 Hz. Under conditions where this accuracy cannot be achieved, the integer shall be set
                to -512 indicating that this field is to be ignored. */
    bitstream_put(&bs, &t, info1a->freq_offset, 10);
    bitstream_emit(&bs, &t);
    crc = crc_bit_block(s->txbuf, 12, 49, 0xFFFF);
    /* 50:65    CRC. */
    bitstream_put(&bs, &t, crc, 16);
    /* 66:69    Fill bits: 1111. */
    bitstream_put(&bs, &t, 0xF, 4);
    /* Add some extra postamble, so we have a whole number of bytes to work with. */
    bitstream_put(&bs, &t, 0, 8);
    bitstream_flush(&bs, &t);
    return 70;
}
/*- End of function --------------------------------------------------------*/

static int infoh_sequence_tx(v34_tx_state_t *s, infoh_t *infoh)
{
    uint8_t *t;
    uint16_t crc;
    bitstream_state_t bs;

    log_infoh(s->logging, true, infoh);
    bitstream_init(&bs, true);
    t = s->txbuf;
    /* 0:3      Fill bits: 1111. */
    /* 4:11     Frame sync: 01110010, where the left-most bit is first in time. */
    bitstream_put(&bs, &t, INFO_FILL_AND_SYNC_BITS, 12);
    /* 12:14    Power reduction requested by the recipient modem receiver. An integer between 0 and 7
                gives the requested power reduction in dB. These bits shall indicate 0 if the source
                modem's INFO0 indicated that the source modem transmitter cannot reduce its power. */
    bitstream_put(&bs, &t, infoh->power_reduction, 3);
    /* 15:21    Length of TRN to be transmitted by the source modem during Phase 3. An integer between
                0 and 127 gives the length of this sequence in 35 ms increments. */
    bitstream_put(&bs, &t, infoh->length_of_trn, 7);
    /* 22       Set to 1 indicates the high carrier frequency is to be used in data mode transmission. This
                must be consistent with the capabilities indicated in the source modem's INFO0. */
    bitstream_put(&bs, &t, infoh->use_high_carrier, 1);
    /* 23:26    Pre-emphasis filter to be used in transmitting from the source modem to the recipient modem.
                These bits form an integer between 0 and 10 which represents the pre-emphasis filter index
                (see Tables 3 and 4). */
    bitstream_put(&bs, &t, infoh->preemphasis_filter, 4);
    /* 27:29    Symbol rate to be used for data transmission. An integer between 0 and 5 gives the symbol rate, where 0
                represents 2400 and a 5 represents 3429. */
    bitstream_put(&bs, &t, infoh->baud_rate, 3);
    /* 30       Set to 1 indicates TRN uses a 16-point constellation, 0 indicates TRN uses a 4-point constellation. */
    bitstream_put(&bs, &t, infoh->trn16, 1);
    bitstream_emit(&bs, &t);
    crc = crc_bit_block(s->txbuf, 12, 30, 0xFFFF);
    /* 31:46    Code CRC. */
    bitstream_put(&bs, &t, crc, 16);
    /* 47:50    Fill bits: 1111. */
    bitstream_put(&bs, &t, 0xF, 4);
    /* Add some extra postamble, so we have a whole number of bytes to work with. */
    bitstream_put(&bs, &t, 0, 8);
    bitstream_flush(&bs, &t);
    return 51;
}
/*- End of function --------------------------------------------------------*/

static int mp_sequence_tx(v34_tx_state_t *s, mp_t *mp)
{
    int i;
    int len;
    uint8_t *t;
    uint16_t crc;
    bitstream_state_t bs;

    log_mp(s->logging, true, mp);
    bitstream_init(&bs, true);
    t = s->txbuf;
    /* 0:16     Frame sync: 11111111111111111. */
    /* 17       Start bit: 0. */
    bitstream_put(&bs, &t, 0x1FFFF, 18);
    /* 18       Type: 0 or 1. */
    bitstream_put(&bs, &t, mp->type, 1);
    /* 19       Reserved for ITU-T: This bit is set to 0 by the transmitting modem and is not
                interpreted by the receiving modem. */
    bitstream_put(&bs, &t, 0, 1);
    /* 20:23    Maximum call modem to answer modem data signalling rate: Data rate = N * 2400
                where N is a four-bit integer between 1 and 14. */
    bitstream_put(&bs, &t, mp->bit_rate_c_to_a, 4);
    /* 24:27    Maximum answer modem to call modem data signalling rate: Data rate = N * 2400
                where N is a four-bit integer between 1 and 14. */
    bitstream_put(&bs, &t, mp->bit_rate_a_to_c, 4);
    /* 28       Auxiliary channel select bit. Set to 1 if modem is capable of supporting and
                enables auxiliary channel. Auxiliary channel is used only if both modems set
                this bit to 1. */
    bitstream_put(&bs, &t, mp->aux_channel_supported, 1);
    /* 29:30    Trellis encoder select bits:
                0 = 16 state; 1 = 32 state; 2 = 64 state; 3 = Reserved for ITU-T.
                Receiver requires remote-end transmitter to use selected trellis encoder. */
    bitstream_put(&bs, &t, mp->trellis_size, 2);
    /* 31       Non-linear encoder parameter select bit for the remote-end transmitter.
                0: Q = 0, 1: Q = 0.3125. */
    bitstream_put(&bs, &t, mp->use_non_linear_encoder, 1);
    /* 32       Constellation shaping select bit for the remote-end transmitter.
                0: minimum, 1: expanded (see Table 10). */
    bitstream_put(&bs, &t, mp->expanded_shaping, 1);
    /* 33       Acknowledge bit. 0 = modem has not received MP from far end. 1 = received MP from far end. */
    bitstream_put(&bs, &t, mp->mp_acknowledged, 1);
    /* 34       Start bit: 0. */
    bitstream_put(&bs, &t, 0, 1);
    /* 35:49    Data signalling rate capability mask.
                Bit 35:2400; bit 36:4800; bit 37:7200;...; bit 46:28 800; bit 47:31 200; bit 48:33 600;
                bit 49: Reserved for ITU-T. (This bit is set to 0 by the transmitting modem and is not
                interpreted by the receiving modem.) Bits set to 1 indicate data signalling rates supported
                and enabled in both transmitter and receiver of modem. */
    bitstream_put(&bs, &t, mp->signalling_rate_mask, 15);
    /* 50       Asymmetric data signalling rate enable. Set to 1 indicates modem capable of asymmetric
                data signalling rates. */
    bitstream_put(&bs, &t, mp->asymmetric_rates_allowed, 1);
    if (mp->type == 1)
    {
        /* 51       Start bit: 0. */
        /* 52:67    Precoding coefficient h(1) real. */
        /* 68       Start bit: 0. */
        /* 69:84    Precoding coefficient h(1) imaginary. */
        /* 85       Start bit: 0. */
        /* 86:101   Precoding coefficient h(2) real. */
        /* 102      Start bit: 0. */
        /* 103:118  Precoding coefficient h(2) imaginary. */
        /* 119      Start bit: 0. */
        /* 120:135  Precoding coefficient h(3) real. */
        /* 136      Start bit: 0. */
        /* 137:152  Precoding coefficient h(3) imaginary. */
        for (i = 0;  i < 3;  i++)
        {
            bitstream_put(&bs, &t, 0, 1);
            bitstream_put(&bs, &t, mp->precoder_coeffs[i].re, 16);
            bitstream_put(&bs, &t, 0, 1);
            bitstream_put(&bs, &t, mp->precoder_coeffs[i].im, 16);
        }
        /*endfor*/
    }
    /*endif*/
    /* 51/153           Start bit: 0. */
    bitstream_put(&bs, &t, 0, 1);
    /* 52:67/154:169    Reserved for ITU-T: These bits are set to 0 by the transmitting modem and are
                        not interpreted by the receiving modem. */
    bitstream_put(&bs, &t, 0, 16);
    /* 68/170           Start bit: 0. */
    bitstream_put(&bs, &t, 0, 1);
    bitstream_emit(&bs, &t);
    crc = 0xFFFF;
    len = (mp->type == 1)  ?  170  :  68;
    for (i = 18;  i < len;  i += 17)
        crc = crc_bit_block(s->txbuf, i, i + 15, crc);
    /*endfor*/
    /* 69:84/171:186    CRC. */
    bitstream_put(&bs, &t, crc, 16);
    /* 85:87 Fill bits: 000.    187 Fill bit: 0. */
    if (mp->type == 1)
        bitstream_put(&bs, &t, 0, 1);
    else
        bitstream_put(&bs, &t, 0, 3);
    /*endif*/
    /* Add some extra postamble, so we have a whole number of bytes to work with. */
    bitstream_put(&bs, &t, 0, 8);
    bitstream_flush(&bs, &t);
    return (mp->type == 1)  ?  188  :  88;
}
/*- End of function --------------------------------------------------------*/

static int mph_sequence_tx(v34_tx_state_t *s, mph_t *mph)
{
    int i;
    int len;
    uint8_t *t;
    uint16_t crc;
    bitstream_state_t bs;

    log_mph(s->logging, true, mph);
    bitstream_init(&bs, true);
    t = s->txbuf;
    /* 0:16     Frame sync: 11111111111111111. */
    /* 17       Start bit: 0. */
    bitstream_put(&bs, &t, 0x1FFFF, 18);
    /* 18       Type: */
    bitstream_put(&bs, &t, mph->type, 1);
    /* 19       Reserved for ITU-T: This bit is set to 0 by the transmitting modem and is not
                interpreted by the receiving modem. */
    bitstream_put(&bs, &t, 0, 1);
    /* 20:23    Maximum data signalling rate:
                Data rate = N * 2400 where N is a four-bit integer between 1 and 14. */
    bitstream_put(&bs, &t, mph->max_data_rate, 4);
    /* 24:26    Reserved for ITU-T: These bits are set to 0 by the transmitting modem and are
                not interpreted by the receiving modem. */
    bitstream_put(&bs, &t, 0, 3);
    /* 27       Control channel data signalling rate selected for remote transmitter.
                0 = 1200 bit/s, 1 = 2400 bit/s (see bit 50 below). */
    bitstream_put(&bs, &t, mph->control_channel_2400, 1);
    /* 28       Reserved for ITU-T: This bit is set to 0 by the transmitting modem and is not
                interpreted by the receiving modem. */
    bitstream_put(&bs, &t, 0, 1);
    /* 29:30    Trellis encoder select bits:
                0 = 16 state; 1 = 32 state; 2 = 64 state; 3 = Reserved for ITU-T.
                Receiver requires remote-end transmitter to use selected trellis encoder. */
    bitstream_put(&bs, &t, mph->trellis_size, 2);
    /* 31       Non-linear encoder parameter select bit for the remote-end transmitter.
                0: Q = 0, 1: Q = 0.3125. */
    bitstream_put(&bs, &t, mph->use_non_linear_encoder, 1);
    /* 32       Constellation shaping select bit for the remote-end transmitter.
                0: minimum, 1: expanded (see Table 10). */
    bitstream_put(&bs, &t, mph->expanded_shaping, 1);
    /* 33       Reserved for ITU-T: This bit is set to 0 by the transmitting modem and is not
                interpreted by the receiving modem. */
    bitstream_put(&bs, &t, 0, 1);
    /* 34       Start bit: 0. */
    bitstream_put(&bs, &t, 0, 1);
    /* 35:49    Data signalling rate capability mask.
                Bit 35:2400; bit 36:4800; bit 37:7200;...; bit 46:28 800; bit 47:31 200; bit 48:33 600;
                bit 49: Reserved for ITU-T. (This bit is set to 0 by the transmitting modem and is not
                interpreted by the receiving modem.) Bits set to 1 indicate data signalling rates supported
                and enabled in both transmitter and receiver of modem. */
    bitstream_put(&bs, &t, mph->signalling_rate_mask, 15);
    /* 50       Enables asymmetric control channel data rates:
                0 = Asymmetric mode not allowed; 1 = Asymmetric mode allowed.
                    Asymmetric mode shall be used only when both modems set bit 50 to 1. If different data
                rates are selected in symmetric mode, both modems shall transmit at the lower rate. */
    bitstream_put(&bs, &t, mph->asymmetric_rates_allowed, 1);
    if (mph->type == 1)
    {
        /* 51       Start bit: 0. */
        /* 52:67    Precoding coefficient h(1) real. */
        /* 68       Start bit: 0. */
        /* 69:84    Precoding coefficient h(1) imaginary. */
        /* 85       Start bit: 0. */
        /* 86:101   Precoding coefficient h(2) real. */
        /* 102      Start bit: 0. */
        /* 103:118  Precoding coefficient h(2) imaginary. */
        /* 119      Start bit: 0. */
        /* 120:135  Precoding coefficient h(3) real. */
        /* 136      Start bit: 0. */
        /* 137:152  Precoding coefficient h(3) imaginary. */
        for (i = 0;  i < 3;  i++)
        {
            bitstream_put(&bs, &t, 0, 1);
            bitstream_put(&bs, &t, mph->precoder_coeffs[i].re, 16);
            bitstream_put(&bs, &t, 0, 1);
            bitstream_put(&bs, &t, mph->precoder_coeffs[i].im, 16);
        }
        /*endfor*/
    }
    /*endif*/
    /* 51/153           Start bit: 0. */
    bitstream_put(&bs, &t, 0, 1);
    /* 52:67/154:169    Reserved for ITU-T: These bits are set to 0 by the transmitting modem and are not
                        interpreted by the receiving modem. */
    bitstream_put(&bs, &t, 0, 16);
    /* 68/170           Start bit: 0. */
    bitstream_put(&bs, &t, 0, 1);
    bitstream_emit(&bs, &t);
    crc = 0xFFFF;
    len = (mph->type == 1)  ?  170  :  68;
    for (i = 18;  i < len;  i += 17)
        crc = crc_bit_block(s->txbuf, i, i + 15, crc);
    /*endfor*/
    /* 69:84/171:186    CRC. */
    bitstream_put(&bs, &t, crc, 16);
    /* 85:87 Fill bits: 000.    187 Fill bit: 0. */
    if (mph->type == 1)
        bitstream_put(&bs, &t, 0, 1);
    else
        bitstream_put(&bs, &t, 0, 3);
    /*endif*/
    /* Add some extra postamble, so we have a whole number of bytes to work with. */
    bitstream_put(&bs, &t, 0, 8);
    bitstream_flush(&bs, &t);
    return (mph->type == 1)  ?  188  :  88;
}
/*- End of function --------------------------------------------------------*/

static int fake_get_bit(void *user_data)
{
    return 1;
}
/*- End of function --------------------------------------------------------*/

static void parse_primary_channel_bitstream(v34_tx_state_t *s)
{
    uint8_t *u;
    const uint8_t *t;
    int i;
    int n;
    int bit;
    int bb;
    int kk;

    /* Parse a series of input data bits into a set of S bits, Q bits, and I bits which we can
       feed into the modulation process. */
    bitstream_init(&s->bs, true);
    u = s->txbuf;
    bb = s->parms.b;
    kk = s->parms.k;
    /* If there are S bits we switch between high mapping frames and low mapping frames based
       on the SWP pattern. We derive SWP algorithmically.  Note that high/low mapping is only
       relevant when b >= 12. */
    s->s_bit_cnt += s->parms.r;
    if (s->s_bit_cnt >= s->parms.p)
    {
        /* This is a high mapping frame */
        s->s_bit_cnt -= s->parms.p;
    }
    else
    {
        if (bb > 12)
        {
            /* We need one less bit in a low mapping frame */
            bb--;
            kk--;
        }
        /*endif*/
    }
    /*endif*/
    i = 0;
    /* The first of the I bits might be auxiliary data */
    s->aux_bit_cnt += s->parms.w;
    if (s->aux_bit_cnt >= s->parms.p)
    {
        s->aux_bit_cnt -= s->parms.p;
        /* Insert an auxiliary data bit after the K bits, where it will appear as
           the first of the I bits. */
        for (  ;  i < kk;  i++)
        {
            if ((bit = s->current_get_bit(s->get_bit_user_data)) == SIG_STATUS_END_OF_DATA)
            {
                /* TODO: Need to handle things properly here. SIG_STATUS_END_OF_DATA may not
                         mean shut down the modem. It may mean shut down the current mode, when
                         we are working half-duplex. */
                s->current_get_bit = fake_get_bit;
            }
            /*endif*/
            bitstream_put(&s->bs, &u, scramble(s, bit), 1);
        }
        /*endfor*/
        /* Auxiliary data bits are not scrambled (V.34/7) */
        bit = (s->get_aux_bit)  ?  s->get_aux_bit(s->get_aux_bit_user_data)  :  0;
        bitstream_put(&s->bs, &u, bit, 1);
        i++;
    }
    for (  ;  i < bb;  i++)
    {
        if ((bit = s->current_get_bit(s->get_bit_user_data)) == SIG_STATUS_END_OF_DATA)
        {
            /* TODO: Need to handle things properly here. SIG_STATUS_END_OF_DATA may not
                     mean shut down the modem. It may mean shut down the current mode, when
                     we are working half-duplex. */
            s->current_get_bit = fake_get_bit;
        }
        /*endif*/
        bitstream_put(&s->bs, &u, scramble(s, bit), 1);
    }
    /*endfor*/
    bitstream_flush(&s->bs, &u);

    bitstream_init(&s->bs, true);
    t = s->txbuf;
    if (s->parms.k)
    {
        /* V.34/9.3.1 */
        /* K is always < 32, so we always get the entire K bits from a single word */
        s->r0 = bitstream_get(&s->bs, &t, kk);
        for (i = 0;  i < 4;  i++)
        {
            /* Some I bits. These are always present, and always 3 bits each. */
            s->ibits[i] = bitstream_get(&s->bs, &t, 3);
            /* Maybe some uncoded Q bits. */
            if (s->parms.q)
            {
                s->qbits[2*i] = bitstream_get(&s->bs, &t, s->parms.q);
                s->qbits[2*i + 1] = bitstream_get(&s->bs, &t, s->parms.q);
            }
            else
            {
                s->qbits[2*i] = 0;
                s->qbits[2*i + 1] = 0;
            }
            /*endif*/
        }
        /*endfor*/
    }
    else
    {
        /* V.34/9.3.2 */
        /* If K is zero (i.e. b = 8, 9, 11, or 12), things need slightly special treatment */
        /* Some I bits. These are always present, and may be 2 or 3 bits each. */
        /* Need to treat 8, 9, 11, and 12 individually */
        s->r0 = 0;
        n = bb - 8;
        for (i = 0;  i < n;  i++)
            s->ibits[i] = bitstream_get(&s->bs, &t, 3);
        /*endfor*/
        for (  ;  i < 4;  i++)
            s->ibits[i] = bitstream_get(&s->bs, &t, 2);
        /*endfor*/
        /* No uncoded Q bits */
        for (i = 0;  i < 8;  i++)
            s->qbits[i] = 0;
        /*endfor*/
    }
    /*endif*/
    span_log(s->logging,
             SPAN_LOG_DEBUG_3,
             "Tx - Parsed %p %8X - %X %X %X %X - %2X %2X %2X %2X %2X %2X %2X %2X\n",
             s,
             s->r0,
             s->ibits[0],
             s->ibits[1],
             s->ibits[2],
             s->ibits[3],
             s->qbits[0],
             s->qbits[1],
             s->qbits[2],
             s->qbits[3],
             s->qbits[4],
             s->qbits[5],
             s->qbits[6],
             s->qbits[7]);
}
/*- End of function --------------------------------------------------------*/

static void shell_map_core(int m, uint32_t r0, int mjk[8])
{
    int32_t a;
    int32_t b;
    int32_t c;
    int32_t d;
    int32_t e;
    int32_t f;
    int32_t g;
    int32_t h;
    int32_t r[6];
    int32_t t1 = 0;
    int32_t t2;
    const uint32_t *g2;
    const uint32_t *g4;
    const uint32_t *z8;

    if (m == 0)
    {
        mjk[0] = 0;
        mjk[1] = 0;
        mjk[2] = 0;
        mjk[3] = 0;
        mjk[4] = 0;
        mjk[5] = 0;
        mjk[6] = 0;
        mjk[7] = 0;
        return;
    }
    /*endif*/
    g2 = g2s[m];
    g4 = g4s[m];
    z8 = z8s[m];

    /* TODO: This code comes directly from the equations in V.34. Can it be made faster? */

    /* When 2^K is exactly M^8 (M = 2 with K = 8, or M = 4 with K = 16), the largest
       r0 is the last 8-tuple of all, which is beyond the end of the z8 table. Stop at
       the largest possible total ring number, 8(M - 1). */
    for (a = 1;  a <= 8*(m - 1)  &&  z8[a] <= r0;  a++)
        /*loop*/;
    /*endfor*/
    /* We are now at a ring which is too big, so step back one */
    a--;

    /* V.34/9-8 */
    t2 = r0 - z8[a];
    for (b = -1;  t2 >= 0;  )
    {
        b++;
        t1 = g4[b]*g4[a - b];
        t2 -= t1;
    }
    /*endfor*/
    r[1] = t2 + t1;

    /* V.34/9-9 */
    r[2] = r[1]%g4[b];

    /* V.34/9-10 */
    r[3] = (r[1] - r[2])/g4[b];

    /* V.34/9-11 */
    t2 = r[2];
    for (c = -1;  t2 >= 0;  )
    {
        c++;
        t1 = g2[c]*g2[b - c];
        t2 -= t1;
    }
    /*endfor*/
    r[4] = t2 + t1;

    /* V.34/9-12 */
    t2 = r[3];
    for (d = -1;  t2 >= 0;  )
    {
        d++;
        t1 = g2[d]*g2[a - b - d];
        t2 -= t1;
    }
    /*endfor*/
    r[5] = t2 + t1;

    /* V.34/9-13 */
    e = r[4]%g2[c];
    /* V.34/9-14 */
    f = (r[4] - e)/g2[c];

    /* V.34/9-15 */
    g = r[5]%g2[d];
    /* V.34/9-16 */

    h = (r[5] - g)/g2[d];

    if (c < m)
    {
        /* V.34/9-17 */
        mjk[0] = e;
        mjk[1] = c - mjk[0];
    }
    else
    {
        /* V.34/9-18 */
        mjk[1] = m - 1 - e;
        mjk[0] = c - mjk[1];
    }
    /*endif*/

    if (b - c < m)
    {
        /* V.34/9-19 */
        mjk[2] = f;
        mjk[3] = b - c - mjk[2];
    }
    else
    {
        /* V.34/9-20 */
        mjk[3] = m - 1 - f;
        mjk[2] = b - c - mjk[3];
    }
    /*endif*/

    if (d < m)
    {
        /* V.34/9-21 */
        mjk[4] = g;
        mjk[5] = d - mjk[4];
    }
    else
    {
        /* V.34/9-22 */
        mjk[5] = m - 1 - g;
        mjk[4] = d - mjk[5];
    }
    /*endif*/

    if (a - b - d < m)
    {
        /* V.34/9-23 */
        mjk[6] = h;
        mjk[7] = a - b - d - mjk[6];
    }
    else
    {
        /* V.34/9-24 */
        mjk[7] = m - 1 - h;
        mjk[6] = a - b - d - mjk[7];
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void shell_map(v34_tx_state_t *s)
{
    shell_map_core(s->parms.m, s->r0, s->mjk);
}
/*- End of function --------------------------------------------------------*/

/* The average power, in grid units, of the 2D points the mapper sends with these
   parameters and random data. Both the transmitter and the receiver use this, so the
   data mode signal is scaled the same way at both ends. V.34/10.1.3 says the average
   power of B1 and data mode should match that of TRN. Precoding and the non-linear
   encoder are not allowed for. */
float v34_data_constellation_power(const v34_parameters_t *parms)
{
    static const int frames = 2048;
    uint32_t seed;
    uint32_t r0;
    int mjk[8];
    int counter;
    int kk;
    int n;
    int i;
    int j;
    int idx;
    double ring_power;
    double total;

    seed = 0x1234567;
    counter = 0;
    total = 0.0;
    for (n = 0;  n < frames;  n++)
    {
        /* The SWP counter, as in V.34/8.2 */
        if (n%parms->p == 0)
            counter = 0;
        /*endif*/
        kk = parms->k;
        counter += parms->r;
        if (counter >= parms->p)
            counter -= parms->p;
        else if (parms->b > 12)
            kk--;
        /*endif*/
        r0 = 0;
        for (i = 0;  i < kk;  i++)
        {
            seed = seed*1103515245 + 12345;
            r0 |= ((seed >> 16) & 1) << i;
        }
        /*endfor*/
        if (parms->k)
            shell_map_core(parms->m, r0, mjk);
        else
            memset(mjk, 0, sizeof(mjk));
        /*endif*/
        for (i = 0;  i < 8;  i++)
        {
            /* The Q bits are uniform, so average over all of them */
            ring_power = 0.0;
            for (j = 0;  j < (1 << parms->q);  j++)
            {
                idx = (mjk[i] << parms->q) + j;
                ring_power += v34_superconstellation[idx][0]*v34_superconstellation[idx][0]
                            + v34_superconstellation[idx][1]*v34_superconstellation[idx][1];
            }
            /*endfor*/
            total += ring_power/(1 << parms->q);
        }
        /*endfor*/
    }
    /*endfor*/
    return (float) (total/(8.0*frames));
}
/*- End of function --------------------------------------------------------*/

static complexi16_t rotate90_clockwise(complexi16_t *x, int quads)
{
    complexi16_t y;

    /* Rotate a point clockwise by "quads" 90 degree steps */
    /* These are simple negate and swap operations */
    switch (quads & 3)
    {
    case 0:
        y.re = x->re;
        y.im = x->im;
        break;
    case 1:
        y.re = x->im;
        y.im = -x->re;
        break;
    case 2:
        y.re = -x->re;
        y.im = -x->im;
        break;
    case 3:
        y.re = -x->im;
        y.im = x->re;
        break;
    }
    /*endswitch*/
    return y;
}
/*- End of function --------------------------------------------------------*/

/* Determine the 3 bits subset label for a particular constellation point */
static int16_t get_binary_subset_label(complexi16_t *pos)
{
    int16_t x;
    int16_t xored;
    int16_t subset;

    /* See V.34/9.6.3.1 */
    xored = pos->re ^ pos->im;
    x = xored & 2;
    subset = ((xored & 4) ^ (x << 1)) | (pos->re & 2) | (x >> 1);
    //printf("XXX Pre subset %d,%d => %d\n", pos->re, pos->im, subset);
    return subset;
}
/*- End of function --------------------------------------------------------*/

static complexi16_t quantize_tx(v34_tx_state_t *s, complexi16_t *x)
{
    complexi16_t y;

    /* Value is stored in Q9.7 format. */
    y.re = abs(x->re);
    y.im = abs(x->im);
    if (s->parms.b >= 56)
    {
        /* 2w is 4 */
        /* Output integer values. i.e. 16:0 */
        /* We must mask out the 1st and 2nd bits, because we are rounding to the 3rd bit.
           All numbers coming out of this routine should be multiples of 4. */
        y.re = (y.re + 0x0FF) >> 7;
        y.re &= ~0x03;
        y.im = (y.im + 0x0FF) >> 7;
        y.im &= ~0x03;
    }
    else
    {
        /* 2w is 2 */
        /* Output integer values. i.e. Q16.0 */
        /* We must mask out the 1st bit because we are rounding to the 2nd bit
           All numbers coming out of this routine should be multiples of 2 (i.e. even). */
        y.re = (y.re + 0x07F) >> 7;
        y.re &= ~0x01;
        y.im = (y.im + 0x07F) >> 7;
        y.im &= ~0x01;
    }
    /*endif*/
    if (x->re < 0)
        y.re = -y.re;
    /*endif*/
    if (x->im < 0)
        y.im = -y.im;
    /*endif*/
    return y;
}
/*- End of function --------------------------------------------------------*/

static complexi16_t precoder_tx_filter(v34_tx_state_t *s)
{
    int i;
    int j;
    complexi32_t sum;
    complexi16_t p;

#if 1
#elif 0
s->precoder_coeffs[0].re = 0x1aee;
s->precoder_coeffs[0].re = 0x0308;
s->precoder_coeffs[1].re = 0xf995;
s->precoder_coeffs[1].re = 0x0065;
s->precoder_coeffs[2].re = 0x0de0;
s->precoder_coeffs[2].re = 0xfe37;
#else
s->precoder_coeffs[0].re = 0x1adb;
s->precoder_coeffs[0].re = 0x0230;
s->precoder_coeffs[1].re = 0xf95b;
s->precoder_coeffs[1].re = 0x0069;
s->precoder_coeffs[2].re = 0x0def;
s->precoder_coeffs[2].re = 0xfe34;
#endif
    /* 9.6.2/V.34 */
    /* h's are stored in Q2.14
       x's are stored in Q9.7
       not sure about x's
       so product is in Q11.21 */
    sum = complex_seti32(0, 0);
    for (i = 0;  i < 3;  i++)
    {
        j = V34_XOFF + s->step_2d - i;
        sum.re += (s->x[j].re*s->precoder_coeffs[i].re - s->x[j].im*s->precoder_coeffs[i].im);
        sum.im += (s->x[j].re*s->precoder_coeffs[i].im + s->x[j].im*s->precoder_coeffs[i].re);
    }
    /*endfor*/
    /* 9.6.2/V.34 item 2 - Round Q11.21 number format to Q9.7 */
    p.re = (abs(sum.re) + 0x01FFFL) >> 14;
    if (sum.re < 0)
        p.re = -p.re;
    /*endif*/
    p.im = (abs(sum.im) + 0x01FFFL) >> 14;
    if (sum.im < 0)
        p.im = -p.im;
    /*endif*/
    return p;
}
/*- End of function --------------------------------------------------------*/

static void qam_mod(v34_tx_state_t *s)
{
//    printf("QAM %p [%6d, %6d] [%8.3f, %8.3f] [%8.3f, %8.3f]\n",
//           s,
//           s->x[V34_XOFF + s->step_2d].re,
//           s->x[V34_XOFF + s->step_2d].im,
//           FP_Q9_7_TO_F(s->x[V34_XOFF + s->step_2d].re),
//           FP_Q9_7_TO_F(s->x[V34_XOFF + s->step_2d].im),
//           35.77*s->x[V34_XOFF + s->step_2d].re,
//           35.77*s->x[V34_XOFF + s->step_2d].im);
//    fflush(stdout);
}
/*- End of function --------------------------------------------------------*/

/* Keep this global until the modem is VERY well tested */
SPAN_DECLARE(int) v34_get_mapping_frame(v34_tx_state_t *s, int16_t bits[16])
{
    int len;
    int y4321;
    int c0;
    int u0;
    int v0;
    int rot;
    int32_t sum1;
    int32_t sum2;
    complexi16_t u;
    complexi16_t v;
    complexi16_t y;
    complexi16_t c_prev;
    int subsets[2];
    int mapping_index;

    /* This gets the four 4D symbols (eight 2D symbols) of a mapping frame */
    parse_primary_channel_bitstream(s);
    shell_map(s);

    u0 = 0;
    for (s->step_2d = 0;  s->step_2d < 8;  s->step_2d++)
    {
        /* Steps to map, precode and trellis code a 4D symbol (2 x 2D symbols)
           Step    Inputs                              Operation               Outputs
            1      Z(m), v(2m)                         9.6.1                   u(2m)
            2      u(2m), c(2m), p(2m)                 9.6.2, item 4           y(2m), x(2m)
            3      x(2m)                               9.6.2, items 1 to 3     c(2m + 1), p(2m + 1)
            4      c(2m), c(2m + 1)                    9.6.3.3                 C0(m)
            5      C0(m), Y0(m), V0(m)                 9.6.3                   U0(m)
            6      Z(m), U0(m), v(2m + 1)              9.6.1                   u(2m + 1)
            7      u(2m + 1), c(2m + 1), p(2m + 1)     9.6.2, item 4           y(2m + 1), x(2m + 1)
            8      x(2m + 1)                           9.6.2, items 1 to 3     c(2m + 2), p(2m + 2)
            9      y(2m), y(2m + 1)                    9.6.3.1, 9.6.3.2        Y0(m + 1) */
        /* 9.6.1/V.34 - Get the initial unrotated constellation point from the table. */
        mapping_index = ((s->mjk[s->step_2d] << s->parms.q) + s->qbits[s->step_2d]);
        v.re = v34_superconstellation[mapping_index][0];
        v.im = v34_superconstellation[mapping_index][1];
//printf("W %d %d %d %d\n", s->step_2d, s->mjk[s->step_2d], s->parms.q, s->qbits[s->step_2d]);
//printf("V %d - %d %d\n", mapping_index, v.re, v.im);
        if ((s->step_2d & 1) == 0)
        {
            /* Figure 6/V.34, 9.5/V.34 - Differential encoder */
            s->z = (s->z + (s->ibits[s->step_2d >> 1] >> 1)) & 3;
            /* Table 11/V.34 step 1, 9.6.1/V.34 - Rotation factor */
            rot = s->z;
        }
        else
        {
            /* Table 11/V.34 step 6, 9.6.1/V.34 - Compute rotation factor */
            rot = (s->z + ((s->ibits[s->step_2d >> 1] & 1) << 1) + u0) & 3;
        }
        /*endif*/
        u = rotate90_clockwise(&v, rot);
//printf("QMA %p [%6d, %6d] [%6d, %6d] (%d)\n", s, v.re, v.im, u.re, u.im, rot);

        /* Table 11/V.34 step 2/7, 9.6.2/V.34 item 4 - Compute the channel output signal y(n), and the precoded signal x(n) */
        y.re = u.re + s->c.re;
        y.im = u.im + s->c.im;
        s->x[V34_XOFF + s->step_2d].re = (y.re << 7) - s->p.re;
        s->x[V34_XOFF + s->step_2d].im = (y.im << 7) - s->p.im;

        subsets[s->step_2d & 1] = get_binary_subset_label(&y);
        qam_mod(s);
        bits[2*s->step_2d] = s->x[V34_XOFF + s->step_2d].re;
        bits[2*s->step_2d + 1] = s->x[V34_XOFF + s->step_2d].im;

        /* Table 11/V.34 step 3/8, 9.6.2/V.34 items 1 and 2 */
        s->p = precoder_tx_filter(s);
        /* The non-linear encoder (V.34/9.7) works on x(n) as it is sent, and is applied
           as the symbols are modulated. It does not affect the precoder. */
        c_prev = s->c;
        /* Table 11/V.34 step 3/8, 9.6.2/V.34 item 3 */
        s->c = quantize_tx(s, &s->p);

        if ((s->step_2d & 1) == 0)
        {
            /* Table 11/V.34 step 4, 9.6.3.3/V.34 */
            sum1 = (c_prev.re + c_prev.im) >> 1;
            sum2 = (s->c.re + s->c.im) >> 1;
            c0 = (sum1 ^ sum2) & 1;
            /* Superframe synchronisation bit inversion indicator */
            /* From Table 12/V.34. If J is 7, then 14 bits of this are used. If J is 8,
               all 16 bits are used. */
            /* Inversions are applied to the first 4D symbol in each half data frame. If P
               is 12, 14 or 16, the inversion will be in the first 4D symbol of a mapping frame.
               If P is 15, the inversions will alternate between being in the first and third 4D
               symbols of a mapping frame. */
            if ((s->data_frame*8 + s->step_2d)%(4*s->parms.p) == 0)
                v0 = (0x5FEE >> s->v0_pattern++) & 1;
            else
                v0 = 0;
            /*endif*/
            /* Table 11/V.34 step 5, 9.6.3/V.34 */
            u0 = (s->y0 ^ c0 ^ v0) & 1;
        }
        else
        {
            y4321 = conv_encode_input[subsets[0]][subsets[1]];
            /* Table 11/V.34 step 9, 9.6.3.1/V.34 and 9.6.3.2/V.34 */
            s->state = s->conv_encode_table[s->state][y4321];
            s->y0 = s->state & 1;
//printf("Y4321 %d %d - %d %d %d\n", subsets[0], subsets[1], y4321, s->y0, s->state);
//printf("WWW 0x%x 0x%x -> 0x%x\n", v0, y4321, s->state);
        }
        /*endif*/
    }
    /*endfor*/
    /* At the end of the eight 2D symbols of a mapping frame. We need to reset some buffers.
       These values are remembered from one mapping frame to the next. */
    s->x[V34_XOFF - 3] = s->x[V34_XOFF + 5];
    s->x[V34_XOFF - 2] = s->x[V34_XOFF + 6];
    s->x[V34_XOFF - 1] = s->x[V34_XOFF + 7];

    if (++s->data_frame >= s->parms.p)
    {
        s->data_frame = 0;

        if (++s->super_frame >= s->parms.j)
        {
            s->super_frame = 0;
            s->v0_pattern = 0;
        }
        /*endif*/
    }
    /*endif*/
//printf("QAZ data frame %d, super frame %d\n", s->data_frame, s->super_frame);

    len = 2*8;
    return len;
}
/*- End of function --------------------------------------------------------*/

static __inline__ float exact_baud_rate(int symbol_rate_code)
{
    float a;
    float c;

    a = baud_rate_parameters[symbol_rate_code].a;
    c = baud_rate_parameters[symbol_rate_code].c;
    return 2400.0f*a/c;
}
/*- End of function --------------------------------------------------------*/

static __inline__ float carrier_frequency(int symbol_rate_code, int low_high)
{
    float d;
    float e;

    d = baud_rate_parameters[symbol_rate_code].low_high[low_high].d;
    e = baud_rate_parameters[symbol_rate_code].low_high[low_high].e;
    return exact_baud_rate(symbol_rate_code)*d/e;
}
/*- End of function --------------------------------------------------------*/

static int get_data_bit(v34_tx_state_t *s)
{
    int bit;

    if (s->txptr >= s->txbits)
        return -1;
    /*endif*/
    bit = (s->txbuf[s->txptr >> 3] >> (s->txptr & 7)) & 1;
    s->txptr++;
    return bit;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_transmission_preamble_baud(v34_state_t *s)
{
    if (++s->tx.txptr >= s->tx.txbits)
        info0_baud_init(s);
    /*endif*/
    return s->tx.lastbit;
}
/*- End of function --------------------------------------------------------*/

static void transmission_preamble_init(v34_state_t *s)
{
    /* Send some bits as the modulator starts up, to allow things to stabilise before the
       important data goes out. */
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - transmission_preamble_init()\n");
    s->tx.txbits = 16;
    s->tx.txptr = 0;
    s->tx.lastbit = complex_sig_set(TRAINING_SCALE(TRAINING_AMP), TRAINING_SCALE(0.0f));
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.current_getbaud = get_transmission_preamble_baud;
    s->tx.stage = V34_TX_STAGE_INITIAL_PREAMBLE;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_info0_baud(v34_state_t *s)
{
    int bit;

    bit = get_data_bit(&s->tx);
    if (s->tx.txptr >= s->tx.txbits)
    {
        /* After INFO0, whether the first one or a repeat, tone A or B follows
           (V.34/11.2.1.1.1, 11.2.1.2.1). A repeat used to send INFO0 again, and
           again, for ever: nothing ever moved the retry stage on. The tone stages
           send INFO0 again if the far end's INFO0 is still bad. */
        initial_ab_not_ab_baud_init(s);
    }
    /*endif*/
    if (bit)
        s->tx.lastbit.re = -s->tx.lastbit.re;
    /*endif*/
    return s->tx.lastbit;
}
/*- End of function --------------------------------------------------------*/

static void info0_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - info0_baud_init()\n");
    s->tx.txbits = info0_sequence_tx(&s->tx);
    /* Round up to a whole number of bytes */
    s->tx.txbits = (s->tx.txbits + 7) & ~7;
    s->tx.txptr = 0;
    s->tx.lastbit = complex_sig_set(TRAINING_SCALE(TRAINING_AMP), TRAINING_SCALE(0.0f));
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.stage = (s->tx.stage >= V34_TX_STAGE_INFO0)  ?  V34_TX_STAGE_INFO0_RETRY  :  V34_TX_STAGE_INFO0;
    s->tx.current_getbaud = get_info0_baud;
}
/*- End of function --------------------------------------------------------*/

static bool fdx_info0_again(v34_state_t *s)
{
    /* Full duplex phase 2 (V.34/11.2.1.1.1, 11.2.1.2.1): send INFO0 again if the far end's
       INFO0 failed, or its tone came with no good INFO0, or it sent INFO0 again without
       acknowledging ours (bit 28), so it did not get ours. The event is used up here, or
       the next tone stage would see it again at once, and INFO0 would never stop. */
    if (s->rx.received_event == V34_EVENT_INFO0_BAD
        ||
        (s->rx.received_event == V34_EVENT_TONE_SEEN  &&  !s->rx.hdx_info0_seen)
        ||
        s->rx.hdx_info0_repeat_req)
    {
        /* A good INFO0 that asks for ours again still counts as received, so the tone
           stage that follows our INFO0 can go on from it */
        if (s->rx.received_event != V34_EVENT_INFO0_OK)
            s->rx.received_event = V34_EVENT_NONE;
        /*endif*/
        s->rx.hdx_info0_repeat_req = false;
        s->tx.info0_acknowledgement = s->rx.hdx_info0_seen;
        if (++s->tx.hdx_info0_repeats > 10)
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - INFO0 exchange failed after %d repeats\n", s->tx.hdx_info0_repeats - 1);
            v34_tx_give_up(s);
            return true;
        }
        /*endif*/
        span_log(&s->logging, SPAN_LOG_FLOW, "Tx - INFO0 again (%d)\n", s->tx.hdx_info0_repeats);
        info0_baud_init(s);
        return true;
    }
    /*endif*/
    return false;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_initial_fdx_a_not_a_baud(v34_state_t *s)
{
    /* Answering side */
    switch (s->tx.stage)
    {
    case V34_TX_STAGE_INITIAL_A:
        /* Send pure tone for at least 50ms (V.34/11.2.1.2.1) */
        if (++s->tx.tone_duration == 30)
        {
            /* 50ms minimum A period has passed - accept an incoming INFO0c */
            s->tx.stage = V34_TX_STAGE_FIRST_A;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_FIRST_A:
        /* Continue sending pure tone until we see an INFO0c message (V.34/11.2.1.2.3) */
        /* Go back to sending INFO0a until we get a clean INFO0c, if need be */
        if (fdx_info0_again(s))
            break;
        /*endif*/
        if (s->rx.received_event == V34_EVENT_INFO0_OK)
        {
            /* First reversal seen - send a phase reversal back */
            s->tx.lastbit.re = -s->tx.lastbit.re;
            s->tx.tone_duration = 1;
            s->tx.stage = V34_TX_STAGE_FIRST_NOT_A;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_FIRST_NOT_A:
        /* Send phase reversed pure tone until we see another phase reversal */
        /* The far end sent INFO0 again without acknowledging ours (V.34/11.2.1.1.1,
           11.2.1.2.1): it never got ours, so it will not answer our tone. Send it again. */
        if (fdx_info0_again(s))
            break;
        /*endif*/
        if (s->rx.received_event == V34_EVENT_REVERSAL_1)
        {
            /* Second reversal seen - wait 40+=1ms */
            s->tx.tone_duration = 0;
            s->tx.stage = V34_TX_STAGE_FIRST_NOT_A_REVERSAL_SEEN;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_FIRST_NOT_A_REVERSAL_SEEN:
        /* Continue sending phase reversed pure tone for 40+-1ms */
        /* TODO: counted from when our receiver reports the reversal, which is 2 bauds
           (3.3ms) after it, as the reversal detector waits for steady tone, and without the
           filter delays, so this is outside 40+-1ms, and the far end's round trip estimate
           is that much long. Taking 2 off made one marginal phase 3 case fail (line model
           5, 147ms each way, 3200 baud); fix with proper line timing. */
        if (++s->tx.tone_duration == 24)
        {
            /* 40ms has passed - send another reversal back */
            s->tx.lastbit.re = -s->tx.lastbit.re;
            s->tx.tone_duration = 0;
            s->tx.stage = V34_TX_STAGE_SECOND_A;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_SECOND_A:
        /* Send phase reversed pure tone for 10ms */
        if (++s->tx.tone_duration == 6)
        {
            /* 10ms has passed - move on to sending L1/L2 */
            l1_l2_signal_init(s);
        }
        /*endif*/
        break;
    }
    /*endswitch*/
    return s->tx.lastbit;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_initial_fdx_b_not_b_baud(v34_state_t *s)
{
    /* Calling side */
    switch (s->tx.stage)
    {
    case V34_TX_STAGE_FIRST_B:
        /* Send pure tone (V.34/11.2.1.1.1) */
        /* Go back to sending INFO0c until we get a clean INFO0a, if need be */
        if (fdx_info0_again(s))
            break;
        /*endif*/
        if (s->rx.received_event == V34_EVENT_INFO0_OK)
        {
            s->tx.stage = V34_TX_STAGE_FIRST_B_INFO_SEEN;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_FIRST_B_INFO_SEEN:
        /* Continue sending pure tone (V.34/11.2.1.1.1) */
        /* The far end sent INFO0 again without acknowledging ours (V.34/11.2.1.1.1,
           11.2.1.2.1): it never got ours, so it will not answer our tone. Send it again. */
        if (fdx_info0_again(s))
            break;
        /*endif*/
        if (s->rx.received_event == V34_EVENT_REVERSAL_1)
        {
            /* First reversal seen - continue sending pure tone for 40+-1ms */
            s->tx.tone_duration = 1;
            s->tx.stage = V34_TX_STAGE_FIRST_NOT_B_WAIT;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_FIRST_NOT_B_WAIT:
        /* Continue sending pure tone for 40+-1ms (V.34/11.2.1.1.3) */
        /* TODO: counted from when our receiver reports the reversal, which is 2 bauds
           (3.3ms) after it, as the reversal detector waits for steady tone, and without the
           filter delays, so this is outside 40+-1ms, and the far end's round trip estimate
           is that much long. Taking 2 off made one marginal phase 3 case fail (line model
           5, 147ms each way, 3200 baud); fix with proper line timing. */
        if (++s->tx.tone_duration == 24)
        {
            /* 40ms has passed - send a phase reversal back */
            s->tx.lastbit.re = -s->tx.lastbit.re;
            s->tx.tone_duration = 1;
            s->tx.stage = V34_TX_STAGE_FIRST_NOT_B;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_FIRST_NOT_B:
        /* Send phase reversed pure tone for 10ms (V.34/11.2.1.1.3) */
        if (++s->tx.tone_duration == 6)
        {
            /* 10ms has passed */
            /* Move on to sending silence */
            s->tx.tone_duration = 0;
            s->tx.stage = V34_TX_STAGE_FIRST_B_SILENCE;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_FIRST_B_SILENCE:
        /* Send silence, as we wait for reversal (V.34/11.2.1.1.4) */
        if (s->rx.received_event == V34_EVENT_REVERSAL_1)
        {
            /* Second reversal seen. We now have the round trip timed */
            s->tx.tone_duration = 1;
            s->tx.stage = V34_TX_STAGE_FIRST_B_POST_REVERSAL_SILENCE;
        }
        else if (s->tx.tone_duration == (1200 - 30))
        {
            /* Timeout, as we have not received a round trip time indication after 2s */
        }
        /*endif*/
        return zero;
    case V34_TX_STAGE_FIRST_B_POST_REVERSAL_SILENCE:
        /* Send silence, as we wait for L2 (V.34/11.2.1.1.4) */
        if (s->rx.received_event == V34_EVENT_L2_SEEN
            ||
            ++s->tx.tone_duration >= 400)
        {
            /* L2 recognised */
            s->tx.lastbit.re = -s->tx.lastbit.re;
            s->tx.tone_duration = 1;
            s->tx.stage = V34_TX_STAGE_SECOND_B;
        }
        /*endif*/
        return zero;
    case V34_TX_STAGE_SECOND_B:
        /* Send pure tone (V.34/11.2.1.1.5) */
        if (++s->tx.tone_duration >= 100)
        //if (s->rx.received_event == V34_EVENT_REVERSAL_3)
        {
            /* Second reversal seen - continue sending pure tone for 40+-1ms */
            s->tx.tone_duration = 1;
            s->tx.stage = V34_TX_STAGE_SECOND_B_WAIT;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_SECOND_B_WAIT:
        /* Continue sending pure tone for 40+-1ms (V.34/11.2.1.1.6) */
        if (++s->tx.tone_duration == 24)
        {
            /* 40ms has passed - send a phase reversal back */
            s->tx.lastbit.re = -s->tx.lastbit.re;
            s->tx.tone_duration = 1;
            s->tx.stage = V34_TX_STAGE_SECOND_NOT_B;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_SECOND_NOT_B:
        /* Send phase reversed pure tone for 10ms (V.34/11.2.1.1.6) */
        if (++s->tx.tone_duration == 6)
        {
            /* 10ms has passed - move on to sending L1/L2 */
            s->tx.tone_duration = 0;
            l1_l2_signal_init(s);
        }
        /*endif*/
        break;
    }
    /*endswitch*/
    return s->tx.lastbit;
}
/*- End of function --------------------------------------------------------*/

static __inline__ bool hdx_is_source(v34_state_t *s)
{
    return (s->tx.half_duplex_source == V34_HALF_DUPLEX_SOURCE);
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_hdx_info0_repeat_baud(v34_state_t *s)
{
    int bit;
    complex_sig_t last;

    /* Half-duplex phase 2 error recovery (V.34/12.2.1.3.1, 12.2.1.4.1, 12.2.2.3.1 and
       12.2.2.4.1): INFO0 over and over, until we have the far end's INFO0, and know it has
       ours, from bit 28 of its INFO0 or from its tone. Then finish the INFO0 in progress,
       and carry on with our tone, as after the first INFO0. */
    bit = get_data_bit(&s->tx);
    if (s->tx.txptr >= s->tx.txbits)
    {
        if (s->rx.hdx_info0_seen  &&  (s->rx.info0_acknowledgement  ||  s->rx.hdx_far_tone_seen))
        {
            span_log(&s->logging,
                     SPAN_LOG_FLOW,
                     "Tx - INFO0 exchanged after %d repeats (far end %s), tone follows\n",
                     s->tx.hdx_info0_repeats,
                     (s->rx.info0_acknowledgement)  ?  "acknowledged ours"  :  "sent its tone");
            /* The far end's tone reversal may already have come during our last INFO0.
               As the source, the recipient's reversal (V.34/12.2.1.1.2, 12.2.2.2.2) comes
               50ms into the tone it took as our acknowledgement. Keep it, or we would miss
               it, take the start of its INFOh for the reversal instead, and L1/L2 would
               come too late for the recipient, which then finds no S (seen on PSTN
               calls with 150ms each way). As the recipient, the source's reversal
               (V.34/12.2.1.2.4, 12.2.2.1.4) has already moved the receiver on to L1/L2:
               leave it there, and go to waiting for L2 below. Putting it back to tone
               loses L1/L2, and the start of L1 is then taken for a second reversal (seen
               on PSTN calls with 400ms to 700ms each way). */
            if (hdx_is_source(s)
                ||
                (s->rx.received_event != V34_EVENT_REVERSAL_1  &&  s->rx.received_event != V34_EVENT_L2_SEEN))
            {
                s->rx.stage = (s->calling_party)  ?  V34_RX_STAGE_TONE_A  :  V34_RX_STAGE_TONE_B;
                if (s->rx.received_event != V34_EVENT_REVERSAL_1)
                    s->rx.received_event = V34_EVENT_INFO0_OK;
                /*endif*/
                s->rx.persistence1 = 0;
                s->rx.persistence2 = 0;
            }
            /*endif*/
            s->rx.hdx_far_tone_seen = false;
            s->rx.hdx_info0_repeat_req = false;
            last = s->tx.lastbit;
            initial_ab_not_ab_baud_init(s);
            /* Keep the phase of the carrier, so the start of the tone is not a reversal */
            s->tx.lastbit = last;
            if (!hdx_is_source(s)
                &&
                (s->rx.received_event == V34_EVENT_REVERSAL_1  ||  s->rx.received_event == V34_EVENT_L2_SEEN))
            {
                /* As the recipient, the source has already reversed its tone and is sending
                   L1/L2, so it has acted on our tone. Do not send tone over its L1/L2, but go
                   quiet and wait for L2 to end, as after our own reversal
                   (V.34/12.2.1.2.5, 12.2.2.1.5). */
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - the source's tone reversal came during our last INFO0, so wait for L2\n");
                s->tx.stage = V34_TX_STAGE_HDX_WAIT_L2;
                s->tx.tone_duration = 0;
            }
            /*endif*/
        }
        else
        {
            if (++s->tx.hdx_info0_repeats > V34_HDX_MAX_INFO0_REPEATS)
            {
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - INFO0 exchange failed after %d repeats\n", s->tx.hdx_info0_repeats - 1);
                v34_tx_give_up(s);
                return zero;
            }
            /*endif*/
            s->tx.info0_acknowledgement = s->rx.hdx_info0_seen;
            s->tx.txbits = info0_sequence_tx(&s->tx);
            s->tx.txbits = (s->tx.txbits + 7) & ~7;
            s->tx.txptr = 0;
        }
        /*endif*/
    }
    /*endif*/
    if (bit)
        s->tx.lastbit.re = -s->tx.lastbit.re;
    /*endif*/
    return s->tx.lastbit;
}
/*- End of function --------------------------------------------------------*/

static void hdx_info0_repeat_init(v34_state_t *s, const char *why)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - %s, so INFO0 again (V.34/12.2.%d.%d.1)\n", why, (hdx_is_source(s) == s->calling_party)  ?  1  :  2, (s->calling_party)  ?  3  :  4);
    if (++s->tx.hdx_info0_repeats > V34_HDX_MAX_INFO0_REPEATS)
    {
        span_log(&s->logging, SPAN_LOG_FLOW, "Tx - INFO0 exchange failed after %d repeats\n", s->tx.hdx_info0_repeats - 1);
        v34_tx_give_up(s);
        return;
    }
    /*endif*/
    /* Bit 28 says whether we have the far end's INFO0 */
    s->tx.info0_acknowledgement = s->rx.hdx_info0_seen;
    s->tx.txbits = info0_sequence_tx(&s->tx);
    s->tx.txbits = (s->tx.txbits + 7) & ~7;
    s->tx.txptr = 0;
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.stage = V34_TX_STAGE_HDX_INFO0_REPEAT;
    s->tx.current_getbaud = get_hdx_info0_repeat_baud;
    s->tx.tone_duration = 0;
    /* Look for the far end's INFO0 (again), and then its tone */
    s->rx.hdx_info0_repeat_req = false;
    s->rx.hdx_far_tone_seen = false;
    s->rx.hdx_info0_tone_run = 0;
    if (s->rx.received_event == V34_EVENT_INFO0_BAD)
        s->rx.received_event = V34_EVENT_NONE;
    /*endif*/
    s->rx.stage = (!s->rx.hdx_info0_seen)  ?  V34_RX_STAGE_INFO0  :  (s->calling_party)  ?  V34_RX_STAGE_TONE_A  :  V34_RX_STAGE_TONE_B;
    s->rx.target_bits = 49 - (4 + 8 + 4);
    s->rx.persistence1 = 0;
    s->rx.persistence2 = 0;
}
/*- End of function --------------------------------------------------------*/

static bool hdx_info0_trouble(v34_state_t *s)
{
    /* Before L1/L2, either our INFO0 failed (or never came) at the far end, which then
       repeats its INFO0 without acknowledging ours, or the far end's failed here */
    if (s->rx.hdx_info0_repeat_req)
    {
        hdx_info0_repeat_init(s, "the far end did not get our INFO0");
        return true;
    }
    /*endif*/
    if (!s->rx.hdx_info0_seen  &&  s->rx.received_event == V34_EVENT_INFO0_BAD)
    {
        hdx_info0_repeat_init(s, "the far end's INFO0 was not received");
        return true;
    }
    /*endif*/
    return false;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_hdx_tone_baud(v34_state_t *s)
{
    /* Half-duplex phase 2 (V.34/12.2). The source modem is the one which sends L1/L2 and
       later S, S-bar, PP and TRN. The recipient sends INFOh. The call modem uses tone B
       and the answer modem tone A, whichever is the source. Tone durations are counted
       in bauds of the 600 baud control channel modulator. */
    switch (s->tx.stage)
    {
    case V34_TX_STAGE_HDX_FIRST_TONE:
        if (hdx_info0_trouble(s))
            return get_hdx_info0_repeat_baud(s);
        /*endif*/
        ++s->tx.tone_duration;
        if (hdx_is_source(s))
        {
            /* V.34/12.2.1.1.2 and 12.2.2.2.2: after INFO0 has been received, wait for the
               recipient's tone phase reversal */
            if (s->rx.received_event == V34_EVENT_REVERSAL_1)
            {
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - recipient's tone reversal seen\n");
                s->tx.tone_duration = 0;
                s->tx.stage = V34_TX_STAGE_HDX_REVERSAL_DELAY;
            }
            /*endif*/
        }
        else
        {
            /* After an INFO0 repeat, the source may already have reversed its tone and be
               sending L1/L2: it took an earlier reversal of ours, before we went round the
               repeat (V.34/12.2.1.4.1, 12.2.2.4.1). Reversing again now would put tone over
               its L1/L2, and our reversal would look like a probing restart to it. Go quiet
               and wait for L2, as after our own reversal (V.34/12.2.1.2.5, 12.2.2.1.5).
               Otherwise, V.34/12.2.1.2.3 and 12.2.2.1.3: when INFO0 has been received and
               our tone has been sent for at least 50ms, reverse its phase. */
            if (s->tx.hdx_info0_repeats > 0
                &&
                (s->rx.received_event == V34_EVENT_REVERSAL_1  ||  s->rx.received_event == V34_EVENT_L2_SEEN))
            {
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - the source's tone reversal came before ours, so wait for L2\n");
                s->tx.tone_duration = 0;
                s->tx.stage = V34_TX_STAGE_HDX_WAIT_L2;
            }
            else if (s->rx.hdx_info0_seen  &&  s->rx.hdx_far_tone_seen  &&  s->tx.tone_duration >= 30)
            {
                s->tx.lastbit.re = -s->tx.lastbit.re;
                s->tx.tone_duration = 0;
                s->tx.stage = V34_TX_STAGE_HDX_REVERSED_TONE;
            }
            /*endif*/
        }
        /*endif*/
        break;
    case V34_TX_STAGE_HDX_REVERSAL_DELAY:
        if (hdx_is_source(s)  &&  s->rx.hdx_info0_repeat_req)
        {
            hdx_info0_repeat_init(s, "the recipient is sending INFO0 again, so it did not get ours");
            return get_hdx_info0_repeat_baud(s);
        }
        /*endif*/
        /* V.34/12.2.1.1.3 and 12.2.2.2.3: wait 40+-10ms, then reverse. The reversal
           reaches the line half the pulse shaping filter (4 symbols) after it is sent. */
        /* Our receiver now waits 2 steady bits after the recipient's reversal before
           reporting it, so 2 bauds less here */
        if (++s->tx.tone_duration >= 24 - 2 - V34_INFO_TX_FILTER_STEPS/2)
        {
            s->tx.lastbit.re = -s->tx.lastbit.re;
            s->tx.tone_duration = 0;
            s->tx.stage = V34_TX_STAGE_HDX_REVERSED_TONE;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_HDX_REVERSED_TONE:
        /* 10ms of tone after the phase reversal */
        if (++s->tx.tone_duration >= 6)
        {
            s->tx.tone_duration = 0;
            if (hdx_is_source(s))
            {
                /* Then L1 and L2 */
                l1_l2_signal_init(s);
            }
            else
            {
                /* Then silence while L1 and L2 are received */
                s->tx.stage = V34_TX_STAGE_HDX_WAIT_L2;
            }
            /*endif*/
        }
        /*endif*/
        break;
    case V34_TX_STAGE_HDX_WAIT_L2:
        /* V.34/12.2.1.2.5 and 12.2.2.1.5: receive L1 for 160ms and L2 for no more than
           500ms, then send tone again */
        if (s->rx.received_event != V34_EVENT_REVERSAL_1
            &&
            s->rx.received_event != V34_EVENT_L2_SEEN
            &&
            hdx_info0_trouble(s))
        {
            /* We reversed our tone, but the source is sending INFO0 again: it did not get
               ours */
            return get_hdx_info0_repeat_baud(s);
        }
        /*endif*/
        ++s->tx.tone_duration;
        if (s->rx.received_event != V34_EVENT_REVERSAL_1
            &&
            s->rx.received_event != V34_EVENT_L2_SEEN)
        {
            /* V.34/12.2.1.4.2 and 12.2.2.4.2: the source's phase reversal has not been
               seen. After 2s from our reversal, send our tone and phase reversal again. */
            if (s->tx.tone_duration >= 1200 - 6)
            {
                if (++s->tx.hdx_restarts > V34_HDX_MAX_RESTARTS)
                {
                    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - source's tone reversal not seen after %d tries\n", s->tx.hdx_restarts);
                    v34_tx_give_up(s);
                    return zero;
                }
                /*endif*/
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - source's tone reversal not seen, tone and reversal again (%d)\n", s->tx.hdx_restarts);
                s->tx.lastbit = complex_sig_set(TRAINING_SCALE(TRAINING_AMP), TRAINING_SCALE(0.0f));
                s->tx.tone_duration = 0;
                s->tx.stage = V34_TX_STAGE_HDX_FIRST_TONE;
                break;
            }
            /*endif*/
            return zero;
        }
        /*endif*/
        if (s->rx.received_event == V34_EVENT_L2_SEEN
            ||
            s->tx.tone_duration >= 400)
        {
            s->tx.lastbit = complex_sig_set(TRAINING_SCALE(TRAINING_AMP), TRAINING_SCALE(0.0f));
            s->tx.tone_duration = 0;
            s->tx.stage = V34_TX_STAGE_HDX_SECOND_TONE;
            break;
        }
        /*endif*/
        return zero;
    case V34_TX_STAGE_HDX_SECOND_TONE:
        /* The source still sends INFO0 without acknowledging ours (V.34/12.2.1.3.1,
           12.2.2.3.1), so it never got our INFO0, and what we took for its reversal and
           L1/L2 was the start of its repeated INFO0. It will not send its tone, so INFOh
           would go nowhere: send our INFO0 again (12.2.1.4.1, 12.2.2.4.1). */
        if (s->rx.hdx_info0_repeat_req)
        {
            hdx_info0_repeat_init(s, "the source is still sending INFO0, so it did not get ours");
            return get_hdx_info0_repeat_baud(s);
        }
        /*endif*/
        /* V.34/12.2.1.2.6 and 12.2.2.1.6: when the source's tone is detected, continue for
           25ms, then send INFOh */
        if (s->rx.received_event == V34_EVENT_TONE_SEEN
            ||
            ++s->tx.tone_duration >= 1200)
        {
            if (s->rx.received_event != V34_EVENT_TONE_SEEN)
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - source's tone not detected\n");
            /*endif*/
            s->tx.tone_duration = 0;
            s->tx.stage = V34_TX_STAGE_HDX_SECOND_TONE_WAIT;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_HDX_SECOND_TONE_WAIT:
        if (++s->tx.tone_duration >= 15)
        {
            s->tx.tone_duration = 0;
            infoh_baud_init(s);
        }
        /*endif*/
        break;
    case V34_TX_STAGE_HDX_POST_L2_TONE:
        /* The recipient missed our INFO0 altogether, sent its tone for a while, then
           started sending its INFO0 again (V.34/12.2.1.4.1, 12.2.2.4.1). What we took for
           its tone reversal was the start of that INFO0, so it will not send INFOh: send
           our INFO0 again. Bit 28 of its INFO0 stays set once it has ours, so this cannot
           be an old request. */
        if (s->rx.hdx_info0_repeat_req)
        {
            hdx_info0_repeat_init(s, "the recipient is sending INFO0 again, so it did not get ours");
            return get_hdx_info0_repeat_baud(s);
        }
        /*endif*/
        /* V.34/12.2.1.1.4 and 12.2.2.2.4: send tone until INFOh is received, then start
           phase 3 */
        if (s->rx.received_event == V34_EVENT_INFOH_OK)
        {
            s->tx.tone_duration = 0;
            s_not_s_baud_init(s);
            return zero;
        }
        /*endif*/
        if (s->rx.hdx_restarts_seen > s->tx.hdx_restarts  &&  s->tx.hdx_restarts < 10)
        {
            /* V.34/12.2.1.3.3 and 12.2.2.3.2 (the recipient's side is 12.2.1.4.2 and
               12.2.2.4.2): the recipient did not see our phase reversal and L1/L2, so it
               has sent its tone and phase reversal again instead of INFOh. Answer that
               reversal as the first time, then send L1/L2 again. */
            s->tx.hdx_restarts = s->rx.hdx_restarts_seen;
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - recipient restarted probing (%d), reversing again\n", s->tx.hdx_restarts);
            s->tx.tone_duration = 0;
            s->tx.stage = V34_TX_STAGE_HDX_REVERSAL_DELAY;
            break;
        }
        /*endif*/
        if (++s->tx.tone_duration >= 1200
            &&
            s->rx.received_event == V34_EVENT_TONE_SEEN
            &&
            (s->rx.bit_count == 0  ||  !s->rx.signal_present))
        {
            /* V.34/12.2.1.3.4 and 12.2.2.4.4: INFOh has not come within 2s of our tone. Keep
               sending the tone, and look for the recipient's tone again. INFOh follows it
               (the recipient sends it again after 12.3.3, or after 12.2.1.4.3 and 12.2.2.3.3).
               Wait for a gap between info frames, so as not to cut one that is arriving. */
            if (++s->tx.hdx_infoh_waits > V34_HDX_MAX_RESTARTS)
            {
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - INFOh not received after %d tries\n", s->tx.hdx_infoh_waits - 1);
                v34_tx_give_up(s);
                return zero;
            }
            /*endif*/
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - INFOh not received after 2s, looking for the recipient's tone again\n");
            s->rx.received_event = V34_EVENT_REVERSAL_1;
            s->rx.stage = V34_RX_STAGE_INFOH;
            s->rx.persistence1 = 0;
            s->rx.persistence2 = 0;
            s->tx.tone_duration = 0;
        }
        /*endif*/
        break;
    }
    /*endswitch*/
    return s->tx.lastbit;
}
/*- End of function --------------------------------------------------------*/

static void hdx_post_l2_tone_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - hdx_post_l2_tone_init()\n");
    s->tx.tone_duration = 0;
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.lastbit = complex_sig_set(TRAINING_SCALE(TRAINING_AMP), TRAINING_SCALE(0.0f));
    s->tx.stage = V34_TX_STAGE_HDX_POST_L2_TONE;
    s->tx.current_getbaud = get_hdx_tone_baud;
}
/*- End of function --------------------------------------------------------*/

static void initial_ab_not_ab_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - initial_ab_not_ab_baud_init()\n");
    s->tx.tone_duration = 0;
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.lastbit = complex_sig_set(TRAINING_SCALE(TRAINING_AMP), TRAINING_SCALE(0.0f));
    if (s->tx.duplex)
    {
        if (s->tx.calling_party)
        {
            s->tx.current_getbaud = get_initial_fdx_b_not_b_baud;
            s->tx.stage = V34_TX_STAGE_FIRST_B;
        }
        else
        {
            s->tx.current_getbaud = get_initial_fdx_a_not_a_baud;
            s->tx.stage = V34_TX_STAGE_INITIAL_A;
        }
        /*endif*/
    }
    else
    {
        s->tx.current_getbaud = get_hdx_tone_baud;
        s->tx.stage = V34_TX_STAGE_HDX_FIRST_TONE;
    }
    /*endif*/
    s->tx.persistence2 = 0;
}
/*- End of function --------------------------------------------------------*/

static int tx_l1_l2(v34_state_t *s, int16_t amp[], int max_len)
{
    int sample;

    /* This signal repeats every 160 samples, so we have the appropriate
       pattern stored, and we just scale and repeat it. We start 6dB above nominal
       power (L1) and then drop the amplitude to nominal power after the first 160ms
       (8 cycles) (L2). L2 should not last longer than 550ms + a round trip time. */
    /* This can occur between:
            !B and INFO1c for a FDX caller
            !B and B for a HDX caller
            A and A for a FDX answerer
            !A and A for a HDX answerer
     */
    for (sample = 0;  sample < max_len;  sample++)
    {
        amp[sample] = (int16_t) lfastrintf(line_probe_samples[s->tx.line_probe_step]*s->tx.line_probe_scaling);
        if (++s->tx.line_probe_step >= LINE_PROBE_SAMPLES)
        {
            s->tx.line_probe_step = 0;
            if (++s->tx.line_probe_cycles == 8)
            {
                /* Move to the L2 stage, by dropping 6dB */
                s->tx.line_probe_scaling *= 0.5f;
                s->tx.state = V34_TX_STAGE_L2;
            }
            else if ((s->tx.duplex  &&  s->tx.line_probe_cycles == (8 + 20))
                     ||
                     (!s->tx.duplex
                      &&
                      (s->rx.received_event == V34_EVENT_TONE_SEEN
                       ||
                       s->rx.hdx_restarts_seen > s->tx.hdx_restarts
                       ||
                       s->tx.line_probe_cycles >= (8 + 100))))
            {
                /* In half-duplex mode L2 continues until the recipient's tone is detected
                   (V.34/12.2.1.1.4 and 12.2.2.2.4), with a 2s limit */
                /* End of line probe sequence */
                if (s->tx.duplex)
                {
                    if (s->tx.calling_party)
                        info1_baud_init(s);
                    else
                        second_a_baud_init(s);
                    /*endif*/
                }
                else
                {
                    /* Only the source modem sends L1/L2 in half-duplex mode */
                    hdx_post_l2_tone_init(s);
                }
                /*endif*/
                break;
            }
            /*endif*/
        }
        /*endif*/
    }
    /*endfor*/
    return sample;
}
/*- End of function --------------------------------------------------------*/

static void l1_l2_signal_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - l2_l2_signal_init()\n");
    s->tx.line_probe_step = 0;
    s->tx.line_probe_cycles = 0;
    s->tx.line_probe_scaling = 0.0008f*s->tx.gain;
    s->tx.current_modulator = V34_MODULATION_L1_L2;
    s->tx.state = V34_TX_STAGE_L1;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_second_a_baud(v34_state_t *s)
{
    switch (s->tx.stage)
    {
    case V34_TX_STAGE_POST_L2_A:
        /* Send pure tone for 50ms (V.34/11.2.1.2.6) */
        if (++s->tx.tone_duration == 30)
        {
            /* 50ms has passed - reverse */
            s->tx.lastbit.re = -s->tx.lastbit.re;
            s->tx.tone_duration = 0;
            s->tx.stage = V34_TX_STAGE_POST_L2_NOT_A;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_POST_L2_NOT_A:
        /* Send phase reversed pure tone for 10ms (V.34/11.2.1.2.6) */
        if (++s->tx.tone_duration == 6)
        {
            /* 10ms has passed - change to silence */
            s->tx.tone_duration = 0;
            s->tx.stage = V34_TX_STAGE_A_SILENCE;
        }
        /*endif*/
        break;
    case V34_TX_STAGE_A_SILENCE:
        /* Send silence, as we wait for L2 (V.34/11.2.1.2.6) */
        if (s->rx.received_event == V34_EVENT_L2_SEEN
            ||
            ++s->tx.tone_duration >= 390)
        {
            /* 650ms has passed - wait for INFO1c message */
            s->tx.lastbit.re = -s->tx.lastbit.re;
            s->tx.tone_duration = 0;
            s->tx.stage = V34_TX_STAGE_PRE_INFO1_A;
        }
        /*endif*/
        return zero;
    case V34_TX_STAGE_PRE_INFO1_A:
        /* V.34/11.2.1.2.9: after receiving INFO1c, send INFO1a. The primary channel
           receiver starts when INFO1a is sent, so INFO1c must have arrived by then. */
        ++s->tx.tone_duration;
        if (s->rx.received_event == V34_EVENT_INFO1_OK)
        {
            s->tx.tone_duration = 0;
            info1_baud_init(s);
        }
        else if (s->tx.tone_duration == 1200)
        {
            /* Timeout, as we have not received INFO1c after 2s. TODO: V.34/11.2.2.2.4 says
               retrain, or send INFOMARKSa. For now, carry on regardless. */
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - INFO1c not received\n");
            s->tx.tone_duration = 0;
            info1_baud_init(s);
        }
        /*endif*/
        break;
    }
    /*endswitch*/
    return s->tx.lastbit;
}
/*- End of function --------------------------------------------------------*/

static void second_a_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - second_a_baud_init()\n");
    s->tx.tone_duration = 0;
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.lastbit = complex_sig_set(TRAINING_SCALE(TRAINING_AMP), TRAINING_SCALE(0.0f));
    s->tx.stage = V34_TX_STAGE_POST_L2_A;
    s->tx.current_getbaud = get_second_a_baud;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_hold_baud(v34_state_t *s)
{
    /* Repeat the current tone, so the symbols already in the pulse shaping filter go out
       whole before L1/L2 takes over the output. Without this the last few symbols of the
       tone (the 10ms after a phase reversal) were cut to about 2ms. */
    if (--s->tx.hold_count <= 0)
        s->tx.current_modulator = V34_MODULATION_L1_L2;
    /*endif*/
    return s->tx.lastbit;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_drain_baud(v34_state_t *s)
{
    /* Zeros, to empty the pulse shaping filter before silence */
    if (--s->tx.drain_count <= 0)
        s->tx.current_modulator = V34_MODULATION_SILENCE;
    /*endif*/
    return zero;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_zero_baud(v34_state_t *s)
{
    /* Used to finish off a block after we have switched to silence */
    return zero;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_infoh_baud(v34_state_t *s)
{
    int bit;

    bit = get_data_bit(&s->tx);
    if (s->tx.txptr >= s->tx.txbits)
    {
        /* V.34/12.3.2.1: after sending INFOh, the recipient goes silent and conditions its
           receiver for S and S-bar, at the symbol rate and carrier INFOh selected */
        v34_rx_primary_channel_start(&s->rx, s->tx.infoh.baud_rate, s->tx.infoh.use_high_carrier);
        /* V.34/12.3.3: S must come within 2s */
        s->rx.hdx_s_wait = 0;
        s->rx.pri_request_trn16 = s->tx.infoh.trn16;
        s->rx.pri_hdx_trn_symbols = s->tx.infoh.length_of_trn*35*baud_rate_parameters[s->tx.infoh.baud_rate].baud_rate/1000;
        /* TODO: the control channel (V.34/12.4) follows phase 3 */
        s->tx.current_getbaud = get_zero_baud;
        tx_silence_init(s, 30000);
        return zero;
    }
    /*endif*/
    if (bit)
        s->tx.lastbit.re = -s->tx.lastbit.re;
    /*endif*/
    return s->tx.lastbit;
}
/*- End of function --------------------------------------------------------*/

static void infoh_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - infoh_baud_init()\n");
    prepare_infoh(s);
    s->tx.txbits = infoh_sequence_tx(&s->tx, &s->tx.infoh);
    s->tx.txbits += 8;
    s->tx.txptr = 0;
#if 0
#if defined(SPANDSP_USE_FIXED_POINT)
    cvec_zeroi16(s->tx.rrc_filter, sizeof(s->tx.rrc_filter)/sizeof(s->tx.rrc_filter[0]));
#else
    cvec_zerof(s->tx.rrc_filter, sizeof(s->tx.rrc_filter)/sizeof(s->tx.rrc_filter[0]));
#endif
    s->tx.lastbit = complex_sig_set(TRAINING_SCALE(0.0f), TRAINING_SCALE(0.0f));
    s->tx.rrc_filter_step = 0;
    s->tx.baud_phase = 0;
#endif

    s->tx.lastbit = complex_sig_set(TRAINING_SCALE(TRAINING_AMP), TRAINING_SCALE(0.0f));
    /* Round up to a whole number of bytes */
    s->tx.txbits = (s->tx.txbits + 7) & ~7;
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.current_getbaud = get_infoh_baud;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_info1_baud(v34_state_t *s)
{
    int bit;

    bit = get_data_bit(&s->tx);
    if (s->tx.txptr >= s->tx.txbits)
    {
        /* V.34/11.2.1.1.8: after INFO1c the call modem is silent until phase 3.
           V.34/11.3.1.2.1: after INFO1a the answer modem starts phase 3. Either
           way the primary channel modulator takes over from here, and starts
           with silence. */
        s_not_s_baud_init(s);
    }
    /*endif*/
    if (bit)
        s->tx.lastbit.re = -s->tx.lastbit.re;
    /*endif*/
    return s->tx.lastbit;
}
/*- End of function --------------------------------------------------------*/

static void info1_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - info1_baud_init()\n");
    if (s->tx.calling_party)
    {
        prepare_info1c(s);
        s->tx.txbits = info1c_sequence_tx(&s->tx, &s->tx.info1c);
        s->tx.txbits += 8;
    }
    else
    {
        prepare_info1a(s);
        s->tx.txbits = info1a_sequence_tx(&s->tx, &s->tx.info1a);
        /* Our receiver now waits for the call modem's phase 3 signals, at the symbol
           rate and carrier we have just chosen for the call to answer direction. */
        if (s->tx.duplex)
            v34_rx_primary_channel_start(&s->rx, s->tx.info1a.baud_rate_c_to_a, s->tx.info1a.use_high_carrier);
        /*endif*/
    }
    /*endif*/
    /* Round up to a whole number of bytes */
    s->tx.txbits = (s->tx.txbits + 7) & ~7;
    s->tx.txptr = 0;
    s->tx.lastbit = complex_sig_set(TRAINING_SCALE(TRAINING_AMP), TRAINING_SCALE(0.0f));
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.stage = V34_TX_STAGE_INFO1;
    s->tx.current_getbaud = get_info1_baud;
}
/*- End of function --------------------------------------------------------*/

/* Point 0 of the quarter superconstellation rotated clockwise by q*90 degrees (V.34/10.1.3.3) */
static __inline__ complex_sig_t quadrant_point(int q)
{
    return training_constellation_4[q & 3];
}
/*- End of function --------------------------------------------------------*/

/* V.34/10.1.3.8: the 16 point TRN takes point p (2Q2 + Q1) of the quarter
   superconstellation of Figure 5, rotated clockwise by q (2I2 + I1) times 90 degrees.
   The points are scaled to the same average power as the 4 point TRN. */
static complex_sig_t trn16_point(int q, int p)
{
    static const float quarter[4][2] =
    {
        { 0.31622777f,  0.31622777f},
        {-0.94868330f,  0.31622777f},
        { 0.31622777f, -0.94868330f},
        {-0.94868330f, -0.94868330f}
    };
    float re;
    float im;
    float t;
    int i;

    re = quarter[p & 3][0];
    im = quarter[p & 3][1];
    for (i = 0;  i < (q & 3);  i++)
    {
        /* Rotate clockwise by 90 degrees */
        t = re;
        re = im;
        im = -t;
    }
    /*endfor*/
    return complex_sig_set(TRAINING_SCALE(re*TRAINING_AMP), TRAINING_SCALE(im*TRAINING_AMP));
}
/*- End of function --------------------------------------------------------*/

/* V.34/10.1.3.7. S alternates point 0 and point 0 rotated counterclockwise by 90 degrees.
   S-bar alternates point 0 rotated by 180 degrees and by 270 degrees. */
static __inline__ complex_sig_t s_point(int n, int bar)
{
    /* Counterclockwise rotation by 90 degrees is clockwise rotation by 270 degrees */
    static const int q[4] = {0, 3, 2, 1};

    return quadrant_point(q[(n & 1) + ((bar)  ?  2  :  0)]);
}
/*- End of function --------------------------------------------------------*/

static void tx_primary_parameters(v34_state_t *s, int baud_rate, int high_carrier)
{
    s->tx.baud_rate = baud_rate;
    s->tx.high_carrier = high_carrier;
    s->tx.v34_carrier_phase_rate = dds_phase_ratef(carrier_frequency(baud_rate, high_carrier));
    v34_set_working_parameters(&s->tx.parms, s->tx.baud_rate, s->tx.bit_rate, true);
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_s_not_s_baud(v34_state_t *s)
{
    complex_sig_t x;

    switch (s->tx.stage)
    {
    case V34_TX_STAGE_WAIT_J:
        /* V.34/11.3.1.1.3: the call modem sends S after it has received J */
        if ((s->rx.pri_events & V34_PRI_EVENT_J))
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - J seen, starting phase 3 transmission\n");
            /* INFO1a has certainly arrived by now */
            tx_primary_parameters(s, s->rx.info1a.baud_rate_c_to_a, s->rx.info1a.use_high_carrier);
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - primary channel %d baud, %.1fHz carrier\n", baud_rate_parameters[s->tx.baud_rate].baud_rate, carrier_frequency(s->tx.baud_rate, s->tx.high_carrier));
            s->tx.stage = V34_TX_STAGE_PRE_S;
            s->tx.seq_count = 0;
            s->tx.tone_duration = 16;
        }
        /*endif*/
        return zero;
    case V34_TX_STAGE_PRE_S:
        if (++s->tx.seq_count >= s->tx.tone_duration)
        {
            s->tx.stage = V34_TX_STAGE_FIRST_S;
            s->tx.seq_count = 0;
        }
        /*endif*/
        return zero;
    case V34_TX_STAGE_FIRST_S:
        x = s_point(s->tx.seq_count, false);
        if (++s->tx.seq_count >= 128)
        {
            s->tx.stage = V34_TX_STAGE_FIRST_NOT_S;
            s->tx.seq_count = 0;
        }
        /*endif*/
        return x;
    case V34_TX_STAGE_FIRST_NOT_S:
        x = s_point(s->tx.seq_count, true);
        if (++s->tx.seq_count >= 16)
        {
            /* We never send MD, so INFO1 always says its length is zero */
            if (s->tx.pri_phase == 3  ||  s->tx.hdx_resync)
                pp_baud_init(s);
            else
                trn_baud_init(s);
            /*endif*/
        }
        /*endif*/
        return x;
    }
    /*endswitch*/
    return zero;
}
/*- End of function --------------------------------------------------------*/

static void s_not_s_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - s_not_s_baud_init()\n");
    s->tx.current_modulator = V34_MODULATION_V34;
    s->tx.current_getbaud = get_s_not_s_baud;
    s->tx.seq_count = 0;
    if (s->tx.pri_phase == 0)
    {
        /* The start of phase 3 */
        s->tx.pri_phase = 3;
        if (!s->tx.duplex)
        {
            /* V.34/12.3.1.1: the source modem sends 70+-5ms of silence, then S, S-bar, PP
               and TRN, using the parameters in the INFOh it received */
            tx_primary_parameters(s, s->rx.infoh.baud_rate, s->rx.infoh.use_high_carrier);
            /* V.34/12.2 Table 22: INFOh bits 12:14 give the minimum power reduction the
               recipient wants from our transmitter, from its line probing. Some
               network paths fail S or TRN at full power. */
            if (s->rx.infoh.power_reduction > 0)
            {
                s->tx.gain = s->tx.nominal_gain*db_to_amplitude_ratio(-(float) s->rx.infoh.power_reduction);
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - transmit power reduced by %ddB, as INFOh asks\n", s->rx.infoh.power_reduction);
            }
            /*endif*/
            s->tx.stage = V34_TX_STAGE_PRE_S;
            s->tx.tone_duration = 70*baud_rate_parameters[s->tx.baud_rate].baud_rate/1000;
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - primary channel %d baud, %.1fHz carrier\n", baud_rate_parameters[s->tx.baud_rate].baud_rate, carrier_frequency(s->tx.baud_rate, s->tx.high_carrier));
            if (s->rx.infoh.trn16)
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - 16 point TRN requested\n");
            /*endif*/
        }
        else if (s->tx.calling_party)
        {
            /* The primary channel parameters are set when J arrives, as INFO1a may still be on its way */
            s->tx.stage = V34_TX_STAGE_WAIT_J;
        }
        else
        {
            tx_primary_parameters(s, s->tx.info1a.baud_rate_a_to_c, s->rx.info1c.rate_data[s->tx.info1a.baud_rate_a_to_c].use_high_carrier);
            /* V.34/11.3.1.2.1: 70+-5ms of silence after INFO1a */
            s->tx.stage = V34_TX_STAGE_PRE_S;
            s->tx.tone_duration = 70*baud_rate_parameters[s->tx.baud_rate].baud_rate/1000;
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - primary channel %d baud, %.1fHz carrier\n", baud_rate_parameters[s->tx.baud_rate].baud_rate, carrier_frequency(s->tx.baud_rate, s->tx.high_carrier));
        }
        /*endif*/
    }
    else
    {
        /* The answer modem's S at the start of phase 4 */
        s->tx.stage = V34_TX_STAGE_FIRST_S;
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_pp_baud(v34_state_t *s)
{
    complex_sig_t x;
    int i;
    int k;
    int l;
    float ph;

    /* V.34/10.1.3.6. Six periods of a 48 symbol sequence. */
    i = s->tx.seq_count%48;
    k = i >> 2;
    l = i & 3;
    if (k%3 == 1)
        ph = (float) M_PI*(k*l + 4)/6.0f;
    else
        ph = (float) M_PI*(k*l)/6.0f;
    /*endif*/
    x = complex_sig_set(TRAINING_SCALE(TRAINING_AMP*cosf(ph)), TRAINING_SCALE(TRAINING_AMP*sinf(ph)));
    if (++s->tx.seq_count >= PP_SYMBOLS*PP_REPEATS)
    {
        /* V.34/12.5.1: in a primary channel resynchronisation B1 follows PP */
        if (s->tx.hdx_resync)
            b1_baud_init(s);
        else
            trn_baud_init(s);
        /*endif*/
    }
    /*endif*/
    return x;
}
/*- End of function --------------------------------------------------------*/

static void pp_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - pp_baud_init()\n");
    s->tx.seq_count = 0;
    s->tx.current_getbaud = get_pp_baud;
}
/*- End of function --------------------------------------------------------*/

static int diff_2bits(v34_state_t *s, int bit1, int bit2)
{
    int q;

    /* V.34/10.1.3.3. Scramble two bits, and differentially encode them. */
    q = scramble(&s->tx, bit1);
    q |= (scramble(&s->tx, bit2) << 1);
    s->tx.diff = (s->tx.diff + q) & 3;
    return s->tx.diff;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_trn_baud(v34_state_t *s)
{
    /* Table 18 and 19/V.34, as transmitted, least significant bit first */
    static const uint16_t j_pattern[2] =
    {
        0x8990, /* 4 point constellation */
        0x89B0  /* 16 point constellation */
    };
    static const uint16_t j_dashed_pattern = 0x899F;
    int q;
    int b1;
    int b2;

    switch (s->tx.stage)
    {
    case V34_TX_STAGE_TRN:
        /* V.34/10.1.3.8. Scrambled ones, 4 point, not differentially encoded. */
        q = scramble(&s->tx, 1);
        q |= (scramble(&s->tx, 1) << 1);
        if (!s->tx.duplex  &&  s->rx.infoh.trn16)
        {
            /* V.34/10.2.3.4: the recipient asked for the 16 point TRN in INFOh bit 30.
               Q1 and Q2 follow I1 and I2, and pick the point in the quadrant. */
            b1 = scramble(&s->tx, 1);
            b1 |= (scramble(&s->tx, 1) << 1);
            s->tx.diff = q;
            if (++s->tx.seq_count >= s->rx.infoh.length_of_trn*35*baud_rate_parameters[s->rx.infoh.baud_rate].baud_rate/1000)
            {
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - TRN sent (%d symbols, 16 point)\n", s->tx.seq_count);
                s->tx.current_getbaud = get_zero_baud;
                v34_rx_cc_start(&s->rx);
                s->tx.silence_next = pph_baud_init_v;
                tx_silence_init(s, 70);
            }
            /*endif*/
            return trn16_point(q, b1);
        }
        /*endif*/
        /* The differential encoder for J and MP starts from the final TRN symbol */
        s->tx.diff = q;
        if (!s->tx.duplex)
        {
            /* In half-duplex mode the length of the training comes from the INFOh message, in 35ms increments */
            if (++s->tx.seq_count >= s->rx.infoh.length_of_trn*35*baud_rate_parameters[s->rx.infoh.baud_rate].baud_rate/1000)
            {
                /* V.34/12.3.1.3 and 12.4.1.1: the control channel follows, after 70ms of silence */
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - TRN sent (%d symbols)\n", s->tx.seq_count);
                s->tx.current_getbaud = get_zero_baud;
                v34_rx_cc_start(&s->rx);
                s->tx.silence_next = pph_baud_init_v;
                tx_silence_init(s, 70);
            }
            /*endif*/
        }
        else if (++s->tx.seq_count >= 512)
        {
            if (s->tx.pri_phase == 3)
            {
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - J\n");
                s->tx.stage = V34_TX_STAGE_J;
                s->tx.persistence2 = j_pattern[0];
                s->tx.seq_count = 0;
            }
            else
            {
                mp_or_mph_baud_init(s);
            }
            /*endif*/
        }
        /*endif*/
        return quadrant_point(q);
    case V34_TX_STAGE_J:
        b1 = s->tx.persistence2 & 1;
        b2 = (s->tx.persistence2 >> 1) & 1;
        s->tx.persistence2 >>= 2;
        q = diff_2bits(s, b1, b2);
        if (++s->tx.seq_count >= 8)
        {
            /* A whole J has been sent */
            s->tx.seq_count = 0;
            s->tx.persistence2 = j_pattern[0];
            if (s->tx.calling_party)
            {
                /* V.34/11.4.1.1.1: after S and S-bar from the answer modem, send one J' then TRN */
                if (s->rx.pri_phase == 4  &&  (s->rx.pri_events & V34_PRI_EVENT_S_BAR))
                {
                    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - J'\n");
                    s->tx.stage = V34_TX_STAGE_J_DASHED;
                    s->tx.persistence2 = j_dashed_pattern;
                }
                /*endif*/
            }
            else
            {
                /* V.34/11.3.1.2.4: after the S to S-bar transition from the call modem, go silent */
                if ((s->rx.pri_events & V34_PRI_EVENT_S_BAR))
                {
                    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - silence until J is received\n");
                    s->tx.stage = V34_TX_STAGE_WAIT_PHASE4;
                }
                /*endif*/
            }
            /*endif*/
        }
        /*endif*/
        return quadrant_point(q);
    case V34_TX_STAGE_J_DASHED:
        b1 = s->tx.persistence2 & 1;
        b2 = (s->tx.persistence2 >> 1) & 1;
        s->tx.persistence2 >>= 2;
        q = diff_2bits(s, b1, b2);
        if (++s->tx.seq_count >= 8)
        {
            s->tx.pri_phase = 4;
            trn_baud_init(s);
        }
        /*endif*/
        return quadrant_point(q);
    case V34_TX_STAGE_WAIT_PHASE4:
        /* V.34/11.3.1.2.6: after receiving J, the answer modem starts phase 4 with S */
        if ((s->rx.pri_events & V34_PRI_EVENT_J))
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - J seen, starting phase 4\n");
            s->tx.pri_phase = 4;
            s_not_s_baud_init(s);
        }
        /*endif*/
        return zero;
    }
    /*endswitch*/
    return zero;
}
/*- End of function --------------------------------------------------------*/

static void trn_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - trn_baud_init()\n");
    /* V.34/10.1.3.8: the scrambler is initialized to zero prior to transmission of TRN */
    s->tx.scramble_reg = 0;
    s->tx.seq_count = 0;
    s->tx.stage = V34_TX_STAGE_TRN;
    s->tx.current_getbaud = get_trn_baud;
}
/*- End of function --------------------------------------------------------*/

static void prepare_mp(v34_state_t *s)
{
    int n;

    n = (s->tx.parms.max_bit_rate_code >> 1) + 1;
    /* Do not offer more than the rate we were configured for */
    if (n > (s->tx.bit_rate >> 1) + 1)
        n = (s->tx.bit_rate >> 1) + 1;
    /*endif*/
    /* What we ask the far end transmitter to do. Precoding coefficients need an MP type 1. */
    s->tx.mp.type = (s->tx.request_precoder[0].re  ||  s->tx.request_precoder[0].im
                     ||
                     s->tx.request_precoder[1].re  ||  s->tx.request_precoder[1].im
                     ||
                     s->tx.request_precoder[2].re  ||  s->tx.request_precoder[2].im)  ?  1  :  0;
    memcpy(s->tx.mp.precoder_coeffs, s->tx.request_precoder, sizeof(s->tx.mp.precoder_coeffs));
    s->tx.mp.bit_rate_c_to_a = n;
    s->tx.mp.bit_rate_a_to_c = n;
    s->tx.mp.aux_channel_supported = 0;
    s->tx.mp.trellis_size = s->tx.request_trellis;
    s->tx.mp.use_non_linear_encoder = s->tx.request_nl;
    s->tx.mp.expanded_shaping = s->tx.request_expanded;
    s->tx.mp.mp_acknowledged = 0;
    s->tx.mp.signalling_rate_mask = (1 << n) - 1;
    s->tx.mp.asymmetric_rates_allowed = 0;
    s->tx.mp_dashed_sent = false;
    /* The receiver needs this too, to choose the data rates */
    s->rx.local_mp = s->tx.mp;
}
/*- End of function --------------------------------------------------------*/

static void prepare_mph(v34_state_t *s)
{
    int n;

    /* V.34/10.2.4.4, Tables 23 and 24 */
    /* tx.bit_rate is a rate code, 2(N - 1). Do not offer more than this symbol rate allows. */
    n = (s->tx.bit_rate >> 1) + 1;
    if (s->tx.parms.max_bit_rate_code > 0  &&  n > (s->tx.parms.max_bit_rate_code >> 1) + 1)
        n = (s->tx.parms.max_bit_rate_code >> 1) + 1;
    /*endif*/
    /* Don't ask for more than this modem has measured the line can take */
    if (s->rx.hdx_rate_limit > 0  &&  n > s->rx.hdx_rate_limit)
        n = s->rx.hdx_rate_limit;
    /*endif*/
    if (n < 1)
        n = 1;
    else if (n > 14)
        n = 14;
    /*endif*/
    s->tx.mph.type = (s->tx.request_precoder[0].re  ||  s->tx.request_precoder[0].im
                      ||
                      s->tx.request_precoder[1].re  ||  s->tx.request_precoder[1].im
                      ||
                      s->tx.request_precoder[2].re  ||  s->tx.request_precoder[2].im)  ?  1  :  0;
    memcpy(s->tx.mph.precoder_coeffs, s->tx.request_precoder, sizeof(s->tx.mph.precoder_coeffs));
    s->tx.mph.max_data_rate = n;
    /* Only 1200 bit/s is supported for the control channel */
    s->tx.mph.control_channel_2400 = 0;
    /* Note 2 of Table 23: the source does not use these */
    if (s->tx.half_duplex_source == V34_HALF_DUPLEX_SOURCE)
    {
        s->tx.mph.trellis_size = 0;
        s->tx.mph.use_non_linear_encoder = false;
        s->tx.mph.expanded_shaping = false;
    }
    else
    {
        s->tx.mph.trellis_size = s->tx.request_trellis;
        s->tx.mph.use_non_linear_encoder = s->tx.request_nl;
        s->tx.mph.expanded_shaping = s->tx.request_expanded;
    }
    /*endif*/
    s->tx.mph.signalling_rate_mask = (1 << n) - 1;
    s->tx.mph.asymmetric_rates_allowed = false;
    s->rx.local_mph = s->tx.mph;
}
/*- End of function --------------------------------------------------------*/

static int highest_enabled_rate(int n, int mask)
{
    while (n > 1  &&  !(mask & (1 << (n - 1))))
        n--;
    /*endwhile*/
    return n;
}
/*- End of function --------------------------------------------------------*/

int v34_hdx_rate_from_snr(int baud_rate, float snr_db)
{
    static const int max_n[6] = {9, 11, 11, 12, 13, 14};
    /* V.34 Table 7: 2400bit/s is only valid at 2400 baud. The other symbol rates start at 4800bit/s. */
    static const int min_n[6] = {1, 2, 2, 2, 2, 2};
    int n;
    float bits;

    /* The highest rate code N (2400N bit/s) the measured SNR allows at this symbol rate.
       A constellation carrying b bits a symbol needs about 10log10(2^b)dB plus a margin.
       The 7dB margin comes from tests with added noise, where the rate this picks ran
       without errors in the data. */
    for (n = max_n[baud_rate];  n > min_n[baud_rate];  n--)
    {
        bits = 2400.0f*n/baud_rate_parameters[baud_rate].baud_rate;
        if (3.0103f*bits + 7.0f <= snr_db)
            break;
        /*endif*/
    }
    /*endfor*/
    return n;
}
/*- End of function --------------------------------------------------------*/

void v34_mph_to_mp(const mph_t *mph, mp_t *mp)
{
    memset(mp, 0, sizeof(*mp));
    mp->type = mph->type;
    mp->bit_rate_a_to_c = mph->max_data_rate;
    mp->bit_rate_c_to_a = mph->max_data_rate;
    mp->trellis_size = mph->trellis_size;
    mp->use_non_linear_encoder = mph->use_non_linear_encoder;
    mp->expanded_shaping = mph->expanded_shaping;
    mp->signalling_rate_mask = mph->signalling_rate_mask;
    memcpy(mp->precoder_coeffs, mph->precoder_coeffs, sizeof(mp->precoder_coeffs));
}
/*- End of function --------------------------------------------------------*/

/* V.34/12.4.1.3: the half-duplex primary channel rate, as N in N x 2400bps, is the highest
   enabled rate no more than the rates in both modems' MPh sequences */
int v34_choose_hdx_rate(const mph_t *local, const mph_t *remote)
{
    int n;

    n = (local->max_data_rate < remote->max_data_rate)  ?  local->max_data_rate  :  remote->max_data_rate;
    n = highest_enabled_rate(n, local->signalling_rate_mask & remote->signalling_rate_mask);
    return (n < 1)  ?  1  :  n;
}
/*- End of function --------------------------------------------------------*/

/* Choose the data signalling rates, as bit rate codes, for each direction from the MP we
   sent and the MP we received (V.34/11.4.1.1.3 and 11.4.1.2.3). */
void v34_choose_data_rates(const mp_t *local, const mp_t *remote, bool calling_party, int *tx_code, int *rx_code)
{
    int mask;
    int c_to_a;
    int a_to_c;

    /* If we have not sent an MP (e.g. when only listening to a line), go by the far end's */
    if (local->bit_rate_c_to_a == 0  ||  local->bit_rate_a_to_c == 0)
        local = remote;
    /*endif*/
    mask = local->signalling_rate_mask & remote->signalling_rate_mask;
    c_to_a = (local->bit_rate_c_to_a < remote->bit_rate_c_to_a)  ?  local->bit_rate_c_to_a  :  remote->bit_rate_c_to_a;
    a_to_c = (local->bit_rate_a_to_c < remote->bit_rate_a_to_c)  ?  local->bit_rate_a_to_c  :  remote->bit_rate_a_to_c;
    if (!local->asymmetric_rates_allowed  ||  !remote->asymmetric_rates_allowed)
    {
        if (c_to_a > a_to_c)
            c_to_a = a_to_c;
        else
            a_to_c = c_to_a;
        /*endif*/
    }
    /*endif*/
    c_to_a = highest_enabled_rate(c_to_a, mask);
    a_to_c = highest_enabled_rate(a_to_c, mask);
    if (c_to_a < 1)
        c_to_a = 1;
    /*endif*/
    if (a_to_c < 1)
        a_to_c = 1;
    /*endif*/
    *tx_code = ((calling_party)  ?  c_to_a  :  a_to_c)*2 - 2;
    *rx_code = ((calling_party)  ?  a_to_c  :  c_to_a)*2 - 2;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_data_baud(v34_state_t *s)
{
    complex_sig_t x;
    float re;
    float im;
    float zeta;
    float phi;

    if (s->tx.data_sym_ptr >= 8)
    {
        if (s->tx.stage == V34_TX_STAGE_HDX_PRI_TURN_OFF  &&  s->tx.turn_off_symbols <= 0)
        {
            /* V.34/12.6.1.1: 70ms of silence, then Sh and Sh-bar. Meanwhile, look for the
               recipient's reply on the control channel. */
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - primary channel off\n");
            s->tx.hdx_resync = false;
            v34_rx_cc_resync(&s->rx);
            s->tx.silence_next = sh_baud_init_v;
            tx_silence_init(s, 70);
            return zero;
        }
        /*endif*/
        if (s->tx.stage == V34_TX_STAGE_B1  &&  s->tx.b1_mapping_frames >= s->tx.parms.p)
        {
            /* B1 is one data frame. Now send the user's data. */
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - B1 sent, data mode at %dbps\n", s->tx.parms.bit_rate);
            s->tx.stage = V34_TX_STAGE_DATA;
            s->tx.current_get_bit = s->tx.get_bit;
        }
        /*endif*/
        v34_get_mapping_frame(&s->tx, s->tx.data_syms);
        s->tx.b1_mapping_frames++;
        s->tx.data_sym_ptr = 0;
    }
    /*endif*/
    /* The mapper output is in Q9.7 grid units */
    re = FP_Q9_7_TO_F(s->tx.data_syms[2*s->tx.data_sym_ptr]);
    im = FP_Q9_7_TO_F(s->tx.data_syms[2*s->tx.data_sym_ptr + 1]);
    if (s->tx.use_non_linear_encoder)
    {
        /* V.34/9.7, with theta = 0.3125. The average energy is that of the constellation. */
        zeta = 0.3125f*(re*re + im*im)/s->tx.data_energy;
        phi = 1.0f + zeta/6.0f + zeta*zeta/120.0f;
        re *= phi;
        im *= phi;
    }
    /*endif*/
    re *= s->tx.data_gain;
    im *= s->tx.data_gain;
    s->tx.data_sym_ptr++;
    s->tx.turn_off_symbols--;
    x = complex_sig_set(TRAINING_SCALE(re), TRAINING_SCALE(im));
    return x;
}
/*- End of function --------------------------------------------------------*/

static void b1_baud_init(v34_state_t *s)
{
    int tx_code;
    int rx_code;
    mp_t far_mph;
    const mp_t *far;

    if (s->tx.duplex)
    {
        v34_choose_data_rates(&s->tx.mp, &s->rx.mp, s->tx.calling_party, &tx_code, &rx_code);
        far = &s->rx.mp;
    }
    else
    {
        /* V.34/12.4.1.3: the recipient's MPh says how we must send */
        tx_code = 2*v34_choose_hdx_rate(&s->tx.mph, &s->rx.mph) - 2;
        v34_mph_to_mp(&s->rx.mph, &far_mph);
        far = &far_mph;
    }
    /*endif*/
    /* The far end's MP says which constellation shaping our transmitter should use */
    v34_set_working_parameters(&s->tx.parms, s->tx.baud_rate, tx_code, far->expanded_shaping);
    if (s->tx.parms.b <= 0)
    {
        /* This should not happen, as the MPs only offer rates valid at this symbol rate */
        span_log(&s->logging, SPAN_LOG_WARNING, "Tx - no valid data rate (code %d) at this symbol rate\n", tx_code);
        s->tx.current_getbaud = get_zero_baud;
        return;
    }
    /*endif*/
    s->tx.data_gain = TRAINING_AMP/sqrtf(v34_data_constellation_power(&s->tx.parms));
    span_log(&s->logging,
             SPAN_LOG_FLOW,
             "Tx - B1, %dbps, b %d, k %d, q %d, m %d, p %d, j %d, r %d, gain %f, trellis %d, non-linear %d, precoder %d\n",
             s->tx.parms.bit_rate,
             s->tx.parms.b,
             s->tx.parms.k,
             s->tx.parms.q,
             s->tx.parms.m,
             s->tx.parms.p,
             s->tx.parms.j,
             s->tx.parms.r,
             s->tx.data_gain,
             far->trellis_size,
             far->use_non_linear_encoder,
             far->type);
    /* V.34/10.1.3.1: the scrambler, trellis encoder, differential encoder and precoder
       start from zero for B1 */
    s->tx.scramble_reg = 0;
    s->tx.state = 0;
    s->tx.y0 = 0;
    s->tx.z = 0;
    s->tx.c = complex_seti16(0, 0);
    s->tx.p = complex_seti16(0, 0);
    memset(s->tx.x, 0, sizeof(s->tx.x));
    /* The far end's MP says how we must precode and encode (V.34/11.4.1.x MP bits 29:32
       and the type 1 coefficients) */
    if (far->type == 1)
        memcpy(s->tx.precoder_coeffs, far->precoder_coeffs, sizeof(s->tx.precoder_coeffs));
    else
        memset(s->tx.precoder_coeffs, 0, sizeof(s->tx.precoder_coeffs));
    /*endif*/
    s->tx.use_non_linear_encoder = far->use_non_linear_encoder;
    s->tx.data_energy = v34_data_constellation_power(&s->tx.parms);
    switch (far->trellis_size)
    {
    case 1:
        s->tx.conv_encode_table = v34_conv32_encode_table;
        break;
    case 2:
        s->tx.conv_encode_table = v34_conv64_encode_table;
        break;
    default:
        s->tx.conv_encode_table = v34_conv16_encode_table;
        break;
    }
    /*endswitch*/
    s->tx.s_bit_cnt = 0;
    s->tx.aux_bit_cnt = 0;
    s->tx.step_2d = 0;
    /* B1 has the bit inversions of the last data frame of a superframe */
    s->tx.data_frame = 0;
    s->tx.super_frame = s->tx.parms.j - 1;
    s->tx.v0_pattern = 2*(s->tx.parms.j - 1);
    /* B1 is scrambled ones */
    s->tx.current_get_bit = fake_get_bit;
    s->tx.b1_mapping_frames = 0;
    s->tx.data_sym_ptr = 8;
    s->tx.stage = V34_TX_STAGE_B1;
    s->tx.current_getbaud = get_data_baud;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_mp_or_mph_baud(v34_state_t *s)
{
    int b1;
    int b2;
    int q;

    switch (s->tx.stage)
    {
    case V34_TX_STAGE_E:
        /* V.34/10.1.3.2: 20 ones, sent like J */
        q = diff_2bits(s, 1, 1);
        if (++s->tx.seq_count >= 10)
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - E sent\n");
            /* V.34/11.4.1.1.4 and 11.4.1.2.4: B1 follows E */
            b1_baud_init(s);
        }
        /*endif*/
        return quadrant_point(q);
    }
    /*endswitch*/
    b1 = get_data_bit(&s->tx);
    b2 = get_data_bit(&s->tx);
    q = diff_2bits(s, b1, b2);
    if (s->tx.txptr >= s->tx.txbits)
    {
        /* A complete MP or MP' has been sent */
        s->tx.mp_sent_count++;
        if (!s->tx.duplex  &&  s->rx.mp_seen >= 1)
        {
            /* V.34/12.4.1.3 and 12.4.2.4: once an MPh has been received, finish the
               current one and send E */
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - MPh sent %d times, E follows\n", s->tx.mp_sent_count);
            e_baud_init(s);
            return quadrant_point(q);
        }
        /*endif*/
        if (s->tx.duplex)
        {
            if (s->tx.mp.mp_acknowledged)
                s->tx.mp_dashed_sent = true;
            /*endif*/
            if (s->tx.mp_dashed_sent  &&  (s->rx.pri_events & (V34_PRI_EVENT_MP_DASHED | V34_PRI_EVENT_E)))
            {
                /* V.34/11.4.1.1.3 and 11.4.1.2.3 */
                span_log(&s->logging, SPAN_LOG_FLOW, "Tx - E\n");
                s->tx.stage = V34_TX_STAGE_E;
                s->tx.seq_count = 0;
                return quadrant_point(q);
            }
            /*endif*/
            if (!s->tx.mp.mp_acknowledged  &&  (s->rx.pri_events & V34_PRI_EVENT_MP))
            {
                /* The far end's MP has been received, so MP becomes MP' */
                s->tx.mp.mp_acknowledged = 1;
                s->tx.txbits = mp_sequence_tx(&s->tx, &s->tx.mp);
            }
            /*endif*/
        }
        /*endif*/
        /* Restart the message */
        s->tx.txptr = 0;
    }
    /*endif*/
    return quadrant_point(q);
}
/*- End of function --------------------------------------------------------*/

static void mp_or_mph_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - mp_baud_init()\n");
    s->tx.current_modulator = V34_MODULATION_V34;
    s->tx.mp_sent_count = 0;
    if (s->tx.duplex)
    {
        prepare_mp(s);
        s->tx.txbits = mp_sequence_tx(&s->tx, &s->tx.mp);
        s->tx.stage = V34_TX_STAGE_MP;
    }
    else
    {
        prepare_mph(s);
        s->tx.txbits = mph_sequence_tx(&s->tx, &s->tx.mph);
        s->tx.mph_sent = true;
        s->tx.stage = V34_TX_STAGE_HDX_MPH;
        s->tx.current_modulator = V34_MODULATION_CC;
    }
    /*endif*/
    s->tx.txptr = 0;
    s->tx.current_getbaud = get_mp_or_mph_baud;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_e_baud(v34_state_t *s)
{
    int q;

    /* V.34/10.1.3.2 and 10.2.4.3. 20 ones, scrambled and differentially encoded. */
    q = diff_2bits(s, 1, 1);
    if (++s->tx.seq_count >= 10)
    {
        /* V.34/12.4.1.4 and 12.4.2.5: control channel user data follows E */
        cc_data_baud_init(s);
    }
    /*endif*/
    return quadrant_point(q);
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_cc_data_baud(v34_state_t *s)
{
    int b1;
    int b2;

    /* V.34/10.2.4: control channel data at 1200 bit/s, scrambled and differentially
       encoded, 2 bits a symbol */
    b1 = s->tx.get_bit(s->tx.get_bit_user_data);
    if (b1 == SIG_STATUS_END_OF_DATA)
        b1 = 1;
    /*endif*/
    b2 = s->tx.get_bit(s->tx.get_bit_user_data);
    if (b2 == SIG_STATUS_END_OF_DATA)
        b2 = 1;
    /*endif*/
    return quadrant_point(diff_2bits(s, b1 & 1, b2 & 1));
}
/*- End of function --------------------------------------------------------*/

static void cc_data_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - control channel data\n");
    s->tx.cc_data = true;
    s->tx.stage = V34_TX_STAGE_HDX_CC_DATA;
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.current_getbaud = get_cc_data_baud;
}
/*- End of function --------------------------------------------------------*/

void v34_tx_cc_pph_detected(v34_state_t *s)
{
    switch (s->tx.stage)
    {
    case V34_TX_STAGE_HDX_AC:
        /* V.34/12.8.1: the far end has answered our AC with PPh */
        pph_baud_init(s);
        return;
    case V34_TX_STAGE_HDX_SH:
    case V34_TX_STAGE_HDX_FIRST_ALT:
        /* V.34/12.6.1.3: the recipient wants new modulation parameters */
        if (s->tx.half_duplex_source == V34_HALF_DUPLEX_SOURCE)
        {
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - the recipient asks for new parameters\n");
            pph_baud_init(s);
        }
        /*endif*/
        return;
    }
    /*endswitch*/
    /* V.34/12.4.2.1: the recipient answers the source's PPh with its own PPh */
    if (s->tx.half_duplex_source != V34_HALF_DUPLEX_SOURCE  &&  s->tx.current_modulator == V34_MODULATION_SILENCE)
    {
        s->tx.silence_next = NULL;
        s->tx.tone_duration = 0;
        pph_baud_init(s);
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

void v34_tx_cc_sh_detected(v34_state_t *s)
{
    /* V.34/12.6.2.2: the recipient answers the source's Sh and Sh-bar with its own */
    if (s->tx.half_duplex_source != V34_HALF_DUPLEX_SOURCE  &&  s->tx.current_modulator == V34_MODULATION_SILENCE)
    {
        s->tx.silence_next = NULL;
        s->tx.tone_duration = 0;
        if (s->rx.hdx_rate_limit > 0  &&  s->rx.hdx_rate_limit < s->rx.hdx_rate_in_use)
        {
            /* V.34/12.6.2.3: we want a different data rate, so restart the control channel
               with PPh, and send a new MPh */
            span_log(&s->logging,
                     SPAN_LOG_FLOW,
                     "Tx - asking for %dbps instead of %dbps\n",
                     2400*s->rx.hdx_rate_limit,
                     2400*s->rx.hdx_rate_in_use);
            v34_rx_cc_listen_for_pph(&s->rx);
            pph_baud_init(s);
            return;
        }
        /*endif*/
        sh_baud_init(s);
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_ac_baud(v34_state_t *s)
{
    /* V.34/10.2.4.1: AC alternates point 0 and point 0 turned by 180 degrees, with no
       differential encoding and no scrambling */
    if (s->rx.cc_pph_seen)
    {
        /* V.34/12.8.1: the far end has answered with PPh. Send PPh, then ALT. */
        pph_baud_init(s);
    }
    else if (++s->tx.ac_symbols >= 6*600)
    {
        /* Nothing has answered for a while. The source may still be sending a long page
           on the primary channel, and it cannot answer until that ends, so allow as long
           as a page can take, which is about as long as T.30 waits too. */
        s->tx.ac_symbols = 0;
        if (++s->tx.ac_periods > V34_HDX_MAX_AC_PERIODS)
        {
            s->tx.retrains = V34_HDX_MAX_RETRAINS + 1;
            v34_tx_give_up(s);
        }
        /*endif*/
    }
    /*endif*/
    return training_constellation_4[(s->tx.ac_symbols & 1)  ?  2  :  0];
}
/*- End of function --------------------------------------------------------*/

static void v34_tx_give_up(v34_state_t *s)
{
    if (s->tx.retrains > 0)
        span_log(&s->logging, SPAN_LOG_WARNING, "Tx - V.34 cannot hold the line after %d retrains. Giving up.\n", s->tx.retrains - 1);
    else
        span_log(&s->logging, SPAN_LOG_WARNING, "Tx - V.34 start up failed. Giving up.\n");
    /*endif*/
    s->tx.silence_next = NULL;
    s->tx.cc_data = false;
    tx_silence_init(s, 3600000);
    v34_rx_cc_off(&s->rx);
    s->rx.put_bit(s->rx.put_bit_user_data, SIG_STATUS_TRAINING_FAILED);
}
/*- End of function --------------------------------------------------------*/

int v34_hdx_rate_floor(int baud_rate)
{
    /* The lowest primary channel rate code (2400N bit/s) this modem will ask for. The
       lowest mappings (K = 0, 4800bit/s at 3200 and 3429 baud, and the like) fail with real
       FAX machines (57 of 180 B1 bits wrong at -34dB MSE, on every try), and a line that
       cannot carry 7200bit/s at these symbol rates is better served by V.17 on a new call. */
    return (baud_rate == V34_BAUD_RATE_2400)  ?  2  :  3;
}
/*- End of function --------------------------------------------------------*/

int v34_hdx_rate_lower(v34_state_t *s, int steps, const char *why)
{
    int n;
    int floor;

    /* Primary channel evidence (B1, the data's MSE, or ECM frames lost) says the rate in
       use is too high: the recipient asks for less at the next control channel start.
       Control channel trouble alone never lowers the primary channel rate. Returns the
       rate code now asked for. */
    floor = v34_hdx_rate_floor(s->rx.baud_rate);
    n = (s->rx.hdx_rate_in_use > 0)  ?  s->rx.hdx_rate_in_use  :  s->rx.hdx_rate_limit;
    if (s->rx.hdx_rate_limit > 0  &&  s->rx.hdx_rate_limit < n)
        n = s->rx.hdx_rate_limit;
    /*endif*/
    if (n <= 0)
        return 0;
    /*endif*/
    n -= steps;
    if (n < floor)
        n = floor;
    /*endif*/
    if (s->rx.hdx_rate_limit <= 0  ||  n < s->rx.hdx_rate_limit)
    {
        s->rx.hdx_rate_limit = n;
        span_log(&s->logging, SPAN_LOG_FLOW, "Rx - %s: next data rate limit %dbps\n", why, 2400*n);
    }
    /*endif*/
    return s->rx.hdx_rate_limit;
}
/*- End of function --------------------------------------------------------*/

void v34_tx_cc_retrain(v34_state_t *s, const char *why)
{
    /* V.34/12.8.1: initiate a control channel retrain */
    if (s->tx.duplex  ||  s->tx.stage == V34_TX_STAGE_HDX_AC)
        return;
    /*endif*/
    if (++s->tx.retrains > V34_HDX_MAX_RETRAINS)
    {
        v34_tx_give_up(s);
        return;
    }
    /*endif*/
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - control channel retrain %d (%s)\n", s->tx.retrains, why);
    /* A control channel retrain says nothing about the primary channel, so the data rate
       stays as it is */
    v34_rx_cc_listen_for_pph(&s->rx);
    s->tx.silence_next = NULL;
    s->tx.tone_duration = 0;
    s->tx.cc_data = false;
    s->tx.hdx_resync = false;
    s->tx.ac_symbols = 0;
    s->tx.cc_watchdog = 0;
    s->tx.current_get_bit = s->tx.get_bit;
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.stage = V34_TX_STAGE_HDX_AC;
    s->tx.current_getbaud = get_ac_baud;
}
/*- End of function --------------------------------------------------------*/

void v34_tx_hdx_phase3_restart(v34_state_t *s)
{
    /* V.34/12.3.3, at the source: the recipient has sent its tone (or a new INFOh) instead
       of PPh, because S did not come or TRN was poor. Stop what we are sending, send our
       tone, and when INFOh arrives start phase 3 again (12.2.1.1.4 and 12.2.2.2.4). */
    if (++s->tx.hdx_p3_retries > V34_HDX_MAX_P3_RETRIES)
    {
        span_log(&s->logging, SPAN_LOG_WARNING, "Tx - the recipient asked for phase 3 again %d times\n", s->tx.hdx_p3_retries - 1);
        s->tx.retrains = V34_HDX_MAX_RETRAINS + 1;
        v34_tx_give_up(s);
        return;
    }
    /*endif*/
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - phase 3 again (%d), our tone until INFOh\n", s->tx.hdx_p3_retries);
    s->tx.pri_phase = 0;
    s->tx.silence_next = NULL;
    s->tx.cc_data = false;
    s->tx.cc_watchdog = 0;
    s->tx.ac_symbols = 0;
    s->tx.hdx_resync = false;
    s->tx.current_get_bit = s->tx.get_bit;
    /* The new INFOh sets the power reduction again */
    s->tx.gain = s->tx.nominal_gain;
    hdx_post_l2_tone_init(s);
}
/*- End of function --------------------------------------------------------*/

void v34_tx_hdx_recipient_retry(v34_state_t *s, const char *why)
{
    /* V.34/12.3.3, at the recipient: send our tone, and after the source's tone, INFOh
       again (12.2.1.2.6 and 12.2.2.1.6). The receiver has already been set to look for
       the source's tone. */
    if (++s->tx.hdx_p3_retries > V34_HDX_MAX_P3_RETRIES)
    {
        span_log(&s->logging, SPAN_LOG_WARNING, "Tx - phase 3 failed %d times (%s)\n", s->tx.hdx_p3_retries - 1, why);
        s->tx.retrains = V34_HDX_MAX_RETRAINS + 1;
        v34_tx_give_up(s);
        return;
    }
    /*endif*/
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - our tone, then INFOh again (%d)\n", s->tx.hdx_p3_retries);
    s->tx.silence_next = NULL;
    s->tx.tone_duration = 0;
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.lastbit = complex_sig_set(TRAINING_SCALE(TRAINING_AMP), TRAINING_SCALE(0.0f));
    s->tx.stage = V34_TX_STAGE_HDX_SECOND_TONE;
    s->tx.current_getbaud = get_hdx_tone_baud;
}
/*- End of function --------------------------------------------------------*/

void v34_tx_cc_far_alt_after_mph(v34_state_t *s)
{
    /* We have the far end's MPh and have sent ours and E, but the far end has gone back
       to ALT instead of sending E (V.34/12.4.1.3, 12.4.2.4). It did not get our MPh, and
       waits for it, so send MPh again (E follows it, as the far end's MPh is known). */
    if (s->tx.duplex  ||  s->tx.stage != V34_TX_STAGE_HDX_CC_DATA  ||  !s->tx.mph_sent)
        return;
    /*endif*/
    if (++s->tx.mph_again > V34_HDX_MAX_MPH_AGAIN)
        return;
    /*endif*/
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - the far end is back to ALT after its MPh, so MPh again (%d)\n", s->tx.mph_again);
    s->tx.cc_data = false;
    s->tx.current_get_bit = s->tx.get_bit;
    mp_or_mph_baud_init(s);
}
/*- End of function --------------------------------------------------------*/

void v34_tx_cc_ac_detected(v34_state_t *s)
{
    /* V.34/12.8.2: respond to the far end's retrain, unless we are already doing so. A
       retrain is of the control channel, so not while we send the primary channel. The
       far end keeps sending AC, so we will answer it once the page is out. */
    if (s->tx.current_modulator != V34_MODULATION_CC  &&  s->tx.current_modulator != V34_MODULATION_SILENCE)
        return;
    /*endif*/
    switch (s->tx.stage)
    {
    case V34_TX_STAGE_HDX_PPH:
        return;
    case V34_TX_STAGE_HDX_SECOND_ALT:
    case V34_TX_STAGE_HDX_MPH:
        /* The initiator is still sending AC. It needs time to hear our PPh and stop, so
           only after a second of AC since our PPh ended does it look like it missed the
           PPh. Then send it again. */
        if (s->tx.since_pph < V34_HDX_PPH_AGAIN_SYMBOLS)
            return;
        /*endif*/
        {
            int watchdog;

            /* Keep the watchdog running, so endless AC still ends in a retrain, which
               counts towards giving up */
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - AC still there, so PPh again\n");
            watchdog = s->tx.cc_watchdog;
            pph_baud_init(s);
            s->tx.cc_watchdog = watchdog;
        }
        return;
    }
    /*endswitch*/
    if (s->tx.stage != V34_TX_STAGE_HDX_AC)
    {
        if (++s->tx.retrains > V34_HDX_MAX_RETRAINS)
        {
            v34_tx_give_up(s);
            return;
        }
        /*endif*/
    }
    /*endif*/
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - answering the far end's control channel retrain\n");
    v34_rx_cc_listen_for_pph(&s->rx);
    s->tx.silence_next = NULL;
    s->tx.tone_duration = 0;
    s->tx.cc_data = false;
    s->tx.hdx_resync = false;
    s->tx.current_get_bit = s->tx.get_bit;
    pph_baud_init(s);
}
/*- End of function --------------------------------------------------------*/

static void sh_baud_init_v(void *user_data)
{
    sh_baud_init((v34_state_t *) user_data);
}
/*- End of function --------------------------------------------------------*/

static void pph_baud_init_v(void *user_data)
{
    pph_baud_init((v34_state_t *) user_data);
}
/*- End of function --------------------------------------------------------*/

static void hdx_primary_resync_init(void *user_data)
{
    v34_state_t *s;

    /* V.34/12.5.1: after 70ms of silence, S for 128T, S-bar for 16T, PP, B1 and then data */
    s = (v34_state_t *) user_data;
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - primary channel resynchronisation\n");
    s->tx.hdx_resync = true;
    s->tx.cc_data = false;
    s->tx.current_modulator = V34_MODULATION_V34;
    s->tx.current_getbaud = get_s_not_s_baud;
    s->tx.stage = V34_TX_STAGE_FIRST_S;
    s->tx.seq_count = 0;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_cc_turn_off_baud(v34_state_t *s)
{
    int q;

    /* V.34/12.6.3: 4T of scrambled ones */
    q = diff_2bits(s, 1, 1);
    if (++s->tx.seq_count >= 4)
    {
        s->tx.cc_data = false;
        if (s->tx.half_duplex_source == V34_HALF_DUPLEX_SOURCE)
        {
            /* V.34/12.6.3.1 and 12.5.1 */
            s->tx.silence_next = hdx_primary_resync_init;
            tx_silence_init(s, 70);
        }
        else
        {
            /* V.34/12.6.3.2: the recipient goes quiet, and receives the primary channel */
            span_log(&s->logging, SPAN_LOG_FLOW, "Tx - control channel off, silent\n");
            s->tx.silence_next = NULL;
            tx_silence_init(s, 3600000);
        }
        /*endif*/
    }
    /*endif*/
    return quadrant_point(q);
}
/*- End of function --------------------------------------------------------*/

static void cc_turn_off_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - control channel turn-off\n");
    s->tx.seq_count = 0;
    s->tx.stage = V34_TX_STAGE_HDX_CC_TURN_OFF;
    s->tx.current_getbaud = get_cc_turn_off_baud;
}
/*- End of function --------------------------------------------------------*/

static void pri_turn_off_init(v34_state_t *s)
{
    /* V.34/12.5.3.1: 35ms of scrambled ones, then the control channel resynchronisation */
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - primary channel turn-off\n");
    s->tx.current_get_bit = fake_get_bit;
    s->tx.turn_off_symbols = 35*baud_rate_parameters[s->tx.baud_rate].baud_rate/1000;
    s->tx.stage = V34_TX_STAGE_HDX_PRI_TURN_OFF;
}
/*- End of function --------------------------------------------------------*/

static void e_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - e_baud_init()\n");
    s->tx.seq_count = 0;
    s->tx.stage = V34_TX_STAGE_HDX_E;
    s->tx.current_getbaud = get_e_baud;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_pph_baud(v34_state_t *s)
{
    int i;

    /* This is the beginning of half-duplex control channel restart */
    /* The 8 symbol PPh signal, which is repeated 4 times, to make a 32 symbol sequence */
    /* See V.34/10.2.4.5 */
    i = s->tx.tone_duration & 0x7;
    if (++s->tx.tone_duration == PPH_SYMBOLS*PPH_REPEATS)
        second_alt_baud_init(s);
    /*endif*/
    /* PPh goes at the same level as the other control channel signals */
    return complex_sig_set(TRAINING_SCALE(TRAINING_AMP*pph_symbols[i].re), TRAINING_SCALE(TRAINING_AMP*pph_symbols[i].im));
}
/*- End of function --------------------------------------------------------*/

static void pph_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - pph_baud_init()\n");
    s->tx.silence_next = NULL;
    s->tx.cc_watchdog = 0;
    s->tx.tone_duration = 0;
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.stage = V34_TX_STAGE_HDX_PPH;
    s->tx.current_getbaud = get_pph_baud;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_second_alt_baud(v34_state_t *s)
{
    int bit;

    /* Signal ALT is transmitted using the control channel modulation with the differential
       encoder enabled and consists of scrambled alternations of binary 0 and 1 at 1200 bit/s.
       The initial state of the scrambler shall be all zeroes. */
    /* See V.34/10.2.4.2 */
    bit = scramble(&s->tx, 0);
    bit = (scramble(&s->tx, 1) << 1) | bit;
    s->tx.diff = (s->tx.diff + bit) & 3;
    /* V.34/12.4.1.1 and 12.4.2.3: ALT lasts at least 16T. MPh follows once the far end's
       PPh has been seen, and the recipient must start MPh within 120T. */
    if (++s->tx.tone_duration >= V34_HDX_ALT_SYMBOLS)
    {
        if (s->rx.cc_pph_seen  ||  (s->tx.half_duplex_source != V34_HALF_DUPLEX_SOURCE  &&  s->tx.tone_duration >= 120))
            mp_or_mph_baud_init(s);
        /*endif*/
    }
    /*endif*/
    return training_constellation_4[s->tx.diff];
}
/*- End of function --------------------------------------------------------*/

static void second_alt_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - second_alt_baud_init()\n");
    s->tx.tone_duration = 0;
    s->tx.since_pph = 0;
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.scramble_reg = 0;
    s->tx.diff = 0;
    s->tx.stage = V34_TX_STAGE_HDX_SECOND_ALT;
    s->tx.current_getbaud = get_second_alt_baud;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_first_alt_baud(v34_state_t *s)
{
    int bit;

    /* Signal ALT is transmitted using the control channel modulation with the differential
       encoder enabled and consists of scrambled alternations of binary 0 and 1 at 1200 bit/s.
       The initial state of the scrambler shall be all zeroes. */
    /* See V.34/10.2.4.2 */
    bit = scramble(&s->tx, 0);
    bit = (scramble(&s->tx, 1) << 1) | bit;
    s->tx.diff = (s->tx.diff + bit) & 3;
    /* V.34/12.6.1.4 and 12.6.2.2: ALT lasts at least 16T and no more than 120T after the
       far end's Sh and Sh-bar, then E. Send nearly the full 120T, as some machines retrain
       the control channel after a 16T ALT. */
    if (++s->tx.tone_duration >= V34_HDX_ALT_SYMBOLS  &&  s->rx.cc_sh_seen)
    {
        e_baud_init(s);
    }
    else if (s->tx.tone_duration >= V34_HDX_CC_TIMEOUT)
    {
        /* V.34/12.6.1.5 and 12.6.2.5 */
        v34_tx_cc_retrain(s, "no Sh or E from the far end after 3s");
    }
    /*endif*/
    return training_constellation_4[s->tx.diff];
}
/*- End of function --------------------------------------------------------*/

static void first_alt_baud_init(v34_state_t *s)
{
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - first_alt_baud_init()\n");
    s->tx.tone_duration = 0;
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.scramble_reg = 0;
    s->tx.diff = 0;
    s->tx.stage = V34_TX_STAGE_HDX_FIRST_ALT;
    s->tx.current_getbaud = get_first_alt_baud;
}
/*- End of function --------------------------------------------------------*/

static complex_sig_t get_sh_baud(v34_state_t *s)
{
#define SH_PLUS_NO_SH_SYMBOLS       32
    static const uint8_t sh_plus_not_sh[SH_PLUS_NO_SH_SYMBOLS] =
    {
        2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1, 2, 1,     /* Sh */
        0, 3, 0, 3, 0, 3, 0, 3                                                      /* !Sh */
    };
    int i;

    /* See V.34/10.2.3.3 */
    i = s->tx.tone_duration;
    if (++s->tx.tone_duration == SH_PLUS_NO_SH_SYMBOLS)
    {
        /* The Sh and !Sh have finished */
        first_alt_baud_init(s);
    }
    /*endif*/
    return training_constellation_4[sh_plus_not_sh[i]];
}
/*- End of function --------------------------------------------------------*/

static void sh_baud_init(v34_state_t *s)
{
    /* V.34/12.6: the start of control channel resynchronisation */
    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - sh_baud_init()\n");
    s->tx.cc_watchdog = 0;
    /* A resynchronisation: ALT then E, with no MPh */
    s->tx.mph_sent = false;
    s->tx.lastbit = complex_sig_set(TRAINING_SCALE(TRAINING_AMP), TRAINING_SCALE(0.0f));
    s->tx.tone_duration = 0;
    s->tx.current_modulator = V34_MODULATION_CC;
    s->tx.stage = V34_TX_STAGE_HDX_SH;
    s->tx.current_getbaud = get_sh_baud;
}
/*- End of function --------------------------------------------------------*/

#if defined(SPANDSP_USE_FIXED_POINT)
static __inline__ uint32_t dist_sq(const complexi_t *x, const complexi_t *y)
{
    return (x->re - y->re)*(x->re - y->re) + (x->im - y->im)*(x->im - y->im);
}
/*- End of function --------------------------------------------------------*/
#else
static __inline__ float dist_sq(const complexf_t *x, const complexf_t *y)
{
    return (x->re - y->re)*(x->re - y->re) + (x->im - y->im)*(x->im - y->im);
}
/*- End of function --------------------------------------------------------*/
#endif

static __inline__ complex_sig_t training_get(v34_tx_state_t *s)
{
    return zero;
}
/*- End of function --------------------------------------------------------*/

static __inline__ complex_sig_t connect_sequence_get(v34_tx_state_t *s)
{
    return zero;
}
/*- End of function --------------------------------------------------------*/

static int tx_v34_modulation(v34_state_t *s, int16_t amp[], int max_len)
{
#if defined(SPANDSP_USE_FIXED_POINT)
    complexi16_t v;
    complexi32_t x;
    complexi_t z;
#else
    complexf_t v;
    complexf_t x;
    complexf_t z;
#endif
    const tx_shaper_t *shaper;
    int num;
    int den;
    int sample;
    bool switched;

    /* The V.34 modulator. */
    num = s->tx.parms.samples_per_symbol_numerator;
    den = s->tx.parms.samples_per_symbol_denominator;
    shaper = v34_tx_shapers[s->tx.baud_rate];
    /* If a stage ends with a change of modulator, finish the sample in hand, and leave
       the rest of the buffer to the new modulator */
    switched = false;
    for (sample = 0;  sample < max_len  &&  !switched;  sample++)
    {
        if ((s->tx.baud_phase += den) >= num)
        {
            s->tx.baud_phase -= num;
            v = s->tx.current_getbaud(s);
            switched = (s->tx.current_modulator != V34_MODULATION_V34);
            if (switched  &&  s->tx.current_modulator == V34_MODULATION_SILENCE  &&  s->tx.current_getbaud != get_drain_baud)
            {
                /* Let the pulse shaping filter empty, so the last symbols go out whole,
                   and take that time from the silence */
                s->tx.current_modulator = V34_MODULATION_V34;
                s->tx.drain_count = V34_TX_DRAIN_BAUDS;
                s->tx.tone_duration -= V34_TX_DRAIN_BAUDS*SAMPLE_RATE/(baud_rate_parameters[s->tx.baud_rate].baud_rate);
                if (s->tx.tone_duration < 0)
                    s->tx.tone_duration = 0;
                /*endif*/
                s->tx.current_getbaud = get_drain_baud;
                switched = false;
            }
            /*endif*/
            s->tx.rrc_filter_re[s->tx.rrc_filter_step] = v.re;
            s->tx.rrc_filter_im[s->tx.rrc_filter_step] = v.im;
            V34_DEBUG_PRINTF("V.34 baud %10.5f %10.5f - %10.5f\n", s->tx.rrc_filter_re[s->tx.rrc_filter_step], s->tx.rrc_filter_im[s->tx.rrc_filter_step], s->tx.gain);
            if (++s->tx.rrc_filter_step >= V34_TX_FILTER_STEPS)
                s->tx.rrc_filter_step = 0;
            /*endif*/
        }
        /*endif*/
        /* Root raised cosine pulse shaping at baseband */
#if defined(SPANDSP_USE_FIXED_POINT)
        x = complex_seti32(0, 0);
        for (i = 0;  i < V34_TX_FILTER_STEPS;  i++)
        {
            x.re += (int32_t) shaper[num - 1 - s->tx.baud_phase][i]*(int32_t) s->tx.rrc_filter[i + s->tx.rrc_filter_step].re;
            x.im += (int32_t) shaper[num - 1 - s->tx.baud_phase][i]*(int32_t) s->tx.rrc_filter[i + s->tx.rrc_filter_step].im;
        }
        /*endfor*/
        /* Now create and modulate the carrier */
        x.re >>= 4;
        x.im >>= 4;
        z = dds_complexi(&(s->tx.carrier_phase), s->tx.v34_carrier_phase_rate);
        /* Don't bother saturating. We should never clip. */
        i = (x.re*z.re - x.im*z.im) >> 15;
        amp[sample] = (int16_t) ((i*s->tx.gain) >> 15);
#else
        /* The filter buffers are circular, and only V34_TX_FILTER_STEPS long */
        x.re = vec_circular_dot_prodf(s->tx.rrc_filter_re, shaper[num - 1 - s->tx.baud_phase], V34_TX_FILTER_STEPS, s->tx.rrc_filter_step);
        x.im = vec_circular_dot_prodf(s->tx.rrc_filter_im, shaper[num - 1 - s->tx.baud_phase], V34_TX_FILTER_STEPS, s->tx.rrc_filter_step);
        /* Now create and modulate the carrier */
        z = dds_complexf(&(s->tx.carrier_phase), s->tx.v34_carrier_phase_rate);
        /* Data mode peaks (non-linear encoding, large constellations) can exceed the
           range, so saturate rather than let the value wrap */
        amp[sample] = fsaturatef((x.re*z.re - x.im*z.im)*s->tx.gain);
#endif
        V34_DEBUG_PRINTF("V.34 sample %d\n", amp[sample]);
    }
    /*endfor*/
    return sample;
}
/*- End of function --------------------------------------------------------*/

static int tx_cc_modulation(v34_state_t *s, int16_t amp[], int max_len)
{
#if defined(SPANDSP_USE_FIXED_POINT)
    complexi16_t v;
    complexi32_t x;
    complexi_t z;
    int16_t iamp;
#else
    complexf_t v;
    complexf_t x;
    complexf_t z;
    float famp;
#endif
    int sample;
    bool switched;

    /* The V.22bis like split band modulator for configuration data and the
       half-duplex control channel. */
    /* The primary channel modulator uses a longer filter buffer. Keep inside ours if we
       have just switched from that. */
    if (s->tx.rrc_filter_step >= V34_INFO_TX_FILTER_STEPS)
        s->tx.rrc_filter_step = 0;
    /*endif*/
    /* If a stage ends with a change of modulator, finish the sample in hand, and leave
       the rest of the buffer to the new modulator */
    switched = false;
    for (sample = 0;  sample < max_len  &&  !switched;  sample++)
    {
        if ((s->tx.baud_phase += 3) >= 40)
        {
            s->tx.baud_phase -= 40;
            if (!s->tx.duplex)
            {
                if (s->tx.stage == V34_TX_STAGE_HDX_SECOND_ALT  ||  s->tx.stage == V34_TX_STAGE_HDX_MPH)
                    s->tx.since_pph++;
                /*endif*/
                if (s->tx.stage == V34_TX_STAGE_HDX_CC_DATA  &&  s->rx.mp_seen >= 2)
                {
                    /* Both ends are on the control channel, so all is well */
                    s->tx.cc_watchdog = 0;
                    s->tx.retrains = 0;
                    s->tx.ac_periods = 0;
                    s->tx.mph_again = 0;
                }
                else if (s->tx.stage >= V34_TX_STAGE_HDX_SH
                         &&
                         s->tx.stage <= V34_TX_STAGE_HDX_CC_DATA
                         &&
                         ++s->tx.cc_watchdog >= V34_HDX_CC_TIMEOUT + 600)
                {
                    v34_tx_cc_retrain(s, "the control channel did not come up");
                }
                /*endif*/
            }
            /*endif*/
            v = s->tx.current_getbaud(s);
            switched = (s->tx.current_modulator != V34_MODULATION_CC);
            if (switched  &&  s->tx.current_modulator == V34_MODULATION_SILENCE  &&  s->tx.current_getbaud != get_drain_baud)
            {
                /* Let the pulse shaping filter empty, so the last symbols go out whole,
                   and take that time from the silence */
                s->tx.current_modulator = V34_MODULATION_CC;
                s->tx.drain_count = V34_CC_TX_DRAIN_BAUDS;
                s->tx.tone_duration -= V34_CC_TX_DRAIN_BAUDS*SAMPLE_RATE/(600);
                if (s->tx.tone_duration < 0)
                    s->tx.tone_duration = 0;
                /*endif*/
                s->tx.current_getbaud = get_drain_baud;
                switched = false;
            }
            else if (switched  &&  s->tx.current_modulator == V34_MODULATION_L1_L2  &&  s->tx.current_getbaud != get_hold_baud)
            {
                /* L1/L2 writes samples directly, so whatever is still in the pulse shaping
                   filter would be lost. Keep the tone going until the symbols already sent
                   have reached the output (V.34/11.2.1.1.6, 11.2.1.2.6, 12.2.1.1.3 and
                   12.2.2.2.3 all need 10ms of tone after the phase reversal, before L1). */
                s->tx.current_modulator = V34_MODULATION_CC;
                s->tx.hold_count = (V34_INFO_TX_FILTER_STEPS + 1)/2;
                s->tx.current_getbaud = get_hold_baud;
                switched = false;
            }
            /*endif*/
            s->tx.rrc_filter_re[s->tx.rrc_filter_step] = v.re;
            s->tx.rrc_filter_im[s->tx.rrc_filter_step] = v.im;
            V34_DEBUG_PRINTF("CC baud %10.5f %10.5f - %10.5f\n",
                             s->tx.rrc_filter_re[s->tx.rrc_filter_step],
                             s->tx.rrc_filter_im[s->tx.rrc_filter_step],
                             s->tx.gain);
            if (++s->tx.rrc_filter_step >= V34_INFO_TX_FILTER_STEPS)
                s->tx.rrc_filter_step = 0;
            /*endif*/
        }
        /*endif*/
        /* Root raised cosine pulse shaping at baseband */
#if defined(SPANDSP_USE_FIXED_POINT)
        x.re = vec_circular_dot_prodi16(s->tx.rrc_filter_re, tx_pulseshaper[TX_PULSESHAPER_COEFF_SETS - 1 - s->tx.baud_phase], V34_INFO_TX_FILTER_STEPS, s->tx.rrc_filter_step) >> 4;
        x.im = vec_circular_dot_prodi16(s->tx.rrc_filter_im, tx_pulseshaper[TX_PULSESHAPER_COEFF_SETS - 1 - s->tx.baud_phase], V34_INFO_TX_FILTER_STEPS, s->tx.rrc_filter_step) >> 4;
        /* Now create and modulate the carrier */
        z = dds_complexi(&s->tx.carrier_phase, s->tx.cc_carrier_phase_rate);
        /* Don't bother saturating. We should never clip. */
        iamp = (x.re*z.re - x.im*z.im) >> 15;
        if (s->tx.guard_phase_rate  &&  (s->tx.rrc_filter[s->tx.rrc_filter_step].re != 0  ||  s->tx.rrc_filter[s->tx.rrc_filter_step].im != 0))
        {
            /* Add the guard tone */
            iamp += dds_mod(&s->tx.guard_phase, s->tx.guard_phase_rate, s->tx.cjo, 0);
        }
        /*endif*/
        amp[sample] = (int16_t) (((int32_t) iamp*s->tx.gain) >> 15);
#else
        x.re = vec_circular_dot_prodf(s->tx.rrc_filter_re, tx_pulseshaper[TX_PULSESHAPER_COEFF_SETS - 1 - s->tx.baud_phase], V34_INFO_TX_FILTER_STEPS, s->tx.rrc_filter_step);
        x.im = vec_circular_dot_prodf(s->tx.rrc_filter_im, tx_pulseshaper[TX_PULSESHAPER_COEFF_SETS - 1 - s->tx.baud_phase], V34_INFO_TX_FILTER_STEPS, s->tx.rrc_filter_step);
        /* Now create and modulate the carrier */
        z = dds_complexf(&s->tx.carrier_phase, s->tx.cc_carrier_phase_rate);
        famp = x.re*z.re - x.im*z.im;
        if (s->tx.guard_phase_rate  &&  (s->tx.rrc_filter_re[s->tx.rrc_filter_step] != 0.0f  ||  s->tx.rrc_filter_im[s->tx.rrc_filter_step] != 0.0f))
        {
            /* Add the guard tone */
            famp += dds_modf(&s->tx.guard_phase, s->tx.guard_phase_rate, s->tx.guard_level, 0);
        }
        /*endif*/
        /* Don't bother saturating. We should never clip. */
        amp[sample] = (int16_t) lfastrintf(famp*s->tx.gain);
#endif
        V34_DEBUG_PRINTF("CC sample %d\n", amp[sample]);
    }
    return sample;
}
/*- End of function --------------------------------------------------------*/

static int tx_silence(v34_state_t *s, int16_t amp[], int max_len)
{
    if (s->tx.tone_duration <= max_len)
    {
        max_len = s->tx.tone_duration;
        s->tx.tone_duration = 0;
        if (s->tx.training_stage == 0x100)
        {
            s->tx.training_stage = 0x101;
            transmission_preamble_init(s);
        }
        else if (s->tx.silence_next)
        {
            void (*next)(void *s);

            next = s->tx.silence_next;
            s->tx.silence_next = NULL;
            next(s);
        }
        /*endif*/
    }
    else
    {
        s->tx.tone_duration -= max_len;
    }
    /*endif*/
    vec_zeroi16(amp, max_len);
    return max_len;
}
/*- End of function --------------------------------------------------------*/

static void tx_silence_init(v34_state_t *s, int duration)
{
    s->tx.tone_duration = milliseconds_to_samples(duration);
    s->tx.current_modulator = V34_MODULATION_SILENCE;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v34_tx(v34_state_t *s, int16_t amp[], int max_len)
{
    int len;
    int lenx;

    len = 0;
    lenx = -1;
    do
    {
        switch (s->tx.current_modulator)
        {
        case V34_MODULATION_V34:
            lenx = tx_v34_modulation(s, &amp[len], max_len - len);
            break;
        case V34_MODULATION_CC:
            lenx = tx_cc_modulation(s, &amp[len], max_len - len);
            break;
        case V34_MODULATION_L1_L2:
            lenx = tx_l1_l2(s, &amp[len], max_len - len);
            break;
        case V34_MODULATION_SILENCE:
            lenx = tx_silence(s, &amp[len], max_len - len);
            break;
        }
        /*endswitch*/
        len += lenx;
        /* Add step by step, so each segment is seen up to date */
        s->tx.sample_time += lenx;
    }
    while (lenx > 0  &&  len < max_len);
    /* If the transmission is short, this should be the end of operation of the modem,
       so we don't really need to worry about the residue and keeping the sample time
       current. */
    return len;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v34_tx_power(v34_state_t *s, float power)
{
    /* The constellation design seems to keep the average power the same, regardless
       of which bit rate is in use. */
#if defined(SPANDSP_USE_FIXED_POINT)
    s->tx.gain = 0.223f*db_to_amplitude_ratio(power - DBM0_MAX_SINE_POWER)*16.0f*(32767.0f/30672.52f)*32768.0f/TX_PULSESHAPER_GAIN;
#else
    s->tx.gain = 0.223f*db_to_amplitude_ratio(power - DBM0_MAX_SINE_POWER)*32768.0f/TX_PULSESHAPER_GAIN;
#endif
    s->tx.nominal_gain = s->tx.gain;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v34_set_get_bit(v34_state_t *s, span_get_bit_func_t get_bit, void *user_data)
{
    if (s->tx.get_bit == s->tx.current_get_bit)
        s->tx.current_get_bit = get_bit;
    /*endif*/
    s->tx.get_bit = get_bit;
    s->tx.get_bit_user_data = user_data;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v34_set_get_aux_bit(v34_state_t *s, span_get_bit_func_t get_bit, void *user_data)
{
    s->tx.get_aux_bit = get_bit;
    s->tx.get_aux_bit_user_data = user_data;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(logging_state_t *) v34_get_logging_state(v34_state_t *s)
{
    return &s->logging;
}
/*- End of function --------------------------------------------------------*/

void v34_set_working_parameters(v34_parameters_t *s, int baud_rate, int bit_rate, int expanded)
{
    /* This should be one of the normal V.34 modes. Not a control channel mode. */
    s->bit_rate = ((bit_rate >> 1) + 1)*2400 + (bit_rate & 1)*200;

    s->b = baud_rate_parameters[baud_rate].mappings[bit_rate].b;
    /* V.34/9.2 */
    if (s->b <= 12)
    {
        /* There are so few bits per mapping frame, that there are only I bits */
        s->k = 0;
        s->q = 0;
    }
    else
    {
        /* We have some K bits and maybe some Q bits */
        /* The baseline for K is the total bits less the I bits */
        s->k = s->b - 12;
        s->q = 0;
        /* If there are too many k bits, we need to trade some of them for
           uncoded Q bits, until the number of K bits is in range. We add
           Q bits in groups of 8, as the rule is each of the Q bit chunks
           in the 8 2D symbols of a mapping frame is the same size. */
        while (s->k >= 32)
        {
            s->k -= 8;
            s->q++;
        }
        /*endwhile*/
    }
    /*endif*/
    s->q_mask = ((1 << s->q) - 1);

    /* Calculating m, as described in V.34/9.2, doesn't always match the values in
       V.34/Table 10, so we use a table, to ensure an exact match. */
    s->m = baud_rate_parameters[baud_rate].mappings[bit_rate].m[(expanded)  ?  1  :  0];

    /* l is easy to calculate from m. We don't need to get it from a table, as
       shown in V.34/Table 10. */
    s->l = 4*s->m*(1 << s->q);
    s->j = baud_rate_parameters[baud_rate].j;
    s->p = baud_rate_parameters[baud_rate].p;
    /* We don't need to use a table entry for w. It is trivial to calculate it from j */
    s->w = (bit_rate & 1)  ?  (15 - s->j)  :  0;
    /* V.34/8.2 */
    s->r = (s->bit_rate*28)/(s->j*100) - (s->b - 1)*s->p;
    
    s->max_bit_rate_code = baud_rate_parameters[baud_rate].max_bit_rate_code;
    /* The numerator of the number of samples per symbol ratio. */
    s->samples_per_symbol_numerator = baud_rate_parameters[baud_rate].samples_per_symbol_numerator;
    /* The denominator of the number of samples per symbol ratio. */
    s->samples_per_symbol_denominator = baud_rate_parameters[baud_rate].samples_per_symbol_denominator;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v34_get_current_bit_rate(v34_state_t *s)
{
    return s->bit_rate;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v34_half_duplex_change_mode(v34_state_t *s, int mode)
{
    switch (mode)
    {
    case V34_HALF_DUPLEX_SOURCE:
    case V34_HALF_DUPLEX_RECIPIENT:
        s->rx.half_duplex_source =
        s->tx.half_duplex_source =
        s->half_duplex_source = mode;
        break;
    case V34_HALF_DUPLEX_CONTROL_CHANNEL:
        /* The source, sending primary channel data, ends it (V.34/12.5.3.1). The recipient
           goes back to the control channel by itself, when the primary channel signal ends. */
        if (s->tx.duplex)
            return -1;
        /*endif*/
        if (s->tx.half_duplex_source != V34_HALF_DUPLEX_SOURCE
            &&
            s->tx.current_modulator == V34_MODULATION_SILENCE
            &&
            s->rx.current_demodulator == V34_MODULATION_V34)
        {
            /* The recipient needs to talk, while waiting for a primary channel which has not
               come. The only way back is a control channel retrain (V.34/12.8). */
            v34_tx_cc_retrain(s, "the recipient needs the control channel");
            return 0;
        }
        /*endif*/
        if (s->tx.half_duplex_source != V34_HALF_DUPLEX_SOURCE  ||  s->tx.stage != V34_TX_STAGE_DATA)
            return -1;
        /*endif*/
        s->rx.half_duplex_state =
        s->tx.half_duplex_state =
        s->half_duplex_state = mode;
        pri_turn_off_init(s);
        break;
    case V34_HALF_DUPLEX_PRIMARY_CHANNEL:
        /* Either modem, on the control channel, ends it (V.34/12.6.3). The source then
           sends the primary channel, and the recipient receives it. */
        if (s->tx.duplex  ||  s->tx.stage != V34_TX_STAGE_HDX_CC_DATA)
            return -1;
        /*endif*/
        s->rx.half_duplex_state =
        s->tx.half_duplex_state =
        s->half_duplex_state = mode;
        cc_turn_off_init(s);
        if (s->tx.half_duplex_source == V34_HALF_DUPLEX_SOURCE)
            v34_rx_cc_off(&s->rx);
        else
            v34_rx_primary_resync_start(&s->rx);
        /*endif*/
        break;
    case V34_HALF_DUPLEX_SILENCE:
        s->rx.half_duplex_state =
        s->tx.half_duplex_state =
        s->half_duplex_state = mode;
        break;
    }
    /*endswitch*/

    return 0;
}
/*- End of function --------------------------------------------------------*/

static int v34_tx_restart(v34_state_t *s, int baud_rate, int bit_rate, int high_carrier)
{
    s->tx.bit_rate = bit_rate;
    s->tx.baud_rate = baud_rate;
    s->tx.high_carrier = high_carrier;
    s->tx.hold_count = 0;
    s->tx.hdx_restarts = 0;
    s->tx.hdx_info0_repeats = 0;
    s->tx.hdx_infoh_waits = 0;
    s->tx.hdx_p3_retries = 0;
    s->tx.retrains = 0;
    s->tx.ac_periods = 0;
    s->tx.ac_symbols = 0;
    s->tx.cc_watchdog = 0;
    s->tx.cc_data = false;
    s->tx.hdx_resync = false;
    s->tx.silence_next = NULL;

    s->tx.v34_carrier_phase_rate = dds_phase_ratef(carrier_frequency(s->tx.baud_rate, s->tx.high_carrier));
    if (s->calling_party)
    {
        s->tx.cc_carrier_phase_rate = dds_phase_ratef(1200.0f);
        s->tx.guard_phase_rate = 0;
        s->tx.guard_level = 0.0f;
    }
    else
    {
        s->tx.cc_carrier_phase_rate = dds_phase_ratef(2400.0f);
        s->tx.guard_phase_rate = 0; //dds_phase_ratef(1800.0f);
        s->tx.guard_level = 4.0f;
    }
    /*endif*/
    v34_set_working_parameters(&s->tx.parms, s->tx.baud_rate, s->tx.bit_rate, true);

#if defined(SPANDSP_USE_FIXED_POINT)
    vec_zeroi16(s->tx.rrc_filter_re, sizeof(s->tx.rrc_filter_re)/sizeof(s->tx.rrc_filter_re[0]));
    vec_zeroi16(s->tx.rrc_filter_im, sizeof(s->tx.rrc_filter_im)/sizeof(s->tx.rrc_filter_im[0]));
#else
    vec_zerof(s->tx.rrc_filter_re, sizeof(s->tx.rrc_filter_re)/sizeof(s->tx.rrc_filter_re[0]));
    vec_zerof(s->tx.rrc_filter_im, sizeof(s->tx.rrc_filter_im)/sizeof(s->tx.rrc_filter_im[0]));
#endif
    s->tx.lastbit = complex_sig_set(TRAINING_SCALE(0.0f), TRAINING_SCALE(0.0f));
    s->tx.rrc_filter_step = 0;
    s->tx.convolution = 0;
    s->tx.scramble_reg = 0;
    s->tx.carrier_phase = 0;

    s->tx.txbits = 0;
    s->tx.txptr = 0;
    s->tx.diff = 0;

    s->tx.line_probe_step = 0;
    s->tx.line_probe_cycles = 0;
    /* Undo any power reduction a previous INFOh asked for */
    s->tx.gain = s->tx.nominal_gain;
    s->tx.line_probe_scaling = 0.0008f*s->tx.gain;

    s->tx.training_stage = 0x100;
    s->tx.pri_phase = 0;
    tx_silence_init(s, 75);

    s->tx.v0_pattern = 0;
    s->tx.super_frame = 0;
    s->tx.data_frame = 0;
    s->tx.s_bit_cnt = 0;
    s->tx.aux_bit_cnt = 0;

    s->tx.conv_encode_table = v34_conv16_encode_table;

    s->tx.current_get_bit = s->tx.get_bit;
    return 0;
}
/*- End of function --------------------------------------------------------*/

static int bit_rate_to_code(int bit_rate)
{
    int code;
    int rate;

    /* Translate between the bit rate as an integer and an internal code that
       represents the N*2400 bps and the possible extra 200 bps for auxilliary data. */
    if (bit_rate > 36800)
        return -1;
    /*endif*/
    code = bit_rate/2400;
    rate = code*2400;
    code = (code - 1) << 1;
    if (rate == bit_rate)
        return code;
    /*endif*/
    if ((rate + 200) == bit_rate)
        return (code | 1);
    /*endif*/
    return -1;
}
/*- End of function --------------------------------------------------------*/

static int baud_rate_to_code(int baud_rate)
{
    int i;

    /* Translate between the baud rate, as the integer nearest approaximation to the
       actual baud rate, and a 0-5 code used internally */
    for (i = 0;  i < 6;  i++)
    {
        if (baud_rate_parameters[i].baud_rate == baud_rate)
            return i;
        /*endif*/
    }
    /*endfor*/
    return -1;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v34_restart(v34_state_t *s, int baud_rate, int bit_rate, bool duplex)
{
    int bit_rate_code;
    int baud_rate_code;
    int high_carrier;

    span_log(&s->logging, SPAN_LOG_FLOW, "Tx - Restarting V.34, %d baud, %dbps\n", baud_rate, bit_rate);
    high_carrier = true;
    if ((bit_rate_code = bit_rate_to_code(bit_rate)) < 0)
        return -1;
    /*endif*/
    if ((baud_rate_code = baud_rate_to_code(baud_rate)) < 0)
        return -1;
    /*endif*/
    /* Check the bit rate and baud rate combination is valid */
    if (baud_rate_parameters[baud_rate_code].mappings[bit_rate_code].b == 0)
        return -1;
    /*endif*/
    s->duplex =
    s->rx.duplex =
    s->tx.duplex = duplex;

    /* Select the default half-duplex configuration */
    s->rx.half_duplex_source =
    s->tx.half_duplex_source =
    s->half_duplex_source = (s->calling_party)  ?  V34_HALF_DUPLEX_SOURCE  :  V34_HALF_DUPLEX_RECIPIENT;

    v34_tx_restart(s, baud_rate_code, bit_rate_code, high_carrier);
    v34_rx_restart(s, baud_rate_code, bit_rate_code, high_carrier);

    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(v34_state_t *) v34_init(v34_state_t *s,
                                     int baud_rate,
                                     int bit_rate,
                                     bool calling_party,
                                     bool duplex,
                                     span_get_bit_func_t get_bit,
                                     void *get_bit_user_data,
                                     span_put_bit_func_t put_bit,
                                     void *put_bit_user_data)
{
    int bit_rate_code;
    int baud_rate_code;

    if ((baud_rate_code = baud_rate_to_code(baud_rate)) < 0)
        return NULL;
    /*endif*/
    if ((bit_rate_code = bit_rate_to_code(bit_rate)) < 0)
        return NULL;
    /*endif*/
    /* Check the bit rate and baud rate combination is valid */
    if (baud_rate_parameters[baud_rate_code].mappings[bit_rate_code].b == 0)
        return NULL;
    /*endif*/
    if (s == NULL)
    {
        if ((s = (v34_state_t *) span_alloc(sizeof(*s))) == NULL)
            return NULL;
        /*endif*/
    }
    /*endif*/
    memset(s, 0, sizeof(*s));
    span_log_init(&s->logging, SPAN_LOG_NONE, NULL);
    span_log_set_protocol(&s->logging, "V.34");
    s->rx.logging = &s->logging;
    s->tx.logging = &s->logging;
    s->bit_rate = bit_rate;
    s->calling_party =
    s->rx.calling_party =
    s->tx.calling_party = calling_party;

    s->rx.stage = V34_RX_STAGE_INFO0;

    s->tx.get_bit = get_bit;
    s->tx.get_bit_user_data = get_bit_user_data;
    v34_tx_power(s, -14.0f);
    v34_restart(s, baud_rate, bit_rate, duplex);

    s->rx.put_bit = put_bit;
    s->rx.put_bit_user_data = put_bit_user_data;
    v34_rx_set_signal_cutoff(s, -45.5f);
    s->rx.agc_scaling = 0.0017f/V34_RX_PULSESHAPER_GAIN;
    s->rx.agc_scaling_save = 0.0f;
    s->rx.carrier_phase_rate_save = 0;

    if (calling_party)
    {
        s->tx.scrambler_tap = 17;
        s->rx.scrambler_tap = 4;
    }
    else
    {
        s->tx.scrambler_tap = 4;
        s->rx.scrambler_tap = 17;
    }
    /*endif*/
    return s;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v34_release(v34_state_t *s)
{
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v34_free(v34_state_t *s)
{
    span_free(s);
    return 0;
}
/*- End of function --------------------------------------------------------*/
/*- End of file ------------------------------------------------------------*/
