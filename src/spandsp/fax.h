/*
 * SpanDSP - a series of DSP components for telephony
 *
 * fax.h - definitions for analogue line ITU T.30 fax processing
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

#if !defined(_SPANDSP_FAX_H_)
#define _SPANDSP_FAX_H_

/*! \page fax_page FAX over analogue modem handling

\section fax_page_sec_1 What does it do?

\section fax_page_sec_2 How does it work?
*/

typedef struct fax_state_s fax_state_t;

#if defined(__cplusplus)
extern "C"
{
#endif

/*! Apply T.30 receive processing to a block of audio samples.
    \brief Apply T.30 receive processing to a block of audio samples.
    \param s The FAX context.
    \param amp The audio sample buffer.
    \param len The number of samples in the buffer.
    \return The number of samples unprocessed. This should only be non-zero if
            the software has reached the end of the FAX call.
*/
SPAN_DECLARE(int) fax_rx(fax_state_t *s, int16_t *amp, int len);

/*! Apply fake T.30 receive processing when a block of audio samples is missing (e.g due
    to packet loss).
    \brief Apply fake T.30 receive processing.
    \param s The FAX context.
    \param len The number of samples to fake.
    \return The number of samples unprocessed. This should only be non-zero if
            the software has reached the end of the FAX call.
*/
SPAN_DECLARE(int) fax_rx_fillin(fax_state_t *s, int len);

/*! Apply T.30 transmit processing to generate a block of audio samples.
    \brief Apply T.30 transmit processing to generate a block of audio samples.
    \param s The FAX context.
    \param amp The audio sample buffer.
    \param max_len The number of samples to be generated.
    \return The number of samples actually generated. This will be zero when
            there is nothing to send.
*/
SPAN_DECLARE(int) fax_tx(fax_state_t *s, int16_t *amp, int max_len);

/*! Select whether silent audio will be sent when FAX transmit is idle.
    \brief Select whether silent audio will be sent when FAX transmit is idle.
    \param s The FAX context.
    \param transmit_on_idle True if silent audio should be output when the FAX transmitter is
           idle. False to transmit zero length audio when the FAX transmitter is idle. The default
           behaviour is false.
*/
SPAN_DECLARE(void) fax_set_transmit_on_idle(fax_state_t *s, int transmit_on_idle);

/*! As the calling side, send V.8 CM after a plain answer tone (CED) as well as after ANSam
    ("V.34 first"), and fall back to T.30 as soon as V.21 HDLC (DIS) is heard. Without this,
    V.8 sends CM after ANSam only.
    \brief Select CM after a plain answer tone.
    \param s The FAX context.
    \param on True to enable. */
SPAN_DECLARE(void) fax_set_v8_cm_on_answer_tone(fax_state_t *s, bool on);
#define SPANDSP_HAS_V8_CM_ON_ANS 1

/*! Select whether a calling FAX, after V.8 has not happened (plain ANS, or no answer
    tone), sends CI to start V.8 when the answering FAX's DIS has the V.8 capability bit
    set (T.30 6.1.4). If the answerer does not answer the CI with ANSam, T.30 carries on
    with its next DIS.
    \brief Select CI on a DIS with the V.8 bit.
    \param s The FAX context.
    \param on True to send CI. */
SPAN_DECLARE(void) fax_set_v8_ci_on_dis(fax_state_t *s, bool on);
#define SPANDSP_HAS_V8_CI_ON_DIS 1

/*! Select whether talker echo protection tone will be sent for the image modems.
    \brief Select whether TEP will be sent for the image modems.
    \param s The FAX context.
    \param use_tep True if TEP should be sent.
*/
SPAN_DECLARE(void) fax_set_tep_mode(fax_state_t *s, int use_tep);

/*! Get a pointer to the T.30 engine associated with a FAX context.
    \brief Get a pointer to the T.30 engine associated with a FAX context.
    \param s The FAX context.
    \return A pointer to the T.30 context, or NULL.
*/
SPAN_DECLARE(t30_state_t *) fax_get_t30_state(fax_state_t *s);

/*! Get a pointer to the logging context associated with a FAX context.
    \brief Get a pointer to the logging context associated with a FAX context.
    \param s The FAX context.
    \return A pointer to the logging context, or NULL.
*/
SPAN_DECLARE(logging_state_t *) fax_get_logging_state(fax_state_t *s);

/*! Restart a FAX context.
    \brief Restart a FAX context.
    \param s The FAX context.
    \param calling_party True if the context is for a calling party. False if the
           context is for an answering party.
    \return 0 for OK, else -1. */
SPAN_DECLARE(int) fax_restart(fax_state_t *s, bool calling_party);

/*! Get the V.34 half-duplex rates of a call. T.30 reports the V.17/V.29/V.27ter rate in its
    statistics (V.27ter 2400bps in a V.34 DCS), so a V.34 call must be reported from here.
    \param s The FAX context.
    \param data_rate The primary channel data rate of the last page sent or received in bps,
           or before the first page the rate the MPh exchange chose. 0 if V.34 was not used.
    \param control_rate The control channel rate, 1200 or 2400bps. 0 if V.34 was not used.
    \return True if V.34 half-duplex was used (a primary channel rate is known). */
SPAN_DECLARE(bool) fax_get_v34_rates(fax_state_t *s, int *data_rate, int *control_rate);
#define SPANDSP_HAS_V34_RATES 1

/*! Why a V.34 call was ended by this end, if it was.
    \param s The FAX context.
    \return "primary_floor" (DCN sent: pages failed at the lowest primary channel rate),
            "control_channel_lost" (the control channel could not be brought back, so the
            call was dropped), or NULL. */
SPAN_DECLARE(const char *) fax_get_v34_end_reason(fax_state_t *s);
#define SPANDSP_HAS_V34_END_REASON 1

/*! Get the size of the fax_state_t as this library was built. A program that allocates
    the structure itself (with SPANDSP_EXPOSE_INTERNAL_STRUCTURES, e.g. FreeSWITCH's
    mod_spandsp) must check this against its own sizeof() before using the library: a
    library built from newer private headers would otherwise overrun the allocation.
    \return The size in bytes. */
SPAN_DECLARE(size_t) fax_state_size(void);
#define SPANDSP_HAS_STATE_SIZE 1

/*! Initialise a FAX context.
    \brief Initialise a FAX context.
    \param s The FAX context.
    \param calling_party True if the context is for a calling party. False if the
           context is for an answering party.
    \return A pointer to the FAX context, or NULL if there was a problem.
*/
SPAN_DECLARE(fax_state_t *) fax_init(fax_state_t *s, bool calling_party);

/*! Release a FAX context.
    \brief Release a FAX context.
    \param s The FAX context.
    \return 0 for OK, else -1. */
SPAN_DECLARE(int) fax_release(fax_state_t *s);

/*! Free a FAX context.
    \brief Free a FAX context.
    \param s The FAX context.
    \return 0 for OK, else -1. */
SPAN_DECLARE(int) fax_free(fax_state_t *s);

#if defined(__cplusplus)
}
#endif

#endif
/*- End of file ------------------------------------------------------------*/
