/*
 * SpanDSP - a series of DSP components for telephony
 *
 * v34rx.c - ITU V.34 modem, receive part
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
#include <stddef.h>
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
#include "spandsp/private/modem_echo.h"
#include "spandsp/private/power_meter.h"
#include "spandsp/private/v34.h"

#include "v22bis_rx_1200_rrc.h"
#include "v22bis_rx_2400_rrc.h"

#include "v34_rx_2400_low_carrier_rrc.h"
#include "v34_rx_2400_high_carrier_rrc.h"
#include "v34_rx_2743_low_carrier_rrc.h"
#include "v34_rx_2743_high_carrier_rrc.h"
#include "v34_rx_2800_low_carrier_rrc.h"
#include "v34_rx_2800_high_carrier_rrc.h"
#include "v34_rx_3000_low_carrier_rrc.h"
#include "v34_rx_3000_high_carrier_rrc.h"
#include "v34_rx_3200_low_carrier_rrc.h"
#include "v34_rx_3200_high_carrier_rrc.h"
#include "v34_rx_3429_rrc.h"

#include "v34_local.h"
#include "v34_tables.h"
#include "v34_superconstellation_map.h"
#include "v34_convolutional_coders.h"
#include "v34_shell_map.h"
#include "v34_probe_signals.h"

/* In data mode a short loss of level is ridden through rather than taken as the end of the
   data: carriers that lose a 20ms packet often fill it with silence and keep the RTP
   sequence going, and ending the data there loses the page (seen on PSTN calls).
   The source's real turn-off, which follows its turn-off ones, is still taken at once.
   The same applies in TRN, where a lost packet otherwise drags the rate chosen down to
   9600bps or so (also seen on PSTN calls). */
#define V34_PRI_GAP_HANGOVER            240
/* After a gap, the samples for which equalizer adaptation and the TRN and data measurements
   stay off, while the gap passes through the equalizer */
#define V34_PRI_GAP_GUARD               160
/* After the guard, the symbols over which the data must be back to within 6dB of its level
   before the gap. If it is not, the gap was a slip of the timing (a packet inserted or
   thrown away), which the receiver cannot follow, and the data ends as before. */
#define V34_PRI_GAP_CHECK_SYMBOLS       100

#if !defined(M_PI)
/* C99 systems may not define M_PI */
#define M_PI 3.14159265358979323846264338327
#endif

#if defined(SPANDSP_USE_FIXED_POINT)
#define FP_FACTOR                       4096
#define FP_SHIFT_FACTOR                 12
#endif

#define FP_Q9_7_TO_F(x)                 ((float) x/128.0f)

#define CARRIER_NOMINAL_FREQ            1800.0f
#define EQUALIZER_DELTA                 0.21f
#define EQUALIZER_SLOW_ADAPT_RATIO      0.1f

#define V34_TRAINING_SEG_1              0
#define V34_TRAINING_SEG_4              0
#define V34_TRAINING_END                0
#define V34_TRAINING_SHUTDOWN_END       0

enum
{
    TRAINING_TX_STAGE_NORMAL_OPERATION_V34 = 0,
    TRAINING_TX_STAGE_NORMAL_OPERATION_CC = 1,
    TRAINING_TX_STAGE_PARKED
};

static const v34_rx_shaper_t *v34_rx_shapers_re[6][2] =
{
    {&rx_pulseshaper_2400_low_carrier_re, &rx_pulseshaper_2400_high_carrier_re},
    {&rx_pulseshaper_2743_low_carrier_re, &rx_pulseshaper_2743_high_carrier_re},
    {&rx_pulseshaper_2800_low_carrier_re, &rx_pulseshaper_2800_high_carrier_re},
    {&rx_pulseshaper_3000_low_carrier_re, &rx_pulseshaper_3000_high_carrier_re},
    {&rx_pulseshaper_3200_low_carrier_re, &rx_pulseshaper_3200_high_carrier_re},
    {&rx_pulseshaper_3429_re, &rx_pulseshaper_3429_re}
};

static const v34_rx_shaper_t *v34_rx_shapers_im[6][2] =
{
    {&rx_pulseshaper_2400_low_carrier_im, &rx_pulseshaper_2400_high_carrier_im},
    {&rx_pulseshaper_2743_low_carrier_im, &rx_pulseshaper_2743_high_carrier_im},
    {&rx_pulseshaper_2800_low_carrier_im, &rx_pulseshaper_2800_high_carrier_im},
    {&rx_pulseshaper_3000_low_carrier_im, &rx_pulseshaper_3000_high_carrier_im},
    {&rx_pulseshaper_3200_low_carrier_im, &rx_pulseshaper_3200_high_carrier_im},
    {&rx_pulseshaper_3429_im, &rx_pulseshaper_3429_im}
};

#if defined(SPANDSP_USE_FIXED_POINT)
#define complex_sig_set(re,im) complex_seti16(re,im)
#define complex_sig_t complexi16_t
#else
#define complex_sig_set(re,im) complex_setf(re,im)
#define complex_sig_t complexf_t
#endif

#if defined(SPANDSP_USE_FIXED_POINT)
#define TRAINING_SCALE(x)       ((int16_t) (32767.0f*x + ((x >= 0.0)  ?  0.5  :  -0.5)))
#else
#define TRAINING_SCALE(x)       (x)
#endif

static const complex_sig_t zero = {TRAINING_SCALE(0.0f), TRAINING_SCALE(0.0f)};

static void process_cc_half_baud(v34_rx_state_t *s, const complexf_t *sample);
static int cc_sh_search(v34_rx_state_t *s, int half, int change);
static bool cc_pph_match(const uint8_t hist[16]);
static void cc_pph_found(v34_rx_state_t *s);

/* V.34/12.8.2: AC for more than 100ms, which is 60 symbols at 600 baud */
#define V34_CC_AC_SYMBOLS       64
static complexf_t cc_eq_output(v34_rx_state_t *s);
static void pri_restart_s_search(v34_rx_state_t *s);
static void pri_eq_reset(v34_rx_state_t *s);
static void process_primary_half_baud(v34_rx_state_t *s, const complexf_t *sample);
static void l1_l2_analysis_init(v34_rx_state_t *s);

static int descramble(v34_rx_state_t *s, int in_bit)
{
    int out_bit;

    /* One of the scrambler taps is a variable, so it can be adjusted for caller or answerer operation. */
    out_bit = (in_bit ^ (s->scramble_reg >> s->scrambler_tap) ^ (s->scramble_reg >> (23 - 1))) & 1;
    s->scramble_reg = (s->scramble_reg << 1) | in_bit;
    return out_bit;
}
/*- End of function --------------------------------------------------------*/

static void data_put_bit(v34_rx_state_t *s, int bit)
{
    if (s->b1_active)
    {
        /* B1 is scrambled ones, and is not passed on */
        s->b1_bits++;
        if (bit != 1)
            s->b1_errors++;
        /*endif*/
        return;
    }
    /*endif*/
    if (!s->duplex)
    {
        /* V.34/12.5.3.1: the half-duplex source ends with 35ms of scrambled ones. T.30
           Annex F data is HDLC, which never has more than 6 ones in a row in a frame, so
           once a long run of ones arrives nothing more can follow. Pass nothing on from
           then until the signal ends, so the decay of the signal is not decoded as data. */
        if (s->pri_ones_squelch)
            return;
        /*endif*/
        /* Not counted in a gap, where the decoded zeros could look like the turn-off ones */
        s->pri_ones_count = (bit  &&  s->carrier_drop_pending <= 0)  ?  s->pri_ones_count + 1  :  0;
        if (s->pri_ones_count >= 64)
        {
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - turn-off ones, data passed on stops\n");
            s->pri_ones_squelch = true;
        }
        /*endif*/
    }
    /*endif*/
    s->data_bits++;
    s->put_bit(s->put_bit_user_data, bit);
}
/*- End of function --------------------------------------------------------*/

static void pack_output_bitstream(v34_rx_state_t *s)
{
    uint8_t *t;
    const uint8_t *u;
    int i;
    int n;
    int bit;
    int bb;
    int kk;

    span_log(s->logging,
             SPAN_LOG_DEBUG_3,
             "Rx - Packed %p %8X - %X %X %X %X - %2X %2X %2X %2X %2X %2X %2X %2X\n",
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
    bitstream_init(&s->bs, true);
    t = s->rxbuf;
    bb = s->parms.b;
    kk = s->parms.k;
    /* If there are S bits, we switch between high mapping frames and low mapping frames based
       on the SWP pattern. We derive SWP algorithmically. Note that high/low mapping is only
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
    if (s->parms.k)
    {
        /* k is always < 32, so we always put the entire k bits into a single word */
        bitstream_put(&s->bs, &t, s->r0, kk);
        /* We can rely on this calculation always producing a value for chunk with no
           fractional part? */
        for (i = 0;  i < 4;  i++)
        {
            /* Some I bits */
            bitstream_put(&s->bs, &t, s->ibits[i], 3);
            if (s->parms.q)
            {
                /* Some Q bits */
                bitstream_put(&s->bs, &t, s->qbits[2*i], s->parms.q);
                bitstream_put(&s->bs, &t, s->qbits[2*i + 1], s->parms.q);
            }
            /*endif*/
        }
        /*endfor*/
    }
    else
    {
        /* If K is zero (i.e. b = 8, 9, 11, or 12), things need slightly special treatment */
        /* Pack 4 'i' fields */
        /* Need to treat 8, 9, 11, and 12 individually */
        n = bb - 8;
        for (i = 0;  i < n;  i++)
            bitstream_put(&s->bs, &t, s->ibits[i], 3);
        /*endfor*/
        for (  ;  i < 4;  i++)
            bitstream_put(&s->bs, &t, s->ibits[i], 2);
        /*endfor*/
    }
    /*endif*/
    bitstream_flush(&s->bs, &t);
#if 0
    V34_DEBUG_PRINTF("Block ");
    for (i = 0;  i < (s->b + 7)/8;  i++)
        V34_DEBUG_PRINTF("%02X ", s->rxbuf[i]);
    /*endfor*/
    V34_DEBUG_PRINTF("\n");
#endif

    bitstream_init(&s->bs, true);
    u = s->rxbuf;
    /* The first of the I bits might be auxiliary data */
    i = 0;
    s->aux_bit_cnt += s->parms.w;
    if (s->aux_bit_cnt >= s->parms.p)
    {
        s->aux_bit_cnt -= s->parms.p;
        for (  ;  i < kk;  i++)
        {
            bit = bitstream_get(&s->bs, &u, 1);
            data_put_bit(s, descramble(s, bit));
        }
        /*endfor*/
        /* Auxiliary data bits are not scrambled (V.34/7) */
        bit = bitstream_get(&s->bs, &u, 1);
        if (s->put_aux_bit)
            s->put_aux_bit(s->put_bit_user_data, bit);
        /*endif*/
        i++;
    }
    for (  ;  i < bb;  i++)
    {
        bit = bitstream_get(&s->bs, &u, 1);
        data_put_bit(s, descramble(s, bit));
    }
    /*endfor*/
}
/*- End of function --------------------------------------------------------*/

static void shell_unmap(v34_rx_state_t *s)
{
    int n21;
    int n22;
    int n23;
    int n24;
    int n41;
    int n42;
    int32_t n8;
    int k;
    int w41;
    int w42;
    int w2;
    int w8;
    const uint32_t *g2;
    const uint32_t *g4;
    const uint32_t *z8;

    int limit;
    int i;

    if (s->parms.k == 0  ||  s->parms.m <= 0)
    {
        s->r0 = 0;
        return;
    }
    /*endif*/
    g2 = g2s[s->parms.m];
    g4 = g4s[s->parms.m];
    z8 = z8s[s->parms.m];

    /* Line errors can give ring numbers which no valid frame has. The g4 and z8 tables
       only reach as far as the valid frames need, so check before using them. A valid
       frame has a total ring number w8 with z8[w8] < 2^K. */
    for (i = 0;  i < 8;  i++)
    {
        if (s->mjk[i] < 0  ||  s->mjk[i] >= s->parms.m)
        {
            s->r0 = 0;
            return;
        }
        /*endif*/
    }
    /*endfor*/
    for (limit = 0;  limit < 8*(s->parms.m - 1)  &&  z8[limit] < (1U << s->parms.k);  limit++)
        /*loop*/;
    /*endfor*/
    if (s->mjk[0] + s->mjk[1] + s->mjk[2] + s->mjk[3] + s->mjk[4] + s->mjk[5] + s->mjk[6] + s->mjk[7] > limit)
    {
        s->r0 = 0;
        return;
    }
    /*endif*/

    /* TODO: This code comes directly from the equations in V.34. Can it be improved? */
    n21 = (s->mjk[6] < s->parms.m - s->mjk[7])  ?  s->mjk[6]  :  (s->parms.m - 1 - s->mjk[7]);
    n22 = (s->mjk[4] < s->parms.m - s->mjk[5])  ?  s->mjk[4]  :  (s->parms.m - 1 - s->mjk[5]);
    n23 = (s->mjk[2] < s->parms.m - s->mjk[3])  ?  s->mjk[2]  :  (s->parms.m - 1 - s->mjk[3]);
    n24 = (s->mjk[0] < s->parms.m - s->mjk[1])  ?  s->mjk[0]  :  (s->parms.m - 1 - s->mjk[1]);

    w2 = s->mjk[4] + s->mjk[5];
    w41 = w2 + s->mjk[6] + s->mjk[7];
    n41 = 0;
    for (k = 0;  k < w2;  k++)
        n41 += g2[k]*g2[w41 - k];
    /*endfor*/
    n41 += n21*g2[w2];
    n41 += n22;

    w2 = s->mjk[0] + s->mjk[1];
    w42 = w2 + s->mjk[2] + s->mjk[3];
    n42 = 0;
    for (k = 0;  k < w2;  k++)
        n42 += g2[k]*g2[w42 - k];
    /*endfor*/
    n42 += n23*g2[w2];
    n42 += n24;

    w8 = w41 + w42;
    n8 = 0;
    for (k = 0;  k < w42;  k++)
        n8 += g4[k]*g4[w8 - k];
    /*endfor*/
    n8 += n41*g4[w42];
    n8 += n42;

    s->r0 = z8[w8] + n8;
    /* A total ring number of exactly the limit can still give an r0 which is too big */
    if (s->r0 >= (1U << s->parms.k))
        s->r0 = 0;
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static int get_inverse_constellation_point(complexi16_t *point)
{
    int x;
    int y;

    x = point->re + 1;
    x = (x + 43)/4;
    if (x < 0)
        x = 0;
    else if (x > 22)
        x = 22;
    /*endif*/
    y = point->im + 1;
    y = (y + 43)/4;
    if (y < 0)
        y = 0;
    else if (y > 22)
        y = 22;
    /*endif*/
    return v34_inverse_superconstellation[y][x];
}
/*- End of function --------------------------------------------------------*/

static complexi16_t rotate90_counterclockwise(complexi16_t *x, int quads)
{
    complexi16_t y;

    /* Rotate a point counter-clockwise by quads 90 degree steps */
    switch (quads & 3)
    {
    case 0:
        y.re = x->re;
        y.im = x->im;
        break;
    case 1:
        y.re = -x->im;
        y.im = x->re;
        break;
    case 2:
        y.re = -x->re;
        y.im = -x->im;
        break;
    case 3:
        y.re = x->im;
        y.im = -x->re;
        break;
    }
    /*endswitch*/
    return y;
}
/*- End of function --------------------------------------------------------*/

/* Determine the 3 bits subset label for a particular constellation point */
static int16_t get_binary_subset_label(complexi16_t *pos)
{
    int x;
    int xored;
    int16_t subset;

    /* See V.34/9.6.3.1 */
    xored = pos->re ^ pos->im;
    x = xored & 2;
    subset = ((xored & 4) ^ (x << 1)) | (pos->re & 2) | (x >> 1);
    //printf("XXX Pre subset %d,%d => %d\n", pos->re, pos->im, subset);
    return subset;
}
/*- End of function --------------------------------------------------------*/

/* The subset label of a point on the odd grid that is held in Q9.7 */
static int v34_point_label(const complexi16_t *pos)
{
    complexi16_t p;

    p.re = pos->re >> 7;
    p.im = pos->im >> 7;
    return get_binary_subset_label(&p);
}
/*- End of function --------------------------------------------------------*/

static complexi16_t quantize_rx(v34_rx_state_t *s, complexi16_t *x)
{
    complexi16_t y;

    /* Value is stored in Q9.7 format. */
    /* Output integer values. i.e. Q16.0 */
    y.re = abs(x->re);
    y.im = abs(x->im);
    if (s->parms.b >= 56)
    {
        /* 2w is 4 */
        /* We must mask out the 1st and 2nd bits, because we are rounding to the 3rd bit.
           All numbers coming out of this routine should be a multiple of 4. */
        y.re = (y.re + 0x0FF) >> 7;
        y.re &= ~0x03;
        y.im = (y.im + 0x0FF) >> 7;
        y.im &= ~0x03;
    }
    else
    {
        /* 2w is 2 */
        /* We must mask out the 1st bit, because we are rounding to the 2nd bit.
           All numbers coming out of this routine should be even. */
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

static complexi16_t precoder_rx_filter(v34_rx_state_t *s)
{
    /* h's are stored in Q2.14
       x's are stored in Q9.7
       not sure about x's
       so product is stored in Q11.21 */
    int i;
    complexi32_t sum;
    complexi16_t p;

    sum.re = 0;
    sum.im = 0;
    for (i = 0;  i < 3;  i++)
    {
        sum.re += ((int32_t) s->x[i].re*s->h[i].re - (int32_t) s->x[i].im*s->h[i].im);
        sum.im += ((int32_t) s->x[i].re*s->h[i].im + (int32_t) s->x[i].im*s->h[i].re);
    }
    /*endfor*/
    /* Round Q11.21 number format to Q9.7 */
    p.re = (abs(sum.re) + 0x01FFFL) >> 14;
    if (sum.re < 0)
        p.re = -p.re;
    /*endif*/
    p.im = (abs(sum.im) + 0x01FFFL) >> 14;
    if (sum.im < 0)
        p.im = -p.im;
    /*endif*/
    for (i = 2;  i > 0;  i--)
        s->x[i] = s->x[i - 1];
    /*endfor*/
    return p;
}
/*- End of function --------------------------------------------------------*/

static complexi16_t prediction_error_filter(v34_rx_state_t *s)
{
    int i;
    complexi32_t sum;
    complexi16_t yt;

    sum.re = (int32_t) s->xt[0].re*16384;
    sum.im = (int32_t) s->xt[0].im*16384;
    for (i = 0;  i < 3;  i++)
    {
        sum.re += ((int32_t) s->xt[i + 1].re*s->h[i].re - (int32_t) s->xt[i + 1].im*s->h[i].im);
        sum.im += ((int32_t) s->xt[i + 1].im*s->h[i].re + (int32_t) s->xt[i + 1].re*s->h[i].im);
    }
    /*endfor*/
    for (i = 3;  i > 0;  i--)
        s->xt[i] = s->xt[i - 1];
    /*endfor*/
    /* Round Q11.21 number format to Q9.7 */
    yt.re = (abs(sum.re) + 0x01FFFL) >> 14;
    if (sum.re < 0)
        yt.re = -yt.re;
    /*endif*/
    yt.im = (abs(sum.im) + 0x01FFFL) >> 14;
    if (sum.im < 0)
        yt.im = -yt.im;
    /*endif*/
    return yt;
}
/*- End of function --------------------------------------------------------*/

static void quantize_n_ways(complexi16_t xy[], complexi16_t *yt)
{
    int16_t q;

    /* Quantize the current x,y point to points in the 4 2D subsets */
    /* TODO: This suits the 16 way convolutional code. The 32 and 64 way codes need 8 way quantization here */

    /* We want to quantize to a -7, -3, 1, 5, 9 grid, but -8, -4, 0, 4, 8 is easier to deal with.
       We subtract 1, quantize to the nearest multiple of 4, and add the 1 back. */
    /* Note that this works in Q9.7 format. */

    /* Offset by one */
    xy[0].re = yt->re - FP_Q9_7(1);
    xy[0].im = yt->im - FP_Q9_7(1);
    /* Round to the nearest multiple of 4 towards zero */
    q = xy[0].re;
    xy[0].re = (abs(xy[0].re) + FP_Q9_7(2)) & ~(FP_Q9_7(4) - 1);
    if (q < 0)
        xy[0].re = -xy[0].re;
    /*endif*/
    q = xy[0].im;
    xy[0].im = (abs(xy[0].im) + FP_Q9_7(2)) & ~(FP_Q9_7(4) - 1);
    if (q < 0)
        xy[0].im = -xy[0].im;
    /*endif*/
    /* Restore the offset of one */
    xy[0].re += FP_Q9_7(1);
    xy[0].im += FP_Q9_7(1);

    /* Subset 0 done. Figure out the rest as offsets from subset 0 */
    xy[1].re = xy[0].re;
    if (yt->re < xy[0].re)
    {
        xy[2].re = xy[0].re - FP_Q9_7(2);
        xy[3].re = xy[0].re - FP_Q9_7(2);
    }
    else
    {
        xy[2].re = xy[0].re + FP_Q9_7(2);
        xy[3].re = xy[0].re + FP_Q9_7(2);
    }
    /*endif*/
    if (yt->im < xy[0].im)
    {
        xy[1].im = xy[0].im - FP_Q9_7(2);
        xy[2].im = xy[0].im - FP_Q9_7(2);
    }
    else
    {
        xy[1].im = xy[0].im + FP_Q9_7(2);
        xy[2].im = xy[0].im + FP_Q9_7(2);
    }
    /*endif*/
    xy[3].im = xy[0].im;
}
/*- End of function --------------------------------------------------------*/

static void viterbi_calculate_candidate_errors(viterbi_t *s, int which, complexi16_t xy[4], complexi16_t *yt)
{
    int i;
    int label;
    complexi16_t pt;
    complexi16_t alt;
    complexi32_t diff;

    /* xy[] holds the nearest point in each of the 4 cosets of 4Z^2 on the odd grid. Each of
       those splits into two of the 8 subsets of Figure 9/V.34, as a checkerboard. The nearest
       point of the other half is one of the 4 neighbours, at a distance of 4. Errors are
       stored as 6:10 */
    for (i = 0;  i < 4;  i++)
    {
        pt = xy[i];
        diff.re = (int32_t) yt->re - pt.re;
        diff.im = (int32_t) yt->im - pt.im;
        alt = pt;
        if (abs(diff.re) >= abs(diff.im))
            alt.re += (diff.re >= 0)  ?  FP_Q9_7(4)  :  -FP_Q9_7(4);
        else
            alt.im += (diff.im >= 0)  ?  FP_Q9_7(4)  :  -FP_Q9_7(4);
        /*endif*/
        label = v34_point_label(&pt);
        s->xy8[which][label] = pt;
        s->error[which][label] = (diff.re*diff.re + diff.im*diff.im) >> 4;
        diff.re = (int32_t) yt->re - alt.re;
        diff.im = (int32_t) yt->im - alt.im;
        label = v34_point_label(&alt);
        s->xy8[which][label] = alt;
        s->error[which][label] = (diff.re*diff.re + diff.im*diff.im) >> 4;
    }
    /*endfor*/
}
/*- End of function --------------------------------------------------------*/

static void viterbi_calculate_branch_errors(viterbi_t *s, int invert)
{
    int s0;
    int s1;
    int br;
    int32_t err;

    /* Each pair of 2D subset labels gives [Y4, Y3, Y2, Y1] by Table 13/V.34. The bit that
       carries Y0 is bit 0 of the two labels exclusive-ored, and a superframe inversion (V0)
       flips it (V.34/9.6.3). */
    for (br = 0;  br < 32;  br++)
        s->branch_error[br] = UINT32_MAX;
    /*endfor*/
    for (s0 = 0;  s0 < 8;  s0++)
    {
        for (s1 = 0;  s1 < 8;  s1++)
        {
            br = ((conv_encode_input[s0][s1] & s->y_mask) << 1) | (((s0 ^ s1) & 1) ^ (invert & 1));
            err = s->error[0][s0] + s->error[1][s1];
            if ((uint32_t) err < s->branch_error[br])
            {
                s->branch_error[br] = err;
                s->vit[s->ptr].bb[0][br] = s->xy8[0][s0];
                s->vit[s->ptr].bb[1][br] = s->xy8[1][s1];
            }
            /*endif*/
        }
        /*endfor*/
    }
    /*endfor*/
}
/*- End of function --------------------------------------------------------*/

static void viterbi_update_path_metrics(viterbi_t *s)
{
    int i;
    int j;
    int prev_state;
    int branch;
    uint32_t curr_min_metric;
    uint32_t min_metric;
    uint32_t metric;
    int min_state;
    int min_branch;
    int prev_ptr;

    curr_min_metric = UINT32_MAX;
    prev_ptr = (s->ptr - 1) & 0xF;
    /* Loop through each state */
    for (i = 0;  i < s->states;  i++)
    {
        min_metric = UINT32_MAX;
        min_state = 0;
        min_branch = 0;
        /* Loop through each possible branch from the previous state */
        for (j = 0;  j < s->inputs;  j++)
        {
            prev_state = s->pred_state[i][j];
            branch = s->pred_branch[i][j];
            metric = s->vit[prev_ptr].cumulative_path_metric[prev_state] + s->branch_error[branch];
            if (metric < min_metric)
            {
                min_metric = metric;
                min_state = prev_state;
                min_branch = branch;
            }
            /*endif*/
        }
        /*endfor*/
        s->vit[s->ptr].cumulative_path_metric[i] = min_metric;
        s->vit[s->ptr].previous_path_ptr[i] = min_state;
        s->vit[s->ptr].pts[i] = min_branch;
        if (min_metric < curr_min_metric)
        {
            curr_min_metric = min_metric;
            s->curr_min_state = i;
        }
        /*endif*/
    }
    /*endfor*/
    for (i = 0;  i < s->states;  i++)
        s->vit[s->ptr].cumulative_path_metric[i] -= curr_min_metric;
    /*endfor*/
}
/*- End of function --------------------------------------------------------*/

static void viterbi_init(viterbi_t *s, int trellis_size)
{
    const uint8_t (*enc)[16];
    int states;
    int mask;
    int st;
    int y;
    int next;
    int n[64];

    /* Build the trellis from the encoder table of Figure 10, 11 or 12/V.34. A branch from
       a state carries the input Y4321 and the Y0 that state gives (bit 0 of the state). */
    switch (trellis_size)
    {
    case V34_TRELLIS_32:
        enc = v34_conv32_encode_table;
        states = 32;
        /* Y3 is not used */
        mask = 0xB;
        break;
    case V34_TRELLIS_64:
        enc = v34_conv64_encode_table;
        states = 64;
        mask = 0xF;
        break;
    default:
        enc = v34_conv16_encode_table;
        states = 16;
        mask = 0x3;
        break;
    }
    /*endswitch*/
    s->states = states;
    s->y_mask = mask;
    memset(n, 0, sizeof(n));
    for (st = 0;  st < states;  st++)
    {
        for (y = 0;  y < 16;  y++)
        {
            if ((y & mask) != y)
                continue;
            /*endif*/
            next = enc[st][y];
            s->pred_state[next][n[next]] = st;
            s->pred_branch[next][n[next]] = (y << 1) | (st & 1);
            n[next]++;
        }
        /*endfor*/
    }
    /*endfor*/
    s->inputs = n[0];
    memset(s->vit, 0, sizeof(s->vit));
    s->ptr = 0;
    s->windup = 15;
}
/*- End of function --------------------------------------------------------*/

static void viterbi_trace_back(viterbi_t *s, complexi16_t y[2])
{
    int branch;
    int next_state;
    int last_baud;
    int i;

    next_state = s->curr_min_state;
    last_baud = (s->ptr - 15) & 0xF;
//printf("FFF %p %2d", s, next_state);
    for (i = s->ptr;  i != last_baud;  i = (i - 1) & 0xF)
    {
        next_state = s->vit[i].previous_path_ptr[next_state];
//printf(" %2d", next_state);
    }
    /*endfor*/
    branch = s->vit[last_baud].pts[next_state];
//printf(" (%d)\n", branch);

    y[0] = s->vit[last_baud].bb[0][branch];
    y[1] = s->vit[last_baud].bb[1][branch];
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

static int process_rx_info0(v34_rx_state_t *s, uint8_t buf[])
{
    bitstream_state_t bs;
    const uint8_t *t;

    memset(&s->far_capabilities, 0, sizeof(s->far_capabilities));
    bitstream_init(&bs, true);
    t = buf;
    s->far_capabilities.support_baud_rate_low_carrier[V34_BAUD_RATE_2400] =
    s->far_capabilities.support_baud_rate_high_carrier[V34_BAUD_RATE_2400] = true;
    s->far_capabilities.support_baud_rate_low_carrier[V34_BAUD_RATE_2743] =
    s->far_capabilities.support_baud_rate_high_carrier[V34_BAUD_RATE_2743] = bitstream_get(&bs, &t, 1);
    s->far_capabilities.support_baud_rate_low_carrier[V34_BAUD_RATE_2800] =
    s->far_capabilities.support_baud_rate_high_carrier[V34_BAUD_RATE_2800] = bitstream_get(&bs, &t, 1);
    s->far_capabilities.support_baud_rate_low_carrier[V34_BAUD_RATE_3429] =
    s->far_capabilities.support_baud_rate_high_carrier[V34_BAUD_RATE_3429] = bitstream_get(&bs, &t, 1);
    s->far_capabilities.support_baud_rate_low_carrier[V34_BAUD_RATE_3000] = bitstream_get(&bs, &t, 1);
    s->far_capabilities.support_baud_rate_high_carrier[V34_BAUD_RATE_3000] = bitstream_get(&bs, &t, 1);
    s->far_capabilities.support_baud_rate_low_carrier[V34_BAUD_RATE_3200] = bitstream_get(&bs, &t, 1);
    s->far_capabilities.support_baud_rate_high_carrier[V34_BAUD_RATE_3200] = bitstream_get(&bs, &t, 1);
    s->far_capabilities.rate_3429_allowed = bitstream_get(&bs, &t, 1);
    s->far_capabilities.support_power_reduction = bitstream_get(&bs, &t, 1);
    s->far_capabilities.max_baud_rate_difference = bitstream_get(&bs, &t, 3);
    s->far_capabilities.from_cme_modem = bitstream_get(&bs, &t, 1);
    s->far_capabilities.support_1664_point_constellation = bitstream_get(&bs, &t, 1);
    s->far_capabilities.tx_clock_source = bitstream_get(&bs, &t, 2);
    s->info0_acknowledgement = bitstream_get(&bs, &t, 1);

    log_info0(s->logging, false, &s->far_capabilities, s->info0_acknowledgement);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static int process_rx_info1c(v34_rx_state_t *s, info1c_t *info1c, uint8_t buf[])
{
    bitstream_state_t bs;
    const uint8_t *t;
    int i;

    bitstream_init(&bs, true);
    t = buf;
    /* 12:14    Minimum power reduction to be implemented by the answer modem transmitter. An integer between 0 and 7
                gives the recommended power reduction in dB. These bits shall indicate 0 if INFO0a indicated that the answer
                modem transmitter cannot reduce its power. */
    info1c->power_reduction = bitstream_get(&bs, &t, 3);
    /* 15:17    Additional power reduction, below that indicated by bits 12-14, which can be tolerated by the call modem
                receiver. An integer between 0 and 7 gives the additional power reduction in dB. These bits shall indicate 0 if
                INFO0a indicated that the answer modem transmitter cannot reduce its power. */
    info1c->additional_power_reduction = bitstream_get(&bs, &t, 3);
    /* 18:24    Length of MD to be transmitted by the call modem during Phase 3. An integer between 0 and 127 gives the
                length of this sequence in 35 ms increments. */
    info1c->md = bitstream_get(&bs, &t, 7);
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
        info1c->rate_data[i].use_high_carrier = bitstream_get(&bs, &t, 1);
        info1c->rate_data[i].pre_emphasis = bitstream_get(&bs, &t, 4);
        info1c->rate_data[i].max_bit_rate = bitstream_get(&bs, &t, 4);
    }
    /*endfor*/
    /* 79:88    Frequency offset of the probing tones as measured by the call modem receiver. The frequency offset number
                shall be the difference between the nominal 1050 Hz line probing signal tone received and the 1050 Hz tone
                transmitted, f(received) and f(transmitted). A two's complement signed integer between -511 and 511 gives the
                measured offset in 0.02 Hz increments. Bit 88 is the sign bit of this integer. The frequency offset measurement
                shall be accurate to 0.25 Hz. Under conditions where this accuracy cannot be achieved, the integer shall be set
                to -512 indicating that this field is to be ignored. */
    info1c->freq_offset = bitstream_get(&bs, &t, 10);
    if ((info1c->freq_offset & 0x200))
        info1c->freq_offset = -(info1c->freq_offset ^ 0x3FF) - 1;
    /*endif*/

    log_info1c(s->logging, false, info1c);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static int process_rx_info1a(v34_rx_state_t *s, info1a_t *info1a, uint8_t buf[])
{
    bitstream_state_t bs;
    const uint8_t *t;

    bitstream_init(&bs, true);
    t = buf;
    /* 12:14    Minimum power reduction to be implemented by the call modem transmitter. An integer between 0 and 7 gives
                the recommended power reduction in dB. These bits shall indicate 0 if INFO0c indicated that the call modem
                transmitter cannot reduce its power. */
    info1a->power_reduction = bitstream_get(&bs, &t, 3);
    /* 15:17    Additional power reduction, below that indicated by bits 12:14, which can be tolerated by the answer modem
                receiver. An integer between 0 and 7 gives the additional power reduction in dB. These bits shall indicate 0 if
                INFO0c indicated that the call modem transmitter cannot reduce its power. */
    info1a->additional_power_reduction = bitstream_get(&bs, &t, 3);
    /* 18:24    Length of MD to be transmitted by the answer modem during Phase 3. An integer between 0 and 127 gives the
                length of this sequence in 35 ms increments. */
    info1a->md = bitstream_get(&bs, &t, 7);
    /* 25       Set to 1 indicates that the high carrier frequency is to be used in transmitting from the call modem to the answer
                modem. This shall be consistent with the capabilities of the call modem indicated in INFO0c. */
    info1a->use_high_carrier = bitstream_get(&bs, &t, 1);
    /* 26:29    Pre-emphasis filter to be used in transmitting from the call modem to the answer modem. These bits form an
                integer between 0 and 10 which represents the pre-emphasis filter index (see Tables 3 and 4). */
    info1a->preemphasis_filter = bitstream_get(&bs, &t, 4);
    /* 30:33    Projected maximum data rate for the selected symbol rate from the call modem to the answer modem. These bits
                form an integer between 0 and 14 which gives the projected data rate as a multiple of 2400 bits/s. */
    info1a->max_data_rate = bitstream_get(&bs, &t, 4);
    /* 34:36    Symbol rate to be used in transmitting from the answer modem to the call modem. An integer between 0 and 5
                gives the symbol rate, where 0 represents 2400 and a 5 represents 3429. The symbol rate selected shall be
                consistent with information in INFO1c and consistent with the symbol rate asymmetry allowed as indicated in
                INFO0a and INFO0c. The carrier frequency and pre-emphasis filter to be used are those already indicated for
                this symbol rate in info1c. */
    info1a->baud_rate_a_to_c = bitstream_get(&bs, &t, 3);
    /* 37:39    Symbol rate to be used in transmitting from the call modem to the answer modem. An integer between 0 and 5
                gives the symbol rate, where 0 represents 2400 and a 5 represents 3429. The symbol rate selected shall be
                consistent with the capabilities indicated in INFO0a and consistent with the symbol rate asymmetry allowed as
                indicated in INFO0a and INFO0c. */
    info1a->baud_rate_c_to_a = bitstream_get(&bs, &t, 3);
    /* 40:49    Frequency offset of the probing tones as measured by the answer modem receiver. The frequency offset number
                shall be the difference between the nominal 1050 Hz line probing signal tone received and the 1050 Hz tone
                transmitted, f(received) and f(transmitted). A two's complement signed integer between -511 and 511 gives the
                measured offset in 0.02 Hz increments. Bit 49 is the sign bit of this integer. The frequency offset measurement
                shall be accurate to 0.25 Hz. Under conditions where this accuracy cannot be achieved, the integer shall be set
                to -512 indicating that this field is to be ignored. */
    info1a->freq_offset = bitstream_get(&bs, &t, 10);
    if ((info1a->freq_offset & 0x200))
        info1a->freq_offset = -(info1a->freq_offset ^ 0x3FF) - 1;
    /*endif*/
    log_info1a(s->logging, false, info1a);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static int process_rx_infoh(v34_rx_state_t *s, infoh_t *infoh, uint8_t buf[])
{
    bitstream_state_t bs;
    const uint8_t *t;

    memset(infoh, 0, sizeof(*infoh));
    bitstream_init(&bs, true);
    t = buf;
    /* 12:14    Power reduction requested by the recipient modem receiver. An integer between 0 and 7
                gives the requested power reduction in dB. These bits shall indicate 0 if the source
                modem's INFO0 indicated that the source modem transmitter cannot reduce its power. */
    infoh->power_reduction = bitstream_get(&bs, &t, 3);
    /* 15:21    Length of TRN to be transmitted by the source modem during Phase 3. An integer between
                0 and 127 gives the length of this sequence in 35 ms increments. */
    infoh->length_of_trn = bitstream_get(&bs, &t, 7);
    /* 22       Set to 1 indicates the high carrier frequency is to be used in data mode transmission. This
                must be consistent with the capabilities indicated in the source modem's INFO0. */
    infoh->use_high_carrier = bitstream_get(&bs, &t, 1);
    /* 23:26    Pre-emphasis filter to be used in transmitting from the source modem to the recipient modem.
                These bits form an integer between 0 and 10 which represents the pre-emphasis filter index
                (see Tables 3 and 4). */
    infoh->preemphasis_filter = bitstream_get(&bs, &t, 4);
    /* 27:29    Symbol rate to be used for data transmission. An integer between 0 and 5 gives the symbol rate, where 0
                represents 2400 and a 5 represents 3429. */
    infoh->baud_rate = bitstream_get(&bs, &t, 3);
    /* 30       Set to 1 indicates TRN uses a 16-point constellation, 0 indicates TRN uses a 4-point constellation. */
    infoh->trn16 = bitstream_get(&bs, &t, 1);

    log_infoh(s->logging, false, infoh);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static int process_rx_mp(v34_rx_state_t *s, mp_t *mp, uint8_t buf[])
{
    int i;
    const uint8_t *t;
    bitstream_state_t bs;

    bitstream_init(&bs, true);
    t = buf;
    /* 18       Type */
    mp->type = bitstream_get(&bs, &t, 1);
    /* 19       Reserved by the ITU */
    bitstream_get(&bs, &t, 1);
    /* 20:23    Maximum call modem to answer modem data signalling rate: Data rate = N * 2400
                where N is a four-bit integer between 1 and 14. */
    mp->bit_rate_c_to_a = bitstream_get(&bs, &t, 4);
    /* 24:27    Maximum answer modem to call modem data signalling rate: Data rate = N * 2400
                where N is a four-bit integer between 1 and 14. */
    mp->bit_rate_a_to_c = bitstream_get(&bs, &t, 4);
    /* 28       Auxiliary channel select bit. Set to 1 if modem is capable of supporting and
                enables auxiliary channel. Auxiliary channel is used only if both modems set
                this bit to 1. */
    mp->aux_channel_supported = bitstream_get(&bs, &t, 1);
    /* 29:30    Trellis encoder select bits:
                0 = 16 state; 1 = 32 state; 2 = 64 state; 3 = Reserved for ITU-T.
                Receiver requires remote-end transmitter to use selected trellis encoder. */
    mp->trellis_size = bitstream_get(&bs, &t, 2);
    /* 31       Non-linear encoder parameter select bit for the remote-end transmitter.
                0: Q = 0, 1: Q = 0.3125. */
    mp->use_non_linear_encoder = bitstream_get(&bs, &t, 1);
    /* 32       Constellation shaping select bit for the remote-end transmitter. 0: minimum,
                1: expanded (see Table 10). */
    mp->expanded_shaping = bitstream_get(&bs, &t, 1);
    /* 33       Acknowledge bit. 0 = modem has not received MP from far end. 1 = received MP from far end. */
    mp->mp_acknowledged = bitstream_get(&bs, &t, 1);
    /* 34       Start bit: 0. */
    bitstream_get(&bs, &t, 1);
    /* 35:49    Data signalling rate capability mask.
                Bit 35:2400; bit 36:4800; bit 37:7200;...; bit 46:28800; bit 47:31200; bit 48:33600;
                bit 49: Reserved for ITU-T. (This bit is set to 0 by the transmitting modem and is not
                interpreted by the receiving modem.) Bits set to 1 indicate data signalling rates supported
                and enabled in both transmitter and receiver of modem. */
    mp->signalling_rate_mask = bitstream_get(&bs, &t, 15);
    /* 50       Asymmetric data signalling rate enable. 1 indicates a modem capable of
                asymmetric data signalling rates. */
    mp->asymmetric_rates_allowed = bitstream_get(&bs, &t, 1);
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
            bitstream_get(&bs, &t, 1);
            mp->precoder_coeffs[i].re = bitstream_get(&bs, &t, 16);
            bitstream_get(&bs, &t, 1);
            mp->precoder_coeffs[i].im = bitstream_get(&bs, &t, 16);
        }
        /*endfor*/
    }
    else
    {
        /* The following are not included in an MP0 message */
        for (i = 0;  i < 3;  i++)
        {
            mp->precoder_coeffs[i].re = 0;
            mp->precoder_coeffs[i].im = 0;
        }
        /*endfor*/
    }
    /*endif*/
    /* We can ignore the remaining bits. They are not used. */

    log_mp(s->logging, false, mp);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static int process_rx_mph(v34_rx_state_t *s, mph_t *mph, uint8_t buf[])
{
    int i;
    const uint8_t *t;
    bitstream_state_t bs;

    bitstream_init(&bs, true);
    t = buf;
    /* 18       Type */
    mph->type = bitstream_get(&bs, &t, 1);
    /* 19       Reserved by the ITU */
    bitstream_get(&bs, &t, 1);
    /* 20:23    Maximum data signalling rate:
                Data rate = N * 2400 where N is a 4-bit integer between 1 and 14. */
    mph->max_data_rate = bitstream_get(&bs, &t, 4);
    /* 24:26    Reserved for ITU-T: These bits are set to 0 by the transmitting modem and are
                not interpreted by the receiving modem. */
    bitstream_get(&bs, &t, 3);
    /* 27       Control channel data signalling rate selected for remote transmitter.
                0 = 1200 bit/s, 1 = 2400 bit/s (see bit 50 below). */
    mph->control_channel_2400 = bitstream_get(&bs, &t, 1);
    /* 28       Reserved for ITU-T: This bit is set to 0 by the transmitting modem and is not
                interpreted by the receiving modem. */
    bitstream_get(&bs, &t, 1);
    /* 29:30    Trellis encoder select bits:
                0 = 16 state; 1 = 32 state; 2 = 64 state; 3 = Reserved for ITU-T.
                Receiver requires remote-end transmitter to use selected trellis encoder. */
    mph->trellis_size = bitstream_get(&bs, &t, 2);
    /* 31       Non-linear encoder parameter select bit for the remote-end transmitter.
                0: Q = 0, 1: Q = 0.3125. */
    mph->use_non_linear_encoder = bitstream_get(&bs, &t, 1);
    /* 32       Constellation shaping select bit for the remote-end transmitter.
                0: minimum, 1: expanded (see Table 10). */
    mph->expanded_shaping = bitstream_get(&bs, &t, 1);
    /* 33       Reserved for ITU-T: This bit is set to 0 by the transmitting modem and is not
                interpreted by the receiving modem. */
    /* 34       Start bit: 0. */
    bitstream_get(&bs, &t, 2);
    /* 35:49    Data signalling rate capability mask.
                Bit 35:2400; bit 36:4800; bit 37:7200;...; bit 46:28800; bit 47:31200; bit 48:33600;
                bit 49: Reserved for ITU-T. (This bit is set to 0 by the transmitting modem and is not
                interpreted by the receiving modem.) Bits set to 1 indicate data signalling rates supported
                and enabled in both transmitter and receiver of modem. */
    mph->signalling_rate_mask = bitstream_get(&bs, &t, 15);
    /* 50       Enables asymmetric control channel data rates:
                0 = Asymmetric mode not allowed; 1 = Asymmetric mode allowed.
                Asymmetric mode shall be used only when both modems set bit 50 to 1. If different data rates are selected
                in symmetric mode, both modems shall transmit at the lower rate. */
    mph->asymmetric_rates_allowed = bitstream_get(&bs, &t, 1);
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
            bitstream_get(&bs, &t, 1);
            mph->precoder_coeffs[i].re = bitstream_get(&bs, &t, 16);
            bitstream_get(&bs, &t, 1);
            mph->precoder_coeffs[i].im = bitstream_get(&bs, &t, 16);
        }
        /*endfor*/
    }
    else
    {
        for (i = 0;  i < 3;  i++)
        {
            mph->precoder_coeffs[i].re = 0;
            mph->precoder_coeffs[i].im = 0;
        }
        /*endfor*/
    }
    /*endif*/
    /* We can ignore the remaining bits. They are not used. */
    log_mph(s->logging, false, mph);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void hdx_log_reversal(v34_rx_state_t *s, const char *who)
{
    /* What the reversal detector saw: the last 32 info bits (newest in bit 0), the
       steady bits counted, the bits with signal present, and the event it replaces */
    span_log(s->logging,
             SPAN_LOG_DEBUG,
             "Rx - %s reversal detail: bits %08X, persistence2 %d, signal bits %d, event %d, stage %d\n",
             who,
             s->bitstream,
             s->persistence2,
             s->hdx_signal_bits,
             s->received_event,
             s->stage);
}
/*- End of function --------------------------------------------------------*/

static void hdx_tone_reversal(v34_rx_state_t *s)
{
    hdx_log_reversal(s, "tone");
    /* A phase reversal after a period of steady tone */
    if (s->half_duplex_source == V34_HALF_DUPLEX_SOURCE)
    {
        if (s->received_event == V34_EVENT_INFO0_OK)
        {
            /* V.34/12.2.1.1.2 and 12.2.2.2.2: the recipient's tone reversal. The next
               info message will be the recipient's INFOh. */
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - recipient's tone reversal\n");
            s->received_event = V34_EVENT_REVERSAL_1;
            /* The recipient goes quiet, then sends its tone after L1/L2 */
        }
        else if (s->received_event == V34_EVENT_REVERSAL_1)
        {
            /* We have sent L1/L2 and are waiting for the recipient's tone, but its tone
               came back with a phase reversal before we had counted 50ms of it. It
               missed our reversal or L1/L2 and has started again (V.34/12.2.1.4.2,
               12.2.2.4.2). */
            s->hdx_restarts_seen++;
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - recipient's tone reversal again (probing restart %d)\n", s->hdx_restarts_seen);
        }
        /*endif*/
    }
    else
    {
        if (s->received_event != V34_EVENT_REVERSAL_1
            &&
            s->received_event != V34_EVENT_L2_SEEN
            &&
            s->received_event != V34_EVENT_TONE_SEEN)
        {
            /* V.34/12.2.1.2.4 and 12.2.2.1.4: the source's tone reversal. L1 and L2 follow. */
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - source's tone reversal\n");
            s->received_event = V34_EVENT_REVERSAL_1;
            s->tone_ab_hop_time = s->sample_time;
            l1_l2_analysis_init(s);
        }
        /*endif*/
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void hdx_put_tone_bit(v34_rx_state_t *s, int bit)
{
    /* Half-duplex phase 2 (V.34/12.2), after INFO0 has been received. A steady tone
       gives zero bits, and a phase reversal gives a one. */
    /* A phase reversal is a single one, after more than 20 steady bits, and followed by
       steady tone again (the far end sends 10ms of tone after it, V.34/12.2.1.1.3,
       12.2.1.2.3). Wait for 2 steady bits after the one before acting on it. The start of
       an info frame (fill 1111, V.34/10.1.2.3) gives two or more ones in a row, so it is
       no longer taken for a reversal: before, the source took the start of the
       recipient's INFOh, and either side the start of a repeated INFO0, for the far end's
       tone reversal. This test carries its own history, so it comes before the
       persistence1 hold-off, which could otherwise hide the one bit position where it
       matches (e.g. just after leaving an INFO0 repeat). */
    if (bit == 0
        &&
        s->signal_present
        &&
        s->hdx_signal_bits >= 24
        &&
        (s->bitstream & 0xFFFFFF) == 0x000004)
    {
        hdx_tone_reversal(s);
        /* The 2 steady bits after the reversal have been used */
        s->persistence1 = 2;
        s->persistence2 = 0;
        return;
    }
    /*endif*/
    if (++s->persistence1 < 10)
        return;
    /*endif*/
    if (bit == 0)
    {
        if (!s->signal_present)
        {
            s->persistence2 = 0;
            return;
        }
        /*endif*/
        if (++s->persistence2 == 30)
        {
            /* 50ms of steady tone */
            s->hdx_far_tone_seen = true;
            if (s->half_duplex_source != V34_HALF_DUPLEX_SOURCE  &&  s->received_event == V34_EVENT_L2_SEEN)
            {
                /* V.34/12.2.1.2.6 and 12.2.2.1.6: the source's tone after L2 */
                span_log(s->logging, SPAN_LOG_FLOW, "Rx - source's tone detected\n");
                s->received_event = V34_EVENT_TONE_SEEN;
            }
            else if (s->half_duplex_source == V34_HALF_DUPLEX_SOURCE  &&  s->received_event == V34_EVENT_REVERSAL_1)
            {
                /* V.34/12.2.1.1.4 and 12.2.2.2.4: the recipient's tone after L1/L2, so
                   stop sending L2. The next info message will be the recipient's INFOh. */
                span_log(s->logging, SPAN_LOG_FLOW, "Rx - recipient's tone detected\n");
                s->received_event = V34_EVENT_TONE_SEEN;
                s->stage = V34_RX_STAGE_INFOH;
                s->target_bits = 51 - (4 + 8 + 4);
            }
            /*endif*/
        }
        /*endif*/
        return;
    }
    /*endif*/
    s->persistence2 = 0;
}
/*- End of function --------------------------------------------------------*/

static void hdx_recipient_tone_seen(v34_rx_state_t *s)
{
    v34_state_t *t;

    /* V.34/12.3.3: the recipient did not get S, or did not like TRN, so it has gone back
       to sending its tone, and will send INFOh again once it hears ours (12.2.1.2.6 and
       12.2.2.1.6), or after 2s anyway (12.2.1.4.3 and 12.2.2.3.3). The source answers as
       in 12.2.1.1.4 and 12.2.2.2.4: our tone, then INFOh, then phase 3 again. */
    span_log(s->logging, SPAN_LOG_FLOW, "Rx - recipient's tone instead of PPh, it wants phase 3 again (V.34/12.3.3)\n");
    s->hdx_p3_watch = false;
    s->hdx_tone_run[0] = 0;
    s->hdx_tone_run[1] = 0;
    s->pri_wait_samples = -1;
    s->current_demodulator = V34_MODULATION_TONES;
    s->stage = V34_RX_STAGE_INFOH;
    s->received_event = V34_EVENT_TONE_SEEN;
    s->target_bits = 51 - (4 + 8 + 4);
    s->bit_count = 0;
    s->bitstream = 0;
    s->hdx_signal_bits = 0;
    s->persistence1 = 0;
    s->persistence2 = 0;
    s->signal_present = true;
    t = span_container_of(s, v34_state_t, rx);
    v34_tx_hdx_phase3_restart(t);
}
/*- End of function --------------------------------------------------------*/

static void hdx_recipient_retry(v34_rx_state_t *s, const char *why)
{
    v34_state_t *t;

    /* V.34/12.3.3: we are the recipient, and S did not come within 2s, or TRN was not
       good enough. Send our tone and look for the source's, then send INFOh again
       (12.2.1.2.6 and 12.2.2.1.6). */
    span_log(s->logging, SPAN_LOG_FLOW, "Rx - %s, so phase 3 again (V.34/12.3.3)\n", why);
    s->hdx_s_wait = -1;
    s->pri_wait_samples = -1;
    s->pri_stage = V34_PRI_RX_IDLE;
    s->current_demodulator = V34_MODULATION_TONES;
    s->stage = (s->calling_party)  ?  V34_RX_STAGE_TONE_A  :  V34_RX_STAGE_TONE_B;
    s->received_event = V34_EVENT_L2_SEEN;
    s->persistence1 = 0;
    s->persistence2 = 0;
    s->bit_count = 0;
    s->bitstream = 0;
    s->hdx_signal_bits = 0;
    s->signal_present = false;
    t = span_container_of(s, v34_state_t, rx);
    v34_tx_hdx_recipient_retry(t, why);
}
/*- End of function --------------------------------------------------------*/

static void put_info_bit(v34_rx_state_t *s, int bit, int time_offset)
{
    /* Put info0, info1, tone A or tone B bits */
    V34_DEBUG_PRINTF("Rx bit = %d\n", bit);
    s->bitstream = (s->bitstream << 1) | bit;
    if (s->signal_present)
        s->hdx_signal_bits++;
    else
        s->hdx_signal_bits = 0;
    /*endif*/
    if (!s->duplex  &&  s->hdx_p3_watch  &&  s->stage == V34_RX_STAGE_INFOH  &&  s->received_event == V34_EVENT_INFOH_OK)
    {
        /* We are sending phase 3 (S, S-bar, PP, TRN) as the source. 100ms of steady tone
           from the recipient means it has given up on it (V.34/12.3.3). That is longer
           than S, whose echo can look like a tone at some symbol rates and carriers. */
        if (bit == 0  &&  s->signal_present)
        {
            if (++s->hdx_tone_run[0] >= 60)
            {
                hdx_recipient_tone_seen(s);
                return;
            }
            /*endif*/
        }
        else
        {
            s->hdx_tone_run[0] = 0;
        }
        /*endif*/
    }
    /*endif*/
    if (!s->duplex
        &&
        s->half_duplex_source == V34_HALF_DUPLEX_SOURCE
        &&
        s->stage == V34_RX_STAGE_INFOH
        &&
        s->received_event == V34_EVENT_TONE_SEEN
        &&
        s->bit_count == 0
        &&
        s->hdx_signal_bits >= 24
        &&
        (s->bitstream & 0xFFFFFF) == 0x000008)
    {
        /* A single phase reversal after at least 33ms of steady tone, then steady tone
           again. INFOh starts with four reversals (fill 1111), so this is not INFOh. It is
           the recipient going back to V.34/12.2.1.2.3 (or 12.2.2.1.3) because it missed
           our phase reversal or L1/L2 (V.34/12.2.1.4.2, 12.2.2.4.2): treat it as its first
           reversal again. */
        hdx_log_reversal(s, "probing restart");
        s->hdx_restarts_seen++;
        span_log(s->logging, SPAN_LOG_FLOW, "Rx - recipient's tone reversal again (probing restart %d)\n", s->hdx_restarts_seen);
        s->received_event = V34_EVENT_REVERSAL_1;
        s->stage = (s->calling_party)  ?  V34_RX_STAGE_TONE_A  :  V34_RX_STAGE_TONE_B;
        s->persistence1 = 0;
        s->persistence2 = 0;
        return;
    }
    /*endif*/
    if (s->stage == V34_RX_STAGE_INFO0  &&  !s->hdx_info0_seen)
    {
        /* In full duplex (V.34/11.2.2.1.1, 11.2.2.2.1) only the tone run is used: the far
           end keeps its tone going until it has our INFO0, so a second of it with no INFO0
           means ours or its INFO0 was lost. Without this a lost INFO0 stopped phase 2 for
           good, as only a bad CRC led to a repeat. */
        /* V.34/12.2.1.3.1, 12.2.1.4.1, 12.2.2.3.1, 12.2.2.4.1: the far end's tone before a
           good INFO0 means its INFO0 was missed altogether, so ask for it again. INFO0
           itself never has a long run without phase reversals. A bad CRC does the same,
           below. Allow a whole second, so the echo of our own tone, before the far end's
           INFO0 has arrived, is not taken for it.
           The far end's INFO0 only comes after 75ms of silence (V.34/12.2.1.1.1, 12.2.1.2.1,
           12.2.2.1.1, 12.2.2.2.1). Before that, as the caller, we may still be hearing its
           V.8 JM, which goes on for a round trip after our CJ (seen on PSTN calls with
           400ms to 700ms each way, where JM alone ran the whole second, and its V.21 bits
           looked like a reversal). So none of this applies until the signal has come up from
           silence, or 3s have passed without that. */
        if (++s->hdx_info0_wait > 1800)
            s->hdx_info0_wait = 1800;
        /*endif*/
        if (!s->hdx_info0_gap_seen  &&  s->hdx_info0_wait < 1800)
        {
            s->hdx_info0_tone_run = 0;
        }
        else if (!s->duplex  &&  s->hdx_signal_bits >= 24  &&  (s->bitstream & 0xFFFFFF) == 0x000008)
        {
            /* A single phase reversal after steady tone, then steady tone again: the far
               end's tone reversal (V.34/12.2.1.1.2, 12.2.1.2.3, 12.2.2.1.3, 12.2.2.2.2),
               which only follows its INFO0. INFO0 starts with four reversals (fill 1111),
               so this is not INFO0. Our own tone does not reverse before we have the far
               end's INFO0, so this is not our echo either. A far end that keeps going round
               its tone and reversal, with silence between (12.2.1.4.2), never gives a whole
               second of tone, so without this we never ask for its INFO0 again. */
            hdx_log_reversal(s, "no INFO0");
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - tone reversal but no INFO0, so INFO0 was missed\n");
            s->received_event = V34_EVENT_INFO0_BAD;
            s->hdx_info0_tone_run = 0;
        }
        else if (bit == 0  &&  s->signal_present)
        {
            if (++s->hdx_info0_tone_run == 600)
            {
                span_log(s->logging, SPAN_LOG_FLOW, "Rx - tone but no INFO0, so INFO0 was missed\n");
                s->received_event = V34_EVENT_INFO0_BAD;
                /* In full duplex the far end's tone does not stop, so start counting again,
                   or this would only ever fire once. When both ends lost the first INFO0, our
                   second repeat is what tells the far end (its second INFO0 without our
                   acknowledgement) that it must send its INFO0 again. */
                if (s->duplex)
                    s->hdx_info0_tone_run = 0;
                /*endif*/
            }
            /*endif*/
        }
        else
        {
            s->hdx_info0_tone_run = 0;
        }
        /*endif*/
    }
    /*endif*/
    if (!s->duplex
        &&
        (s->stage == V34_RX_STAGE_TONE_A
         ||
         s->stage == V34_RX_STAGE_TONE_B
         ||
         (s->stage == V34_RX_STAGE_INFOH  &&  s->received_event == V34_EVENT_REVERSAL_1)))
    {
        hdx_put_tone_bit(s, bit);
    }
    else
    {
        switch (s->stage)
        {
        case V34_RX_STAGE_TONE_A:
            /* Calling side */
            /* A reversal is a single one after more than 20 steady bits, confirmed by 2
               steady bits after it, so the start of an info frame (fill 1111), e.g. a
               repeated INFO0, is not taken for one. As in half duplex, this test comes
               before the persistence1 hold-off. */
            if (bit == 0
                &&
                s->signal_present
                &&
                s->hdx_signal_bits >= 24
                &&
                (s->bitstream & 0xFFFFFF) == 0x000004)
            {
                V34_DEBUG_PRINTF("Rx bit reversal in tone A\n");
                switch (s->received_event)
                {
                case V34_EVENT_REVERSAL_1:
                    span_log(s->logging, SPAN_LOG_FLOW, "Rx - reversal 2 in tone A\n");
                    s->tone_ab_hop_time = s->sample_time + time_offset;
                    s->received_event = V34_EVENT_REVERSAL_2;
                    l1_l2_analysis_init(s);
                    break;
                case V34_EVENT_REVERSAL_2:
                case V34_EVENT_L2_SEEN:
                    span_log(s->logging, SPAN_LOG_FLOW, "Rx - reversal 3 in tone A\n");
                    s->tone_ab_hop_time = s->sample_time + time_offset;
                    s->received_event = V34_EVENT_REVERSAL_3;
                    /* The next info message will be INFO1a */
                    s->target_bits = 70 - (4 + 8 + 4);
                    s->stage = V34_RX_STAGE_INFO1A;
                    break;
                default:
                    span_log(s->logging, SPAN_LOG_FLOW, "Rx - reversal 1 in tone A\n");
                    s->tone_ab_hop_time = s->sample_time + time_offset;
                    s->received_event = V34_EVENT_REVERSAL_1;
                    break;
                }
                /*endswitch*/
                s->persistence1 = 2;
                s->persistence2 = 0;
                break;
            }
            /*endif*/
            if (++s->persistence1 < 10)
                break;
            /*endif*/
            if (bit == 0)
            {
                if (++s->persistence2 == 20)
                {
                    //s->received_event = V34_EVENT_TONE_SEEN;
                }
                /*endif*/
                break;
            }
            /*endif*/
            s->persistence2 = 0;
            break;
        case V34_RX_STAGE_TONE_B:
            /* Answering side */
            /* A reversal is a single one after more than 20 steady bits, confirmed by 2
               steady bits after it, so the start of an info frame (fill 1111), e.g. a
               repeated INFO0, is not taken for one. As in half duplex, this test comes
               before the persistence1 hold-off. */
            if (bit == 0
                &&
                s->signal_present
                &&
                s->hdx_signal_bits >= 24
                &&
                (s->bitstream & 0xFFFFFF) == 0x000004)
            {
                V34_DEBUG_PRINTF("Rx bit reversal in tone B\n");
                switch (s->received_event)
                {
                case V34_EVENT_REVERSAL_2:
                    span_log(s->logging, SPAN_LOG_FLOW, "Rx - reversal 3 in tone B\n");
                    s->tone_ab_hop_time = s->sample_time + time_offset;
                    s->received_event = V34_EVENT_REVERSAL_3;
                    break;
                case V34_EVENT_REVERSAL_1:
                    /* TODO: Need to avoid getting here falsely, just because the tone has resumed */
                    span_log(s->logging, SPAN_LOG_FLOW, "Rx - reversal 2 in tone B\n");
                    s->tone_ab_hop_time = s->sample_time + time_offset;
                    s->received_event = V34_EVENT_REVERSAL_2;
                    /* The next info message will be INFO1c */
                    s->target_bits = 109 - (4 + 8 + 4);
                    l1_l2_analysis_init(s);
                    break;
                default:
                    span_log(s->logging, SPAN_LOG_FLOW, "Rx - reversal 1 in tone B\n");
                    s->tone_ab_hop_time = s->sample_time + time_offset;
                    s->received_event = V34_EVENT_REVERSAL_1;
                    break;
                }
                /*endswitch*/
                s->persistence1 = 2;
                s->persistence2 = 0;
                break;
            }
            /*endif*/
            if (++s->persistence1 < 10)
                break;
            /*endif*/
            if (bit == 0)
            {
                if (++s->persistence2 == 20)
                {
                    //s->received_event = V34_EVENT_TONE_SEEN;
                }
                /*endif*/
                break;
            }
            /*endif*/
            s->persistence2 = 0;
            break;
        }
        /*endswitch*/
    }
    /*endif*/
    /* Search for INFO0, INFOh, INFO1a or INFO1c messages. */
    if (s->bit_count == 0)
    {
        /* Look for info message sync code */
        if ((s->bitstream & 0x3FF) == 0x372)
        {
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - info sync code detected\n");
            V34_DEBUG_PRINTF("Rx bit info sync code detected\n");
            s->crc = 0xFFFF;
            s->bit_count = 1;
        }
        /*endif*/
    }
    else
    {
        /* Every 8 bits save the resulting byte */
        if ((s->bit_count & 0x07) == 0)
            s->info_buf[(s->bit_count >> 3) - 1] = bit_reverse8(s->bitstream & 0xFF);
        /*endif*/
        s->crc = crc_itu16_bits(bit, 1, s->crc);
        if (s->bit_count++ == s->target_bits)
        {
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - info CRC result 0x%x\n", s->crc);
            V34_DEBUG_PRINTF("Rx bit CRC result 0x%X\n", s->crc);
            V34_DEBUG_PRINTF("Rx 0x%02X 0x%02X 0x%02X 0x%02X 0x%02X 0x%02X 0x%02X 0x%02X 0x%02X\n",
                   s->info_buf[0],
                   s->info_buf[1],
                   s->info_buf[2],
                   s->info_buf[3],
                   s->info_buf[4],
                   s->info_buf[5],
                   s->info_buf[6],
                   s->info_buf[7],
                   s->info_buf[8]);
            if (s->crc == 0)
            {
                switch (s->stage)
                {
                case V34_RX_STAGE_TONE_A:
                case V34_RX_STAGE_TONE_B:
                case V34_RX_STAGE_INFO0:
                    process_rx_info0(s, s->info_buf);
                    if (!s->duplex
                        &&
                        s->half_duplex_source == V34_HALF_DUPLEX_SOURCE
                        &&
                        s->received_event == V34_EVENT_REVERSAL_1
                        &&
                        s->info0_acknowledgement)
                    {
                        /* We have the recipient's tone reversal and have answered it with
                           L1/L2 (V.34/12.2.1.1.2, 12.2.2.2.2). An INFO0 that acknowledges ours
                           after that is a late repeat, sent before the recipient saw our
                           reversal. Taking it would wipe the reversal and leave the receiver
                           set for INFO0, so the recipient's INFOh would then fail its CRC and
                           no S would follow (seen in simulation with 500ms to 750ms each way).
                           An INFO0 that does not acknowledge ours still goes on below, so a
                           recipient that never got ours can still ask for it again. */
                        span_log(s->logging, SPAN_LOG_FLOW, "Rx - INFO0 after the recipient's tone reversal, a late repeat, ignored\n");
                        break;
                    }
                    /*endif*/
                    s->stage = (s->calling_party)  ?   V34_RX_STAGE_TONE_A  :  V34_RX_STAGE_TONE_B;
                    s->received_event = V34_EVENT_INFO0_OK;
                    s->hdx_info0_seen = true;
                    if (++s->hdx_info0_count >= 2  &&  !s->info0_acknowledgement)
                    {
                        /* V.34/12.2.1.3.1, 12.2.1.4.1, 12.2.2.3.1, 12.2.2.4.1: INFO0 again,
                           not acknowledging ours, so the far end did not get ours */
                        span_log(s->logging, SPAN_LOG_FLOW, "Rx - INFO0 repeated by the far end, which did not get ours\n");
                        s->hdx_info0_repeat_req = true;
                    }
                    /*endif*/
                    break;
                case V34_RX_STAGE_INFOH:
                    process_rx_infoh(s, &s->infoh, s->info_buf);
                    s->received_event = V34_EVENT_INFOH_OK;
                    if (!s->duplex  &&  s->half_duplex_source == V34_HALF_DUPLEX_SOURCE)
                    {
                        if (s->hdx_p3_watch)
                        {
                            /* V.34/12.3.3: a new INFOh while we send phase 3. We missed the
                               recipient's tone, but this INFOh will do: phase 3 again,
                               with what it asks for. */
                            span_log(s->logging, SPAN_LOG_FLOW, "Rx - INFOh again during phase 3 (V.34/12.3.3)\n");
                            v34_tx_hdx_phase3_restart(span_container_of(s, v34_state_t, rx));
                        }
                        /*endif*/
                        /* Keep the info receiver on through phase 3, to catch the
                           recipient's tone or INFOh if it wants phase 3 again */
                        s->hdx_p3_watch = true;
                        s->hdx_tone_run[0] = 0;
                        s->hdx_tone_run[1] = 0;
                    }
                    else
                    {
                        s->stage = V34_RX_STAGE_CC;
                    }
                    /*endif*/
                    break;
                case V34_RX_STAGE_INFO1C:
                    process_rx_info1c(s, &s->info1c, s->info_buf);
                    s->received_event = V34_EVENT_INFO1_OK;
                    break;
                case V34_RX_STAGE_INFO1A:
                    process_rx_info1a(s, &s->info1a, s->info_buf);
                    if (s->info1a.baud_rate_a_to_c > 5)
                    {
                        /* 6 and 7 are reserved symbol rate codes */
                        span_log(s->logging, SPAN_LOG_FLOW, "Rx - INFO1a with a reserved symbol rate code %d\n", s->info1a.baud_rate_a_to_c);
                        s->received_event = V34_EVENT_INFO1_BAD;
                        break;
                    }
                    /*endif*/
                    s->received_event = V34_EVENT_INFO1_OK;
                    /* Phase 3 starts with the answer modem sending S, at the symbol rate and carrier
                       it has just chosen for the answer to call direction (V.34/11.3.1.1.1) */
                    v34_rx_primary_channel_start(s, s->info1a.baud_rate_a_to_c, s->pri_high_carrier_table[s->info1a.baud_rate_a_to_c]);
                    break;
                }
                /*endswitch*/
            }
            else
            {
                switch (s->stage)
                {
                case V34_RX_STAGE_TONE_A:
                case V34_RX_STAGE_TONE_B:
                case V34_RX_STAGE_INFO0:
                    /* Once INFO0 has been received, a failed frame here is a false sync
                       in noise or in the far end's tone. Reporting it would wipe out the
                       phase 2 event (e.g. the tone reversal) the transmitter is acting on. */
                    if (!s->hdx_info0_seen)
                        s->received_event = V34_EVENT_INFO0_BAD;
                    /*endif*/
                    break;
                case V34_RX_STAGE_INFOH:
                    break;
                case V34_RX_STAGE_INFO1C:
                case V34_RX_STAGE_INFO1A:
                    s->received_event = V34_EVENT_INFO1_BAD;
                    break;
                }
                /*endswitch*/
            }
            /*endif*/
            s->bit_count = 0;
        }
        /*endif*/
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static int info_rx(v34_rx_state_t *s, const int16_t amp[], int len)
{
    int i;
    int step;
    complexf_t z;
    complexf_t zz;
    complexf_t sample;
    float ii;
    float qq;
    uint32_t angle;
    int32_t ang;
    int32_t power;

    s->agc_scaling = 0.01f;
    step = 6;
    for (i = 0;  i < len;  i++)
    {
        power = power_meter_update(&s->power, amp[i]);
        if (s->signal_present)
        {
            if (power < s->carrier_off_power)
            {
span_log(s->logging, SPAN_LOG_FLOW, "Signal down\n");
                s->signal_present = false;
                s->persistence2 = 0;
            }
            /*endif*/
        }
        else
        {
            if (power > s->carrier_on_power)
            {
span_log(s->logging, SPAN_LOG_FLOW, "Signal up\n");
                s->signal_present = true;
                s->persistence2 = 0;
                /* The far end's INFO0 follows 75ms of silence. The signal coming up without
                   that, at the start of phase 2, is the tail of its V.8 JM. */
                if (s->stage == V34_RX_STAGE_INFO0  &&  !s->hdx_info0_seen  &&  s->hdx_info0_quiet >= 320)
                    s->hdx_info0_gap_seen = true;
                /*endif*/
                s->hdx_info0_quiet = 0;
            }
            else if (s->hdx_info0_quiet < 320)
            {
                s->hdx_info0_quiet++;
            }
            /*endif*/
        }
        /*endif*/
        s->rrc_filter[s->rrc_filter_step] = amp[i];
        if (++s->rrc_filter_step >= V34_RX_FILTER_STEPS)
            s->rrc_filter_step = 0;
        /*endif*/
        if (s->calling_party)
        {
#if defined(SPANDSP_USE_FIXED_POINT)
            ii = vec_circular_dot_prodi16(s->rrc_filter, rx_pulseshaper_2400_re[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
            qq = vec_circular_dot_prodi16(s->rrc_filter, rx_pulseshaper_2400_im[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
#else
            ii = vec_circular_dot_prodf(s->rrc_filter, rx_pulseshaper_2400_re[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
            qq = vec_circular_dot_prodf(s->rrc_filter, rx_pulseshaper_2400_im[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
#endif
        }
        else
        {
#if defined(SPANDSP_USE_FIXED_POINT)
            ii = vec_circular_dot_prodi16(s->rrc_filter, rx_pulseshaper_1200_re[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
            qq = vec_circular_dot_prodi16(s->rrc_filter, rx_pulseshaper_1200_im[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
#else
            ii = vec_circular_dot_prodf(s->rrc_filter, rx_pulseshaper_1200_re[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
            qq = vec_circular_dot_prodf(s->rrc_filter, rx_pulseshaper_1200_im[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
#endif
        }
        /*endif*/
        sample.re = ii*s->agc_scaling;
        sample.im = qq*s->agc_scaling;
        /* Shift to baseband - since this is done in full complex form, the result is clean. */
        z = dds_lookup_complexf(s->carrier_phase);
        zz.re = sample.re*z.re - sample.im*z.im;
        zz.im = -sample.re*z.im - sample.im*z.re;
        angle = arctan2(zz.im, zz.re);
        /* The difference of two DDS phases, taken in uint32_t so it wraps, then read as
           signed. abs() of it was an int conversion plus abs(INT_MIN) at 180 degrees. */
        ang = (int32_t) (angle - s->last_angles[1]);
        if ((ang > DDS_PHASE(90.0f)  ||  ang < -DDS_PHASE(90.0f))  &&  s->blip_duration > 3)
        {
            put_info_bit(s, 1, i);
            s->duration = 0;
            s->blip_duration = 0;
        }
        else
        {
            if (s->blip_duration > 60)
            {
                /* We are getting rather late for a transition. This must be a zero bit. */
                put_info_bit(s, 0, i);
                /* Step on by one bit time. */
                s->blip_duration -= 40;
            }
            /*endif*/
        }
        /*endif*/
        s->last_angles[1] = s->last_angles[0];
        s->last_angles[0] = angle;
        s->duration++;
        s->blip_duration += 3;
        dds_advancef(&s->carrier_phase, s->cc_carrier_phase_rate);
        if (s->current_demodulator == V34_MODULATION_V34)
            return i + 1;
        /*endif*/
    }
    /*endfor*/
    return len;
}
/*- End of function --------------------------------------------------------*/

static __inline__ void cc_symbol_sync(v34_rx_state_t *s)
{
    int i;
#if defined(SPANDSP_USE_FIXED_POINT)
    int32_t v;
    int32_t p;
#else
    float v;
    float p;
#endif

    /* This routine adapts the position of the half baud samples entering the equalizer. */

    /* This symbol sync scheme is based on the technique first described by Dominique Godard in
        Passband Timing Recovery in an All-Digital Modem Receiver
        IEEE TRANSACTIONS ON COMMUNICATIONS, VOL. COM-26, NO. 5, MAY 1978 */

    /* This is slightly rearranged from figure 3b of the Godard paper, as this saves a couple of
       maths operations */
#if defined(SPANDSP_USE_FIXED_POINT)
    /* TODO: The scalings used here need more thorough evaluation, to see if overflows are possible. */
    /* Cross correlate */
    v = (((s->cc_ted.symbol_sync_low[1] >> 5)*(s->cc_ted.symbol_sync_high[0] >> 4)) >> 15)*s->cc_ted.low_band_edge_coeff[2]
      - (((s->cc_ted.symbol_sync_low[0] >> 5)*(s->cc_ted.symbol_sync_high[1] >> 4)) >> 15)*s->cc_ted.high_band_edge_coeff[2]
      + (((s->cc_ted.symbol_sync_low[1] >> 5)*(s->cc_ted.symbol_sync_high[1] >> 4)) >> 15)*s->cc_ted.mixed_edges_coeff_3;
    /* Filter away any DC component */
    p = v - s->cc_ted.symbol_sync_dc_filter[1];
    s->cc_ted.symbol_sync_dc_filter[1] = s->cc_ted.symbol_sync_dc_filter[0];
    s->cc_ted.symbol_sync_dc_filter[0] = v;
    /* A little integration will now filter away much of the HF noise */
    s->cc_ted.baud_phase -= p;
    v = abs(s->cc_ted.baud_phase);
    if (v > 100*FP_FACTOR)
    {
        i = (v > 1000*FP_FACTOR)  ?  15  :  1;
        if (s->cc_ted.baud_phase < 0)
            i = -i;
        /*endif*/
        //printf("v = %10.5f %5d - %f %f %d %d\n", v, i, p, s->cc_ted.baud_phase, s->total_baud_timing_correction);
        s->eq_put_step += i;
        s->total_baud_timing_correction += i;
    }
    /*endif*/
#else
    /* Cross correlate */
    v = s->cc_ted.symbol_sync_low[1]*s->cc_ted.symbol_sync_high[0]*s->cc_ted.low_band_edge_coeff[2]
      - s->cc_ted.symbol_sync_low[0]*s->cc_ted.symbol_sync_high[1]*s->cc_ted.high_band_edge_coeff[2]
      + s->cc_ted.symbol_sync_low[1]*s->cc_ted.symbol_sync_high[1]*s->cc_ted.mixed_edges_coeff_3;
    /* Filter away any DC component  */
    p = v - s->cc_ted.symbol_sync_dc_filter[1];
    s->cc_ted.symbol_sync_dc_filter[1] = s->cc_ted.symbol_sync_dc_filter[0];
    s->cc_ted.symbol_sync_dc_filter[0] = v;
    /* A little integration will now filter away much of the HF noise */
    s->cc_ted.baud_phase -= p;
    v = fabsf(s->cc_ted.baud_phase);
    if (v > 100.0f)
    {
        i = (v > 200.0f)  ?  2  :  1;
        if (s->cc_ted.baud_phase < 0.0f)
            i = -i;
        /*endif*/
        //printf("v = %10.5f %5d - %f %f %d\n", v, i, p, s->cc_ted.baud_phase, s->total_baud_timing_correction);
        s->eq_put_step += i;
        s->total_baud_timing_correction += i;
    }
    /*endif*/
#endif
}
/*- End of function --------------------------------------------------------*/

static __inline__ void pri_symbol_sync(v34_rx_state_t *s)
{
    int i;
#if defined(SPANDSP_USE_FIXED_POINT)
    int32_t v;
    int32_t p;
#else
    float v;
    float p;
#endif

    /* This routine adapts the position of the half baud samples entering the equalizer. */

    /* This symbol sync scheme is based on the technique first described by Dominique Godard in
        Passband Timing Recovery in an All-Digital Modem Receiver
        IEEE TRANSACTIONS ON COMMUNICATIONS, VOL. COM-26, NO. 5, MAY 1978 */

    /* This is slightly rearranged from figure 3b of the Godard paper, as this saves a couple of
       maths operations */
#if defined(SPANDSP_USE_FIXED_POINT)
    /* TODO: The scalings used here need more thorough evaluation, to see if overflows are possible. */
    /* Cross correlate */
    v = (((s->pri_ted.symbol_sync_low[1] >> 5)*(s->pri_ted.symbol_sync_high[0] >> 4)) >> 15)*s->pri_ted.low_band_edge_coeff[2]
      - (((s->pri_ted.symbol_sync_low[0] >> 5)*(s->pri_ted.symbol_sync_high[1] >> 4)) >> 15)*s->pri_ted.high_band_edge_coeff[2]
      + (((s->pri_ted.symbol_sync_low[1] >> 5)*(s->pri_ted.symbol_sync_high[1] >> 4)) >> 15)*s->pri_ted.mixed_edges_coeff_3;
    /* Filter away any DC component */
    p = v - s->pri_ted.symbol_sync_dc_filter[1];
    s->pri_ted.symbol_sync_dc_filter[1] = s->pri_ted.symbol_sync_dc_filter[0];
    s->pri_ted.symbol_sync_dc_filter[0] = v;
    /* A little integration will now filter away much of the HF noise */
    s->pri_ted.baud_phase -= p;
    v = abs(s->pri_ted.baud_phase);
    if (v > 100*FP_FACTOR)
    {
        i = (v > 1000*FP_FACTOR)  ?  15  :  1;
        if (s->pri_ted.baud_phase < 0)
            i = -i;
        /*endif*/
        //printf("v = %10.5f %5d - %f %f %d %d\n", v, i, p, s->pri_ted.baud_phase, s->total_baud_timing_correction);
        s->eq_put_step += i;
        s->total_baud_timing_correction += i;
    }
    /*endif*/
#else
    /* Cross correlate */
    v = s->pri_ted.symbol_sync_low[1]*s->pri_ted.symbol_sync_high[0]*s->pri_ted.low_band_edge_coeff[2]
      - s->pri_ted.symbol_sync_low[0]*s->pri_ted.symbol_sync_high[1]*s->pri_ted.high_band_edge_coeff[2]
      + s->pri_ted.symbol_sync_low[1]*s->pri_ted.symbol_sync_high[1]*s->pri_ted.mixed_edges_coeff_3;
    /* Filter away any DC component  */
    p = v - s->pri_ted.symbol_sync_dc_filter[1];
    s->pri_ted.symbol_sync_dc_filter[1] = s->pri_ted.symbol_sync_dc_filter[0];
    s->pri_ted.symbol_sync_dc_filter[0] = v;
    /* A little integration will now filter away much of the HF noise */
    s->pri_ted.baud_phase -= p;
    v = fabsf(s->pri_ted.baud_phase);
    if (v > 100.0f)
    {
        i = (v > 200.0f)  ?  2  :  1;
        if (s->pri_ted.baud_phase < 0.0f)
            i = -i;
        /*endif*/
        //printf("v = %10.5f %5d - %f %f %d\n", v, i, p, s->pri_ted.baud_phase, s->total_baud_timing_correction);
        s->eq_put_step += i;
        s->total_baud_timing_correction += i;
    }
    /*endif*/
#endif
}
/*- End of function --------------------------------------------------------*/

static void create_godard_coeffs(ted_t *coeffs, float carrier, float baud_rate, float alpha)
{
    float low_edge;
    float high_edge;

    /* Create the coefficient set for an arbitrary Godard TED/symbol sync filter */
    low_edge = 2.0*M_PI*(carrier - baud_rate/2.0)/SAMPLE_RATE;
    high_edge = 2.0*M_PI*(carrier + baud_rate/2.0)/SAMPLE_RATE;

#if defined(SPANDSP_USE_FIXED_POINT)
    coeffs->low_band_edge_coeff[0] = ((int32_t)(FP_FACTOR*(2.0*alpha*cos(low_edge))));
    coeffs->high_band_edge_coeff[0] = ((int32_t)(FP_FACTOR*(2.0*alpha*cos(high_edge))));
    coeffs->low_band_edge_coeff[1] =
    coeffs->high_band_edge_coeff[1] = ((int32_t)(FP_FACTOR*(-alpha*alpha)));
    coeffs->low_band_edge_coeff[2] = ((int32_t)(FP_FACTOR*(-alpha*sin(low_edge))));
    coeffs->high_band_edge_coeff[2] = ((int32_t)(FP_FACTOR*(-alpha*sin(high_edge))));
    coeffs->mixed_edges_coeff_3 = ((int32_t)(FP_FACTOR*(-alpha*alpha*(sin(high_edge)*cos(low_edge) - sin(low_edge)*cos(high_edge)))));
#else
    coeffs->low_band_edge_coeff[0] = 2.0*alpha*cos(low_edge);
    coeffs->high_band_edge_coeff[0] = 2.0*alpha*cos(high_edge);
    coeffs->low_band_edge_coeff[1] =
    coeffs->high_band_edge_coeff[1] = -alpha*alpha;
    coeffs->low_band_edge_coeff[2] = -alpha*sin(low_edge);
    coeffs->high_band_edge_coeff[2] = -alpha*sin(high_edge);
    coeffs->mixed_edges_coeff_3 = -alpha*alpha*(sin(high_edge)*cos(low_edge) - sin(low_edge)*cos(high_edge));
#endif
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(float) v34_rx_carrier_frequency(v34_state_t *s)
{
    return dds_frequency(s->rx.v34_carrier_phase_rate);
}
/*- End of function --------------------------------------------------------*/

#if 0

SPAN_DECLARE(float) v34_rx_symbol_timing_correction(v34_state_t *s)
{
    return (float) s->rx.total_baud_timing_correction/((float) V34_RX_PULSESHAPER_COEFF_SETS*10.0f/3.0f);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(float) v34_rx_signal_power(v34_state_t *s)
{
    return power_meter_current_dbm0(&s->rx.power);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v34_equalizer_state(v34_state_t *s, complexf_t **coeffs)
{
    *coeffs = s->rx.eq_coeff;
    return V34_EQUALIZER_PRE_LEN + 1 + V34_EQUALIZER_POST_LEN;
}
/*- End of function --------------------------------------------------------*/

static void report_status_change(v34_rx_state_t *s, int status)
{
    if (s->status_handler)
        s->status_handler(s->status_user_data, status);
    else if (s->put_bit)
        s->put_bit(s->put_bit_user_data, status);
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void equalizer_save(v34_rx_state_t *s)
{
    cvec_copyf(s->eq_coeff_save, s->eq_coeff, V34_EQUALIZER_PRE_LEN + 1 + V34_EQUALIZER_POST_LEN);
}
/*- End of function --------------------------------------------------------*/

static void equalizer_restore(v34_rx_state_t *s)
{
    cvec_copyf(s->eq_coeff, s->eq_coeff_save, V34_EQUALIZER_PRE_LEN + 1 + V34_EQUALIZER_POST_LEN);
    cvec_zerof(s->eq_buf, V34_EQUALIZER_MASK);

    s->eq_put_step = V34_RX_PULSESHAPER_COEFF_SETS*10/(3*2) - 1;
    s->eq_step = 0;
    s->eq_delta = EQUALIZER_SLOW_ADAPT_RATIO*EQUALIZER_DELTA/(V34_EQUALIZER_PRE_LEN + 1 + V34_EQUALIZER_POST_LEN);
}
/*- End of function --------------------------------------------------------*/

static void equalizer_reset(v34_rx_state_t *s)
{
    /* Start with an equalizer based on everything being perfect */
    cvec_zerof(s->eq_coeff, V34_EQUALIZER_PRE_LEN + 1 + V34_EQUALIZER_POST_LEN);
    s->eq_coeff[V34_EQUALIZER_PRE_LEN] = complex_sig_set(TRAINING_SCALE(3.0f), TRAINING_SCALE(0.0f));
    cvec_zerof(s->eq_buf, V34_EQUALIZER_MASK);

    s->eq_put_step = V34_RX_PULSESHAPER_COEFF_SETS*10/(3*2) - 1;
    s->eq_step = 0;
    s->eq_delta = EQUALIZER_DELTA/(V34_EQUALIZER_PRE_LEN + 1 + V34_EQUALIZER_POST_LEN);
}
/*- End of function --------------------------------------------------------*/

static __inline__ complexf_t equalizer_get(v34_rx_state_t *s)
{
    int i;
    int p;
    complexf_t z;
    complexf_t z1;

    /* Get the next equalized value. */
    z = zero;
    p = s->eq_step - 1;
    for (i = 0;  i < V34_EQUALIZER_PRE_LEN + 1 + V34_EQUALIZER_POST_LEN;  i++)
    {
        p = (p - 1) & V34_EQUALIZER_MASK;
        z1 = complex_mulf(&s->eq_coeff[i], &s->eq_buf[p]);
        z = complex_addf(&z, &z1);
    }
    /*endfor*/
    return z;
}
/*- End of function --------------------------------------------------------*/

static void tune_equalizer(v34_rx_state_t *s, const complexf_t *z, const complexf_t *target)
{
    int i;
    int p;
    complexf_t ez;
    complexf_t z1;

    /* Find the x and y mismatch from the exact constellation position. */
    ez = complex_subf(target, z);
    //span_log(s->logging, SPAN_LOG_FLOW, "Rx - Equalizer error %f\n", sqrt(ez.re*ez.re + ez.im*ez.im));
    ez.re *= s->eq_delta;
    ez.im *= s->eq_delta;

    p = s->eq_step - 1;
    for (i = 0;  i < V34_EQUALIZER_PRE_LEN + 1 + V34_EQUALIZER_POST_LEN;  i++)
    {
        p = (p - 1) & V34_EQUALIZER_MASK;
        z1 = complex_conjf(&s->eq_buf[p]);
        z1 = complex_mulf(&ez, &z1);
        s->eq_coeff[i] = complex_addf(&s->eq_coeff[i], &z1);
        /* Leak a little to tame uncontrolled wandering */
        s->eq_coeff[i].re *= 0.9999f;
        s->eq_coeff[i].im *= 0.9999f;
    }
    /*endfor*/
}
/*- End of function --------------------------------------------------------*/

static void track_carrier(v34_rx_state_t *s, const complexf_t *z, const complexf_t *target)
{
    float error;

    /* For small errors the imaginary part of the difference between the actual and the target
       positions is proportional to the phase error, for any particular target. However, the
       different amplitudes of the various target positions scale things. */
    error = z->im*target->re - z->re*target->im;

    s->v34_carrier_phase_rate += (int32_t) (s->carrier_track_i*error);
    s->carrier_phase += (int32_t) (s->carrier_track_p*error);
    //span_log(s->logging, SPAN_LOG_FLOW, "Rx - Im = %15.5f   f = %15.5f\n", error, dds_frequencyf(s->v34_carrier_phase_rate));
    //printf("XXX Im = %15.5f   f = %15.5f   %f %f %f %f (%f %f)\n", error, dds_frequencyf(s->v34_carrier_phase_rate), target->re, target->im, z->re, z->im, s->carrier_track_i, s->carrier_track_p);
}
/*- End of function --------------------------------------------------------*/

static __inline__ void put_bit(v34_rx_state_t *s, int bit)
{
    int out_bit;

    /* We need to strip the last part of the training - the test period of all 1s -
       before we let data go to the application. */
    if (s->training_stage == TRAINING_TX_STAGE_NORMAL_OPERATION_V34)
    {
        out_bit = descramble(s, bit);
        s->put_bit(s->put_bit_user_data, out_bit);
    }
    else if (s->training_stage == TRAINING_STAGE_TEST_ONES)
    {
        /* The bits during the final stage of training should be all ones. However,
           buggy modems mean you cannot rely on this. Therefore we don't bother
           testing for ones, but just rely on a constellation mismatch measurement. */
        out_bit = descramble(s, bit);
        //span_log(s->logging, SPAN_LOG_FLOW, "Rx - A 1 is really %d\n", out_bit);
    }
    /*endif*/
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

#if defined(SPANDSP_USE_FIXED_POINT)
#else
static void straight_line_fit(float *slope, float *intercept, const float x[], const float y[], int data_points)
{
    float sum_x;
    float sum_y;
    float sum_xy;
    float sum_x2;
    float slopex;
    int i;

    sum_x = 0.0f;
    sum_y = 0.0f;
    sum_xy = 0.0f;
    sum_x2 = 0.0f;
    for (i = 0;  i < data_points;  i++)
    {
        sum_x += x[i];
        sum_y += y[i];
        sum_xy += x[i]*y[i];
        sum_x2 += x[i]*x[i];
    }
    /*endfor*/
    slopex = (sum_xy - sum_x*sum_y/data_points)/(sum_x2 - sum_x*sum_x/data_points);
    if (slope)
        *slope = slopex;
    /*endif*/
    if (intercept)
        *intercept = (sum_y - slopex*sum_x)/data_points;
    /*endif*/
}
/*- End of function --------------------------------------------------------*/
#endif

static void slow_dft(complexf_t data[], int len)
{
    int i;
    int bin;
    float arg;
    complexf_t buf[len];

    for (i = 0;  i < len;  i++)
    {
        buf[i].re = data[i].re;
        buf[i].im = data[i].im;
    }
    /*endfor*/

    for (bin = 0;  bin <= len/2;  bin++)
    {
        data[bin].re =
        data[bin].im = 0.0;
        for (i = 0;  i < len;  i++)
        {
            arg = bin*2.0f*3.1415926535f*i/(float) len;
            data[bin].re -= buf[i].re*sinf(arg);
            data[bin].im += buf[i].re*cosf(arg);
        }
        /*endfor*/
    }
    /*endfor*/
}
/*- End of function --------------------------------------------------------*/

static int perform_l1_l2_analysis(v34_rx_state_t *s)
{
    /* Phase adjustments to compensate for the tones which are sent phase inverted */
    static const float adjust[25] =
    {
        0.0f,           /**/
        3.14159265f,    /* 300 */
        0.0f,           /**/
        0.0f,           /**/
        0.0f,           /**/
        42.0f,          /* Tone not sent */
        0.0f,           /* 1050 nominal line probe frequency */
        42.0f,          /* Tone not sent */
        0.0f,           /**/
        0.0f,           /**/
        3.14159265f,    /* 1650 */
        42.0f,          /* Tone not sent */
        0.0f,           /**/
        0.0f,           /**/
        3.14159265f,    /* 2250 */
        42.0f,          /* Tone not sent */
        0.0f,           /**/
        3.14159265f,    /* 2700 */
        0.0f,           /**/
        3.14159265f,    /* 3000 */
        3.14159265f,    /* 3150 */
        3.14159265f,    /* 3300 */
        3.14159265f,    /* 3450 */
        0.0f,           /**/
        0.0f            /**/
    };
    int i;
    int j;

    slow_dft(s->dft_buffer, LINE_PROBE_SAMPLES);
    /* Now resolve the analysis into gain and phase values for the bins which contain the tones */ 
    /* Base things around what happens at 1050Hz the first time through. */
    if (s->l1_l2_duration == 0)
        s->base_phase = atan2f(s->dft_buffer[21].im, s->dft_buffer[21].re);
    /*endif*/
    for (i = 0;  i < 25;  i++)
    {
        if (adjust[i] < 7.0f)
        {
            /* This tone should be present in the transmitted signal. */
            j = 3*(i + 1);
            s->l1_l2_gains[i] = sqrtf(s->dft_buffer[j].re*s->dft_buffer[j].re
                                    + s->dft_buffer[j].im*s->dft_buffer[j].im);
            s->l1_l2_phases[i] = fmodf(atan2f(s->dft_buffer[j].im, s->dft_buffer[j].re) - s->base_phase + adjust[i],
                                       3.14159265f);
        }
        else
        {
            /* This tone should not be present in the transmitted signal. */
            s->l1_l2_gains[i] = 0.0f;
            s->l1_l2_phases[i] = 0.0f;
        }
        /*endif*/
    }
    /*endfor*/
    for (i = 0;  i < 25;  i++)
    {
        V34_DEBUG_PRINTF("DFT %4d, %12.5f, %12.5f, %12.5f\n",
               i,
               (i + 1)*150.0f,
               s->l1_l2_gains[i],
               s->l1_l2_phases[i]);
        span_log(s->logging, SPAN_LOG_FLOW, "DFT %4d, %12.5f, %12.5f, %12.5f\n",
                 i,
                 (i + 1)*150.0f,
                 s->l1_l2_gains[i],
                 s->l1_l2_phases[i]);
    }
    /*endfor*/
    //straight_line_fit(&slope, &intercept, x, y, data_points);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void l1_l2_analysis_init(v34_rx_state_t *s)
{
    span_log(s->logging, SPAN_LOG_FLOW, "Rx - Expect L1/L2\n");
    s->dft_ptr = 0;
    s->base_phase = 42.0;
    s->l1_l2_duration = 0;
    s->current_demodulator = V34_MODULATION_L1_L2;
    s->stage = V34_RX_STAGE_L1_L2;
}
/*- End of function --------------------------------------------------------*/

static int l1_l2_analysis(v34_rx_state_t *s, const int16_t amp[], int len)
{
    int i;

    /* We need to work over whole cycles of the L1/L2 pattern, to avoid windowing and
       all its ills. One cycle takes 160/3 samples at 8000 samples/second, so we will
       process groups of 3 cycles, and run a Fourier transform every 160 samples (20ms).
       Since this is not a suitable length for an FFT we have to run a slow DFT. However,
       we don't do this for much of the time, so its not that big a deal. */
    for (i = 0;  i < len;  i++)
    {
        s->dft_buffer[s->dft_ptr].re = amp[i];
        s->dft_buffer[s->dft_ptr].im = 0.0f;
        if (++s->dft_ptr >= LINE_PROBE_SAMPLES)
        {
            /* We now have 160 samples, so process the 3 cycles we should have in the buffer. */
            perform_l1_l2_analysis(s);
            s->dft_ptr = 0;
            span_log(s->logging, SPAN_LOG_FLOW, "L1/L2 analysis x %d\n", s->l1_l2_duration);
            if (++s->l1_l2_duration > 20)
            {
                span_log(s->logging, SPAN_LOG_FLOW, "L1/L2 analysis done\n");
                s->received_event = V34_EVENT_L2_SEEN;
                s->current_demodulator = V34_MODULATION_TONES;
                if (s->duplex)
                {
                    s->stage = (s->calling_party)  ?  V34_RX_STAGE_TONE_A  :  V34_RX_STAGE_INFO1C;
                }
                else
                {
                    /* Look for the source's tone */
                    s->stage = (s->calling_party)  ?  V34_RX_STAGE_TONE_A  :  V34_RX_STAGE_TONE_B;
                    s->persistence1 = 0;
                    s->persistence2 = 0;
                }
                /*endif*/
            }
            /*endif*/
        }
        /*endif*/
    }
    /*endfor*/
    /* Also run this signal through the info analysis, so we pick up A or B tones */
    info_rx(s, amp, len);

    return 0;
}
/*- End of function --------------------------------------------------------*/

#define V34_CC_EQ_LEN       15
#define V34_CC_EQ_DELTA     (0.05f/V34_CC_EQ_LEN)

static void process_cc_half_baud(v34_rx_state_t *s, const complexf_t *sample)
{
    complexf_t y;
    complexf_t target;
    complexf_t err;
    complexf_t z;
    float gain;
    float v;
    int k;
    int i;
    int data_bits;
    mp_t mp;
    mph_t mph;
    uint32_t ang1;
    uint32_t ang2;
    uint32_t ang3;
    int bits[4];
    v34_state_t *t;

    /* This routine processes every half a baud, as we put things into the equalizer
       at the T/2 rate. This routine adapts the position of the half baud samples,
       which the caller takes. */
#if 0
    /* Add a sample to the equalizer's circular buffer, but don't calculate anything at this time. */
    s->eq_buf[s->eq_step] = *sample;
    s->eq_step = (s->eq_step + 1) & V34_EQUALIZER_MASK;
#endif

    if (!s->duplex  &&  s->cc_mode == V34_CC_RX_OFF)
    {
        /* Half-duplex, with the control channel off. The source is sending the primary
           channel, and the recipient is quiet. Hold the AGC, equalizer, carrier loop and
           symbol timing as they are, rather than let them wander on silence or noise, so
           they are still close when the recipient's control channel comes back. */
        return;
    }
    /*endif*/
    /* A T/2 spaced equalizer, which learns from QPSK decisions (V.34/10.2.4 sends every
       control channel signal as a point of the 4 point constellation, apart from PPh,
       whose 45 degree steps also land on it). An AGC keeps its input near unit power. */
    v = sample->re*sample->re + sample->im*sample->im;
    /* Fast attack, so the start of a signal after silence does not swamp the equalizer */
    s->cc_eq_power += (v - s->cc_eq_power)*((v > s->cc_eq_power)  ?  0.1f  :  0.005f);
    gain = (s->cc_eq_power > 1.0e-10f)  ?  1.0f/sqrtf(s->cc_eq_power)  :  1.0f;
    s->cc_eq_buf[s->cc_eq_step] = complex_setf(sample->re*gain, sample->im*gain);
    if (++s->cc_eq_step >= V34_CC_EQ_LEN)
        s->cc_eq_step = 0;
    /*endif*/

    if (!s->duplex  &&  (s->cc_mode == V34_CC_RX_WAIT_SH  ||  (s->cc_mode == V34_CC_RX_WAIT_PPH  &&  s->cc_hunt)))
    {
        /* After the primary channel the far end's symbol timing is new, and could be as
           much as half a symbol away from where we last sampled. Look for Sh on both
           half baud phases, with the equalizer as the last control channel left it, and
           take whichever phase finds it as the new symbol phase. */
        s->baud_half ^= 1;
        y = cc_eq_output(s);
        ang1 = arctan2(y.re, y.im);
        ang2 = arctan2(s->cc_half_last[s->baud_half].re, s->cc_half_last[s->baud_half].im);
        data_bits = (ang1 - ang2 + DDS_PHASE(45.0f)) >> 30;
        s->cc_half_last[s->baud_half] = y;
        if (s->baud_half == 0)
        {
            cc_symbol_sync(s);
            s->cc_symbols++;
            if (s->cc_mode == V34_CC_RX_WAIT_SH  &&  ++s->cc_wait_symbols >= 3*600  &&  s->half_duplex_source != V34_HALF_DUPLEX_SOURCE)
            {
                s->cc_wait_symbols = 0;
                /* V.34/12.6.2.4: no Sh within 3s of the end of the primary channel data */
                t = span_container_of(s, v34_state_t, rx);
                v34_tx_cc_retrain(t, "no Sh from the source after 3s");
                return;
            }
            /*endif*/
        }
        /*endif*/
        k = s->baud_half;
        if (s->hdx_p3_watch  &&  s->cc_mode == V34_CC_RX_WAIT_PPH)
        {
            /* V.34/12.3.3: 100ms of the recipient's tone instead of PPh */
            if (data_bits == 0  &&  s->cc_eq_power > 0.01f)
            {
                if (++s->hdx_tone_run[k] >= 60)
                {
                    hdx_recipient_tone_seen(s);
                    return;
                }
                /*endif*/
            }
            else
            {
                s->hdx_tone_run[k] = 0;
            }
            /*endif*/
        }
        /*endif*/
        /* Look for AC (repeated 180 degree steps) on this half */
        if (data_bits == 2  &&  s->cc_eq_power > 0.01f)
        {
            if (++s->cc_half_ac_count[k] == V34_CC_AC_SYMBOLS)
            {
                span_log(s->logging, SPAN_LOG_FLOW, "Rx - AC detected (half %d)\n", k);
                s->baud_half = 0;
                s->last_sample = y;
                s->cc_half_ac_count[0] = 0;
                s->cc_half_ac_count[1] = 0;
                t = span_container_of(s, v34_state_t, rx);
                v34_tx_cc_ac_detected(t);
                return;
            }
            /*endif*/
        }
        else
        {
            s->cc_half_ac_count[k] = 0;
        }
        /*endif*/
        /* Look for PPh on this half (V.34/12.6.1.3, 12.8) */
        memmove(&s->cc_half_hist[k][0], &s->cc_half_hist[k][1], 15);
        s->cc_half_hist[k][15] = data_bits;
        if (s->cc_eq_power > 0.01f  &&  cc_pph_match(s->cc_half_hist[k]))
        {
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - PPh detected (half %d)\n", k);
            s->baud_half = 0;
            s->last_sample = y;
            s->cc_eq_settle = 0;
            cc_pph_found(s);
            return;
        }
        /*endif*/
        if (s->cc_mode == V34_CC_RX_WAIT_SH  &&  cc_sh_search(s, s->baud_half, data_bits))
        {
            /* Make this the half on which we decide symbols */
            s->baud_half = 0;
            s->last_sample = y;
        }
        /*endif*/
        return;
    }
    /*endif*/

    /* On alternate insertions we have a whole baud and must process it. */
    if ((s->baud_half ^= 1))
        return;
    /*endif*/
    cc_symbol_sync(s);

    y = complex_setf(0.0f, 0.0f);
    for (i = 0;  i < V34_CC_EQ_LEN;  i++)
    {
        k = (s->cc_eq_step + i) % V34_CC_EQ_LEN;
        y.re += s->cc_eq_coeff[i].re*s->cc_eq_buf[k].re - s->cc_eq_coeff[i].im*s->cc_eq_buf[k].im;
        y.im += s->cc_eq_coeff[i].re*s->cc_eq_buf[k].im + s->cc_eq_coeff[i].im*s->cc_eq_buf[k].re;
    }
    /*endfor*/
    /* A phase locked loop puts the points on the 45 degree diagonals. It uses the 4th
       power of the point, which needs no decisions, so it cannot sit half way between
       two points, as decision directed adaptation can. */
    z = y;
    y.re = z.re*s->cc_rot.re - z.im*s->cc_rot.im;
    y.im = z.re*s->cc_rot.im + z.im*s->cc_rot.re;
    {
        complexf_t y2;
        float y4re;
        float y4im;
        float ph;

        y2.re = y.re*y.re - y.im*y.im;
        y2.im = 2.0f*y.re*y.im;
        y4re = y2.re*y2.re - y2.im*y2.im;
        y4im = 2.0f*y2.re*y2.im;
        /* For a point on a diagonal, y^4 is negative real */
        ph = atan2f(-y4im, -y4re)/4.0f;
        ph *= (s->cc_eq_settle > 8)  ?  0.05f  :  0.2f;
        y2 = s->cc_rot;
        s->cc_rot.re = y2.re*cosf(ph) + y2.im*sinf(ph);
        s->cc_rot.im = y2.im*cosf(ph) - y2.re*sinf(ph);
        /* Keep it a pure rotation, or rounding slowly scales the points */
        ph = sqrtf(s->cc_rot.re*s->cc_rot.re + s->cc_rot.im*s->cc_rot.im);
        if (ph > 0.0f)
        {
            s->cc_rot.re /= ph;
            s->cc_rot.im /= ph;
        }
        /*endif*/
    }
    /* Nearest point of the 4 point constellation, at unit magnitude */
    target.re = (y.re >= 0.0f)  ?  0.7071068f  :  -0.7071068f;
    target.im = (y.im >= 0.0f)  ?  0.7071068f  :  -0.7071068f;
    /* The error, turned back to the equalizer's own output */
    z.re = target.re - y.re;
    z.im = target.im - y.im;
    err.re = z.re*s->cc_rot.re + z.im*s->cc_rot.im;
    err.im = z.im*s->cc_rot.re - z.re*s->cc_rot.im;
    s->cc_eq_mse += (z.re*z.re + z.im*z.im - s->cc_eq_mse)*0.02f;
    if (!s->duplex  &&  s->mp_seen >= 2  &&  s->cc_eq_settle > 8  &&  y.re*y.re + y.im*y.im > 0.25f)
    {
        s->cc_err_acc += z.re*z.re + z.im*z.im;
        s->cc_err_n++;
    }
    /*endif*/
    /* Only adapt while there is a signal, and once the AGC has settled on it */
    if (s->cc_eq_power > s->cc_eq_power_max)
        s->cc_eq_power_max = s->cc_eq_power;
    else
        s->cc_eq_power_max *= 0.999f;
    /*endif*/
    /* The floor is about -48dBm0 */
    if (s->cc_eq_power > 0.1f*s->cc_eq_power_max  &&  s->cc_eq_power > 0.01f)
        s->cc_eq_settle++;
    else
        s->cc_eq_settle = 0;
    /*endif*/
    /* ALT starts as a run of 180 degree steps, which would pull the equalizer away from
       a good setting on a sloped line, so hold the equalizer while ALT is expected: after
       PPh or Sh, and outside an MPh, until E. */
    if (!s->duplex  &&  s->cc_mode == V34_CC_RX_RUN  &&  s->mp_seen < 2  &&  s->mp_count < 0)
        s->cc_eq_settle = (s->cc_eq_settle > 8)  ?  8  :  s->cc_eq_settle;
    /*endif*/
    for (i = 0;  s->cc_eq_settle > 8  &&  i < V34_CC_EQ_LEN;  i++)
    {
        k = (s->cc_eq_step + i) % V34_CC_EQ_LEN;
        /* coeff += mu.err.conj(x) */
        s->cc_eq_coeff[i].re += V34_CC_EQ_DELTA*(err.re*s->cc_eq_buf[k].re + err.im*s->cc_eq_buf[k].im);
        s->cc_eq_coeff[i].im += V34_CC_EQ_DELTA*(err.im*s->cc_eq_buf[k].re - err.re*s->cc_eq_buf[k].im);
    }
    /*endfor*/
    sample = &y;

    /* Slice the phase difference, to get a pair of data bits */
    ang1 = arctan2(sample->re, sample->im);
    ang2 = arctan2(s->last_sample.re, s->last_sample.im);
    ang3 = ang1 - ang2 + DDS_PHASE(45.0f);
    data_bits = ang3 >> 30;
    s->last_sample = *sample;
    s->cc_symbols++;

    if (!s->duplex  &&  s->hdx_p3_watch  &&  s->cc_mode == V34_CC_RX_WAIT_PPH)
    {
        /* V.34/12.3.3: 100ms of the recipient's tone (no phase changes) instead of PPh */
        if (data_bits == 0  &&  s->cc_eq_power > 0.01f)
        {
            if (++s->hdx_tone_run[0] >= 60)
            {
                hdx_recipient_tone_seen(s);
                return;
            }
            /*endif*/
        }
        else
        {
            s->hdx_tone_run[0] = 0;
        }
        /*endif*/
    }
    /*endif*/
    if (!s->duplex
        &&
        (s->cc_mode == V34_CC_RX_WAIT_PPH  ||  (s->cc_mode == V34_CC_RX_RUN  &&  s->mp_seen >= 2)))
    {
        /* Look for AC (V.34/12.8.2), which is a run of 180 degree steps */
        if (data_bits == 2  &&  s->cc_eq_power > 0.01f)
        {
            if (++s->cc_ac_count == V34_CC_AC_SYMBOLS)
            {
                span_log(s->logging, SPAN_LOG_FLOW, "Rx - AC detected\n");
                s->cc_ac_count = 0;
                t = span_container_of(s, v34_state_t, rx);
                v34_tx_cc_ac_detected(t);
                return;
            }
            /*endif*/
        }
        else
        {
            s->cc_ac_count = 0;
        }
        /*endif*/
    }
    /*endif*/
    if (!s->duplex)
    {
        switch (s->cc_mode)
        {
        case V34_CC_RX_OFF:
            return;
        case V34_CC_RX_WAIT_SH:
            return;
        case V34_CC_RX_RUN:
            /* Spot the end of the far end's control channel signal */
            if (s->cc_eq_power < 0.01f*s->cc_eq_power_max  ||  s->cc_eq_power < 0.01f)
            {
                if (++s->cc_quiet_count == 10)
                {
                    span_log(s->logging, SPAN_LOG_FLOW, "Rx - control channel signal down (MSE %.1fdB over %d symbols)\n", 10.0f*log10f(s->cc_err_acc/(s->cc_err_n + 1.0e-10f) + 1.0e-10f), s->cc_err_n);
                    s->cc_mode = V34_CC_RX_OFF;
                    s->put_bit(s->put_bit_user_data, SIG_STATUS_CARRIER_DOWN);
                    return;
                }
                /*endif*/
            }
            else
            {
                s->cc_quiet_count = 0;
            }
            /*endif*/
            break;
        default:
            break;
        }
        /*endswitch*/
    }
    /*endif*/
    if (!s->duplex  &&  s->cc_mode == V34_CC_RX_WAIT_PPH)
    {
        /* V.34/10.2.4.5: PPh is an 8 symbol sequence, sent 4 times. Its phase changes, in
           clockwise quarter turns (as data_bits counts them), repeat as 0, 3, 1, 0, 2, 1, 3, 2.
           Look for 2 whole periods of that, at any alignment. */
        memmove(&s->cc_hist[0], &s->cc_hist[1], 15);
        s->cc_hist[15] = data_bits;
        if (s->cc_symbols >= 16  &&  cc_pph_match(s->cc_hist))
        {
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - PPh detected\n");
            cc_pph_found(s);
        }
        /*endif*/
        return;
    }
    /*endif*/

    /* Descramble the data bits. */
    for (i = 0;  i < 2;  i++)
    {
        bits[i] = descramble(s, data_bits & 1);
        data_bits >>= 1;
    }
    /*endfor*/

    /* Scan for MP/MPh and HDLC messages. */
    for (i = 0;  i < 2;  i++)
    {
        s->bitstream = (s->bitstream << 1) | bits[i];
        if (s->mp_seen >= 2)
        {
            /* Real control channel data */
            s->put_bit(s->put_bit_user_data, bits[i]);
            continue;
        }
        /*endif*/
        if (s->mp_seen == 1  &&  !s->duplex  &&  !s->cc_e_after_sh)
        {
            /* ALT is alternating ones and zeros once descrambled. 64 in a row, after the far
               end's MPh, means it has gone back to ALT to wait for our MPh. Not in a
               resynchronisation (Sh, then ALT and E, with no MPh), where ALT is normal. */
            if (((s->bitstream ^ (s->bitstream >> 1)) & 1))
            {
                if (++s->alt_run == 64)
                {
                    v34_state_t *t;

                    s->alt_run = 0;
                    span_log(s->logging, SPAN_LOG_FLOW, "Rx - ALT after the far end's MPh\n");
                    t = span_container_of(s, v34_state_t, rx);
                    v34_tx_cc_far_alt_after_mph(t);
                }
                /*endif*/
            }
            else
            {
                s->alt_run = 0;
            }
            /*endif*/
        }
        /*endif*/
        if (s->mp_seen == 1
            &&
            ((s->bitstream & 0xFFFFF) == 0xFFFFF  ||  (s->cc_e_after_sh  &&  (s->bitstream & 0xFFFFFF) == 0x7E7E7E)))
        {
            if ((s->bitstream & 0xFFFFF) != 0xFFFFF)
                span_log(s->logging, SPAN_LOG_FLOW, "Rx - E missed, but HDLC flags follow\n");
            /*endif*/
            /* E is 20 consecutive ones, which signals the end of the MPh messages,
               and the start of actual user data */
            if (s->duplex)
            {
                /* TODO: start data reception */
            }
            else
            {
                span_log(s->logging, SPAN_LOG_FLOW, "Rx - E detected, control channel data follows\n");
                s->mp_seen = 2;
                s->cc_err_acc = 0.0f;
                s->cc_err_n = 0;
                s->put_bit(s->put_bit_user_data, SIG_STATUS_CARRIER_UP);
            }
            /*endif*/
        }
        else if ((s->bitstream & 0x7FFFE) == 0x7FFFC)
        {
            s->crc = 0xFFFF;
            s->bit_count = 0;
            s->mp_count = 17;
            /* Check the type bit, and set the expected length accordingly. */
            if (bits[i])
            {
                s->mp_len = 186 + 1;
                s->mp_and_fill_len = 186 + 1 + 1;
            }
            else
            {
                s->mp_len = 84 + 1;
                s->mp_and_fill_len = 84 + 3 + 1;
            }
            /*endif*/
        }
        /*endif*/
        if (s->mp_count >= 0)
        {
            s->mp_count++;
            /* Don't include the start bits in the CRC calculation. These occur every 16 bits of
               real data - i.e. every 17 bits, including the start bits themselves. */
            if (s->mp_count%17 != 0)
                s->crc = crc_itu16_bits(bits[i], 1, s->crc);
            /*endif*/
            s->bit_count++;
            if ((s->bit_count & 0x07) == 0)
                s->info_buf[(s->bit_count >> 3) - 1] = bit_reverse8(s->bitstream & 0xFF);
            /*endif*/
            if (s->mp_count >= s->mp_len)
            {
                if (s->mp_count == s->mp_len)
                {
                    /* This should be the end of the MPh message */
                    if (s->crc == 0)
                    {
                        if (s->duplex)
                        {
                            process_rx_mp(s, &mp, s->info_buf);
                            t = span_container_of(s, v34_state_t, rx);
                            if (mp.type == 1)
                            {
                                /* Set the precoder coefficients we are to use */
                                memcpy(&t->tx.precoder_coeffs, mp.precoder_coeffs, sizeof(t->tx.precoder_coeffs));
                            }
                            /*endif*/
                            switch (mp.trellis_size)
                            {
                            case V34_TRELLIS_16:
                                t->tx.conv_encode_table = v34_conv16_encode_table;
                                break;
                            case V34_TRELLIS_32:
                                t->tx.conv_encode_table = v34_conv32_encode_table;
                                break;
                            case V34_TRELLIS_64:
                                t->tx.conv_encode_table = v34_conv64_encode_table;
                                break;
                            default:
                                span_log(&t->logging, SPAN_LOG_FLOW, "Rx - Unexpected trellis size code %d\n", mp.trellis_size);
                                break;
                            }
                            /*endswitch*/
                        }
                        else
                        {
                            process_rx_mph(s, &mph, s->info_buf);
                            s->mph = mph;
                            t = span_container_of(s, v34_state_t, rx);
                            if (mph.type == 1)
                            {
                                /* Set the precoder coefficients we are to use */
                                memcpy(&t->tx.precoder_coeffs, mph.precoder_coeffs, sizeof(t->tx.precoder_coeffs));
                            }
                            /*endif*/
                            switch (mph.trellis_size)
                            {
                            case V34_TRELLIS_16:
                                t->tx.conv_encode_table = v34_conv16_encode_table;
                                break;
                            case V34_TRELLIS_32:
                                t->tx.conv_encode_table = v34_conv32_encode_table;
                                break;
                            case V34_TRELLIS_64:
                                t->tx.conv_encode_table = v34_conv64_encode_table;
                                break;
                            default:
                                span_log(&t->logging, SPAN_LOG_FLOW, "Rx - Unexpected trellis size code %d\n", mph.trellis_size);
                                break;
                            }
                            /*endswitch*/
                        }
                        /*endif*/
                        s->mp_seen = 1;
                    }
                    /*endif*/
                }
                /*endif*/
                /* Allow for the fill bits before ending the MP message */
                if (s->mp_count == s->mp_and_fill_len)
                    s->mp_count = -1;
                /*endif*/
            }
            /*endif*/
        }
        /*endif*/
    }
    /*endfor*/
}
/*- End of function --------------------------------------------------------*/

static complexf_t cc_eq_output(v34_rx_state_t *s)
{
    complexf_t y;
    complexf_t z;
    int i;
    int k;

    /* The control channel equalizer output, turned by the carrier phase correction */
    z = complex_setf(0.0f, 0.0f);
    for (i = 0;  i < V34_CC_EQ_LEN;  i++)
    {
        k = (s->cc_eq_step + i) % V34_CC_EQ_LEN;
        z.re += s->cc_eq_coeff[i].re*s->cc_eq_buf[k].re - s->cc_eq_coeff[i].im*s->cc_eq_buf[k].im;
        z.im += s->cc_eq_coeff[i].re*s->cc_eq_buf[k].im + s->cc_eq_coeff[i].im*s->cc_eq_buf[k].re;
    }
    /*endfor*/
    y.re = z.re*s->cc_rot.re - z.im*s->cc_rot.im;
    y.im = z.re*s->cc_rot.im + z.im*s->cc_rot.re;
    return y;
}
/*- End of function --------------------------------------------------------*/

static bool cc_pph_match(const uint8_t hist[16])
{
    /* V.34/10.2.4.5: PPh is an 8 symbol sequence, sent 4 times. Its phase changes, in
       clockwise quarter turns (as data_bits counts them), repeat as 0, 3, 1, 0, 2, 1, 3, 2.
       Look for 2 whole periods of that, at any alignment. */
    static const uint8_t pph_changes[8] = {0, 3, 1, 0, 2, 1, 3, 2};
    int j;
    int k;

    for (k = 0;  k < 8;  k++)
    {
        for (j = 0;  j < 16;  j++)
        {
            if (hist[j] != pph_changes[(j + k) & 7])
                break;
            /*endif*/
        }
        /*endfor*/
        if (j == 16)
            return true;
        /*endif*/
    }
    /*endfor*/
    return false;
}
/*- End of function --------------------------------------------------------*/

static void cc_pph_found(v34_rx_state_t *s)
{
    v34_state_t *t;

    s->cc_e_after_sh = false;
    s->cc_pph_seen = true;
    s->hdx_p3_watch = false;
    s->cc_hunt = false;
    s->cc_mode = V34_CC_RX_RUN;
    s->cc_quiet_count = 0;
    s->cc_ac_count = 0;
    s->mp_seen = 0;
    s->mp_count = -1;
    s->bitstream = 0;
    t = span_container_of(s, v34_state_t, rx);
    v34_tx_cc_pph_detected(t);
}
/*- End of function --------------------------------------------------------*/

void v34_rx_cc_listen_for_pph(v34_rx_state_t *s)
{
    /* V.34/12.6.1.3, 12.6.2.3, 12.8: look for PPh, then MPh. If the control channel
       receiver was not running, the far end's symbol timing is not known, so hunt on both
       half baud phases. */
    span_log(s->logging, SPAN_LOG_FLOW, "Rx - control channel receiver waiting for PPh\n");
    s->cc_hunt = (s->current_demodulator != V34_MODULATION_CC  ||  s->cc_mode == V34_CC_RX_WAIT_SH  ||  s->cc_mode == V34_CC_RX_OFF);
    if (s->current_demodulator != V34_MODULATION_CC)
    {
        s->cc_half_last[0] = complex_setf(0.0f, 0.0f);
        s->cc_half_last[1] = complex_setf(0.0f, 0.0f);
        s->cc_eq_power_max = 0.0f;
    }
    /*endif*/
    s->current_demodulator = V34_MODULATION_CC;
    s->cc_mode = V34_CC_RX_WAIT_PPH;
    s->cc_pph_seen = false;
    s->cc_sh_seen = false;
    s->cc_e_after_sh = false;
    s->cc_symbols = 0;
    s->cc_ac_count = 0;
    s->cc_half_ac_count[0] = 0;
    s->cc_half_ac_count[1] = 0;
    memset(s->cc_hist, 0xFF, sizeof(s->cc_hist));
    memset(s->cc_half_hist, 0xFF, sizeof(s->cc_half_hist));
    s->cc_quiet_count = 0;
    s->cc_eq_settle = 0;
    s->mp_seen = -1;
    s->mp_count = -1;
    s->bitstream = 0;
    s->bit_count = 0;
    s->pri_wait_samples = -1;
}
/*- End of function --------------------------------------------------------*/

static int cc_sh_search(v34_rx_state_t *s, int half, int change)
{
    v34_state_t *t;

    /* V.34/10.2.4.6: Sh alternates between two points 90 degrees apart, so its phase
       changes alternate between +90 and -90 degrees. Sh-bar is the same, shifted by 180
       degrees, so the change into Sh-bar shows as two changes in the same direction. */
    if ((change & 1)  &&  s->cc_eq_power > 0.01f)
    {
        if (change != s->cc_half_change[half])
        {
            s->cc_half_sh_count[half]++;
        }
        else if (s->cc_half_sh_count[half] >= 10)
        {
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - Sh and Sh-bar detected (%d symbols of Sh, half %d, MSE %.1fdB, other half %d)\n", s->cc_half_sh_count[half], half, 10.0f*log10f(s->cc_eq_mse + 1.0e-10f), s->cc_half_sh_count[half ^ 1]);
            s->cc_sh_seen = true;
            s->cc_mode = V34_CC_RX_RUN;
            s->cc_quiet_count = 0;
            /* Let the carrier loop pull in quickly before the equalizer adapts again */
            s->cc_eq_settle = 0;
            /* E follows ALT. ALT never looks like HDLC flags, so if a bit error hides E,
               flags in the data which follows will do. */
            s->mp_seen = 1;
            s->cc_e_after_sh = true;
            s->mp_count = -1;
            s->bitstream = 0;
            t = span_container_of(s, v34_state_t, rx);
            v34_tx_cc_sh_detected(t);
            return true;
        }
        else
        {
            s->cc_half_sh_count[half] = 0;
        }
        /*endif*/
    }
    else
    {
        s->cc_half_sh_count[half] = 0;
    }
    /*endif*/
    s->cc_half_change[half] = change;
    return false;
}
/*- End of function --------------------------------------------------------*/

void v34_rx_cc_off(v34_rx_state_t *s)
{
    /* The control channel receiver keeps running, but passes nothing on */
    span_log(s->logging, SPAN_LOG_FLOW, "Rx - control channel receiver off (MSE %.1fdB over %d symbols)\n", 10.0f*log10f(s->cc_err_acc/(s->cc_err_n + 1.0e-10f) + 1.0e-10f), s->cc_err_n);
    s->cc_mode = V34_CC_RX_OFF;
}
/*- End of function --------------------------------------------------------*/

void v34_rx_cc_resync(v34_rx_state_t *s)
{
    /* V.34/12.6: look for Sh and Sh-bar, then E. The equalizer and symbol timing carry on
       from the last time the control channel was received. */
    span_log(s->logging, SPAN_LOG_FLOW, "Rx - control channel receiver waiting for Sh\n");
    s->current_demodulator = V34_MODULATION_CC;
    s->cc_mode = V34_CC_RX_WAIT_SH;
    s->cc_hunt = false;
    s->cc_wait_symbols = 0;
    s->cc_err_acc = 0.0f;
    s->cc_err_n = 0;
    s->cc_half_ac_count[0] = 0;
    s->cc_half_ac_count[1] = 0;
    memset(s->cc_half_hist, 0xFF, sizeof(s->cc_half_hist));
    s->pri_wait_samples = -1;
    s->cc_sh_seen = false;
    s->cc_half_sh_count[0] = 0;
    s->cc_half_sh_count[1] = 0;
    s->cc_half_change[0] = -1;
    s->cc_half_change[1] = -1;
    s->cc_half_last[0] = complex_setf(0.0f, 0.0f);
    s->cc_half_last[1] = complex_setf(0.0f, 0.0f);
    s->cc_quiet_count = 0;
    s->cc_eq_settle = 0;
    s->cc_eq_power_max = 0.0f;
    s->mp_seen = -1;
    s->mp_count = -1;
    s->bitstream = 0;
    s->bit_count = 0;
}
/*- End of function --------------------------------------------------------*/

void v34_rx_primary_resync_start(v34_rx_state_t *s)
{
    /* V.34/12.5.2: look for S and S-bar, then retrain with PP, then B1 and the data. The
       source's symbol timing is new, so the equalizer starts afresh, as in phase 3, and
       PP trains it. */
    span_log(s->logging, SPAN_LOG_FLOW, "Rx - primary channel resynchronisation\n");
    s->cc_mode = V34_CC_RX_OFF;
    s->pri_resync = true;
    s->carrier_drop_pending = 0;
    s->pri_gap_check = 0;
    s->pri_gap_failed = false;
    s->pri_wait_samples = 0;
    s->pri_put_step = s->pri_half_baud_step;
    s->pri_half = 0;
    s->signal_present = false;
    s->pri_eq_delta_save = 0.0f;
    s->pri_eq_delta_base = 0.0f;
    s->pri_in_power = 0.0f;
    pri_eq_reset(s);
    s->current_demodulator = V34_MODULATION_V34;
    pri_restart_s_search(s);
}
/*- End of function --------------------------------------------------------*/

void v34_rx_cc_start(v34_rx_state_t *s)
{
    int i;

    /* Start the control channel receiver (V.34/10.2.4), at 600 baud on the far end's
       control channel carrier */
    span_log(s->logging, SPAN_LOG_FLOW, "Rx - control channel receiver started\n");
    s->current_demodulator = V34_MODULATION_CC;
    s->cc_err_acc = 0.0f;
    s->cc_err_n = 0;
    s->carrier_phase = 0;
    s->agc_scaling = 0.0017f/V34_RX_PULSESHAPER_GAIN;
    for (i = 0;  i < V34_RX_FILTER_STEPS;  i++)
        s->rrc_filter[i] = 0;
    /*endfor*/
    s->rrc_filter_step = 0;
    s->eq_put_step = RX_PULSESHAPER_2400_COEFF_SETS*40/(3*2) - 1;
    s->baud_half = 0;
    for (i = 0;  i < 2;  i++)
    {
        s->cc_ted.symbol_sync_low[i] = 0;
        s->cc_ted.symbol_sync_high[i] = 0;
        s->cc_ted.symbol_sync_dc_filter[i] = 0;
    }
    /*endfor*/
    s->cc_ted.baud_phase = 0;
    s->last_sample = complex_setf(1.0f, 0.0f);
    memset(s->cc_eq_coeff, 0, sizeof(s->cc_eq_coeff));
    memset(s->cc_eq_buf, 0, sizeof(s->cc_eq_buf));
    /* The newest sample is at the end of the buffer. The start tap must be a whole number
       of symbols (an even number of taps) older than the newest sample, which is the one
       taken at the symbol instant. */
    s->cc_eq_coeff[V34_CC_EQ_LEN - 1 - 6] = complex_setf(1.0f, 0.0f);
    s->cc_eq_step = 0;
    s->cc_rot = complex_setf(1.0f, 0.0f);
    s->cc_eq_power = 0.0f;
    s->cc_eq_power_max = 0.0f;
    s->cc_eq_settle = 0;
    s->cc_eq_mse = 1.0f;
    s->cc_pph_seen = false;
    s->cc_mode = V34_CC_RX_WAIT_PPH;
    s->cc_hunt = false;
    s->cc_e_after_sh = false;
    s->cc_ac_count = 0;
    s->pri_wait_samples = -1;
    s->cc_sh_seen = false;
    s->cc_quiet_count = 0;
    s->cc_symbols = 0;
    memset(s->cc_hist, 0xFF, sizeof(s->cc_hist));
    s->mp_seen = -1;
    s->mp_count = -1;
    s->bitstream = 0;
    s->bit_count = 0;
    s->scramble_reg = 0;
}
/*- End of function --------------------------------------------------------*/

static int cc_rx(v34_rx_state_t *s, const int16_t amp[], int len)
{
    int i;
    int step;
#if defined(SPANDSP_USE_FIXED_POINT)
    complexi16_t z;
    complexi16_t zz;
    complexi16_t sample;
#else
    complexf_t z;
    complexf_t zz;
    complexf_t sample;
#endif
    float ii;
    float qq;
    float v;

    step = 6;
    for (i = 0;  i < len;  i++)
    {
        s->rrc_filter[s->rrc_filter_step] = amp[i];
        if (++s->rrc_filter_step >= V34_RX_FILTER_STEPS)
            s->rrc_filter_step = 0;
        /*endif*/

        //if ((power = signal_detect(s, amp[i])) == 0)
        //    continue;
        ///*endif*/
        //if (s->training_stage == TRAINING_STAGE_PARKED)
        //    continue;
        ///*endif*/
        /* Only spend effort processing this data if the modem is not
           parked, after training failure. */
        s->eq_put_step -= RX_PULSESHAPER_2400_COEFF_SETS;
        step = -s->eq_put_step;
        if (step > RX_PULSESHAPER_2400_COEFF_SETS - 1)
            step = RX_PULSESHAPER_2400_COEFF_SETS - 1;
        /*endif*/
        while (step < 0)
            step += RX_PULSESHAPER_2400_COEFF_SETS;
        /*endwhile*/
        if (s->calling_party)
        {
#if defined(SPANDSP_USE_FIXED_POINT)
            ii = vec_circular_dot_prodi16(s->rrc_filter, rx_pulseshaper_2400_re[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
#else
            ii = vec_circular_dot_prodf(s->rrc_filter, rx_pulseshaper_2400_re[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
#endif
        }
        else
        {
#if defined(SPANDSP_USE_FIXED_POINT)
            ii = vec_circular_dot_prodi16(s->rrc_filter, rx_pulseshaper_1200_re[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
#else
            ii = vec_circular_dot_prodf(s->rrc_filter, rx_pulseshaper_1200_re[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
#endif
        }
        /*endif*/
#if defined(SPANDSP_USE_FIXED_POINT)
        //sample.re = (ii*(int32_t) s->agc_scaling) >> 15;
        sample.re = ii*s->agc_scaling;
#else
        sample.re = ii*s->agc_scaling;
#endif
        /* Symbol timing synchronisation band edge filters */
        /* Low Nyquist band edge filter */
        v = s->cc_ted.symbol_sync_low[0]*s->cc_ted.low_band_edge_coeff[0] + s->cc_ted.symbol_sync_low[1]*s->cc_ted.low_band_edge_coeff[1] + sample.re;
        s->cc_ted.symbol_sync_low[1] = s->cc_ted.symbol_sync_low[0];
        s->cc_ted.symbol_sync_low[0] = v;
        /* High Nyquist band edge filter */
        v = s->cc_ted.symbol_sync_high[0]*s->cc_ted.high_band_edge_coeff[0] + s->cc_ted.symbol_sync_high[1]*s->cc_ted.high_band_edge_coeff[1] + sample.re;
        s->cc_ted.symbol_sync_high[1] = s->cc_ted.symbol_sync_high[0];
        s->cc_ted.symbol_sync_high[0] = v;

        /* Put things into the equalization buffer at T/2 rate. The symbol synchcronisation
           will fiddle the step to align this with the symbols. */
        if (s->eq_put_step <= 0)
        {
            /* Only AGC until we have locked down the setting. */
            //if (s->agc_scaling_save == 0.0f)
#if defined(SPANDSP_USE_FIXED_POINT)
            //s->agc_scaling = saturate16(((int32_t) (1024.0f*FP_SCALE(2.17f)))/fixed_sqrt32(power));
#else
            //s->agc_scaling = (FP_SCALE(2.17f)/RX_PULSESHAPER_GAIN)/fixed_sqrt32(power);
#endif
            s->eq_put_step += RX_PULSESHAPER_2400_COEFF_SETS*40/(3*2);
            if (s->calling_party)
            {
#if defined(SPANDSP_USE_FIXED_POINT)
                qq = vec_circular_dot_prodi16(s->rrc_filter, rx_pulseshaper_2400_im[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
#else
                qq = vec_circular_dot_prodf(s->rrc_filter, rx_pulseshaper_2400_im[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
#endif
            }
            else
            {
#if defined(SPANDSP_USE_FIXED_POINT)
                qq = vec_circular_dot_prodi16(s->rrc_filter, rx_pulseshaper_1200_im[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
#else
                qq = vec_circular_dot_prodf(s->rrc_filter, rx_pulseshaper_1200_im[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
#endif
            }
            /*endif*/
#if defined(SPANDSP_USE_FIXED_POINT)
            //sample.im = (qq*(int32_t) s->agc_scaling) >> 15;
            sample.im = qq*s->agc_scaling;
            z = dds_lookup_complexi16(s->carrier_phase);
#else
            sample.im = qq*s->agc_scaling;
            z = dds_lookup_complexf(s->carrier_phase);
#endif
            zz.re = sample.re*z.re - sample.im*z.im;
            zz.im = -sample.re*z.im - sample.im*z.re;
            process_cc_half_baud(s, &zz);

            //angle = arctan2(zz.im, zz.re);
            //printf("XYX1 %10.5f %10.5f\n", atan2(zz.re, zz.im), sqrt(zz.re*zz.re + zz.im*zz.im));
        }
        /*endif*/
#if defined(SPANDSP_USE_FIXED_POINT)
        dds_advance(&s->carrier_phase, s->cc_carrier_phase_rate);
#else
        dds_advancef(&s->carrier_phase, s->cc_carrier_phase_rate);
#endif
    }
    /*endfor*/
    return 0;
}
/*- End of function --------------------------------------------------------*/

/* Primary channel receiver for start-up phases 3 and 4 (V.34/10.1.3, 11.3 and 11.4).
   The front end is a polyphase band pass filter (the V.34 receive pulse shapers),
   followed by demodulation to baseband, a T/2 fractionally spaced equalizer, and
   symbol decisions. Equalizer outputs are normalised so the training constellation
   points (S, PP, TRN, J, MP, E) have unit magnitude. */

/* T/2 steps, in units of 1/(V34_RX_PULSESHAPER_COEFF_SETS*7) of a sample, for each symbol rate.
   The symbol rates are 2400*N/D, so a half symbol is 8000*D/(2*2400*N) samples. */
static const int pri_half_baud_steps[6] =
{
    2240,       /* 2400 */
    1960,       /* 2400*8/7 */
    1920,       /* 2400*7/6 */
    1792,       /* 2400*5/4 */
    1680,       /* 2400*4/3 */
    1568        /* 2400*10/7 */
};
#define PRI_STEP_UNITS          (V34_RX_PULSESHAPER_COEFF_SETS*7)
#define PRI_EQ_DELTA            0.25f
#define PRI_EQ_FINE_FACTOR      0.125f
#define PRI_TRN_FINE_SYMBOLS    128
#define PRI_S_DETECT_SYMBOLS    32
#define PRI_TRN_MIN_SYMBOLS     64

static const char *pri_stage_to_str(int stage)
{
    switch (stage)
    {
    case V34_PRI_RX_IDLE:
        return "idle";
    case V34_PRI_RX_WAIT_S:
        return "wait S";
    case V34_PRI_RX_S:
        return "S";
    case V34_PRI_RX_S_BAR:
        return "S-bar";
    case V34_PRI_RX_PP:
        return "PP";
    case V34_PRI_RX_TRN:
        return "TRN";
    case V34_PRI_RX_DIFF:
        return "diff";
    case V34_PRI_RX_WAIT_QUIET:
        return "wait quiet";
    case V34_PRI_RX_DATA:
        return "data";
    }
    /*endswitch*/
    return "???";
}
/*- End of function --------------------------------------------------------*/

/* Point 0 of the quarter superconstellation, rotated clockwise by q*90 degrees, at unit magnitude. */
static __inline__ complexf_t pri_quadrant_point(int q)
{
    static const complexf_t pts[4] =
    {
        { 0.70710678f,  0.70710678f},
        { 0.70710678f, -0.70710678f},
        {-0.70710678f, -0.70710678f},
        {-0.70710678f,  0.70710678f}
    };

    return pts[q & 3];
}
/*- End of function --------------------------------------------------------*/

static __inline__ int pri_quadrant(const complexf_t *z)
{
    if (z->re >= 0.0f)
        return (z->im >= 0.0f)  ?  0  :  1;
    /*endif*/
    return (z->im >= 0.0f)  ?  3  :  2;
}
/*- End of function --------------------------------------------------------*/

/* Decide a received training point. For the 4 point constellation q is the clockwise
   rotation of point 0 and p is 0. For the 16 point constellation (V.34/10.1.3.8) p
   selects one of points 0 to 3 of the quarter superconstellation, and q is the clockwise
   rotation applied to it. The 16 point constellation is scaled to unit average power. */
static complexf_t pri_decide(v34_rx_state_t *s, const complexf_t *z, int *q, int *p)
{
    static const complexf_t quarter[4] =
    {
        { 0.31622777f,  0.31622777f},
        {-0.94868330f,  0.31622777f},
        { 0.31622777f, -0.94868330f},
        {-0.94868330f, -0.94868330f}
    };
    complexf_t t;
    complexf_t best_t;
    float d;
    float best;
    int i;
    int j;

    if (!s->pri_trn16)
    {
        *q = pri_quadrant(z);
        *p = 0;
        return pri_quadrant_point(*q);
    }
    /*endif*/
    best = 1.0e30f;
    best_t = quarter[0];
    *q = 0;
    *p = 0;
    for (i = 0;  i < 4;  i++)
    {
        t = quarter[i];
        for (j = 0;  j < 4;  j++)
        {
            d = (z->re - t.re)*(z->re - t.re) + (z->im - t.im)*(z->im - t.im);
            if (d < best)
            {
                best = d;
                best_t = t;
                *q = j;
                *p = i;
            }
            /*endif*/
            /* Rotate clockwise by 90 degrees */
            t = complex_setf(t.im, -t.re);
        }
        /*endfor*/
    }
    /*endfor*/
    return best_t;
}
/*- End of function --------------------------------------------------------*/

/* V.34/10.1.3.6 */
static complexf_t pri_pp_point(int i)
{
    int k;
    int l;
    float ph;

    i %= 48;
    k = i >> 2;
    l = i & 3;
    if (k%3 == 1)
        ph = (float) M_PI*(k*l + 4)/6.0f;
    else
        ph = (float) M_PI*(k*l)/6.0f;
    /*endif*/
    return complex_setf(cosf(ph), sinf(ph));
}
/*- End of function --------------------------------------------------------*/

/* V.34/10.1.3.7: S alternates point 0 and point 0 rotated counterclockwise by 90 degrees.
   S-bar alternates point 0 rotated by 180 degrees and by 270 degrees. */
static __inline__ complexf_t pri_s_point(int n, int bar)
{
    static const complexf_t pts[4] =
    {
        { 0.70710678f,  0.70710678f},
        {-0.70710678f,  0.70710678f},
        {-0.70710678f, -0.70710678f},
        { 0.70710678f, -0.70710678f}
    };

    return pts[(n & 1) + ((bar)  ?  2  :  0)];
}
/*- End of function --------------------------------------------------------*/

static __inline__ complexf_t pri_mul_conj(const complexf_t *x, const complexf_t *y)
{
    /* x*conj(y) */
    return complex_setf(x->re*y->re + x->im*y->im, x->im*y->re - x->re*y->im);
}
/*- End of function --------------------------------------------------------*/

static __inline__ int pri_descramble(v34_rx_state_t *s, uint32_t *reg, int in_bit)
{
    int out_bit;

    out_bit = (in_bit ^ (*reg >> s->scrambler_tap) ^ (*reg >> (23 - 1))) & 1;
    *reg = (*reg << 1) | in_bit;
    return out_bit;
}
/*- End of function --------------------------------------------------------*/

static void pri_eq_reset(v34_rx_state_t *s)
{
    cvec_zerof(s->pri_eq_coeff, V34_PRI_EQ_LEN);
    s->pri_eq_coeff[V34_PRI_EQ_PRE_LEN] = complex_setf(1.0f, 0.0f);
    cvec_zerof(s->pri_eq_buf, V34_PRI_EQ_BUF_MASK + 1);
    s->pri_eq_step = 0;
    s->pri_eq_delta = 0.0f;
}
/*- End of function --------------------------------------------------------*/

static complexf_t pri_eq_get(v34_rx_state_t *s)
{
    int i;
    int p;
    complexf_t z;
    complexf_t z1;

    z = complex_setf(0.0f, 0.0f);
    p = s->pri_eq_step - 1;
    for (i = 0;  i < V34_PRI_EQ_LEN;  i++)
    {
        z1 = complex_mulf(&s->pri_eq_coeff[i], &s->pri_eq_buf[(p - i) & V34_PRI_EQ_BUF_MASK]);
        z = complex_addf(&z, &z1);
    }
    /*endfor*/
    return z;
}
/*- End of function --------------------------------------------------------*/

static float pri_eq_tune(v34_rx_state_t *s, const complexf_t *z, const complexf_t *target)
{
    int i;
    int p;
    complexf_t ez;
    complexf_t z1;
    float err;

    ez = complex_subf(target, z);
    err = ez.re*ez.re + ez.im*ez.im;
    ez.re *= s->pri_eq_delta;
    ez.im *= s->pri_eq_delta;
    p = s->pri_eq_step - 1;
    for (i = 0;  i < V34_PRI_EQ_LEN;  i++)
    {
        z1 = complex_conjf(&s->pri_eq_buf[(p - i) & V34_PRI_EQ_BUF_MASK]);
        z1 = complex_mulf(&ez, &z1);
        s->pri_eq_coeff[i] = complex_addf(&s->pri_eq_coeff[i], &z1);
    }
    /*endfor*/
    return err;
}
/*- End of function --------------------------------------------------------*/

static void pri_ls_reset(v34_rx_state_t *s)
{
    memset(s->pri_ls_r, 0, sizeof(s->pri_ls_r));
    memset(s->pri_ls_b, 0, sizeof(s->pri_ls_b));
    s->pri_ls_d2 = 0.0f;
    s->pri_ls_n = 0;
}
/*- End of function --------------------------------------------------------*/

static void pri_ls_accumulate(v34_rx_state_t *s, int sym)
{
    complexf_t x[V34_PRI_EQ_LEN];
    complexf_t cx;
    complexf_t target;
    int i;
    int j;
    int p;

    /* The equalizer output is y = sum(c[i]*x[i]), with x[i] the T/2 samples, newest first.
       Minimising sum(|y - d|^2) gives R.c = b, with R = sum(conj(x).x^T) and b = sum(conj(x).d). */
    p = s->pri_pp_sym_idx[sym];
    for (i = 0;  i < V34_PRI_EQ_LEN;  i++)
        x[i] = (p - i >= 0)  ?  s->pri_pp_samples[p - i]  :  complex_setf(0.0f, 0.0f);
    /*endfor*/
    target = pri_pp_point(sym);
    for (i = 0;  i < V34_PRI_EQ_LEN;  i++)
    {
        cx = complex_conjf(&x[i]);
        for (j = 0;  j < V34_PRI_EQ_LEN;  j++)
        {
            s->pri_ls_r[i][j].re += cx.re*x[j].re - cx.im*x[j].im;
            s->pri_ls_r[i][j].im += cx.re*x[j].im + cx.im*x[j].re;
        }
        /*endfor*/
        s->pri_ls_b[i].re += cx.re*target.re - cx.im*target.im;
        s->pri_ls_b[i].im += cx.re*target.im + cx.im*target.re;
    }
    /*endfor*/
    s->pri_ls_d2 += target.re*target.re + target.im*target.im;
    s->pri_ls_n++;
}
/*- End of function --------------------------------------------------------*/

static int pri_ls_solve(v34_rx_state_t *s)
{
    complexf_t a[V34_PRI_EQ_LEN][V34_PRI_EQ_LEN + 1];
    complexf_t t;
    complexf_t f;
    float load;
    float m;
    float best;
    int n;
    int i;
    int j;
    int k;
    int piv;

    /* Solve R.c = b by Gaussian elimination with partial pivoting. A little diagonal
       loading keeps things sane if the signal does not excite every tap. */
    n = V34_PRI_EQ_LEN;
    load = 0.0f;
    for (i = 0;  i < n;  i++)
        load += s->pri_ls_r[i][i].re;
    /*endfor*/
    load = 1.0e-4f*load/n + 1.0e-20f;
    for (i = 0;  i < n;  i++)
    {
        for (j = 0;  j < n;  j++)
            a[i][j] = s->pri_ls_r[i][j];
        /*endfor*/
        a[i][i].re += load;
        a[i][n] = s->pri_ls_b[i];
    }
    /*endfor*/
    for (k = 0;  k < n;  k++)
    {
        piv = k;
        best = 0.0f;
        for (i = k;  i < n;  i++)
        {
            m = a[i][k].re*a[i][k].re + a[i][k].im*a[i][k].im;
            if (m > best)
            {
                best = m;
                piv = i;
            }
            /*endif*/
        }
        /*endfor*/
        if (best <= 0.0f)
            return -1;
        /*endif*/
        if (piv != k)
        {
            for (j = k;  j <= n;  j++)
            {
                t = a[k][j];
                a[k][j] = a[piv][j];
                a[piv][j] = t;
            }
            /*endfor*/
        }
        /*endif*/
        /* f = 1/a[k][k] */
        f = complex_setf(a[k][k].re/best, -a[k][k].im/best);
        for (i = k + 1;  i < n;  i++)
        {
            t = complex_mulf(&a[i][k], &f);
            for (j = k;  j <= n;  j++)
            {
                a[i][j].re -= t.re*a[k][j].re - t.im*a[k][j].im;
                a[i][j].im -= t.re*a[k][j].im + t.im*a[k][j].re;
            }
            /*endfor*/
        }
        /*endfor*/
    }
    /*endfor*/
    for (i = n - 1;  i >= 0;  i--)
    {
        t = a[i][n];
        for (j = i + 1;  j < n;  j++)
        {
            t.re -= a[i][j].re*s->pri_eq_coeff[j].re - a[i][j].im*s->pri_eq_coeff[j].im;
            t.im -= a[i][j].re*s->pri_eq_coeff[j].im + a[i][j].im*s->pri_eq_coeff[j].re;
        }
        /*endfor*/
        m = a[i][i].re*a[i][i].re + a[i][i].im*a[i][i].im;
        f = complex_setf(a[i][i].re/m, -a[i][i].im/m);
        s->pri_eq_coeff[i] = complex_mulf(&t, &f);
    }
    /*endfor*/
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void pri_track_carrier(v34_rx_state_t *s, const complexf_t *z, const complexf_t *target)
{
    float error;

    /* The imaginary part of z*conj(target) is proportional to the phase error, for small errors */
    error = z->im*target->re - z->re*target->im;
    s->v34_carrier_phase_rate += (int32_t) (s->carrier_track_i*error);
    s->carrier_phase += (int32_t) (s->carrier_track_p*error);
}
/*- End of function --------------------------------------------------------*/

static void pri_set_stage(v34_rx_state_t *s, int stage)
{
    s->pri_cand_n = 0;
    s->pri_shadow_reg = 0;
    span_log(s->logging, SPAN_LOG_FLOW, "Rx - primary channel phase %d: %s -> %s\n", s->pri_phase, pri_stage_to_str(s->pri_stage), pri_stage_to_str(stage));
    s->pri_stage = stage;
    s->pri_count = 0;
    /* A gap, its guard and its check belong to the stage they started in */
    s->carrier_drop_pending = 0;
    s->pri_gap_check = 0;
    s->pri_gap_failed = false;
}
/*- End of function --------------------------------------------------------*/

static void pri_restart_s_search(v34_rx_state_t *s)
{
    int i;

    for (i = 0;  i < 2;  i++)
    {
        cvec_zerof(s->pri_hist[i], V34_PRI_HISTORY);
        s->pri_hist_ptr[i] = 0;
        s->pri_s_metric[i] = 0.0f;
        s->pri_s_count[i] = 0;
    }
    /*endfor*/
    s->pri_quiet_count = 0;
    pri_set_stage(s, V34_PRI_RX_WAIT_S);
}
/*- End of function --------------------------------------------------------*/

/* Check the start bits, then the CRC, of an MP sequence of len bits (to the end of the
   CRC). The CRC covers everything except the frame sync, start bits and fill bits, so
   it covers each 16 bit block after a start bit. Returns the CRC remainder, which is
   zero for a good MP, or 0xFFFFFFFF if a start bit is wrong. */
static uint32_t pri_mp_check(const uint8_t bits[], int len)
{
    uint16_t crc;
    int i;
    int crc_start;

    crc_start = len - 16;
    for (i = 17;  i < crc_start;  i += 17)
    {
        if (bits[i] != 0)
            return 0xFFFFFFFF;
        /*endif*/
    }
    /*endfor*/
    crc = 0xFFFF;
    for (i = 18;  i < crc_start;  i++)
    {
        if ((i % 17) == 0)
            continue;
        /*endif*/
        crc = crc_itu16_bits(bits[i], 1, crc);
    }
    /*endfor*/
    for (i = crc_start;  i < len;  i++)
        crc = crc_itu16_bits(bits[i], 1, crc);
    /*endfor*/
    return crc;
}
/*- End of function --------------------------------------------------------*/

static void pri_mp_bit(v34_rx_state_t *s, int bit)
{
    int i;
    uint32_t crc;
    uint8_t buf[25];

    if (s->pri_mp_bit_count == 0)
    {
        /* Hunt for the frame sync (17 ones) and the following start bit */
        if (bit == 0  &&  s->pri_ones_run >= 17)
        {
            for (i = 0;  i < 17;  i++)
                s->pri_mp_bits[i] = 1;
            /*endfor*/
            s->pri_mp_bits[17] = 0;
            s->pri_mp_bit_count = 18;
            s->pri_mp_len = 0;
        }
        /*endif*/
        return;
    }
    /*endif*/
    s->pri_mp_bits[s->pri_mp_bit_count++] = (uint8_t) bit;
    if (s->pri_mp_bit_count == 19)
    {
        /* We now have the type bit, so we know the length (to the end of the CRC) */
        s->pri_mp_len = (s->pri_mp_bits[18])  ?  187  :  85;
        return;
    }
    /*endif*/
    if (s->pri_mp_len == 0  ||  s->pri_mp_bit_count < s->pri_mp_len)
        return;
    /*endif*/
    if ((crc = pri_mp_check(s->pri_mp_bits, s->pri_mp_len)) == 0xFFFFFFFF)
    {
        span_log(s->logging, SPAN_LOG_FLOW, "Rx - MP start bit is not zero\n");
        s->pri_mp_bit_count = 0;
        return;
    }
    /*endif*/
    span_log(s->logging, SPAN_LOG_FLOW, "Rx - MP type %d, CRC result 0x%x\n", s->pri_mp_bits[18], crc);
    if (crc == 0)
    {
        memset(buf, 0, sizeof(buf));
        for (i = 18;  i < s->pri_mp_len;  i++)
        {
            if (s->pri_mp_bits[i])
                buf[(i - 18) >> 3] |= (1 << ((i - 18) & 7));
            /*endif*/
        }
        /*endfor*/
        process_rx_mp(s, &s->mp, buf);
        s->pri_events |= V34_PRI_EVENT_MP;
        if (s->mp.mp_acknowledged)
            s->pri_events |= V34_PRI_EVENT_MP_DASHED;
        /*endif*/
    }
    /*endif*/
    s->pri_mp_bit_count = 0;
}
/*- End of function --------------------------------------------------------*/

static void pri_data_start(v34_rx_state_t *s)
{
    int tx_code;
    int rx_code;

    if (s->duplex)
    {
        v34_choose_data_rates(&s->local_mp, &s->mp, s->calling_party, &tx_code, &rx_code);
    }
    else
    {
        /* V.34/12.4.1.3. Our MPh says how the source must send to us. */
        s->hdx_rate_in_use = v34_choose_hdx_rate(&s->local_mph, &s->mph);
#if defined(V34_TEST_HOOKS)
        {
            /* Offline replay of a recorded call: the recording holds the far end's pages at
               the rates the recorded receiver asked for, not the rates this one asks for.
               V34_REPLAY_RATES="8,6,4,..." gives the rate code of each page in turn. */
            static int replay_page = 0;
            const char *r;
            int k;

            if ((r = getenv("V34_REPLAY_RATES")))
            {
                for (k = 0;  k < replay_page  &&  r;  k++)
                {
                    if ((r = strchr(r, ',')))
                        r++;
                    /*endif*/
                }
                /*endfor*/
                if (r  &&  atoi(r) > 0)
                {
                    span_log(s->logging, SPAN_LOG_FLOW, "Rx - replay: page %d at the recorded %dbps (this receiver chose %dbps)\n", replay_page, 2400*atoi(r), 2400*s->hdx_rate_in_use);
                    s->hdx_rate_in_use = atoi(r);
                }
                /*endif*/
                replay_page++;
            }
            /*endif*/
        }
#endif
        rx_code = 2*s->hdx_rate_in_use - 2;
        v34_mph_to_mp(&s->local_mph, &s->local_mp);
    }
    /*endif*/
    /* Our MP told the far end which constellation shaping to use */
    v34_set_working_parameters(&s->parms, s->baud_rate, rx_code, s->local_mp.expanded_shaping);
    if (s->parms.b <= 0)
    {
        span_log(s->logging, SPAN_LOG_WARNING, "Rx - no valid data rate (code %d) at this symbol rate\n", rx_code);
        pri_set_stage(s, V34_PRI_RX_IDLE);
        return;
    }
    /*endif*/
    s->data_energy = v34_data_constellation_power(&s->parms);
    s->data_scale = sqrtf(s->data_energy);
    /* Our MP told the far end which precoder and non-linear encoder to use */
    s->data_nl = s->local_mp.use_non_linear_encoder;
    span_log(s->logging,
             SPAN_LOG_FLOW,
             "Rx - B1 expected, %dbps, b %d, k %d, q %d, m %d, p %d, j %d, r %d, scale %f\n",
             s->parms.bit_rate,
             s->parms.b,
             s->parms.k,
             s->parms.q,
             s->parms.m,
             s->parms.p,
             s->parms.j,
             s->parms.r,
             s->data_scale);
    /* V.34/10.1.3.1: B1 starts with the scrambler, trellis encoder, differential encoder
       and precoder all at zero */
    s->scramble_reg = 0;
    memset(s->x, 0, sizeof(s->x));
    memset(s->xt, 0, sizeof(s->xt));
    if (s->local_mp.type == 1)
        memcpy(s->h, s->local_mp.precoder_coeffs, sizeof(s->h));
    else
        memset(s->h, 0, sizeof(s->h));
    /*endif*/
    memset(s->ww, 0, sizeof(s->ww));
    memset(s->data_xq, 0, sizeof(s->data_xq));
    /* Our MP told the far end which trellis code to use */
    viterbi_init(&s->viterbi, s->local_mp.trellis_size);
    s->vit_in_4d = 0;
    s->vit_v0_index = 2*(s->parms.j - 1);
    s->s_bit_cnt = 0;
    s->aux_bit_cnt = 0;
    s->step_2d = 0;
    /* B1 has the bit inversions of the last data frame of a superframe */
    s->data_frame = 0;
    s->super_frame = s->parms.j - 1;
    s->v0_pattern = 2*(s->parms.j - 1);
    s->data_sym_count = 0;
    s->b1_active = true;
    s->b1_bits = 0;
    s->b1_errors = 0;
    s->data_symbols = 0;
    s->data_bits = 0;
    s->data_mse = 0.0f;
    s->pri_gap_check = 0;
    s->pri_gap_failed = false;
    s->pri_gap_seen = false;
    s->pri_data_power_ref = power_meter_current(&s->power);
    s->pri_ones_count = 0;
    s->pri_ones_squelch = false;
    pri_set_stage(s, V34_PRI_RX_DATA);
}
/*- End of function --------------------------------------------------------*/

static __inline__ float slice_odd(float x)
{
    /* The nearest odd integer */
    return 2.0f*floorf(0.5f*x) + 1.0f;
}
/*- End of function --------------------------------------------------------*/

/* The non-linear projection function of V.34/9.7, for a point of energy e */
static __inline__ float nl_phi(float e, float average_energy)
{
    float zeta;

    zeta = 0.3125f*e/average_energy;
    return 1.0f + zeta/6.0f + zeta*zeta/120.0f;
}
/*- End of function --------------------------------------------------------*/

static float pri_eq_delay(v34_rx_state_t *s)
{
    complexf_t num;
    complexf_t den;
    float mag;
    int i;

    /* The equalizer's group delay at the middle of the band (baseband 0Hz), in T/2 taps:
       Re(sum(i*c[i])/sum(c[i])), which is -d(phase)/d(omega) of its response there. When
       the far end's symbols slide by d taps, the equalizer's response is multiplied by
       exp(-j.omega.d), so this moves by d, whatever the shape of the line. It is linear in
       the taps, so it moves smoothly as the timing slides between taps. The energy
       centroid used before did not: it swung by 2 or 3 taps each time the timing passed
       half way between two taps, so the per-page fit read the clock offset wrongly,
       sometimes with the wrong sign. */
    num = complex_setf(0.0f, 0.0f);
    den = complex_setf(0.0f, 0.0f);
    for (i = 0;  i < V34_PRI_EQ_LEN;  i++)
    {
        num.re += i*s->pri_eq_coeff[i].re;
        num.im += i*s->pri_eq_coeff[i].im;
        den.re += s->pri_eq_coeff[i].re;
        den.im += s->pri_eq_coeff[i].im;
    }
    /*endfor*/
    mag = den.re*den.re + den.im*den.im;
    if (mag < 1.0e-6f)
        return -1.0f;
    /*endif*/
    return (num.re*den.re + num.im*den.im)/mag;
}
/*- End of function --------------------------------------------------------*/

static void pri_timing_update(v34_rx_state_t *s)
{
    float c;
    float x;

    /* Symbol timing for the data. Two real modems' clocks differ, so the far end's
       symbols slide past our sampling, and the equalizer's taps slide with them. Within
       a page the equalizer follows. Over the page, fit a line to its delay, and at the
       end of the page take the slope off the clock offset, which then corrects the
       sampling all the time, training included, for later pages.
       Closing a loop inside the page, through the equalizer's adaptation, goes unstable
       on a noisy line, where that adaptation is slow. */
    if (s->data_symbols < 300  ||  (s->data_symbols % 500) != 0)
        return;
    /*endif*/
    if (s->data_symbols == 500)
    {
        s->pri_fit_n = 0;
        s->pri_fit_x = 0.0f;
        s->pri_fit_y = 0.0f;
        s->pri_fit_xx = 0.0f;
        s->pri_fit_xy = 0.0f;
    }
    /*endif*/
    if ((c = pri_eq_delay(s)) < 0.0f)
        return;
    /*endif*/
    x = s->data_symbols/1000.0f;
    s->pri_fit_n++;
    s->pri_fit_x += x;
    s->pri_fit_y += c;
    s->pri_fit_xx += x*x;
    s->pri_fit_xy += x*c;
}
/*- End of function --------------------------------------------------------*/

static void pri_timing_page_end(v34_rx_state_t *s)
{
    float d;
    float slope;

    /* At least 5000 symbols, for a fair line */
    if (s->duplex  ||  s->pri_fit_n < 10)
        return;
    /*endif*/
    if (s->b1_failed)
    {
        /* The page did not lock on, so its drift is not the far end's clock */
        span_log(s->logging, SPAN_LOG_FLOW, "Rx - B1 failed, so this page's drift is not used for the clock offset\n");
        s->pri_fit_n = 0;
        return;
    }
    /*endif*/
    d = s->pri_fit_n*s->pri_fit_xx - s->pri_fit_x*s->pri_fit_x;
    if (d <= 0.0f)
        return;
    /*endif*/
    /* T/2 taps per 1000 symbols, so per symbol */
    slope = (s->pri_fit_n*s->pri_fit_xy - s->pri_fit_x*s->pri_fit_y)/d/1000.0f;
    if (s->pri_timing_pages > 0  &&  fabsf(slope*0.5e6f) > 30.0f)
    {
        /* Once the offset has been learned, a page that seems to drift by more than 30ppm
           is far more likely a poor fit (a bad resynchronisation) than the far end's
           clock moving. Leave the offset as it is. */
        span_log(s->logging, SPAN_LOG_FLOW, "Rx - equalizer drift %.1fppm over the page is too much to trust. Clock offset stays %.1fppm\n", slope*0.5e6f, s->pri_timing_freq*0.5e6f);
        s->pri_fit_n = 0;
        return;
    }
    /*endif*/
    s->pri_timing_pages++;
    /* The equalizer's delay follows the drift closely (85ppm of 100ppm seen on a first
       page, while the equalizer was still settling), so take the drift as seen. Later
       pages close in on the offset. */
    s->pri_timing_freq += slope;
    /* No more than 200ppm. V.34 asks for 100ppm, at each end. */
    if (s->pri_timing_freq > 4.0e-4f)
        s->pri_timing_freq = 4.0e-4f;
    else if (s->pri_timing_freq < -4.0e-4f)
        s->pri_timing_freq = -4.0e-4f;
    /*endif*/
    span_log(s->logging, SPAN_LOG_FLOW, "Rx - equalizer drift %.1fppm over the page. Clock offset now %.1fppm\n", slope*0.5e6f, s->pri_timing_freq*0.5e6f);
    s->pri_fit_n = 0;
}
/*- End of function --------------------------------------------------------*/

static void pri_data_symbol(v34_rx_state_t *s, const complexf_t *z)
{
    complexf_t target;
    complexf_t err;
    complexf_t g;
    complexf_t pp;
    complexi32_t sum;
    complexi16_t pq;
    float gx;
    float gy;
    float phi;
    float zeta;
    float r;
    float rr;
    int i;

    g = complex_setf(z->re*s->data_scale, z->im*s->data_scale);
    if (s->data_nl)
    {
        /* Undo the non-linear encoder. The received radius is r' = r.phi(r^2), so solve
           for r by Newton's method. Simple iteration converges too slowly for the
           large points that precoding can give. */
        rr = sqrtf(g.re*g.re + g.im*g.im);
        if (rr > 0.0f)
        {
            r = rr;
            for (i = 0;  i < 10;  i++)
            {
                zeta = 0.3125f*r*r/s->data_energy;
                phi = 1.0f + zeta/6.0f + zeta*zeta/120.0f;
                /* d(r.phi)/dr = phi + 2.zeta.(1/6 + zeta/60) */
                r -= (r*phi - rr)/(phi + 2.0f*zeta*(1.0f/6.0f + zeta/60.0f));
            }
            /*endfor*/
            g.re *= r/rr;
            g.im *= r/rr;
        }
        /*endif*/
    }
    /*endif*/
    /* Keep wild points (e.g. when the signal is lost) inside the Q9.7 range */
    if (fabsf(g.re) > 250.0f)
        g.re = copysignf(250.0f, g.re);
    /*endif*/
    if (fabsf(g.im) > 250.0f)
        g.im = copysignf(250.0f, g.im);
    /*endif*/
    /* With precoding, x(n) = y(n) - p(n), where y(n) is on the odd integer grid and p(n) is
       filtered from the previous x (V.34/9.6.2). Slice y, and take the decision for x from
       that. p(n) is worked out from our decided x exactly as the transmitter does it, in
       Q9.7 with the same rounding, so with correct decisions it is exactly the transmitter's
       p(n). Working it out in floating point, or from the received x, lets small errors
       build up through the strong feedback of large precoder coefficients. */
    sum = complex_seti32(0, 0);
    for (i = 0;  i < 3;  i++)
    {
        sum.re += ((int32_t) s->data_xq[i].re*s->h[i].re - (int32_t) s->data_xq[i].im*s->h[i].im);
        sum.im += ((int32_t) s->data_xq[i].re*s->h[i].im + (int32_t) s->data_xq[i].im*s->h[i].re);
    }
    /*endfor*/
    pq.re = (abs(sum.re) + 0x01FFF) >> 14;
    if (sum.re < 0)
        pq.re = -pq.re;
    /*endif*/
    pq.im = (abs(sum.im) + 0x01FFF) >> 14;
    if (sum.im < 0)
        pq.im = -pq.im;
    /*endif*/
    pp = complex_setf(pq.re/128.0f, pq.im/128.0f);
    gx = slice_odd(g.re + pp.re);
    gy = slice_odd(g.im + pp.im);
    s->data_xq[2] = s->data_xq[1];
    s->data_xq[1] = s->data_xq[0];
    s->data_xq[0].re = saturate16((int32_t) gx*128 - pq.re);
    s->data_xq[0].im = saturate16((int32_t) gy*128 - pq.im);
    gx = s->data_xq[0].re/128.0f;
    gy = s->data_xq[0].im/128.0f;
    phi = (s->data_nl)  ?  nl_phi(gx*gx + gy*gy, s->data_energy)  :  1.0f;
    target = complex_setf(gx*phi/s->data_scale, gy*phi/s->data_scale);
    err = complex_subf(&target, z);
    /* Not while riding through a gap in the data: the gap would lower the rate asked for
       next, and adapting to it would pull the equalizer and the carrier off the signal */
    if (s->carrier_drop_pending == 0)
    {
        if (s->pri_gap_check > 0)
        {
            s->pri_gap_err += err.re*err.re + err.im*err.im;
            if (--s->pri_gap_check == 0
                &&
                s->pri_gap_err/V34_PRI_GAP_CHECK_SYMBOLS > 4.0f*s->data_mse)
            {
                span_log(s->logging,
                         SPAN_LOG_FLOW,
                         "Rx - the data did not come back after the gap (MSE %.1fdB, %.1fdB before), so it ends\n",
                         10.0f*log10f(s->pri_gap_err/V34_PRI_GAP_CHECK_SYMBOLS + 1.0e-10f),
                         10.0f*log10f(s->data_mse + 1.0e-10f));
                s->pri_gap_failed = true;
            }
            /*endif*/
        }
        else
        {
            s->data_mse += ((err.re*err.re + err.im*err.im) - s->data_mse)*0.01f;
        }
        /*endif*/
        pri_eq_tune(s, z, &target);
        pri_track_carrier(s, z, &target);
    }
    /*endif*/
#if defined(V34_BYPASS_VITERBI)
    s->data_syms[2*s->data_sym_count] = (int16_t) gx << 7;
    s->data_syms[2*s->data_sym_count + 1] = (int16_t) gy << 7;
#else
    /* The Viterbi decoder takes the unsliced point, in Q9.7 */
    s->data_syms[2*s->data_sym_count] = (int16_t) lrintf(g.re*128.0f);
    s->data_syms[2*s->data_sym_count + 1] = (int16_t) lrintf(g.im*128.0f);
#endif
    if (++s->data_sym_count >= 8)
    {
        v34_put_mapping_frame(s, s->data_syms);
        s->data_sym_count = 0;
    }
    /*endif*/
    if ((++s->data_symbols % 10000) == 0)
    {
        span_log(s->logging,
                 SPAN_LOG_FLOW,
                 "Rx - data, %d symbols, %d bits, MSE %.2fdB\n",
                 s->data_symbols,
                 s->data_bits,
                 10.0f*log10f(s->data_mse + 1.0e-10f));
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void pri_diff_bit(v34_rx_state_t *s, int bit)
{
    uint16_t pattern;

    s->pri_bit_history = (s->pri_bit_history << 1) | bit;
    if (bit)
        s->pri_ones_run++;
    /*endif*/
    pattern = s->pri_bit_history & 0xFFFF;
    if (s->pri_phase == 3)
    {
        /* Table 18 and 19/V.34. The left-most bit is first in time. */
        if (pattern == 0x0991  ||  pattern == 0x0D91)
        {
            if (!(s->pri_events & V34_PRI_EVENT_J))
                span_log(s->logging, SPAN_LOG_FLOW, "Rx - J received (%d point TRN requested)\n", (pattern == 0x0991)  ?  4  :  16);
            /*endif*/
            s->pri_events |= V34_PRI_EVENT_J;
            /* This tells us the constellation we must use for TRN, MP and E in phase 4 */
            s->pri_j16 = (pattern == 0x0D91);
            if (s->calling_party)
            {
                /* The answer modem will continue sending J until it sees our S to S-bar
                   transition. Then it goes quiet, and starts phase 4 with S and S-bar
                   (V.34/11.3.1.2.4 and 11.4.1.2.1). Look for that S now, rather than
                   relying on detecting the silence, which noise may hide. */
                s->pri_phase = 4;
                s->pri_events &= ~V34_PRI_EVENT_S_BAR;
                pri_restart_s_search(s);
            }
            /*endif*/
        }
        else if (pattern == 0xF991  &&  (s->pri_events & V34_PRI_EVENT_J))
        {
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - J' received\n");
            s->pri_events |= V34_PRI_EVENT_J_DASHED;
            /* TRN follows immediately, with the scrambler reset to zero */
            s->pri_phase = 4;
            s->pri_trn16 = s->pri_request_trn16;
            s->scramble_reg = 0;
            pri_set_stage(s, V34_PRI_RX_TRN);
            s->pri_trn_bits = 0;
            s->pri_trn_errors = 0;
        }
        /*endif*/
    }
    else
    {
        pri_mp_bit(s, bit);
        if (s->pri_ones_run >= 20  &&  (s->pri_events & V34_PRI_EVENT_MP)  &&  !(s->pri_events & V34_PRI_EVENT_E))
        {
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - E received\n");
            s->pri_events |= V34_PRI_EVENT_E;
            /* B1 starts with the next symbol */
            if (s->duplex)
                pri_data_start(s);
            /*endif*/
        }
        /*endif*/
    }
    /*endif*/
    if (!bit)
        s->pri_ones_run = 0;
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void pri_s_search(v34_rx_state_t *s, int half, const complexf_t *z)
{
    complexf_t p1;
    complexf_t p2;
    complexf_t d1;
    complexf_t d2;
    complexf_t r;
    complexf_t t;
    complexf_t zz;
    float m1;
    float m2;
    float inst;
    float e;
    int ptr;
    int i;
    int n;

    ptr = s->pri_hist_ptr[half];
    p1 = s->pri_hist[half][(ptr - 1) & (V34_PRI_HISTORY - 1)];
    p2 = s->pri_hist[half][(ptr - 2) & (V34_PRI_HISTORY - 1)];
    s->pri_hist[half][ptr] = *z;
    s->pri_hist_ptr[half] = (ptr + 1) & (V34_PRI_HISTORY - 1);
    d1 = pri_mul_conj(z, &p1);
    d2 = pri_mul_conj(z, &p2);
    m1 = sqrtf((z->re*z->re + z->im*z->im)*(p1.re*p1.re + p1.im*p1.im)) + 1.0e-20f;
    m2 = sqrtf((z->re*z->re + z->im*z->im)*(p2.re*p2.re + p2.im*p2.im)) + 1.0e-20f;
    if (s->pri_stage == V34_PRI_RX_WAIT_S)
    {
        /* For S, successive symbols differ by +-90 degrees, and alternate symbols are the same */
        inst = fabsf(d1.im)/m1;
        if (d2.re/m2 < inst)
            inst = d2.re/m2;
        /*endif*/
        s->pri_s_metric[half] += (inst - s->pri_s_metric[half])*0.1f;
        /* Before the equalizer has trained, line distortion holds the metric for a
           clean S below 1. On a band limited line at 3200 baud (line model 3) it sat at
           0.77 all through S, so 0.8 never saw it. The other half symbol and the tones
           before S read near 0 or below, and 32 symbols in a row are still needed. */
        if (s->signal_present  &&  s->pri_s_metric[half] > 0.65f)
        {
            if (++s->pri_s_count[half] >= PRI_S_DETECT_SYMBOLS
                &&
                s->pri_s_metric[half] >= s->pri_s_metric[half ^ 1])
            {
                s->pri_sym_half = half;
                span_log(s->logging, SPAN_LOG_FLOW, "Rx - S detected (half %d, metrics %.3f %.3f)\n", half, s->pri_s_metric[0], s->pri_s_metric[1]);
                pri_set_stage(s, V34_PRI_RX_S);
            }
            /*endif*/
        }
        else
        {
            s->pri_s_count[half] = 0;
        }
        /*endif*/
        return;
    }
    /*endif*/
    /* We are in S, looking for the S to S-bar transition, which shows as two
       consecutive symbols reversed with respect to the ones two symbols earlier. */
    if (half != s->pri_sym_half)
        return;
    /*endif*/
    if (++s->pri_count > 2000)
    {
        span_log(s->logging, SPAN_LOG_FLOW, "Rx - S-bar not found\n");
        pri_restart_s_search(s);
        return;
    }
    /*endif*/
    if (d2.re/m2 < -0.5f)
    {
        if (++s->pri_s_count[half] < 2)
            return;
        /*endif*/
        /* This is the second symbol of S-bar. Use the recent history, whose content we
           now know exactly, to correct the gain and phase of the equalizer. */
        r = complex_setf(0.0f, 0.0f);
        e = 0.0f;
        n = 24;
        for (i = 0;  i < n;  i++)
        {
            /* i = 0 is the current symbol, which is S-bar symbol 1 */
            zz = s->pri_hist[half][(s->pri_hist_ptr[half] - 1 - i) & (V34_PRI_HISTORY - 1)];
            if (i <= 1)
                t = pri_s_point(1 - i, true);
            else
                t = pri_s_point(1 - i, false);
            /*endif*/
            d1 = pri_mul_conj(&zz, &t);
            r = complex_addf(&r, &d1);
            e += 1.0f;
        }
        /*endfor*/
        r.re /= e;
        r.im /= e;
        /* Scale the equalizer by 1/r */
        e = r.re*r.re + r.im*r.im;
        if (e > 0.0f)
        {
            t = complex_setf(r.re/e, -r.im/e);
            for (i = 0;  i < V34_PRI_EQ_LEN;  i++)
                s->pri_eq_coeff[i] = complex_mulf(&s->pri_eq_coeff[i], &t);
            /*endfor*/
            /* Normalised LMS step, for the power at the equalizer input */
            s->pri_eq_delta = PRI_EQ_DELTA/(V34_PRI_EQ_LEN*s->pri_in_power + 1.0e-20f);
            s->pri_eq_delta_base = s->pri_eq_delta;
        }
        /*endif*/
        span_log(s->logging, SPAN_LOG_FLOW, "Rx - S to S-bar transition (gain %.4f, phase %.1f deg)\n", sqrtf(e), atan2f(r.im, r.re)*180.0f/(float) M_PI);
        s->pri_events |= V34_PRI_EVENT_S_BAR;
        s->pri_pp_sample_count = 0;
        s->pri_pp_extra = 0;
        pri_set_stage(s, V34_PRI_RX_S_BAR);
        s->pri_count = 2;
        s->pri_mse = 0.0f;
        s->pri_mse_recent = 1.0f;
        s->pri_mse_count = 0;
        return;
    }
    /*endif*/
    s->pri_s_count[half] = 0;
}
/*- End of function --------------------------------------------------------*/

static void pri_pp_train(v34_rx_state_t *s)
{
    complexf_t best_coeff[V34_PRI_EQ_LEN];
    complexf_t r_save[V34_PRI_EQ_LEN][V34_PRI_EQ_LEN];
    float e2;
    float best_e2;
    int best_k;
    int k;
    int n;
    int i;

    /* PP is periodic, with period 48. Find the least squares equalizer for each of the
       48 possible alignments of the sequence with our symbol count, and keep the best.
       This protects against an S to S-bar transition detected a few symbols out. Only
       the middle of PP is used, so a misalignment does not pull in other signals. */
    pri_ls_reset(s);
    for (n = 48;  n < 240;  n++)
        pri_ls_accumulate(s, n);
    /*endfor*/
    memcpy(r_save, s->pri_ls_r, sizeof(r_save));
    best_e2 = 1.0e30f;
    best_k = 0;
    for (k = 0;  k < 48;  k++)
    {
        /* R does not depend on the alignment. Only b does. */
        memset(s->pri_ls_b, 0, sizeof(s->pri_ls_b));
        for (n = 48;  n < 240;  n++)
        {
            complexf_t x;
            complexf_t t;
            int p;

            p = s->pri_pp_sym_idx[n];
            t = pri_pp_point(n + k);
            for (i = 0;  i < V34_PRI_EQ_LEN;  i++)
            {
                x = (p - i >= 0)  ?  s->pri_pp_samples[p - i]  :  complex_setf(0.0f, 0.0f);
                s->pri_ls_b[i].re += x.re*t.re + x.im*t.im;
                s->pri_ls_b[i].im += x.re*t.im - x.im*t.re;
            }
            /*endfor*/
        }
        /*endfor*/
        memcpy(s->pri_ls_r, r_save, sizeof(r_save));
        if (pri_ls_solve(s))
            continue;
        /*endif*/
        /* At the optimum the residual is d2 - Re(b^H.c) */
        e2 = s->pri_ls_d2;
        for (i = 0;  i < V34_PRI_EQ_LEN;  i++)
            e2 -= s->pri_ls_b[i].re*s->pri_eq_coeff[i].re + s->pri_ls_b[i].im*s->pri_eq_coeff[i].im;
        /*endfor*/
        if (e2 < best_e2)
        {
            best_e2 = e2;
            best_k = k;
            memcpy(best_coeff, s->pri_eq_coeff, sizeof(best_coeff));
        }
        /*endif*/
    }
    /*endfor*/
    if (best_e2 >= 1.0e30f)
    {
        /* No solution, so leave the equalizer as it is and let TRN train it. Assume
           the alignment we already have, not one left from an earlier page. */
        span_log(s->logging, SPAN_LOG_FLOW, "Rx - PP least squares equalizer failed\n");
        s->pri_pp_align = 0;
        return;
    }
    /*endif*/
    memcpy(s->pri_eq_coeff, best_coeff, sizeof(best_coeff));
    /* Our symbol n is PP symbol n + best_k. Take the alignment closest to what we expected. */
    k = (best_k >= 24)  ?  best_k - 48  :  best_k;
    s->pri_pp_extra = (k < 0)  ?  -k  :  0;
    s->pri_pp_align = k;
    span_log(s->logging, SPAN_LOG_FLOW, "Rx - PP least squares equalizer, alignment %d, MSE %.2fdB\n", k, 10.0f*log10f(best_e2/s->pri_ls_n + 1.0e-10f));
}
/*- End of function --------------------------------------------------------*/

static void pri_symbol(v34_rx_state_t *s, const complexf_t *z)
{
    complexf_t target;
    uint8_t cand_bits[V34_PRI_CAND_BITS];
    bool accept;
    int i;
    int j;
    int k;
    int n;
    int nb;
    int ii;
    int bit;
    int pq;
    int q;
    int dq;
    float err;

    switch (s->pri_stage)
    {
    case V34_PRI_RX_S_BAR:
        target = pri_s_point(s->pri_count, true);
        err = pri_eq_tune(s, z, &target);
        pri_track_carrier(s, z, &target);
        if (++s->pri_count >= 16)
        {
            /* In phase 4 TRN, MP and E use the constellation size we asked for in our J */
            s->pri_trn16 = (s->pri_phase == 4  ||  !s->duplex)  ?  s->pri_request_trn16  :  false;
            if (s->pri_phase == 3)
            {
                pri_set_stage(s, V34_PRI_RX_PP);
            }
            else
            {
                s->scramble_reg = 0;
                s->pri_trn_bits = 0;
                s->pri_trn_errors = 0;
                pri_set_stage(s, V34_PRI_RX_TRN);
            }
            /*endif*/
            s->pri_mse = 0.0f;
            s->pri_mse_recent = 1.0f;
            s->pri_mse_count = 0;
        }
        /*endif*/
        break;
    case V34_PRI_RX_PP:
        if (s->pri_count < 288)
            s->pri_pp_sym_idx[s->pri_count] = s->pri_pp_sample_count - 1;
        /*endif*/
        target = pri_pp_point(s->pri_count);
        err = target.re - z->re;
        err = err*err + (target.im - z->im)*(target.im - z->im);
        if (s->pri_count >= 240  &&  s->pri_count < 288)
        {
            s->pri_mse += err;
            s->pri_mse_count++;
        }
        /*endif*/
        if (++s->pri_count == 288  &&  !s->pri_resync)
        {
            span_log(s->logging, SPAN_LOG_FLOW, "Rx - PP done, MSE over last 48 symbols before training %.2fdB\n", 10.0f*log10f(s->pri_mse/s->pri_mse_count + 1.0e-10f));
            pri_pp_train(s);
        }
        /*endif*/
        if (s->pri_resync)
        {
            /* V.34/12.5: B1 follows PP straight away, so train before PP ends, and
               start B1 exactly where PP ends, at whichever alignment training found. */
            if (s->pri_count == 240)
            {
                pri_pp_train(s);
                s->pri_pp_end = 288 - s->pri_pp_align;
            }
            /*endif*/
            if (s->pri_count > 240  &&  s->pri_count >= s->pri_pp_end)
            {
                s->pri_resync = false;
                pri_data_start(s);
            }
            /*endif*/
            break;
        }
        /*endif*/
        if (s->pri_count >= 288 + s->pri_pp_extra)
        {
            s->scramble_reg = 0;
            s->pri_trn_bits = 0;
            s->pri_trn_errors = 0;
            s->pri_mse = 0.0f;
            s->pri_mse_recent = 1.0f;
            s->pri_mse_count = 0;
            s->pri_data_power_ref = power_meter_current(&s->power);
            pri_set_stage(s, V34_PRI_RX_TRN);
        }
        /*endif*/
        break;
    case V34_PRI_RX_TRN:
        target = pri_decide(s, z, &q, &pq);
        /* Once the equalizer has settled, use a smaller step, to reduce the noise the
           adaptation itself adds */
        if (s->pri_count == PRI_TRN_FINE_SYMBOLS)
            s->pri_eq_delta = s->pri_eq_delta_base*PRI_EQ_FINE_FACTOR;
        /*endif*/
        if (s->carrier_drop_pending == 0)
        {
            err = pri_eq_tune(s, z, &target);
            pri_track_carrier(s, z, &target);
            s->pri_mse += err;
            s->pri_mse_count++;
            s->pri_mse_recent += (err - s->pri_mse_recent)*0.02f;
        }
        /*endif*/
        nb = (s->pri_trn16)  ?  4  :  2;
        dq = (q - s->pri_last_quadrant) & 3;
        s->pri_last_quadrant = q;
        if (!s->duplex)
        {
            /* V.34/12.3.2.3: in half-duplex mode TRN lasts for the time set in INFOh, and
               the control channel follows. There is no J or MP to look for. */
            ii = q | (pq << 2);
            for (k = 0;  k < nb;  k++)
            {
                bit = pri_descramble(s, &s->scramble_reg, (ii >> k) & 1);
                if (s->pri_count >= 12  &&  s->carrier_drop_pending == 0)
                {
                    s->pri_trn_bits++;
                    s->pri_trn_errors += !bit;
                }
                /*endif*/
            }
            /*endfor*/
            /* Stop a few symbols early, as the last ones are cut short when the source
               modem stops sending */
            if (++s->pri_count >= s->pri_hdx_trn_symbols - 4  &&  s->pri_count >= 64)
            {
                span_log(s->logging, SPAN_LOG_FLOW,
                         "Rx - TRN received, %d symbols, %d/%d bit errors, MSE %.2fdB (recent %.2fdB)\n",
                         s->pri_count,
                         s->pri_trn_errors,
                         s->pri_trn_bits,
                         10.0f*log10f(s->pri_mse/(s->pri_mse_count + 1.0e-10f) + 1.0e-10f),
                         10.0f*log10f(s->pri_mse_recent + 1.0e-10f));
                s->pri_events |= V34_PRI_EVENT_TRN_DONE;
                {
                    bool bad;

                    /* V.34/12.3.3: TRN not satisfactorily received. More than 1 bit in 10
                       wrong is far below any data rate, so the training failed. */
                    bad = (s->pri_trn_bits > 0  &&  10*s->pri_trn_errors > s->pri_trn_bits);
                    /* Gaps left too little of TRN to judge it by */
                    if (s->pri_mse_count < 64)
                        bad = true;
                    /*endif*/
                    if (bad)
                    {
                        hdx_recipient_retry(s, "TRN not satisfactory");
                        return;
                    }
                    /*endif*/
                }
                {
                    int n;

                    /* Pick the data rate from what TRN measured (V.34/12.4.2.3 lets the
                       recipient's MPh set the most the source may send) */
                    n = v34_hdx_rate_from_snr(s->baud_rate, -10.0f*log10f(s->pri_mse/(s->pri_mse_count + 1.0e-10f) + 1.0e-10f));
                    /* Not below the floor. If the line cannot do that, the pages will fail
                       at the floor, and the call ends cleanly so the sender redials. */
                    if (n < v34_hdx_rate_floor(s->baud_rate))
                        n = v34_hdx_rate_floor(s->baud_rate);
                    /*endif*/
                    if (s->hdx_rate_limit <= 0  ||  n < s->hdx_rate_limit)
                        s->hdx_rate_limit = n;
                    /*endif*/
                    span_log(s->logging, SPAN_LOG_FLOW, "Rx - rate choice from TRN: up to %dbps\n", 2400*s->hdx_rate_limit);
                }
                pri_set_stage(s, V34_PRI_RX_IDLE);
                /* V.34/12.3.2.3 and 12.4.2.1: look for the source's PPh on the control channel */
                v34_rx_cc_start(s);
            }
            /*endif*/
            break;
        }
        /*endif*/
        /* The end of TRN is followed by differentially encoded J (phase 3) or MP (phase 4),
           with the scrambler continuing. We cannot tell from one symbol where TRN ends, so
           each symbol starts candidates which assume the differential data starts there.
           A candidate survives while its descrambled bits match the expected start of J
           (Table 18/V.34) or the frame sync of MP (17 ones and a zero start bit). */
        if (s->pri_count >= PRI_TRN_MIN_SYMBOLS  &&  s->pri_cand_n <= V34_PRI_CANDIDATES - 5)
        {
            /* Real modems do not all agree on the reference for differentially encoding
               the first symbol after TRN (V.34/10.1.3.3 says it is the final TRN symbol),
               so try all 4 references for the first symbol. */
            for (j = 0;  j < 4;  j++)
            {
                i = s->pri_cand_n++;
                s->pri_cand_reg[i] = s->scramble_reg;
                s->pri_cand_count[i] = 0;
                s->pri_cand_mask[i] = (s->pri_phase == 3)  ?  0x3  :  0x4;
                s->pri_cand_errors[i] = s->pri_trn_errors;
                s->pri_cand_ref[i] = j;
                s->pri_cand_mp_len[i] = 0;
            }
            /*endfor*/
            /* The candidates above can only catch the first J or MP after TRN, because once
               TRN has ended the TRN descrambler is fed the wrong bits. A shadow descrambler,
               fed differentially decoded bits all through TRN, is in sync by 23 bits after
               TRN ends, so a candidate started from it can catch a later J or MP if the
               first one was damaged. */
            if (s->pri_cand_n < V34_PRI_CANDIDATES)
            {
                i = s->pri_cand_n++;
                s->pri_cand_reg[i] = s->pri_shadow_reg;
                s->pri_cand_count[i] = 0;
                s->pri_cand_mask[i] = (s->pri_phase == 3)  ?  0x3  :  0x4;
                s->pri_cand_errors[i] = s->pri_trn_errors;
                s->pri_cand_ref[i] = 0;
                s->pri_cand_mp_len[i] = 0;
            }
            /*endif*/
        }
        /*endif*/
        ii = dq | (pq << 2);
        for (k = 0;  k < nb;  k++)
            pri_descramble(s, &s->pri_shadow_reg, (ii >> k) & 1);
        /*endfor*/
        for (i = 0;  i < s->pri_cand_n;  )
        {
            ii = (s->pri_cand_count[i] == 0)  ?  ((dq - s->pri_cand_ref[i]) & 3)  :  dq;
            ii |= (pq << 2);
            n = nb*s->pri_cand_count[i];
            for (k = 0;  k < nb;  k++)
            {
                bit = pri_descramble(s, &s->pri_cand_reg[i], (ii >> k) & 1);
                if (n + k < V34_PRI_CAND_BITS)
                    s->pri_cand_bits[i][n + k] = (uint8_t) bit;
                /*endif*/
                /* J is sent repeatedly, so we can insist on two complete copies */
                if (((0x8990 >> ((n + k) & 0xF)) & 1) != bit)
                    s->pri_cand_mask[i] &= ~0x1;
                /*endif*/
                if (((0x89B0 >> ((n + k) & 0xF)) & 1) != bit)
                    s->pri_cand_mask[i] &= ~0x2;
                /*endif*/
                if ((n + k < 17  &&  !bit)  ||  (n + k == 17  &&  bit))
                    s->pri_cand_mask[i] &= ~0x4;
                /*endif*/
                if (n + k == 18)
                {
                    /* We have the type bit, so we know how long the MP is */
                    s->pri_cand_mp_len[i] = (bit)  ?  187  :  85;
                }
                /*endif*/
            }
            /*endfor*/
            n = nb*(s->pri_cand_count[i] + 1);
            accept = false;
            if (s->pri_cand_mask[i] & 0x4)
            {
                /* The frame sync is only 18 bits, and with the 16 point constellation part
                   of each TRN symbol descrambles the same whichever way it is decoded, so
                   the frame sync alone often matches somewhere in a long TRN. Insist on a
                   complete MP with a good CRC. */
                if (s->pri_cand_mp_len[i]  &&  n >= s->pri_cand_mp_len[i])
                {
                    if (pri_mp_check(s->pri_cand_bits[i], s->pri_cand_mp_len[i]) == 0)
                        accept = true;
                    else
                        s->pri_cand_mask[i] &= ~0x4;
                    /*endif*/
                }
                /*endif*/
            }
            else if (s->pri_cand_mask[i]  &&  n >= 32)
            {
                accept = true;
            }
            /*endif*/
            if (s->pri_cand_mask[i] == 0)
            {
                /* This candidate is dead */
                s->pri_cand_n--;
                s->pri_cand_reg[i] = s->pri_cand_reg[s->pri_cand_n];
                s->pri_cand_count[i] = s->pri_cand_count[s->pri_cand_n];
                s->pri_cand_mask[i] = s->pri_cand_mask[s->pri_cand_n];
                s->pri_cand_errors[i] = s->pri_cand_errors[s->pri_cand_n];
                s->pri_cand_ref[i] = s->pri_cand_ref[s->pri_cand_n];
                s->pri_cand_mp_len[i] = s->pri_cand_mp_len[s->pri_cand_n];
                memcpy(s->pri_cand_bits[i], s->pri_cand_bits[s->pri_cand_n], V34_PRI_CAND_BITS);
                continue;
            }
            /*endif*/
            s->pri_cand_count[i]++;
            if (accept)
            {
                /* Enough bits match, so TRN ended where this candidate started */
                span_log(s->logging, SPAN_LOG_FLOW,
                         "Rx - TRN ends after %d symbols, %d/%d bit errors, MSE %.2fdB (recent %.2fdB) (first symbol reference offset %d)\n",
                         s->pri_count + 1 - s->pri_cand_count[i],
                         s->pri_cand_errors[i],
                         s->pri_trn_bits - nb*(s->pri_cand_count[i] - 1),
                         10.0f*log10f(s->pri_mse/s->pri_mse_count + 1.0e-10f),
                         10.0f*log10f(s->pri_mse_recent + 1.0e-10f),
                         s->pri_cand_ref[i]);
                s->scramble_reg = s->pri_cand_reg[i];
                s->pri_bit_history = 0xFFFFFFFF;
                s->pri_ones_run = 0;
                s->pri_mp_bit_count = 0;
                memcpy(cand_bits, s->pri_cand_bits[i], V34_PRI_CAND_BITS);
                pri_set_stage(s, V34_PRI_RX_DIFF);
                s->pri_count = n/nb;
                for (k = 0;  k < n  &&  k < V34_PRI_CAND_BITS  &&  s->pri_stage == V34_PRI_RX_DIFF;  k++)
                    pri_diff_bit(s, cand_bits[k]);
                /*endfor*/
                return;
            }
            /*endif*/
            i++;
        }
        /*endfor*/
        ii = q | (pq << 2);
        for (k = 0;  k < nb;  k++)
        {
            bit = pri_descramble(s, &s->scramble_reg, (ii >> k) & 1);
            /* The descrambler needs 23 bits to synchronise if TRN started before we expected */
            if (s->pri_count >= 12)
            {
                s->pri_trn_bits++;
                s->pri_trn_errors += !bit;
            }
            /*endif*/
        }
        /*endfor*/
        s->pri_count++;
        break;
    case V34_PRI_RX_DATA:
        pri_data_symbol(s, z);
        if (!s->duplex)
            pri_timing_update(s);
        /*endif*/
        break;
    case V34_PRI_RX_DIFF:
        target = pri_decide(s, z, &q, &pq);
        pri_eq_tune(s, z, &target);
        pri_track_carrier(s, z, &target);
        nb = (s->pri_trn16)  ?  4  :  2;
        dq = (q - s->pri_last_quadrant) & 3;
        s->pri_last_quadrant = q;
        s->pri_count++;
        ii = dq | (pq << 2);
        for (k = 0;  k < nb  &&  s->pri_stage == V34_PRI_RX_DIFF;  k++)
            pri_diff_bit(s, pri_descramble(s, &s->scramble_reg, (ii >> k) & 1));
        /*endfor*/
        break;
    }
    /*endswitch*/
}
/*- End of function --------------------------------------------------------*/

static void process_primary_half_baud(v34_rx_state_t *s, const complexf_t *sample)
{
    complexf_t z;
    float p;

    s->pri_eq_buf[s->pri_eq_step] = *sample;
    s->pri_eq_step = (s->pri_eq_step + 1) & V34_PRI_EQ_BUF_MASK;
    s->pri_half ^= 1;
    if (s->pri_stage == V34_PRI_RX_S_BAR  ||  s->pri_stage == V34_PRI_RX_PP)
    {
        if (s->pri_pp_sample_count < (int) (sizeof(s->pri_pp_samples)/sizeof(s->pri_pp_samples[0])))
            s->pri_pp_samples[s->pri_pp_sample_count++] = *sample;
        /*endif*/
    }
    /*endif*/
    if (s->pri_stage == V34_PRI_RX_IDLE)
        return;
    /*endif*/
    if (s->pri_stage == V34_PRI_RX_WAIT_S  ||  s->pri_stage == V34_PRI_RX_S)
    {
        p = sample->re*sample->re + sample->im*sample->im;
        if (s->pri_stage == V34_PRI_RX_WAIT_S)
            s->pri_in_power += (p - s->pri_in_power)*0.02f;
        /*endif*/
        z = pri_eq_get(s);
        pri_s_search(s, s->pri_half, &z);
        return;
    }
    /*endif*/
    if (s->pri_half != s->pri_sym_half)
        return;
    /*endif*/
    z = pri_eq_get(s);
    if (s->qam_report)
        s->qam_report(s->qam_user_data, &z, &z, s->pri_stage);
    /*endif*/
    pri_symbol(s, &z);
}
/*- End of function --------------------------------------------------------*/

static int primary_channel_rx(v34_rx_state_t *s, const int16_t amp[], int len)
{
    int i;
    int step;
    int32_t power;
    bool low;
    bool gap_ok;
    complexf_t z;
    complexf_t zz;
    complexf_t sample;
    float ii;
    float qq;

    for (i = 0;  i < len;  i++)
    {
        power = power_meter_update(&s->power, amp[i]);
        if (s->hdx_s_wait >= 0)
        {
            /* V.34/12.3.3: after sending INFOh the recipient allows 2s for S */
            if (s->pri_stage > V34_PRI_RX_S_BAR)
            {
                s->hdx_s_wait = -1;
            }
            else if (++s->hdx_s_wait >= 2*SAMPLE_RATE)
            {
                hdx_recipient_retry(s, "no S within 2s of INFOh");
                return i + 1;
            }
            /*endif*/
        }
        /*endif*/
        if (!s->duplex  &&  s->pri_wait_samples >= 0  &&  s->pri_stage != V34_PRI_RX_DATA)
        {
            if (++s->pri_wait_samples >= 8*SAMPLE_RATE)
            {
                /* The source's primary channel has not come, or the training failed. Go
                   back to the control channel, where the source's Sh, or its retrain,
                   will come. */
                span_log(s->logging, SPAN_LOG_FLOW, "Rx - no primary channel data after 8s (%s)\n", pri_stage_to_str(s->pri_stage));
                pri_set_stage(s, V34_PRI_RX_IDLE);
                v34_rx_cc_resync(s);
                /* The rest of the block goes to the control channel receiver */
                return i + 1;
            }
            /*endif*/
        }
        else if (s->pri_stage == V34_PRI_RX_DATA)
        {
            s->pri_wait_samples = -1;
        }
        /*endif*/
        if ((s->pri_stage == V34_PRI_RX_DATA  ||  s->pri_stage == V34_PRI_RX_TRN)  &&  !s->duplex)
        {
            /* In half-duplex mode the source's turn-off must be seen even when line noise
               keeps the level above the carrier off threshold, so also watch for a fall of
               more than 12dB below the level during the data. The same fall spots a lost
               packet in TRN or the data, as the carrier off threshold takes too long to
               reach for a 20ms gap. */
            if (power > s->pri_data_power_ref/4)
                s->pri_data_power_ref += (power - s->pri_data_power_ref)/1024;
            /*endif*/
        }
        /*endif*/
        low = (power < s->carrier_off_power
               ||
               ((s->pri_stage == V34_PRI_RX_DATA  ||  s->pri_stage == V34_PRI_RX_TRN)
                &&
                !s->duplex
                &&
                (s->pri_gap_failed
                 ||
                 power < s->pri_data_power_ref/16
                 ||
                 /* Once in a gap, it only ends when the level is well back (6dB of
                    hysteresis), so a level hovering at the threshold cannot hold it open */
                 (s->carrier_drop_pending > 0  &&  power < s->pri_data_power_ref/4))));
        /* Gaps are ridden through in half-duplex TRN and data, but not after the source's
           turn-off ones, which mark the real end of the data */
        gap_ok = (!s->duplex
                  &&
                  !s->pri_gap_failed
                  &&
                  (s->pri_stage == V34_PRI_RX_TRN
                   ||
                   /* Not early in the data, before data_mse has settled enough to check
                      that the data came back after the gap */
                   (s->pri_stage == V34_PRI_RX_DATA  &&  !s->pri_ones_squelch  &&  s->data_symbols >= 300)));
        if (s->signal_present)
        {
            if (low  &&  s->carrier_drop_pending < 0)
                s->carrier_drop_pending = 0;
            /*endif*/
            if (low  &&  (!gap_ok  ||  ++s->carrier_drop_pending >= V34_PRI_GAP_HANGOVER))
            {
                s->carrier_drop_pending = 0;
                s->pri_gap_failed = false;
                s->pri_gap_check = 0;
                s->signal_present = false;
                span_log(s->logging, SPAN_LOG_FLOW, "Rx - primary channel signal down (%s)\n", pri_stage_to_str(s->pri_stage));
                if (s->pri_stage == V34_PRI_RX_DATA)
                {
                    /* The end of the data. Stop, rather than let the equalizer and the
                       decoder chew on noise. */
                    span_log(s->logging,
                             SPAN_LOG_FLOW,
                             "Rx - data mode ended, %d symbols, %d bits, MSE %.2fdB, clock offset %.1fppm\n",
                             s->data_symbols,
                             s->data_bits,
                             10.0f*log10f(s->data_mse + 1.0e-10f),
                             s->pri_timing_freq*0.5e6f);
                    s->put_bit(s->put_bit_user_data, SIG_STATUS_CARRIER_DOWN);
                    pri_set_stage(s, V34_PRI_RX_IDLE);
                    /* A gap may have been a slip, which would throw the clock fit off */
                    if (s->pri_gap_seen)
                        s->pri_fit_n = 0;
                    else
                        pri_timing_page_end(s);
                    /*endif*/
                    if (!s->duplex  &&  s->data_symbols > 2000)
                    {
                        int n;

                        /* If the data was noisier than the rate allows, ask for less next time.
                           The data's own MSE reads about 1.5dB worse than TRN's on the
                           same line, hence the smaller margin built in here. */
                        n = v34_hdx_rate_from_snr(s->baud_rate, 1.5f - 10.0f*log10f(s->data_mse + 1.0e-10f));
                        if (n < v34_hdx_rate_floor(s->baud_rate))
                            n = v34_hdx_rate_floor(s->baud_rate);
                        /*endif*/
                        if (s->b1_failed)
                        {
                            /* A failed B1 is a failed resynchronisation, not a sign of the line.
                               The same rate gets another try. */
                            span_log(s->logging, SPAN_LOG_FLOW, "Rx - B1 failed, so no rate choice from this page's data\n");
                        }
                        else if (n < s->hdx_rate_in_use  &&  (s->hdx_rate_limit <= 0  ||  n < s->hdx_rate_limit))
                        {
                            s->hdx_rate_limit = n;
                            span_log(s->logging, SPAN_LOG_FLOW, "Rx - rate choice from the data: up to %dbps\n", 2400*n);
                        }
                        /*endif*/
                    }
                    /*endif*/
                    if (!s->duplex)
                    {
                        /* V.34/12.5.3.2 and 12.6.2.1: back to the control channel */
                        v34_rx_cc_resync(s);
                        return i + 1;
                    }
                    /*endif*/
                }
                else if (s->pri_stage != V34_PRI_RX_WAIT_S  &&  s->pri_stage != V34_PRI_RX_IDLE)
                {
                    s->pri_events |= V34_PRI_EVENT_SIGNAL_LOST;
                }
                /*endif*/
            }
            else if (!low)
            {
                if (s->carrier_drop_pending > 0)
                {
                    span_log(s->logging, SPAN_LOG_FLOW, "Rx - primary channel gap of %d samples (%s), carried on\n", s->carrier_drop_pending, pri_stage_to_str(s->pri_stage));
                    /* The equalizer still holds the gap for a while: keep adaptation and
                       the measurements off until it has passed through */
                    s->carrier_drop_pending = -V34_PRI_GAP_GUARD;
                    if (s->pri_stage == V34_PRI_RX_DATA)
                    {
                        s->pri_gap_check = V34_PRI_GAP_CHECK_SYMBOLS;
                        s->pri_gap_err = 0.0f;
                        s->pri_gap_seen = true;
                    }
                    /*endif*/
                }
                else if (s->carrier_drop_pending < 0)
                {
                    s->carrier_drop_pending++;
                }
                /*endif*/
            }
            /*endif*/
        }
        else
        {
            if (power > s->carrier_on_power)
            {
                s->signal_present = true;
                span_log(s->logging, SPAN_LOG_FLOW, "Rx - primary channel signal up (%s)\n", pri_stage_to_str(s->pri_stage));
            }
            /*endif*/
        }
        /*endif*/
        s->rrc_filter[s->rrc_filter_step] = amp[i];
        if (++s->rrc_filter_step >= V34_RX_FILTER_STEPS)
            s->rrc_filter_step = 0;
        /*endif*/
        s->pri_put_step -= PRI_STEP_UNITS;
        if (s->pri_put_step <= 0)
        {
            step = (-s->pri_put_step)/7;
            if (step > V34_RX_PULSESHAPER_COEFF_SETS - 1)
                step = V34_RX_PULSESHAPER_COEFF_SETS - 1;
            /*endif*/
            if (!s->duplex)
            {
                int adj;

                /* Timing recovery: the learned clock offset, in half symbols per symbol,
                   applied every half symbol. A later sample means a larger step. When the
                   far end's clock is fast, the equalizer's energy drifts to newer taps,
                   and we must sample sooner. */
                s->pri_timing_acc -= s->pri_timing_freq*0.5f*s->pri_half_baud_step;
                adj = (int) s->pri_timing_acc;
                if (adj)
                {
                    s->pri_put_step += adj;
                    s->pri_timing_acc -= adj;
                }
                /*endif*/
            }
            /*endif*/
            ii = vec_circular_dot_prodf(s->rrc_filter, (*s->shaper_re)[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
            qq = vec_circular_dot_prodf(s->rrc_filter, (*s->shaper_im)[step], V34_RX_FILTER_STEPS, s->rrc_filter_step);
            sample.re = ii*s->agc_scaling;
            sample.im = qq*s->agc_scaling;
            /* Shift to baseband */
            z = dds_lookup_complexf(s->carrier_phase);
            zz.re = sample.re*z.re - sample.im*z.im;
            zz.im = -sample.re*z.im - sample.im*z.re;
            s->pri_put_step += s->pri_half_baud_step;
            process_primary_half_baud(s, &zz);
            if (s->current_demodulator != V34_MODULATION_V34)
            {
                /* The primary channel has ended. The rest of the block goes to whichever
                   receiver takes over. */
                return i + 1;
            }
            /*endif*/
        }
        /*endif*/
        dds_advancef(&s->carrier_phase, s->v34_carrier_phase_rate);
    }
    /*endfor*/
    return 0;
}
/*- End of function --------------------------------------------------------*/

void v34_rx_primary_channel_start(v34_rx_state_t *s, int baud_rate, int high_carrier)
{
    s->baud_rate = baud_rate;
    s->high_carrier = high_carrier;
    s->shaper_re = v34_rx_shapers_re[baud_rate][high_carrier];
    s->shaper_im = v34_rx_shapers_im[baud_rate][high_carrier];
    s->pri_half_baud_step = pri_half_baud_steps[baud_rate];
    s->pri_put_step = s->pri_half_baud_step;
    s->v34_carrier_phase_rate = dds_phase_ratef(carrier_frequency(baud_rate, high_carrier));
    s->carrier_phase = 0;
    s->carrier_track_i = 100000.0f;
    s->carrier_track_p = 10000000.0f;
    s->pri_phase = 3;
    s->pri_events = 0;
    s->pri_trn16 = false;
    s->pri_j16 = false;
    /* We always ask for 4 point TRN in our J */
    s->pri_request_trn16 = false;
    s->pri_eq_delta_save = 0.0f;
    s->pri_eq_delta_base = 0.0f;
    s->pri_in_power = 0.0f;
    s->pri_half = 0;
    s->pri_last_quadrant = 0;
    pri_eq_reset(s);
    s->current_demodulator = V34_MODULATION_V34;
    span_log(s->logging,
             SPAN_LOG_FLOW,
             "Rx - primary channel receiver started, %d baud, %.1fHz carrier\n",
             baud_rate_parameters[baud_rate].baud_rate,
             carrier_frequency(baud_rate, high_carrier));
    pri_restart_s_search(s);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v34_put_mapping_frame(v34_rx_state_t *s, int16_t bits[16])
{
    int i;
    int j;
    int constel;
    int invert;
    complexi16_t c;
    complexi16_t p;
    complexi16_t u;
    complexi16_t v;
    complexi16_t y[2];

    /* Put the four 4D symbols (eight 2D symbols) of a mapping frame */
    for (i = 0;  i < 8;  i++)
    {
        s->xt[0].re = bits[2*i];
        s->xt[0].im = bits[2*i + 1];
//printf("AMZ %p [%6d, %6d] [%8.3f, %8.3f]\n", s, s->xt[0].re, s->xt[0].im, FP_Q9_7_TO_F(s->xt[0].re), FP_Q9_7_TO_F(s->xt[0].im));
        s->yt = prediction_error_filter(s);
        quantize_n_ways(s->xy[i & 1], &s->yt);
//printf("CCC %p [%8.3f, %8.3f] [%8.3f, %8.3f] [%8.3f, %8.3f] [%8.3f, %8.3f]\n",
//       s,
//       FP_Q9_7_TO_F(s->xy[i & 1][0].re),
//       FP_Q9_7_TO_F(s->xy[i & 1][0].im),
//       FP_Q9_7_TO_F(s->xy[i & 1][1].re),
//       FP_Q9_7_TO_F(s->xy[i & 1][1].im),
//       FP_Q9_7_TO_F(s->xy[i & 1][2].re),
//       FP_Q9_7_TO_F(s->xy[i & 1][2].im),
//       FP_Q9_7_TO_F(s->xy[i & 1][3].re),
//       FP_Q9_7_TO_F(s->xy[i & 1][3].im));
        viterbi_calculate_candidate_errors(&s->viterbi, i & 1, s->xy[i & 1], &s->yt);
#if defined(V34_BYPASS_VITERBI)
        y[i & 1].re = s->xt[0].re;
        y[i & 1].im = s->xt[0].im;
//printf("CCD %p [%8.3f, %8.3f]\n", s, FP_Q9_7_TO_F(y[i & 1].re), FP_Q9_7_TO_F(y[i & 1].im));
#endif
        if ((i & 1))
        {
            /* Deal with super-frame sync inversion. The Viterbi decoder delays its
               output, so this must count the 4D symbols as they go in, not as they come
               out (V.34/9.6.3, Table 12). */
            if (s->vit_in_4d%(2*s->parms.p) == 0)
            {
                invert = (0x5FEE >> s->vit_v0_index) & 1;
                if (++s->vit_v0_index >= 2*s->parms.j)
                    s->vit_v0_index = 0;
                /*endif*/
            }
            else
            {
                invert = false;
            }
            /*endif*/
            if (++s->vit_in_4d >= 4*s->parms.p)
                s->vit_in_4d = 0;
            /*endif*/
            viterbi_calculate_branch_errors(&s->viterbi, invert);
            viterbi_update_path_metrics(&s->viterbi);
//printf("EEE %p %4d %4d %4d %4d %4d %4d %4d %4d (%d)\n",
//       s,
//       s->viterbi.branch_error[0],
//       s->viterbi.branch_error[1],
//       s->viterbi.branch_error[2],
//       s->viterbi.branch_error[3],
//       s->viterbi.branch_error[4],
//       s->viterbi.branch_error[5],
//       s->viterbi.branch_error[6],
//       s->viterbi.branch_error[7],
//       s->viterbi.windup);
#if defined(V34_BYPASS_VITERBI)
            {
#else
            if (s->viterbi.windup)
            {
                /* Wait for the Viterbi buffer to fill with symbols. */
                s->viterbi.windup--;
            }
            else
            {
                viterbi_trace_back(&s->viterbi, y);
#endif
                /* We now have two points in y to be decoded. They are in Q9.7 format. */
//printf("AAA %p [%8.3f, %8.3f] [%8.3f, %8.3f]\n",
//       s,
//       FP_Q9_7_TO_F(y[0].re),
//       FP_Q9_7_TO_F(y[0].im),
//       FP_Q9_7_TO_F(y[1].re),
//       FP_Q9_7_TO_F(y[1].im));
                for (j = 0;  j < 2;  j++)
                {
                    p = precoder_rx_filter(s);

                    c = quantize_rx(s, &p);
                    s->x[0].re = y[j].re - p.re;
                    s->x[0].im = y[j].im - p.im;
                    u.re = (y[j].re >> 7) - c.re;
                    u.im = (y[j].im >> 7) - c.im;

                    s->ww[j + 1] = get_binary_subset_label(&u);
                    v = rotate90_counterclockwise(&u, s->ww[j + 1]);
                    constel = get_inverse_constellation_point(&v);
//printf("AMQ %p %d [%d, %d] [%d, %d] %d\n", s, constel, v.re, v.im, u.re, u.im, s->ww[j + 1]);
//printf("AMQ %p [%6d, %6d] (%d) [%6d, %6d] [%8.3f, %8.3f]\n", s, v.re, v.im, s->ww[j + 1], u.re, u.im, FP_Q9_7_TO_F(y[j].re), FP_Q9_7_TO_F(y[j].im));
                    s->qbits[s->step_2d + j] = constel & s->parms.q_mask;
                    s->mjk[s->step_2d + j] = constel >> s->parms.q;
                }
                /*endfor*/
                /* Compute the I bits */
                s->ibits[s->step_2d >> 1] = (((s->ww[1] - s->ww[0]) & 3) << 1)
                                          | (((s->ww[2] - s->ww[1]) >> 1) & 1);
                s->ww[0] = s->ww[1];
                s->step_2d += 2;
                if (s->step_2d == 8)
                {
                    shell_unmap(s);
                    pack_output_bitstream(s);
                    if (++s->data_frame >= s->parms.p)
                    {
                        s->data_frame = 0;
                        if (s->b1_active)
                        {
                            /* B1 is known data. More than 1 bit in 10 wrong means the receiver
                               did not lock on to this page (or the mapping is wrong), whatever
                               the MSE says. */
                            s->b1_failed = (s->b1_bits > 0  &&  10*s->b1_errors > s->b1_bits);
                            span_log(s->logging,
                                     SPAN_LOG_FLOW,
                                     "Rx - B1 received, %d/%d bit errors, MSE %.2fdB%s\n",
                                     s->b1_errors,
                                     s->b1_bits,
                                     10.0f*log10f(s->data_mse + 1.0e-10f),
                                     (s->b1_failed)  ?  " (B1 failed)"  :  "");
                            s->b1_active = false;
                            s->put_bit(s->put_bit_user_data, SIG_STATUS_TRAINING_SUCCEEDED);
                        }
                        /*endif*/
                        if (++s->super_frame >= s->parms.j)
                        {
                            s->super_frame = 0;
                            s->v0_pattern = 0;
                        }
                        /*endif*/
                    }
                    /*endif*/
//printf("ZAQ data frame %d, super frame %d\n", s->data_frame, s->super_frame);
                    s->step_2d = 0;
                }
                /*endif*/
            }
            /*endif*/
            s->viterbi.ptr = (s->viterbi.ptr + 1) & 0xF;
        }
        /*endif*/
    }
    /*endfor*/
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v34_rx_fillin(v34_state_t *s, int len)
{
    int i;

    /* We want to sustain the current state (i.e carrier on<->carrier off), and
       try to sustain the carrier phase. We should probably push the filters, as well */
    span_log(&s->logging, SPAN_LOG_FLOW, "Rx - Fill-in %d samples\n", len);
    for (i = 0;  i < len;  i++)
    {
#if defined(SPANDSP_USE_FIXED_POINT)
        dds_advance(&s->rx.carrier_phase, s->rx.v34_carrier_phase_rate);
#else
        dds_advancef(&s->rx.carrier_phase, s->rx.v34_carrier_phase_rate);
#endif
    }
    /*endfor*/
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) v34_rx(v34_state_t *s, const int16_t amp[], int len)
{
    int leny;
    int lenx;

    /* Each demodulator returns the number of samples it consumed, which is less than the
       number offered if it switched to another demodulator part way through the block,
       or 0 if it consumed everything. */
    leny = 0;
    do
    {
        lenx = 0;
        switch (s->rx.current_demodulator)
        {
        case V34_MODULATION_V34:
            lenx = primary_channel_rx(&s->rx, &amp[leny], len - leny);
            break;
        case V34_MODULATION_CC:
            lenx = cc_rx(&s->rx, &amp[leny], len - leny);
            break;
        case V34_MODULATION_L1_L2:
            lenx = l1_l2_analysis(&s->rx, &amp[leny], len - leny);
            break;
        case V34_MODULATION_TONES:
            lenx = info_rx(&s->rx, &amp[leny], len - leny);
            break;
        }
        /*endswitch*/
        if (lenx <= 0)
            lenx = len - leny;
        /*endif*/
        leny += lenx;
        /* Add step by step, so each segment is seen up to date */
        s->rx.sample_time += lenx;
    }
    while (leny < len);
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v34_rx_set_signal_cutoff(v34_state_t *s, float cutoff)
{
    /* The 0.4 factor allows for the gain of the DC blocker */
    s->rx.carrier_on_power = (int32_t) (power_meter_level_dbm0(cutoff + 2.5f)*0.4f);
    s->rx.carrier_off_power = (int32_t) (power_meter_level_dbm0(cutoff - 2.5f)*0.4f);
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v34_set_put_bit(v34_state_t *s, span_put_bit_func_t put_bit, void *user_data)
{
    s->rx.put_bit = put_bit;
    s->rx.put_bit_user_data = user_data;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v34_set_put_aux_bit(v34_state_t *s, span_put_bit_func_t put_bit, void *user_data)
{
    s->rx.put_aux_bit = put_bit;
    s->rx.put_aux_bit_user_data = user_data;
}
/*- End of function --------------------------------------------------------*/

int v34_rx_restart(v34_state_t *s, int baud_rate, int bit_rate, int high_carrier)
{
    int i;

    s->rx.baud_rate = baud_rate;
    s->rx.bit_rate = bit_rate;
    s->rx.high_carrier = high_carrier;

    s->rx.v34_carrier_phase_rate = dds_phase_ratef(carrier_frequency(s->rx.baud_rate, s->rx.high_carrier));
    s->rx.cc_carrier_phase_rate = dds_phase_ratef((s->calling_party)  ?  2400.0f  :  1200.0f);
    v34_set_working_parameters(&s->rx.parms, s->rx.baud_rate, s->rx.bit_rate, true);

    s->rx.high_sample = 0;
    s->rx.low_samples = 0;
    s->rx.carrier_drop_pending = false;
    /* The primary channel watchdog only runs after a resynchronisation starts */
    s->rx.pri_wait_samples = -1;

    power_meter_init(&s->rx.power, 4);

    s->rx.carrier_phase = 0;
    s->rx.agc_scaling_save = 0.0f;
    s->rx.agc_scaling = 0.0017f/V34_RX_PULSESHAPER_GAIN;
    //equalizer_reset(&s->rx);
    s->rx.carrier_track_i = 5000.0f;
    s->rx.carrier_track_p = 40000.0f;

    /* Create a default symbol sync filter */
    create_godard_coeffs(&s->rx.pri_ted,
                         s->rx.high_carrier,
                         s->rx.baud_rate,
                         0.99f);
    create_godard_coeffs(&s->rx.cc_ted,
                         (s->calling_party)  ?  2400.0f  :  1200.0f,
                         600,
                         0.99f);
    /* Initialise the working data for symbol timing synchronisation */
#if defined(SPANDSP_USE_FIXED_POINT)
    for (i = 0;  i < 2;  i++)
    {
        s->rx.pri_ted.symbol_sync_low[i] = 0;
        s->rx.pri_ted.symbol_sync_high[i] = 0;
        s->rx.pri_ted.symbol_sync_dc_filter[i] = 0;
    }
    /*endfor*/
    s->rx.pri_ted.baud_phase = 0;
    for (i = 0;  i < 2;  i++)
    {
        s->rx.cc_ted.symbol_sync_low[i] = 0;
        s->rx.cc_ted.symbol_sync_high[i] = 0;
        s->rx.cc_ted.symbol_sync_dc_filter[i] = 0;
    }
    /*endfor*/
    s->rx.cc_ted.baud_phase = 0;
#else
    for (i = 0;  i < 2;  i++)
    {
        s->rx.pri_ted.symbol_sync_low[i] = 0.0f;
        s->rx.pri_ted.symbol_sync_high[i] = 0.0f;
        s->rx.pri_ted.symbol_sync_dc_filter[i] = 0.0f;
    }
    /*endfor*/
    s->rx.pri_ted.baud_phase = 0.0f;
    for (i = 0;  i < 2;  i++)
    {
        s->rx.cc_ted.symbol_sync_low[i] = 0.0f;
        s->rx.cc_ted.symbol_sync_high[i] = 0.0f;
        s->rx.cc_ted.symbol_sync_dc_filter[i] = 0.0f;
    }
    /*endfor*/
    s->rx.cc_ted.baud_phase = 0.0f;
#endif
    s->rx.baud_half = 0;

    s->rx.bitstream = 0;
    s->rx.bit_count = 0;
    s->rx.duration = 0;
    s->rx.blip_duration = 0;
    s->rx.last_angles[0] = 0;
    s->rx.last_angles[1] = 0;
    s->rx.total_baud_timing_correction = 0;

    s->rx.stage = V34_RX_STAGE_INFO0;
    s->rx.hdx_info0_seen = false;
    s->rx.hdx_far_tone_seen = false;
    s->rx.hdx_info0_count = 0;
    s->rx.hdx_info0_repeat_req = false;
    s->rx.hdx_info0_tone_run = 0;
    s->rx.hdx_info0_gap_seen = false;
    s->rx.hdx_info0_quiet = 0;
    s->rx.hdx_info0_wait = 0;
    s->rx.hdx_signal_bits = 0;
    s->rx.hdx_restarts_seen = 0;
    s->rx.hdx_p3_watch = false;
    s->rx.hdx_tone_run[0] = 0;
    s->rx.hdx_tone_run[1] = 0;
    s->rx.hdx_s_wait = -1;
    /* The first info message is INFO0, in both half and full duplex modes (V.34/11.2 and 12.2) */
    s->rx.target_bits = 49 - (4 + 8 + 4);

    s->rx.mp_count = -1;
    s->rx.mp_len = 0;
    s->rx.mp_seen = -1;

    s->rx.viterbi.ptr = 0;
    s->rx.viterbi.windup = 15;

    s->rx.eq_put_step = RX_PULSESHAPER_2400_COEFF_SETS*40/(3*2) - 1;
    s->rx.eq_step = 0;
    s->rx.scramble_reg = 0;

    s->rx.current_demodulator = V34_MODULATION_TONES;
    s->rx.pri_stage = V34_PRI_RX_IDLE;
    s->rx.pri_phase = 0;
    s->rx.pri_events = 0;
    viterbi_init(&s->rx.viterbi, V34_TRELLIS_16);

    s->rx.v0_pattern = 0;
    s->rx.super_frame = 0;
    s->rx.data_frame = 0;
    s->rx.vit_in_4d = 0;
    s->rx.vit_v0_index = 0;
    s->rx.s_bit_cnt = 0;
    s->rx.aux_bit_cnt = 0;

    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) v34_set_qam_report_handler(v34_state_t *s, qam_report_handler_t handler, void *user_data)
{
    s->rx.qam_report = handler;
    s->rx.qam_user_data = user_data;
}
/*- End of function --------------------------------------------------------*/
/*- End of file ------------------------------------------------------------*/
