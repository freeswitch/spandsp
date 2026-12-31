/*
 * SpanDSP - a series of DSP components for telephony
 *
 * modem_connect_tones.c - Generation and detection of tones
 *                         associated with modems calling and answering calls.
 *
 * Written by Steve Underwood <steveu@coppice.org>
 *
 * Copyright (C) 2006 Steve Underwood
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

/* CNG is 0.5s+-15% of 1100+-38Hz, 3s+-15% off, repeating.

   CED is 0.2s silence, 3.3+-0.7s of 2100+-15Hz, and 75+-20ms of silence.

   Calling tone is 0.5s-0.7s of 1300Hz+-15Hz, 1.5s-2.0s off, repeating.

   ANS is 3.3+-0.7s of 2100+-15Hz.

   ANS/ is 3.3+-0.7s of 2100+-15Hz, with phase reversals (180+-10 degrees, hopping in <1ms) every 450+-25ms.

   ANSam/ is 2100+-1Hz, with phase reversals (180+-10 degrees, hopping in <1ms) every 450+-25ms, and AM with a sinewave of 15+-0.1Hz.
   The modulated envelope ranges in amplitude between (0.8+-0.01) and (1.2+-0.01) times its average
   amplitude. It lasts up to 5s, but will be stopped early if the V.8 protocol proceeds. */

#if defined(HAVE_CONFIG_H)
#include "config.h"
#endif

#include <inttypes.h>
#include <stdlib.h>
#include <memory.h>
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
#include <stdio.h>

#include "spandsp/telephony.h"
#include "spandsp/alloc.h"
#include "spandsp/fast_convert.h"
#include "spandsp/logging.h"
#include "spandsp/complex.h"
#include "spandsp/dds.h"
#include "spandsp/tone_detect.h"
#include "spandsp/tone_generate.h"
#include "spandsp/super_tone_rx.h"
#include "spandsp/power_meter.h"
#include "spandsp/async.h"
#include "spandsp/fsk.h"
#include "spandsp/modem_connect_tones.h"

#include "spandsp/private/power_meter.h"
#include "spandsp/private/fsk.h"
#include "spandsp/private/modem_connect_tones.h"

#define HDLC_FRAMING_OK_THRESHOLD       5

SPAN_DECLARE(const char *) modem_connect_tone_to_str(int tone)
{
    switch (tone)
    {
    case MODEM_CONNECT_TONES_NONE:
        return "No tone";
    case MODEM_CONNECT_TONES_FAX_CNG:
        return "FAX CNG";
    case MODEM_CONNECT_TONES_ANS:
        return "ANS or FAX CED";
    case MODEM_CONNECT_TONES_ANS_PR:
        return "ANS/";
    case MODEM_CONNECT_TONES_ANSAM:
        return "ANSam";
    case MODEM_CONNECT_TONES_ANSAM_PR:
        return "ANSam/";
    case MODEM_CONNECT_TONES_FAX_PREAMBLE:
        return "FAX preamble";
    case MODEM_CONNECT_TONES_FAX_CED_OR_PREAMBLE:
        return "FAX CED or preamble";
    case MODEM_CONNECT_TONES_BELL_ANS:
        return "Bell ANS";
    case MODEM_CONNECT_TONES_CALLING_TONE:
        return "Calling tone";
    }
    /*endswitch*/
    return "???";
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) modem_connect_tones_tx(modem_connect_tones_tx_state_t *s,
                                         int16_t amp[],
                                         int len)
{
    int16_t mod;
    int i;
    int xlen;

    i = 0;
    switch (s->tone_type)
    {
    case MODEM_CONNECT_TONES_FAX_CNG:
        for (  ;  i < len;  i++)
        {
            if (s->duration_timer > milliseconds_to_samples(3000))
            {
                if ((xlen = i + s->duration_timer - milliseconds_to_samples(3000)) > len)
                    xlen = len;
                /*endif*/
                s->duration_timer -= (xlen - i);
                for (  ;  i < xlen;  i++)
                    amp[i] = dds_mod(&s->tone_phase, s->tone_phase_rate, s->level, 0);
                /*endfor*/
            }
            /*endif*/
            if (s->duration_timer > 0)
            {
                if ((xlen = i + s->duration_timer) > len)
                    xlen = len;
                /*endif*/
                s->duration_timer -= (xlen - i);
                memset(amp + i, 0, sizeof(int16_t)*(xlen - i));
                i = xlen;
            }
            /*endif*/
            if (s->duration_timer == 0)
                s->duration_timer = milliseconds_to_samples(500 + 3000);
            /*endif*/
        }
        /*endfor*/
        break;
    case MODEM_CONNECT_TONES_ANS:
        if (s->duration_timer < len)
            len = s->duration_timer;
        /*endif*/
        if (s->duration_timer > milliseconds_to_samples(2600))
        {
            /* There is some initial silence to be generated. */
            if ((i = s->duration_timer - milliseconds_to_samples(2600)) > len)
                i = len;
            /*endif*/
            memset(amp, 0, sizeof(int16_t)*i);
        }
        /*endif*/
        for (  ;  i < len;  i++)
            amp[i] = dds_mod(&s->tone_phase, s->tone_phase_rate, s->level, 0);
        /*endfor*/
        s->duration_timer -= len;
        break;
    case MODEM_CONNECT_TONES_ANS_PR:
        if (s->duration_timer < len)
            len = s->duration_timer;
        /*endif*/
        if (s->duration_timer > milliseconds_to_samples(3300))
        {
            if ((i = s->duration_timer - milliseconds_to_samples(3300)) > len)
                i = len;
            /*endif*/
            memset(amp, 0, sizeof(int16_t)*i);
        }
        /*endif*/
        for (  ;  i < len;  i++)
        {
            if (--s->hop_timer <= 0)
            {
                s->hop_timer = milliseconds_to_samples(450);
                s->tone_phase += 0x80000000;
            }
            /*endif*/
            amp[i] = dds_mod(&s->tone_phase, s->tone_phase_rate, s->level, 0);
        }
        /*endfor*/
        s->duration_timer -= len;
        break;
    case MODEM_CONNECT_TONES_ANSAM:
        if (s->duration_timer < len)
            len = s->duration_timer;
        /*endif*/
        if (s->duration_timer > milliseconds_to_samples(5000))
        {
            /* There is some initial silence to be generated. */
            if ((i = s->duration_timer - milliseconds_to_samples(5000)) > len)
                i = len;
            /*endif*/
            memset(amp, 0, sizeof(int16_t)*i);
        }
        /*endif*/
        for (  ;  i < len;  i++)
        {
            mod = (int16_t) (s->level + dds_mod(&s->mod_phase, s->mod_phase_rate, s->mod_level, 0));
            amp[i] = dds_mod(&s->tone_phase, s->tone_phase_rate, mod, 0);
        }
        /*endfor*/
        s->duration_timer -= len;
        break;
    case MODEM_CONNECT_TONES_ANSAM_PR:
        if (s->duration_timer < len)
            len = s->duration_timer;
        /*endif*/
        if (s->duration_timer > milliseconds_to_samples(5000))
        {
            /* There is some initial silence to be generated. */
            if ((i = s->duration_timer - milliseconds_to_samples(5000)) > len)
                i = len;
            /*endif*/
            memset(amp, 0, sizeof(int16_t)*i);
        }
        /*endif*/
        for (  ;  i < len;  i++)
        {
            if (--s->hop_timer <= 0)
            {
                s->hop_timer = milliseconds_to_samples(450);
                s->tone_phase += 0x80000000;
            }
            /*endif*/
            mod = (int16_t) (s->level + dds_mod(&s->mod_phase, s->mod_phase_rate, s->mod_level, 0));
            amp[i] = dds_mod(&s->tone_phase, s->tone_phase_rate, mod, 0);
        }
        /*endfor*/
        s->duration_timer -= len;
        break;
    case MODEM_CONNECT_TONES_BELL_ANS:
        if (s->duration_timer < len)
            len = s->duration_timer;
        /*endif*/
        if (s->duration_timer > milliseconds_to_samples(2600))
        {
            /* There is some initial silence to be generated. */
            if ((i = s->duration_timer - milliseconds_to_samples(2600)) > len)
                i = len;
            /*endif*/
            memset(amp, 0, sizeof(int16_t)*i);
        }
        /*endif*/
        for (  ;  i < len;  i++)
            amp[i] = dds_mod(&s->tone_phase, s->tone_phase_rate, s->level, 0);
        /*endfor*/
        s->duration_timer -= len;
        break;
    case MODEM_CONNECT_TONES_CALLING_TONE:
        for (  ;  i < len;  i++)
        {
            if (s->duration_timer > milliseconds_to_samples(2000))
            {
                if ((xlen = i + s->duration_timer - milliseconds_to_samples(2000)) > len)
                    xlen = len;
                /*endif*/
                s->duration_timer -= (xlen - i);
                for (  ;  i < xlen;  i++)
                    amp[i] = dds_mod(&s->tone_phase, s->tone_phase_rate, s->level, 0);
                /*endfor*/
            }
            /*endif*/
            if (s->duration_timer > 0)
            {
                if ((xlen = i + s->duration_timer) > len)
                    xlen = len;
                /*endif*/
                s->duration_timer -= (xlen - i);
                memset(amp + i, 0, sizeof(int16_t)*(xlen - i));
                i = xlen;
            }
            /*endif*/
            if (s->duration_timer == 0)
                s->duration_timer = milliseconds_to_samples(600 + 2000);
            /*endif*/
        }
        /*endfor*/
        break;
    default:
        break;
    }
    /*endswitch*/
    return len;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(modem_connect_tones_tx_state_t *) modem_connect_tones_tx_init(modem_connect_tones_tx_state_t *s,
                                                                           int tone_type)
{
    int alloced;

    alloced = false;
    if (s == NULL)
    {
        if ((s = (modem_connect_tones_tx_state_t *) span_alloc(sizeof(*s))) == NULL)
            return NULL;
        /*endif*/
        alloced = true;
    }
    /*endif*/
    s->tone_type = tone_type;
    switch (s->tone_type)
    {
    case MODEM_CONNECT_TONES_FAX_CNG:
        /* 0.5s of 1100Hz+-38Hz + 3.0s of silence repeating. Timing +-15% */
        s->tone_phase_rate = dds_phase_rate(1100.0);
        s->level = dds_scaling_dbm0(-11);
        s->duration_timer = milliseconds_to_samples(500 + 3000);
        s->mod_phase_rate = 0;
        s->tone_phase = 0;
        s->mod_phase = 0;
        s->mod_level = 0;
        s->hop_timer = 0;
        break;
    case MODEM_CONNECT_TONES_ANS:
    case MODEM_CONNECT_TONES_ANSAM:
        /* 0.2s of silence, then 2.6s to 4s of 2100Hz+-15Hz tone, then 75ms of silence. */
        s->tone_phase_rate = dds_phase_rate(2100.0);
        s->level = dds_scaling_dbm0(-11);
        if (s->tone_type == MODEM_CONNECT_TONES_ANSAM)
        {
            s->mod_phase_rate = dds_phase_rate(15.0);
            s->mod_level = s->level/5;
            s->duration_timer = milliseconds_to_samples(200 + 5000);
        }
        else
        {
            s->mod_phase_rate = 0;
            s->mod_level = 0;
            s->duration_timer = milliseconds_to_samples(200 + 2600);
        }
        /*endif*/
        s->tone_phase = 0;
        s->mod_phase = 0;
        s->hop_timer = 0;
        break;
    case MODEM_CONNECT_TONES_ANS_PR:
    case MODEM_CONNECT_TONES_ANSAM_PR:
        s->tone_phase_rate = dds_phase_rate(2100.0);
        s->level = dds_scaling_dbm0(-12);
        if (s->tone_type == MODEM_CONNECT_TONES_ANSAM_PR)
        {
            s->mod_phase_rate = dds_phase_rate(15.0);
            s->mod_level = s->level/5;
            s->duration_timer = milliseconds_to_samples(200 + 5000);
        }
        else
        {
            s->mod_phase_rate = 0;
            s->mod_level = 0;
            s->duration_timer = milliseconds_to_samples(200 + 3300);
        }
        /*endif*/
        s->tone_phase = 0;
        s->mod_phase = 0;
        s->hop_timer = milliseconds_to_samples(450);
        break;
    case MODEM_CONNECT_TONES_BELL_ANS:
        /* 0.2s of silence, then 2.6s to 4s of 2225Hz+-15Hz tone, then 75ms of silence. */
        s->tone_phase_rate = dds_phase_rate(2225.0);
        s->level = dds_scaling_dbm0(-11);
        s->mod_phase_rate = 0;
        s->mod_level = 0;
        s->duration_timer = milliseconds_to_samples(200 + 2600);
        s->tone_phase = 0;
        s->mod_phase = 0;
        s->hop_timer = 0;
        break;
    case MODEM_CONNECT_TONES_CALLING_TONE:
        /* 0.6s of 1300Hz+-15Hz + 2.0s of silence repeating. */
        s->tone_phase_rate = dds_phase_rate(1300.0);
        s->level = dds_scaling_dbm0(-11);
        s->duration_timer = milliseconds_to_samples(600 + 2000);
        s->mod_phase_rate = 0;
        s->tone_phase = 0;
        s->mod_phase = 0;
        s->mod_level = 0;
        s->hop_timer = 0;
        break;
    default:
        if (alloced)
            span_free(s);
        /*endif*/
        return NULL;
    }
    /*endswitch*/
    return s;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) modem_connect_tones_tx_release(modem_connect_tones_tx_state_t *s)
{
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) modem_connect_tones_tx_free(modem_connect_tones_tx_state_t *s)
{
    span_free(s);
    return 0;
}
/*- End of function --------------------------------------------------------*/

static void report_tone_state(modem_connect_tones_rx_state_t *s, int tone, int level)
{
    if (tone != s->tone_present)
    {
        if (s->tone_callback)
        {
            s->tone_callback(s->callback_data, tone, level, 0);
        }
        else
        {
            if (tone != MODEM_CONNECT_TONES_NONE)
                s->hit = tone;
            /*endif*/
        }
        /*endif*/
        s->tone_present = tone;
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

static void v21_put_bit(void *user_data, int bit)
{
    modem_connect_tones_rx_state_t *s;

    s = (modem_connect_tones_rx_state_t *) user_data;
    if (bit < 0)
    {
        /* Special conditions. */
        switch (bit)
        {
        case SIG_STATUS_CARRIER_DOWN:
            /* Only declare tone off, if we were the one to declare tone on. */
            if (s->tone_present == MODEM_CONNECT_TONES_FAX_PREAMBLE)
                report_tone_state(s, MODEM_CONNECT_TONES_NONE, -99);
            /* Fall through */
        case SIG_STATUS_CARRIER_UP:
            s->raw_bit_stream = 0;
            s->num_bits = 0;
            s->flags_seen = 0;
            s->framing_ok_announced = false;
            break;
        default:
            break;
        }
        /*endswitch*/
        return;
    }
    /*endif*/
    /* Look for enough FAX V.21 message preamble (back to back HDLC flag octets) to be sure
       we are really seeing preamble, and declare the signal to be present. Any change from
       preamble declares the signal to not be present, though it will probably be the body
       of the messages following the preamble. */
    s->raw_bit_stream = (s->raw_bit_stream << 1) | ((bit << 8) & 0x100);
    s->num_bits++;
    if ((s->raw_bit_stream & 0x7F00) == 0x7E00)
    {
        if ((s->raw_bit_stream & 0x8000))
        {
            /* Hit HDLC abort */
            s->flags_seen = 0;
        }
        else
        {
            /* Hit HDLC flag */
            if (s->flags_seen < HDLC_FRAMING_OK_THRESHOLD)
            {
                /* Check the flags are back-to-back when testing for valid preamble. This
                   greatly reduces the chances of false preamble detection, and anything
                   which doesn't send them back-to-back is badly broken. */
                if (s->num_bits != 8)
                    s->flags_seen = 0;
                /*endif*/
                if (++s->flags_seen >= HDLC_FRAMING_OK_THRESHOLD  &&  !s->framing_ok_announced)
                {
                    report_tone_state(s, MODEM_CONNECT_TONES_FAX_PREAMBLE, lfastrintf(fsk_rx_signal_power(&(s->v21rx))));
                    s->framing_ok_announced = true;
                }
                /*endif*/
            }
            /*endif*/
        }
        /*endif*/
        s->num_bits = 0;
    }
    else
    {
        if (s->flags_seen >= HDLC_FRAMING_OK_THRESHOLD)
        {
            if (s->num_bits == 8)
            {
                s->framing_ok_announced = false;
                s->flags_seen = 0;
            }
            /*endif*/
        }
        /*endif*/
    }
    /*endif*/
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) modem_connect_tones_rx(modem_connect_tones_rx_state_t *s,
                                         const int16_t amp[],
                                         int len)
{
    int i;
    int16_t notched;
    float v1;
    float famp;
    float filtered;
    float nb_dev;
    bool noisy;
    bool tone_test;
    bool off_test;

    switch (s->tone_type)
    {
    case MODEM_CONNECT_TONES_FAX_CNG:
        for (i = 0;  i < len;  i++)
        {
            famp = amp[i];
            /* A Cauer notch at 1100Hz, spread just wide enough to meet our detection bandwidth
               criteria. */
            /* Poles 0.736618498*exp(+-1047/4000 * PI * j)
               Zeroes exp(+-1099.5/4000 * PI * j) */
            v1 = 0.792928f*famp + 1.0018744927985f*s->znotch_1 - 0.54196833412465f*s->znotch_2;
            famp = v1 - 1.2994747954630f*s->znotch_1 + s->znotch_2;
            s->znotch_2 = s->znotch_1;
            s->znotch_1 = v1;
            notched = (int16_t) lfastrintf(famp);

            /* Estimate the overall energy in the channel, and the energy in
               the notch (i.e. overall channel energy - tone energy => noise).
               Use abs instead of multiply for speed (is it really faster?). */
            s->channel_level += ((abs(amp[i]) - s->channel_level) >> 5);
            s->notch_level += ((abs(notched) - s->notch_level) >> 5);
            if (s->channel_level > 70  &&  s->notch_level*6 < s->channel_level)
            {
                /* There is adequate energy in the channel, and it is mostly at 1100Hz. */
                if (s->tone_present != MODEM_CONNECT_TONES_FAX_CNG)
                {
                    if (++s->tone_cycle_duration >= milliseconds_to_samples(415))
                    {
                        report_tone_state(s,
                                          MODEM_CONNECT_TONES_FAX_CNG,
                                          lfastrintf(((s->channel_level == 0)  ?  (-96.329f + DBM0_MAX_POWER)  :  amplitude_ratio_to_db(s->channel_level/32768.0f)) + DBM0_MAX_POWER + 0.8f));
                    }
                    /*endif*/
                }
                /*endif*/
            }
            else
            {
                /* If the signal looks wrong, even for a moment, we consider this the
                   end of the tone. */
                if (s->tone_present == MODEM_CONNECT_TONES_FAX_CNG)
                    report_tone_state(s, MODEM_CONNECT_TONES_NONE, -99);
                /*endif*/
                s->tone_cycle_duration = 0;
            }
            /*endif*/
        }
        /*endfor*/
        break;
    case MODEM_CONNECT_TONES_FAX_PREAMBLE:
        /* Ignore any CED tone, and just look for V.21 preamble. */
        fsk_rx(&(s->v21rx), amp, len);
        break;
    case MODEM_CONNECT_TONES_FAX_CED_OR_PREAMBLE:
        /* Also look for V.21 preamble. A lot of machines don't send the 2100Hz burst. It
           might also not be seen all the way through the channel, due to switching delays. */
        fsk_rx(&(s->v21rx), amp, len);
        /* Now fall through and look for a 2100Hz tone */
    case MODEM_CONNECT_TONES_ANS:
        for (i = 0;  i < len;  i++)
        {
            famp = amp[i];
            /* A Cauer bandpass at 15Hz, with which we demodulate the AM signal. */
            /* Poles 0.9983989*exp(+-15/4000 * PI * j)
               Zeroes exp(0/4000 * PI * j) */
            v1 = fabs(famp) + 1.996667f*s->z15hz_1 - 0.9968004f*s->z15hz_2;
            filtered = 0.001599787f*(v1 - s->z15hz_2);
            s->z15hz_2 = s->z15hz_1;
            s->z15hz_1 = v1;
            s->am_level += abs((int) lfastrintf(filtered)) - (s->am_level >> 8);
            //printf("%9.1f %10.4f %9d %9d\n", famp, filtered, s->am_level, s->channel_level);
            /* A Cauer notch at 2100Hz, spread just wide enough to meet our detection bandwidth
               criteria. */
            /* Poles 0.7144255*exp(+-2105.612/4000 * PI * j)
               Zeroes exp(+-2099.9/4000 * PI * j) */
            v1 = 0.7552f*famp - 0.1183852f*s->znotch_1 - 0.5104039f*s->znotch_2;
            famp = v1 + 0.1567596f*s->znotch_1 + s->znotch_2;
            s->znotch_2 = s->znotch_1;
            s->znotch_1 = v1;
            notched = (int16_t) lfastrintf(famp);
            /* Estimate the overall energy in the channel, and the energy in
               the notch (i.e. overall channel energy - tone energy => noise).
               Use abs instead of multiply for speed (is it really faster?).
               Damp the overall energy a little more for a stable result.
               Damp the notch energy a little less, so we don't damp out the
               blip every time the phase reverses. */
            s->channel_level += ((abs(amp[i]) - s->channel_level) >> 5);
            s->notch_level += ((abs(notched) - s->notch_level) >> 4);
            {
                float re;
                float env;

                /* A complex resonator at 2100Hz, about 100Hz wide. On a noisy line it finds
                   the tone where the notch test cannot, as it looks at so much less of the
                   noise. Its output is scaled so a pure tone of amplitude A gives A/2,
                   against A*2/pi for channel_level. The phase reversals show as dips in it. */
                float im;

                re = 0.96f*(s->nb_re*-0.07845910f - s->nb_im*0.99691733f) + amp[i];
                im = 0.96f*(s->nb_re*0.99691733f + s->nb_im*-0.07845910f);
                /* The phase step from one output to the next gives the tone's frequency */
                s->nb_dre += (re*s->nb_re + im*s->nb_im - s->nb_dre)*(1.0f/32.0f);
                s->nb_dim += (im*s->nb_re - re*s->nb_im - s->nb_dim)*(1.0f/32.0f);
                s->nb_re = re;
                s->nb_im = im;
                env = 0.04f*sqrtf(s->nb_re*s->nb_re + s->nb_im*s->nb_im);
                s->nb_level += (env - s->nb_level)*(1.0f/32.0f);
                /* The 15Hz AM, from the resonator's envelope */
                v1 = env + 1.996667f*s->z15env_1 - 0.9968004f*s->z15env_2;
                filtered = 0.001599787f*(v1 - s->z15env_2);
                s->z15env_2 = s->z15env_1;
                s->z15env_1 = v1;
                s->am_env_level += fabsf(filtered) - s->am_env_level*(1.0f/256.0f);
            }
            /* This should cut off at about -43dBm0 */
            if (s->channel_level <= 70)
            {
                /* A dropout of up to 40ms in a tone already being timed (a lost or concealed
                   packet somewhere on the path) is not the end of the tone. Keep the cycle
                   timing running through it. Anything longer ends the tone. */
                if ((s->good_cycles > 0  ||  s->tone_present != MODEM_CONNECT_TONES_NONE)
                    &&
                    ++s->dropout < milliseconds_to_samples(40))
                {
                    s->tone_cycle_duration++;
                    /* The step rings the 15Hz AM filter, so the AM must be timed afresh */
                    s->tone_samples = 0;
                    s->am_samples = 0;
                    continue;
                }
                /*endif*/
                /* If the energy level is low for longer, we consider this the
                   end of the tone. */
                if (s->tone_present != MODEM_CONNECT_TONES_NONE)
                    report_tone_state(s, MODEM_CONNECT_TONES_NONE, -99);
                /*endif*/
                s->tone_cycle_duration = 0;
                s->good_cycles = 0;
                s->tone_on = false;
                s->dropout = 0;
                s->tone_samples = 0;
                continue;
            }
            /*endif*/
            s->dropout = 0;
            /* There is adequate energy in the channel. Is it mostly at 2100Hz? Either the
               notch takes nearly all of it, or, on a noisy line, the narrow resonator finds
               a strong tone and the notch still takes most of the energy. */
            s->tone_cycle_duration++;
            /* On a clean line, the notch test decides, as it always has. On a line too
               noisy for that, the resonator decides. It needs a strong tone within 50Hz
               of 2100Hz, and sees a phase reversal as a dip, or a jump in frequency. */
            s->notch_slow += (s->notch_level - s->notch_slow)*(1.0f/512.0f);
            noisy = (s->notch_slow*8.0f >= s->channel_level);
            if (noisy)
            {
                nb_dev = fabsf(atan2f(s->nb_dim, s->nb_dre) - 2.0f*3.14159265f*2100.0f/SAMPLE_RATE);
                tone_test = (s->nb_level*10.0f > s->channel_level*6.0f
                             &&
                             s->notch_level*3 < s->channel_level
                             &&
                             nb_dev < 2.0f*3.14159265f*50.0f/SAMPLE_RATE);
                off_test = (s->nb_level*2.0f < s->channel_level  ||  nb_dev > 2.0f*3.14159265f*150.0f/SAMPLE_RATE);
            }
            else
            {
                tone_test = (s->notch_level*6 < s->channel_level);
                off_test = (s->notch_level*5 > s->channel_level);
            }
            /*endif*/
            if (tone_test)
            {
                s->tone_off_samples = 0;
                s->tone_samples++;
                if (s->fast_ansam  &&  s->tone_present == MODEM_CONNECT_TONES_NONE)
                {
                    /* Any step in level (the tone starting, a dip, a dropout) rings the 15Hz
                       filter for a while, and can look like AM. So the AM only counts once the
                       tone has been steady for 200ms, and must then hold for 200ms. */
                    if (s->tone_samples > milliseconds_to_samples(200)
                        &&
                        ((noisy)  ?  (s->am_env_level*15.0f/256.0f > s->nb_level)  :  (s->am_level*15/256 > s->channel_level)))
                    {
                        s->am_samples++;
                    }
                    else
                    {
                        s->am_samples = 0;
                    }
                    /*endif*/
                }
                /*endif*/
                if (s->am_samples >= milliseconds_to_samples(200))
                {
                    /* 2100Hz with a steady 15Hz AM is ANSam. Report it now, so V.8 can start
                       its Te period, rather than waiting about 1.4s for three phase reversals.
                       A glitch on the path then cannot push CM past the end of a short ANSam. */
                    s->am_samples = 0;
                    report_tone_state(s,
                                      (s->good_cycles > 0)  ?  MODEM_CONNECT_TONES_ANSAM_PR  :  MODEM_CONNECT_TONES_ANSAM,
                                      lfastrintf(((s->channel_level == 0)  ?  (-96.329f + DBM0_MAX_POWER)  :  amplitude_ratio_to_db(s->channel_level/32768.0f)) + DBM0_MAX_POWER + 0.8f));
                }
                /*endif*/
                /* The notch test says yes, so we have the tone. */
                /* We should get a kick from the notch filter every 450+-25ms, as the phase reverses, for an
                   EC disable tone. For a simple answer tone, the tone should persist unbroken for longer. */
                if (!s->tone_on)
                {
                    if (s->tone_cycle_duration >= milliseconds_to_samples(450 - 25))
                    {
                        if (++s->good_cycles == 3)
                        {
                            report_tone_state(s,
                                              ((noisy)  ?  (s->am_env_level*15.0f/256.0f > s->nb_level)  :  (s->am_level*15/256 > s->channel_level))  ?  MODEM_CONNECT_TONES_ANSAM_PR  :  MODEM_CONNECT_TONES_ANS_PR,
                                              lfastrintf(((s->channel_level == 0)  ?  (-96.329f + DBM0_MAX_POWER)  :  amplitude_ratio_to_db(s->channel_level/32768.0f)) + DBM0_MAX_POWER + 0.8f));
                        }
                        /*endif*/
                    }
                    else if (s->good_cycles > 0)
                    {
                        /* A kick well inside a cycle, after good cycles, is a glitch on the
                           path (a slip or a concealed packet), not a phase reversal. Ignore it,
                           and keep timing the cycle from the last real reversal. */
                        s->tone_on = true;
                        continue;
                    }
                    else
                    {
                        s->good_cycles = 0;
                    }
                    /*endif*/
                    /* Cycles are timed from rising edge to rising edge */
                    s->tone_cycle_duration = 0;
                }
                else
                {
                    if (s->tone_cycle_duration >= milliseconds_to_samples(450 + 100))
                    {
                        if (s->tone_present == MODEM_CONNECT_TONES_NONE)
                        {
                            report_tone_state(s,
                                              ((noisy)  ?  (s->am_env_level*15.0f/256.0f > s->nb_level)  :  (s->am_level*15/256 > s->channel_level))  ?  MODEM_CONNECT_TONES_ANSAM  :  MODEM_CONNECT_TONES_ANS,
                                              lfastrintf(((s->channel_level == 0)  ?  (-96.329f + DBM0_MAX_POWER)  :  amplitude_ratio_to_db(s->channel_level/32768.0f)) + DBM0_MAX_POWER + 0.8f));
                        }
                        /*endif*/
                        s->good_cycles = 0;
                        s->tone_cycle_duration = milliseconds_to_samples(450 + 100);
                    }
                    /*endif*/
                }
                /*endif*/
                s->tone_on = true;
            }
            else if (off_test)
            {
                if (++s->tone_off_samples >= milliseconds_to_samples(50))
                    s->tone_samples = 0;
                /*endif*/
                if (s->tone_present == MODEM_CONNECT_TONES_ANS)
                {
                    report_tone_state(s, MODEM_CONNECT_TONES_NONE, -99);
                    s->good_cycles = 0;
                }
                else
                {
                    if (s->tone_cycle_duration >= milliseconds_to_samples(450 + 25))
                    {
                        /* The change came too late for a cycle of ANS_PR tone */
                        if (s->tone_present == MODEM_CONNECT_TONES_ANS_PR  ||  s->tone_present == MODEM_CONNECT_TONES_ANSAM_PR)
                            report_tone_state(s, MODEM_CONNECT_TONES_NONE, -99);
                        /*endif*/
                        s->good_cycles = 0;
                    }
                    /*endif*/
                }
                /*endif*/
                s->tone_on = false;
            }
            /*endif*/
        }
        /*endfor*/
        break;
    case MODEM_CONNECT_TONES_BELL_ANS:
        for (i = 0;  i < len;  i++)
        {
            famp = amp[i];
            /* A Cauer notch at 2225Hz, spread just wide enough to meet our detection bandwidth
               criteria. */
            /* Poles 0.7144255*exp(+-2230.612/4000 * PI * j)
               Zeroes exp(+-2224.9/4000 * PI * j) */
            v1 = 0.739651f*famp - 0.257384f*s->znotch_1 - 0.510404f*s->znotch_2;
            famp = v1 + 0.351437f*s->znotch_1 + s->znotch_2;
            s->znotch_2 = s->znotch_1;
            s->znotch_1 = v1;
            notched = (int16_t) lfastrintf(famp);

            /* Estimate the overall energy in the channel, and the energy in
               the notch (i.e. overall channel energy - tone energy => noise).
               Use abs instead of multiply for speed (is it really faster?). */
            s->channel_level += ((abs(amp[i]) - s->channel_level) >> 5);
            s->notch_level += ((abs(notched) - s->notch_level) >> 5);
            if (s->channel_level > 70  &&  s->notch_level*6 < s->channel_level)
            {
                /* There is adequate energy in the channel, and it is mostly at 2225Hz. */
                if (s->tone_present != MODEM_CONNECT_TONES_BELL_ANS)
                {
                    if (++s->tone_cycle_duration >= milliseconds_to_samples(415))
                    {
                        report_tone_state(s,
                                          MODEM_CONNECT_TONES_BELL_ANS,
                                          lfastrintf(((s->channel_level == 0)  ?  (-96.329f + DBM0_MAX_POWER)  :  amplitude_ratio_to_db(s->channel_level/32768.0f)) + DBM0_MAX_POWER + 0.8f));
                    }
                    /*endif*/
                }
                /*endif*/
            }
            else
            {
                /* If the signal looks wrong, even for a moment, we consider this the
                   end of the tone. */
                if (s->tone_present == MODEM_CONNECT_TONES_BELL_ANS)
                    report_tone_state(s, MODEM_CONNECT_TONES_NONE, -99);
                /*endif*/
                s->tone_cycle_duration = 0;
            }
            /*endif*/
        }
        /*endfor*/
        break;
    case MODEM_CONNECT_TONES_CALLING_TONE:
        for (i = 0;  i < len;  i++)
        {
            famp = amp[i];
            /* A Cauer notch at 1300Hz, spread just wide enough to meet our detection bandwidth
               criteria. */
            /* Poles 0.736618498*exp(+-1247/4000 * PI * j)
               Zeroes exp(+-1299.5/4000 * PI * j) */
            v1 = 0.755582f*famp + 0.820887174515f*s->znotch_1 - 0.541968324778f*s->znotch_2;
            famp = v1 - 1.0456667108f*s->znotch_1 + s->znotch_2;
            s->znotch_2 = s->znotch_1;
            s->znotch_1 = v1;
            notched = (int16_t) lfastrintf(famp);

            /* Estimate the overall energy in the channel, and the energy in
               the notch (i.e. overall channel energy - tone energy => noise).
               Use abs instead of multiply for speed (is it really faster?). */
            s->channel_level += ((abs(amp[i]) - s->channel_level) >> 5);
            s->notch_level += ((abs(notched) - s->notch_level) >> 5);
            if (s->channel_level > 70  &&  s->notch_level*6 < s->channel_level)
            {
                /* There is adequate energy in the channel, and it is mostly at 1300Hz. */
                if (s->tone_present != MODEM_CONNECT_TONES_CALLING_TONE)
                {
                    if (++s->tone_cycle_duration >= milliseconds_to_samples(415))
                    {
                        report_tone_state(s,
                                          MODEM_CONNECT_TONES_CALLING_TONE,
                                          lfastrintf(((s->channel_level == 0)  ?  (-96.329f + DBM0_MAX_POWER)  :  amplitude_ratio_to_db(s->channel_level/32768.0f)) + DBM0_MAX_POWER + 0.8f));
                    }
                    /*endif*/
                }
                /*endif*/
            }
            else
            {
                /* If the signal looks wrong, even for a moment, we consider this the
                   end of the tone. */
                if (s->tone_present == MODEM_CONNECT_TONES_CALLING_TONE)
                    report_tone_state(s, MODEM_CONNECT_TONES_NONE, -99);
                /*endif*/
                s->tone_cycle_duration = 0;
            }
            /*endif*/
        }
        /*endfor*/
        break;
    default:
        break;
    }
    /*endswitch*/
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) modem_connect_tones_rx_fillin(modem_connect_tones_rx_state_t *s, int len)
{
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(void) modem_connect_tones_rx_set_fast_ansam(modem_connect_tones_rx_state_t *s, bool fast)
{
    s->fast_ansam = fast;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) modem_connect_tones_rx_get(modem_connect_tones_rx_state_t *s)
{
    int x;

    x = s->hit;
    s->hit = MODEM_CONNECT_TONES_NONE;
    return x;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(modem_connect_tones_rx_state_t *) modem_connect_tones_rx_init(modem_connect_tones_rx_state_t *s,
                                                                           int tone_type,
                                                                           span_tone_report_func_t tone_callback,
                                                                           void *user_data)
{
    if (s == NULL)
    {
        if ((s = (modem_connect_tones_rx_state_t *) span_alloc(sizeof(*s))) == NULL)
            return NULL;
        /*endif*/
    }
    /*endif*/

    s->real_time_reports = (tone_type & MODEM_CONNECT_TONES_REAL_TIME_REPORTS) != 0;
    /* Remove any tone modifiers in the upper bits of the tone type */
    s->tone_type = tone_type & 0xFFF;
    switch (s->tone_type)
    {
    case MODEM_CONNECT_TONES_FAX_PREAMBLE:
    case MODEM_CONNECT_TONES_FAX_CED_OR_PREAMBLE:
        fsk_rx_init(&(s->v21rx), &preset_fsk_specs[FSK_V21CH2], FSK_FRAME_MODE_SYNC, v21_put_bit, s);
        fsk_rx_set_signal_cutoff(&(s->v21rx), -45.5f);
        break;
    case MODEM_CONNECT_TONES_ANS_PR:
    case MODEM_CONNECT_TONES_ANSAM:
    case MODEM_CONNECT_TONES_ANSAM_PR:
        /* Treat these all the same for receive purposes */
        s->tone_type = MODEM_CONNECT_TONES_ANS;
        break;
    default:
        break;
    }
    /*endswitch*/
    s->channel_level = 0;
    s->notch_level = 0;
    s->am_level = 0;
    s->tone_present = MODEM_CONNECT_TONES_NONE;
    s->tone_cycle_duration = 0;
    s->good_cycles = 0;
    s->dropout = 0;
    s->fast_ansam = false;
    s->tone_samples = 0;
    s->tone_off_samples = 0;
    s->am_samples = 0;
    s->hit = MODEM_CONNECT_TONES_NONE;
    s->tone_on = false;
    s->tone_callback = tone_callback;
    s->callback_data = user_data;
    s->znotch_1 = 0.0f;
    s->znotch_2 = 0.0f;
    s->z15hz_1 = 0.0f;
    s->z15hz_2 = 0.0f;
    s->nb_re = 0.0f;
    s->nb_im = 0.0f;
    s->nb_level = 0.0f;
    s->nb_dre = 0.0f;
    s->nb_dim = 0.0f;
    s->notch_slow = 0.0f;
    s->z15env_1 = 0.0f;
    s->z15env_2 = 0.0f;
    s->am_env_level = 0.0f;
    s->num_bits = 0;
    s->flags_seen = 0;
    s->framing_ok_announced = false;
    s->raw_bit_stream = 0;
    return s;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) modem_connect_tones_rx_release(modem_connect_tones_rx_state_t *s)
{
    return 0;
}
/*- End of function --------------------------------------------------------*/

SPAN_DECLARE(int) modem_connect_tones_rx_free(modem_connect_tones_rx_state_t *s)
{
    span_free(s);
    return 0;
}
/*- End of function --------------------------------------------------------*/
/*- End of file ------------------------------------------------------------*/
