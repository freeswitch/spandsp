/*
 * SpanDSP - a series of DSP components for telephony
 *
 * private/t38_gateway.h - A T.38, less the packet exchange part
 *
 * Written by Steve Underwood <steveu@coppice.org>
 *
 * Copyright (C) 2005, 2006, 2007 Steve Underwood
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

#if !defined(_SPANDSP_PRIVATE_T38_GATEWAY_H_)
#define _SPANDSP_PRIVATE_T38_GATEWAY_H_

/*! The number of HDLC transmit buffers */
#define T38_TX_HDLC_BUFS        256
/*! The maximum length of an HDLC frame buffer. This must be big enough for ECM frames. */
#define T38_MAX_HDLC_LEN        260
/*! The receive buffer length */
#define T38_RX_BUF_LEN          2048

/*!
    T.38 gateway T.38 side channel descriptor.
*/
typedef struct
{
    /*! \brief Core T.38 IFP support */
    t38_core_state_t t38;

    /*! \brief If NSF, NSC, and NSS are to be suppressed by altering their contents to
               something the far end will not recognise, this is the amount to overwrite. */
    int suppress_nsx_len[2];
    /*! \brief If NSF, NSC, and NSS are to be suppressed by altering their contents to
               something the far end will not recognise, this is the string to use for overwriting. */
    uint8_t suppress_nsx_string[2][MAX_NSX_SUPPRESSION];

    /*! \brief True if we need to corrupt the HDLC frame in progress, so the receiver cannot
               interpret it. The two values are for the two directions. */
    bool corrupt_current_frame[2];

    /*! \brief the current class of field being received - i.e. none, non-ECM or HDLC */
    int current_rx_field_class;
    /*! \brief The T.38 indicator currently in use */
    int in_progress_rx_indicator;

    /*! \brief The current T.38 data type being sent. */
    int current_tx_data_type;
} t38_gateway_t38_state_t;

/*!
    T.38 gateway audio side channel descriptor.
*/
typedef struct
{
    /*! \brief The FAX modem set for the audio side fo the gateway. */
    fax_modems_state_t modems;
} t38_gateway_audio_state_t;

/*!
    T.38 gateway T.38 side state.
*/
typedef struct
{
    /*! \brief non-ECM and HDLC modem receive data buffer. */
    uint8_t data[T38_RX_BUF_LEN];
    /*! \brief Current pointer into the data buffer. */
    int data_ptr;
    /*! \brief The current octet being received as non-ECM data. */
    uint16_t bit_stream;
    /*! \brief The number of bits taken from the modem for the current scan row. This
               is used during non-ECM transmission with fill bit removal to see that
               T.38 packet transmissions do not stretch too far apart. */
    int bits_absorbed;
    /*! \brief The current bit number in the current non-ECM octet. */
    int bit_no;
    /*! \brief Progressively calculated CRC for HDLC messages received from a modem. */
    uint16_t crc;
    /*! \brief True if non-ECM fill bits are to be stripped when sending image data. */
    bool fill_bit_removal;
    /*! \brief The number of octets to send in each image packet (non-ECM or ECM) at
               the current rate and the current specified packet interval. */
    int octets_per_data_packet;

    /*! \brief The number of bits into the non-ECM buffer */
    int in_bits;
    /*! \brief The number of octets fed out from the non-ECM buffer */
    int out_octets;
} t38_gateway_to_t38_state_t;

/*!
    T.38 gateway HDLC buffer.
*/
typedef struct
{
    /*! \brief HDLC message buffers. */
    uint8_t buf[T38_MAX_HDLC_LEN];
    /*! \brief HDLC message lengths. */
    int16_t len;
    /*! \brief HDLC message status flags. */
    uint16_t flags;
    /*! \brief HDLC buffer contents. */
    int16_t contents;
} t38_gateway_hdlc_buf_t;

/*!
    T.38 gateway HDLC state.
*/
typedef struct
{
    /*! \brief HDLC message buffers. */
    t38_gateway_hdlc_buf_t buf[T38_TX_HDLC_BUFS];
    /*! \brief HDLC buffer number for input. */
    int in;
    /*! \brief HDLC buffer number for output. */
    int out;
} t38_gateway_hdlc_state_t;

#if defined(SPANDSP_SUPPORT_V34)
/*!
    T.38 gateway V.8 and V.34 half-duplex relay state (T.38 version 3, T.30 Annex F).
*/
typedef struct
{
    /*! \brief Where the relay is: unchecked, off, watching for ANSam, V.8, or V.34 */
    int phase;
    /*! \brief True if our audio side is the V.8 calling side */
    bool calling;
    /*! \brief True if our audio side sends the primary channel (the image) */
    bool source;
    /*! \brief V.8 on the audio side */
    v8_state_t v8;
    /*! \brief True once V.8 has nothing more to send */
    bool v8_tx_done;
    /*! \brief True once the v8-ansam indicator has gone to the T.38 side */
    bool ansam_sent;
    /*! \brief True while V.8 waits for the T.38 side's cm-message or jm-message */
    bool v8_waiting;
    /*! \brief The CM profile the T.38 side sent, or 0 */
    int t38_cm_profile;
    /*! \brief Samples until a V.8 wait gives up */
    int v8_timer;
    /*! \brief Samples left for the ANSam watch */
    int watch_timer;
    /*! \brief The primary channel rate the T.38 side announced, or 0 */
    int t38_rate;
    /*! \brief The primary channel rate we last announced to the T.38 side, or 0 */
    int announced_rate;
    /*! \brief The V.34 indicator we last sent to the T.38 side, or -1 */
    int t38_tx_indicator;
    /*! \brief True once the audio control channel has come up */
    bool cc_up;
    /*! \brief True once our audio control channel has started sending data */
    bool tx_cc_started;
    /*! \brief True while the audio primary channel is being received */
    bool rx_pri;
    /*! \brief The channel the audio HDLC receiver feeds (0 control, 1 primary) */
    int rx_channel;
    /*! \brief A run of ones on the received control channel */
    int ones_run;
    /*! \brief The HDLC transmitter for the audio V.34 modem */
    hdlc_tx_state_t hdlc_tx;
    /*! \brief The channel being sent on the audio side (0 control, 1 primary) */
    int tx_channel;
    /*! \brief The audio modem's transmit stage last seen */
    int last_tx_stage;
    /*! \brief True while sending ones on the control channel, before the primary channel */
    bool send_ones;
    /*! \brief The number of those ones sent */
    int ones_sent;
    /*! \brief True once the far modem's control channel has stopped */
    bool far_quiet;
    /*! \brief True while the primary channel turns off */
    bool hold_hdlc;
    /*! \brief True once a recipient's control channel restart has been asked for */
    bool cc_requested;
    /*! \brief A channel change waiting for the end of a flag */
    int pending;
    /*! \brief The last bits sent, to find the end of a flag */
    int last8;
    /*! \brief The rate the audio V.34 modem started with */
    int start_rate;
    /*! \brief Samples sent to the audio side, as a clock */
    int64_t samples;
    /*! \brief The first frame of the last message from T.38 to the audio side */
    uint8_t last_first[T38_MAX_HDLC_LEN];
    /*! \brief Its length */
    int last_first_len;
    /*! \brief When it went */
    int64_t last_first_time;
    /*! \brief True while the rest of a repeated message is dropped */
    bool dropping;
    /*! \brief True once the audio side has sent a frame since */
    bool answered;
    /*! \brief When the audio side last sent a frame */
    int64_t answer_time;
    /*! \brief True while the frames of a message from T.38 go to the audio side */
    bool in_group;
    /*! \brief Repeated messages from T.38 dropped */
    int repeats_dropped;
    /*! \brief Frames relayed: [0] T.38 to audio, [1] audio to T.38; [x][0] control, [x][1] primary */
    int frames[2][2];
} t38_gateway_v34_state_t;
#endif

/*!
    T.38 gateway core descriptor.
*/
typedef struct
{
    /*! \brief A bit mask of the currently supported modem types. */
    int supported_modems;
    /*! \brief True if ECM FAX mode is allowed through the gateway. */
    bool ecm_allowed;

    /*! \brief True if in image data modem is to use short training. This usually
               follows image_data_mode, but in ECM mode T.30 defines recovery
               conditions in which long training is used for image data. */
    bool short_train;
    /*! \brief True if in image data mode, as opposed to TCF mode. */
    bool image_data_mode;
    /*! \brief The minimum permitted bits per FAX scan line row. */
    int min_row_bits;

    /*! \brief True if we should count the next MCF as a page end, else false */
    bool count_page_on_mcf;
    /*! \brief The number of pages for which a confirm (MCF) message was returned. */
    int pages_confirmed;

    /*! \brief True if we are in error correcting (ECM) mode */
    bool ecm_mode;
    /*! \brief The current bit rate for the fast modem. */
    int fast_bit_rate;
    /*! \brief The current fast receive modem type. */
    int fast_rx_modem;
    /*! \brief The type of fast receive modem currently active, which may be T38_NONE */
    int fast_rx_active;

    /*! \brief The current timed operation. */
    int timed_mode;
    /*! \brief The number of samples until the next timeout event */
    int samples_to_timeout;

    /*! Buffer for HDLC and non-ECM data going to the T.38 channel */
    t38_gateway_to_t38_state_t to_t38;
    /*! Buffer for data going to an HDLC modem. */
    t38_gateway_hdlc_state_t hdlc_to_modem;
    /*! Buffer for data going to a non-ECM mode modem. */
    t38_non_ecm_buffer_state_t non_ecm_to_modem;

    /*! \brief A pointer to a callback routine to be called when frames are
        exchanged. */
    t38_gateway_real_time_frame_handler_t real_time_frame_handler;
    /*! \brief An opaque pointer supplied in real time frame callbacks. */
    void *real_time_frame_user_data;
#if defined(SPANDSP_SUPPORT_V34)
    /*! V.8 and V.34 half-duplex relay */
    t38_gateway_v34_state_t v34;
#endif
} t38_gateway_core_state_t;

/*!
    T.38 gateway state.
*/
struct t38_gateway_state_s
{
    /*! T.38 side state */
    t38_gateway_t38_state_t t38x;
    /*! Audio side state */
    t38_gateway_audio_state_t audio;
    /*! T.38 core state */
    t38_gateway_core_state_t core;

    /*! \brief Error and flow logging control */
    logging_state_t logging;
};

#endif
/*- End of file ------------------------------------------------------------*/
