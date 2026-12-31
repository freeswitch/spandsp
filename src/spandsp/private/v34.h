/*
 * SpanDSP - a series of DSP components for telephony
 *
 * private/v34.h - ITU V.34 modem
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

#if !defined(_SPANDSP_PRIVATE_V34_H_)
#define _SPANDSP_PRIVATE_V34_H_

/*! The number of taps in the info data transmit pulse shaping filter */
#define V34_INFO_TX_FILTER_STEPS            9
#define V34_TX_FILTER_STEPS                 31

#define V34_RX_FILTER_STEPS                 27
#define V34_RX_PULSESHAPER_COEFF_SETS       192
#define V34_RX_CC_PULSESHAPER_COEFF_SETS    12

#define V34_EQUALIZER_PRE_LEN               63
#define V34_EQUALIZER_POST_LEN              63
#define V34_EQUALIZER_MASK                  127

/*! The offset between x index values, and what they mean in terms of the V.34
    spec numbering */
#define V34_XOFF                            3

#define V34_RX_PULSESHAPER_GAIN             1.000000f

extern const complexf_t v34_constellation[16];

#if defined(SPANDSP_USE_FIXED_POINT)
typedef int16_t v34_rx_shaper_t[V34_RX_PULSESHAPER_COEFF_SETS][V34_RX_FILTER_STEPS];
typedef int16_t cc_rx_shaper_t[V34_RX_CC_PULSESHAPER_COEFF_SETS][V34_RX_FILTER_STEPS];
#else
typedef float v34_rx_shaper_t[V34_RX_PULSESHAPER_COEFF_SETS][V34_RX_FILTER_STEPS];
typedef float cc_rx_shaper_t[V34_RX_CC_PULSESHAPER_COEFF_SETS][V34_RX_FILTER_STEPS];
#endif

typedef const uint8_t conv_encode_table_t[16];
typedef const uint8_t conv_decode_table_t[4];

enum
{
    V34_MODULATION_V34 = 0,
    V34_MODULATION_CC,
    V34_MODULATION_TONES,
    V34_MODULATION_L1_L2,
    V34_MODULATION_SILENCE
};

enum v34_rx_stages_e
{
    V34_RX_STAGE_INFO0 = 1,
    V34_RX_STAGE_INFOH,
    V34_RX_STAGE_INFO1C,
    V34_RX_STAGE_INFO1A,
    V34_RX_STAGE_TONE_A,
    V34_RX_STAGE_TONE_B,
    V34_RX_STAGE_L1_L2,
    V34_RX_STAGE_CC,
    V34_RX_STAGE_PRIMARY_CHANNEL
};

enum v34_tx_stages_e
{
    /*! \brief An initial bit of extra preamble ahead of the first INFO0, to ensure
               bit synchronisation is OK by the first bit of INFO0 */
    V34_TX_STAGE_INITIAL_PREAMBLE = 1,
    /*! \brief INFO0 is being transmitted the first time */
    V34_TX_STAGE_INFO0,
    /*! \brief Transmitting A while waiting for 50ms timeout */
    V34_TX_STAGE_INITIAL_A,
    /*! \brief Transmitting A while waiting for received INFO0c */
    V34_TX_STAGE_FIRST_A,
    V34_TX_STAGE_FIRST_NOT_A,
    V34_TX_STAGE_FIRST_NOT_A_REVERSAL_SEEN,
    V34_TX_STAGE_SECOND_A,
    /*! \brief L1 is being transmitted */
    V34_TX_STAGE_L1,
    /*! \brief L2 is being transmitted */
    V34_TX_STAGE_L2,
    V34_TX_STAGE_POST_L2_A,
    V34_TX_STAGE_POST_L2_NOT_A,
    V34_TX_STAGE_A_SILENCE,
    V34_TX_STAGE_PRE_INFO1_A,
    /*! \brief INFO1 is being trasnmitted */
    V34_TX_STAGE_INFO1,

    V34_TX_STAGE_FIRST_B,
    V34_TX_STAGE_FIRST_B_INFO_SEEN,
    V34_TX_STAGE_FIRST_NOT_B_WAIT,
    V34_TX_STAGE_FIRST_NOT_B,
    V34_TX_STAGE_FIRST_B_SILENCE,
    V34_TX_STAGE_FIRST_B_POST_REVERSAL_SILENCE,
    V34_TX_STAGE_SECOND_B,
    V34_TX_STAGE_SECOND_B_WAIT,
    V34_TX_STAGE_SECOND_NOT_B,
    /*! \brief INFO0 is being resent on a bad startup */
    V34_TX_STAGE_INFO0_RETRY,

    V34_TX_STAGE_FIRST_S,
    V34_TX_STAGE_FIRST_NOT_S,
    /*! \brief The optional MD is being transmitted */
    V34_TX_STAGE_MD,
    V34_TX_STAGE_SECOND_S,
    V34_TX_STAGE_SECOND_NOT_S,
    /*! \brief TRN is being transmitted */
    V34_TX_STAGE_TRN,
    /*! \brief J is being transmitted */
    V34_TX_STAGE_J,
    /*! \brief J' is being transmitted */
    V34_TX_STAGE_J_DASHED,
    /*! \brief MP is being transmitted */
    V34_TX_STAGE_MP,
    /*! \brief Silence, while the call modem waits for J in phase 3 */
    V34_TX_STAGE_WAIT_J,
    /*! \brief Silence before S */
    V34_TX_STAGE_PRE_S,
    /*! \brief Silence, while the answer modem waits for J at the end of phase 3 */
    V34_TX_STAGE_WAIT_PHASE4,
    /*! \brief E is being transmitted */
    V34_TX_STAGE_E,
    /*! \brief B1 is being transmitted */
    V34_TX_STAGE_B1,
    /*! \brief Data mode */
    V34_TX_STAGE_DATA,

    /*! \brief Half-duplex phase 2 stages (V.34/12.2) */
    /*! \brief Tone after INFO0 */
    V34_TX_STAGE_HDX_FIRST_TONE,
    /*! \brief Source: the 40ms wait before reversing the tone */
    V34_TX_STAGE_HDX_REVERSAL_DELAY,
    /*! \brief The 10ms of tone after the reversal */
    V34_TX_STAGE_HDX_REVERSED_TONE,
    /*! \brief Recipient: silence while L1 and L2 are received */
    V34_TX_STAGE_HDX_WAIT_L2,
    /*! \brief Recipient: tone, waiting for the source's tone */
    V34_TX_STAGE_HDX_SECOND_TONE,
    /*! \brief Recipient: 25ms more tone before INFOh */
    V34_TX_STAGE_HDX_SECOND_TONE_WAIT,
    /*! \brief Source: tone after L2, until INFOh is received */
    V34_TX_STAGE_HDX_POST_L2_TONE,
    /*! \brief Half-duplex phase 2: INFO0 again, as error recovery */
    V34_TX_STAGE_HDX_INFO0_REPEAT,

    /*! \brief Half-duplex control channel stages */
    /*! \brief Sh and !Sh are being transmitted */
    V34_TX_STAGE_HDX_SH,
    /*! \brief The first ALT is being transmitted */
    V34_TX_STAGE_HDX_FIRST_ALT,
    /*! \brief The PPh is being transmitted */
    V34_TX_STAGE_HDX_PPH,
    /*! \brief The second ALT is being transmitted */
    V34_TX_STAGE_HDX_SECOND_ALT,
    /*! \brief MPh is being transmitted */
    V34_TX_STAGE_HDX_MPH,
    /*! \brief E is being transmitted */
    V34_TX_STAGE_HDX_E,
    V34_TX_STAGE_HDX_CC_DATA,
    /*! \brief 4T of scrambled ones, to end the control channel (V.34/12.6.3) */
    V34_TX_STAGE_HDX_CC_TURN_OFF,
    /*! \brief 35ms of scrambled ones, to end the primary channel (V.34/12.5.3.1) */
    V34_TX_STAGE_HDX_PRI_TURN_OFF,
    /*! \brief Half-duplex control channel retrain (V.34/12.8): sending AC */
    V34_TX_STAGE_HDX_AC
};

enum v34_events_e
{
    V34_EVENT_NONE = 0,
    V34_EVENT_TONE_SEEN,
    V34_EVENT_REVERSAL_1,
    V34_EVENT_REVERSAL_2,
    V34_EVENT_REVERSAL_3,
    V34_EVENT_INFO0_OK,
    V34_EVENT_INFO0_BAD,
    V34_EVENT_INFO1_OK,
    V34_EVENT_INFO1_BAD,
    V34_EVENT_INFOH_OK,
    V34_EVENT_INFOH_BAD,
    V34_EVENT_L2_SEEN,
    V34_EVENT_S
};

/*! Bits in v34_rx_state_t.pri_events, set by the primary channel receiver during phases 3 and 4.
    They are cumulative, so the transmitter cannot miss an event. */
enum
{
    /*! The S to S-bar transition has been seen */
    V34_PRI_EVENT_S_BAR = 0x01,
    /*! A J sequence has been received */
    V34_PRI_EVENT_J = 0x02,
    /*! A J' sequence has been received */
    V34_PRI_EVENT_J_DASHED = 0x04,
    /*! An MP sequence has been received correctly */
    V34_PRI_EVENT_MP = 0x08,
    /*! An MP' sequence (MP with the acknowledge bit set) has been received correctly */
    V34_PRI_EVENT_MP_DASHED = 0x10,
    /*! An E sequence has been received */
    V34_PRI_EVENT_E = 0x20,
    /*! The signal has dropped after being present */
    V34_PRI_EVENT_SIGNAL_LOST = 0x40,
    /*! \brief Half-duplex: TRN has been received for the length INFOh set */
    V34_PRI_EVENT_TRN_DONE = 0x80
};

/*! Stages of the primary channel receiver during phases 3 and 4 */
enum
{
    V34_PRI_RX_IDLE = 0,
    /*! Looking for signal S */
    V34_PRI_RX_WAIT_S,
    /*! S seen, looking for the S to S-bar transition */
    V34_PRI_RX_S,
    /*! In S-bar */
    V34_PRI_RX_S_BAR,
    /*! In PP, training the equalizer from the known sequence */
    V34_PRI_RX_PP,
    /*! In TRN, refining the equalizer and checking the descrambled bits are all ones */
    V34_PRI_RX_TRN,
    /*! Receiving differentially encoded data (J, J', MP, MP', E) */
    V34_PRI_RX_DIFF,
    /*! Waiting for the far end to go quiet */
    V34_PRI_RX_WAIT_QUIET,
    /*! \brief B1 and data mode */
    V34_PRI_RX_DATA
};

#define V34_PRI_EQ_PRE_LEN                  15
#define V34_PRI_EQ_POST_LEN                 15
#define V34_PRI_EQ_LEN                      (V34_PRI_EQ_PRE_LEN + 1 + V34_PRI_EQ_POST_LEN)
#define V34_PRI_EQ_BUF_MASK                 63
#define V34_PRI_HISTORY                     32
#define V34_PRI_CANDIDATES                  64
#define V34_PRI_CAND_BITS                   192

typedef struct
{
    bool support_baud_rate_low_carrier[6];
    bool support_baud_rate_high_carrier[6];
    bool support_power_reduction;
    uint8_t max_baud_rate_difference;
    bool support_1664_point_constellation;
    uint8_t tx_clock_source;
    bool from_cme_modem;
    bool rate_3429_allowed;
} v34_capabilities_t;

typedef struct
{
    bool use_high_carrier;
    int pre_emphasis;
    int max_bit_rate;
} info1c_baud_rate_parms_t;

typedef struct
{
    int power_reduction;
    int additional_power_reduction;
    int md;
    int freq_offset;
    info1c_baud_rate_parms_t rate_data[6];
} info1c_t;

typedef struct
{
    int power_reduction;
    int additional_power_reduction;
    int md;
    int freq_offset;
    bool use_high_carrier;
    int preemphasis_filter;
    int max_data_rate;
    int baud_rate_a_to_c;
    int baud_rate_c_to_a;
} info1a_t;

typedef struct
{
    int power_reduction;
    int length_of_trn;
    bool use_high_carrier;
    int preemphasis_filter;
    int baud_rate;
    bool trn16;
} infoh_t;

typedef struct
{
    int type;
    int bit_rate_a_to_c;
    int bit_rate_c_to_a;
    int aux_channel_supported;
    int trellis_size;
    bool use_non_linear_encoder;
    bool expanded_shaping;
    bool mp_acknowledged;
    int signalling_rate_mask;
    bool asymmetric_rates_allowed;
    /*! \brief Only in an MP1 message */
    complexi16_t precoder_coeffs[3];
} mp_t;

typedef struct
{
    int type;
    int max_data_rate;
    int control_channel_2400;
    int trellis_size;
    bool use_non_linear_encoder;
    bool expanded_shaping;
    int signalling_rate_mask;
    bool asymmetric_rates_allowed;
    /*! \brief Only in an MPH1 message */
    complexi16_t precoder_coeffs[3];
} mph_t;

/*! The set of working parameters, which defines operation at the current settings */
typedef struct
{
    /*! \brief The code (0-16) for the maximum bit rate */
    int max_bit_rate_code;
    /*! \brief Parameters for the current bit rate and baud rate */
    int bit_rate;
    /*! \brief Bits per high mapping frame. A low mapping frame is one bit less. */
    int b;
    int j;
    /*! \brief The number of shell mapped bits */
    int k;
    int l;
    int m;
    int p;
    /*! \brief The number of uncoded Q bits per 2D symbol */
    int q;
    int q_mask;
    /*! \brief Mapping frame switching parameter */
    int r;
    int w;
    /*! The numerator of the number of samples per symbol ratio. */
    int samples_per_symbol_numerator;
    /*! The denominator of the number of samples per symbol ratio. */
    int samples_per_symbol_denominator;
} v34_parameters_t;

typedef struct
{
    /*! \brief True if this is the calling side modem. */
    bool calling_party;
    /*! \brief True if this is a full duplex modem. */
    bool duplex;
    /*! The current source end when in half-duplex mode */
    int half_duplex_source;
    /*! The current operating state when in half-duplex mode */
    int half_duplex_state;
    /*! \brief What to start when the current silence ends (NULL for nothing) */
    void (*silence_next)(void *s);
    /*! \brief True once the control channel data mode has started */
    bool cc_data;
    /*! \brief True for a primary channel resynchronisation (V.34/12.5), where B1 follows PP */
    bool hdx_resync;
    /*! \brief Symbols of primary channel turn-off still to send */
    int turn_off_symbols;
    /*! \brief Control channel symbols since the control channel last started, resynchronised
               or retrained, until both ends have sent E. Too many means a retrain is
               needed (V.34/12.6.1.5, 12.6.1.6, 12.6.2.5). */
    int cc_watchdog;
    /*! \brief Retrains since the control channel last came up properly */
    int retrains;
    /*! \brief Symbols of AC sent in this retrain */
    int ac_symbols;
    int ac_periods;
    /*! \brief Control channel symbols since our PPh ended (V.34/12.8.2) */
    int since_pph;
    /*! \brief MPh sent again since the control channel last came up properly */
    int mph_again;
    /*! \brief True when this control channel start sent MPh (not a resynchronisation) */
    bool mph_sent;
    /*! \brief Zero symbols still to send to empty the pulse shaping filter before silence */
    int drain_count;
    /*! \brief Symbols of the current tone still to send, so the pulse shaping filter has
               put the last of it out before L1/L2 replaces the CC modulator */
    int hold_count;
    /*! \brief Half-duplex phase 2: times the source has restarted the tone B reversal and
               L1/L2 because the recipient asked again (V.34/12.2.1.3, 12.2.2.3) */
    int hdx_restarts;
    /*! \brief Half-duplex: ask the source for the 16 point TRN in our INFOh */
    bool infoh_request_trn16;
    /*! \brief Half-duplex phase 2: INFO0 frames sent again, because one end did not
               receive the other's INFO0 (V.34/12.2.1.3.1, 12.2.1.4.1, 12.2.2.3.1, 12.2.2.4.1) */
    int hdx_info0_repeats;
    /*! \brief Half-duplex phase 2: times the source has waited 2s for INFOh and looked
               for the recipient's tone again (V.34/12.2.1.3.4, 12.2.2.4.4) */
    int hdx_infoh_waits;
    /*! \brief Half-duplex: times phase 3 has been started again, because the recipient
               sent its tone instead of PPh (V.34/12.3.3) */
    int hdx_p3_retries;
    /*! \brief */
    int bit_rate;
    /*! \brief The callback function used to get the next bit to be transmitted. */
    span_get_bit_func_t get_bit;
    /*! \brief A user specified opaque pointer passed to the get_bit function. */
    void *get_bit_user_data;

    /*! \brief The callback function used to get the next aux channel bit to be transmitted. */
    span_get_bit_func_t get_aux_bit;
    /*! \brief A user specified opaque pointer passed to the get_aux_bit function. */
    void *get_aux_bit_user_data;

    /*! \brief The current baud rate selection, as a value from 0 to 5. */
    int baud_rate;
    /*! \brief True if using the higher of the two carrier frequency options. */
    bool high_carrier;

    /*! \brief The register for the data scrambler. */
    uint32_t scramble_reg;
    /*! \brief The scrambler tap which selects between the caller and answerer scramblers */
    int scrambler_tap;

    bool use_non_linear_encoder;

#if defined(SPANDSP_USE_FIXED_POINT)
    complexi16_t (*current_getbaud)(v34_state_t *s);
#else
    complexf_t (*current_getbaud)(v34_state_t *s);
#endif

    /*! \brief Mapping frame parsed input */
    uint32_t r0;
    uint16_t qbits[8];
    uint16_t ibits[4];

    /*! \brief (x0,y0) (x1,y1)... */
    int mjk[8];

    int step_2d;

    bitstream_state_t bs;
    uint32_t bitstream;

    int i;

    /*! \brief Parameters for the current bit rate and baud rate */
    v34_parameters_t parms;

    /*! \brief We need to remember some old x values
               in the C code:  x[0]  x[1]  x[2]  x[3] x[4] x[5] x[6] x[7] x[8] x[9] x[10]
               in V.34:        x[-3] x[-2] x[-1] x[0] x[1] x[2] x[3] x[4] x[5] x[6] x[7] */
    complexi16_t x[8 + V34_XOFF];
    /*! \brief Precoder coefficients */
    complexi16_t precoder_coeffs[3];

    complexi16_t c;
    complexi16_t p;
    int z;
    int y0;
    int state;

#if defined(SPANDSP_USE_FIXED_POINT)
    int16_t gain;
#else
    float gain;
#endif
    /*! \brief The gain for the nominal transmit power, before any power reduction */
    float nominal_gain;

#if defined(SPANDSP_USE_FIXED_POINT)
    /*! \brief The root raised cosine (RRC) pulse shaping filter buffer. */
    int16_t rrc_filter_re[V34_TX_FILTER_STEPS];
    int16_t rrc_filter_im[V34_TX_FILTER_STEPS];
    complexi16_t lastbit;
#else
    /*! \brief The root raised cosine (RRC) pulse shaping filter buffer. */
    float rrc_filter_re[V34_TX_FILTER_STEPS];
    float rrc_filter_im[V34_TX_FILTER_STEPS];
    complexf_t lastbit;
#endif
    /*! \brief Current offset into the RRC pulse shaping filter buffer. */
    int rrc_filter_step;

    /*! \brief The current phase of the carrier (i.e. the DDS parameter). */
    uint32_t carrier_phase;
    /*! \brief The update rate for the phase of the control channel carrier (i.e. the DDS increment). */
    int32_t cc_carrier_phase_rate;
    /*! \brief The update rate for the phase of the V.34 carrier (i.e. the DDS increment). */
    int32_t v34_carrier_phase_rate;

    /*! \brief The current phase of the guard tone (i.e. the DDS parameter). */
    uint32_t guard_phase;
    /*! \brief The update rate for the phase of the guard tone (i.e. the DDS increment). */
    int32_t guard_phase_rate;
    /*! \brief Guard tone signal level. */
    float guard_level;
    /*! \brief The current fractional phase of the baud timing. */
    int baud_phase;

    int stage;
    int convolution;
    int training_stage;
    int current_modulator;
    int diff;

    int line_probe_cycles;
    int line_probe_step;
    float line_probe_scaling;
    int tone_duration;

    int super_frame;
    int data_frame;
    int s_bit_cnt;
    int aux_bit_cnt;

    uint16_t v0_pattern;

    /*! \brief The 2D symbols of the current data mode mapping frame, in Q9.7 */
    int16_t data_syms[16];
    /*! \brief The next symbol of data_syms to send */
    int data_sym_ptr;
    /*! \brief Mapping frames sent since B1 started */
    int b1_mapping_frames;
    /*! \brief Scales grid units to the transmitted level */
    float data_gain;
    /*! \brief The average energy of the data constellation, in grid units */
    float data_energy;
    /*! \brief What our MP asks of the far end transmitter. Non-zero precoder
               coefficients make it an MP type 1. */
    complexi16_t request_precoder[3];
    bool request_nl;
    /*! \brief The trellis code our MP asks the far end to use (V34_TRELLIS_16/32/64) */
    int request_trellis;
    bool request_expanded;

    uint8_t txbuf[50];
    int txbits;
    int txptr;
    const conv_encode_table_t *conv_encode_table;

    bool info0_acknowledgement;

    union
    {
        info1a_t info1a;
        info1c_t info1c;
        infoh_t infoh;
    };
    union
    {
        mp_t mp;
        mph_t mph;
    };

    int persistence2;

    /*! \brief The get_bit function in use at any instant. */
    span_get_bit_func_t current_get_bit;

    /*! \brief Used to align the transmit and receive positions, to ensure things like
               round trip delay are properly handled. */
    span_sample_timer_t sample_time;

    logging_state_t *logging;
    /*! \brief The start-up phase (3 or 4) the primary channel transmitter is in */
    int pri_phase;
    /*! \brief A general purpose symbol or bit counter for the current primary channel sequence */
    int seq_count;
    /*! \brief The number of complete MP sequences sent since TRN */
    int mp_sent_count;
    /*! \brief True once an MP' has been sent completely */
    bool mp_dashed_sent;
} v34_tx_state_t;

typedef struct
{
#if defined(SPANDSP_USE_FIXED_POINT)
    /*! \brief Low band edge filter for symbol sync. */
    int32_t symbol_sync_low[2];
    /*! \brief High band edge filter for symbol sync. */
    int32_t symbol_sync_high[2];
    /*! \brief DC filter for symbol sync. */
    int32_t symbol_sync_dc_filter[2];
    /*! \brief Baud phase for symbol sync. */
    int32_t baud_phase;
    
    /*! \brief Low band edge filter coefficients for symbol sync. */
    int32_t low_band_edge_coeff[3];
    /*! \brief High band edge filter coefficients for symbol sync. */
    int32_t high_band_edge_coeff[3];
    /*! \brief A coefficient common to the low and high band edges */
    int32_t mixed_edges_coeff_3;
#else
    /*! \brief Low band edge filter for symbol sync. */
    float symbol_sync_low[2];
    /*! \brief High band edge filter for symbol sync. */
    float symbol_sync_high[2];
    /*! \brief DC filter for symbol sync. */
    float symbol_sync_dc_filter[2];
    /*! \brief Baud phase for symbol sync. */
    float baud_phase;

    /*! \brief Low band edge filter coefficients for symbol sync. */
    float low_band_edge_coeff[3];
    /*! \brief High band edge filter coefficients for symbol sync. */
    float high_band_edge_coeff[3];
    /*! \brief A coefficient common to the low and high band edges */
    float mixed_edges_coeff_3;
#endif
} ted_t;

typedef struct
{
    /*! \brief Viterbi trellis state table
               16 4D symbols deep, with up to 64 states each, circularly addressed */
    struct
    {
        /*! \brief Cumulative path metric */
        uint32_t cumulative_path_metric[64];
        /*! \brief Previous path pointer */
        uint8_t previous_path_ptr[64];
        /*! \brief The branch taken into each state */
        uint8_t pts[64];
        /*! \brief The pair of 2D points for each of up to 32 branches (4D subsets) */
        complexi16_t bb[2][32];
    } vit[16];
    /*! \brief Latest viterbi table slot. */
    int ptr;
    /*! \brief Countdown to the first data being available from the viterbi pipeline */
    int windup;
    int16_t curr_min_state;

    /*! \brief The nearest point in each of the eight 2D subsets of Figure 9/V.34, for the
               two 2D symbols of a 4D symbol, indexed by subset label */
    complexi16_t xy8[2][8];
    /*! \brief The squared errors to those points */
    int32_t error[2][8];

    /*! \brief Squared 4D branch errors, indexed by branch ((Y4321 & mask) << 1) | Y0 */
    uint32_t branch_error[32];

    /*! \brief The number of trellis states (16, 32 or 64) */
    int states;
    /*! \brief The number of branches into each state (4, 8 or 16) */
    int inputs;
    /*! \brief The bits of Y4321 that the code uses */
    int y_mask;
    /*! \brief Predecessor state, and branch, for each input into each state */
    uint8_t pred_state[64][16];
    uint8_t pred_branch[64][16];
} viterbi_t;

typedef struct
{
    /*! \brief True if this is the calling side modem. */
    bool calling_party;
    /*! \brief True if this is a full duplex modem. */
    bool duplex;
    /*! The current source end when in half-duplex mode */
    int half_duplex_source;
    /*! The current operating state when in half-duplex mode */
    int half_duplex_state;
    /*! \brief */
    int bit_rate;
    /*! \brief The callback function used to put each bit received. */
    span_put_bit_func_t put_bit;
    /*! \brief A user specified opaque pointer passed to the put_bit routine. */
    void *put_bit_user_data;

    /*! \brief The callback function used to put each aux bit received. */
    span_put_bit_func_t put_aux_bit;
    /*! \brief A user specified opaque pointer passed to the put_aux_bit routine. */
    void *put_aux_bit_user_data;

    /*! \brief A callback function which may be enabled to report every symbol's
               constellation position. */
    qam_report_handler_t qam_report;
    /*! \brief A user specified opaque pointer passed to the qam_report callback
               routine. */
    void *qam_user_data;

    /*! \brief The current baud rate selection, as a value from 0 to 5. */
    int baud_rate;
    /*! \brief True if using the higher of the two carrier frequency options. */
    bool high_carrier;

    int stage;
    int received_event;

    /*! \brief The register for the data scrambler. */
    uint32_t scramble_reg;
    /*! \brief The scrambler tap which selects between the caller and answerer scramblers */
    int scrambler_tap;

    uint16_t v0_pattern;

    /*! \brief A power meter, to measure the HPF'ed signal power in the channel. */
    power_meter_t power;
    /*! \brief The power meter level at which carrier on is declared. */
    int32_t carrier_on_power;
    /*! \brief The power meter level at which carrier off is declared. */
    int32_t carrier_off_power;
    bool signal_present;

    bitstream_state_t bs;
    uint32_t bitstream;

    /*! \brief Mapping frame output */
    uint32_t r0;
    uint16_t qbits[8];
    uint16_t ibits[4];

    /*! \brief (x0,y0) (x1,y1)... */
    int mjk[8];

    int step_2d;

    /*! \brief Parameters for the current bit rate and baud rate */
    v34_parameters_t parms;

    /*! \brief yt's are the noise corrupted points fed to the viterbi decoder.
               Assumed to have format 9:7 (7 fractional bits) */
    complexi16_t yt;
    complexi16_t xt[4];
  
    complexi16_t x[3];
    complexi16_t h[3];

    /*! \brief These are quantized points in the respective 2D coset (0,1,2,3) */
    complexi16_t xy[2][4];

    viterbi_t viterbi;
    /*! \brief 4D symbols into the Viterbi decoder since the start of the data frame */
    int vit_in_4d;
    /*! \brief The bit inversion pattern index for the next half data frame into the Viterbi decoder */
    int vit_v0_index;

    /*! \brief The MP we sent, which with the far end's MP sets the data rates */
    mp_t local_mp;
    /*! \brief Sliced 2D points of the mapping frame being received, in Q9.7 */
    int16_t data_syms[16];
    /*! \brief The number of 2D points in data_syms */
    int data_sym_count;
    /*! \brief Scales the equalizer output (TRN at unit power) to grid units */
    float data_scale;
    /*! \brief The average energy of the data constellation, in grid units */
    float data_energy;
    /*! \brief True if the far end transmitter uses the non-linear encoder (V.34/9.7) */
    bool data_nl;
    /*! \brief The last three decided x(n), in Q9.7, for the precoder in the slicer */
    complexi16_t data_xq[3];
    /*! \brief True while B1 is being received */
    bool b1_active;
    int b1_bits;
    int b1_errors;
    /*! \brief True when the last B1 had too many bit errors (a failed resynchronisation) */
    bool b1_failed;
    /*! \brief A run of alternating bits after the far end's MPh: ALT again */
    int alt_run;
    /*! \brief Pages whose drift has gone into the clock offset */
    int pri_timing_pages;
    /*! \brief Data mode statistics */
    int data_symbols;
    int data_bits;
    float data_mse;

    /*! \brief ww contains old z, current z and current w */
    int16_t ww[3];

    /*! \brief The current phase of the carrier (i.e. the DDS parameter). */
    uint32_t carrier_phase;
    /*! \brief The carrier update rate saved for reuse when using short training. */
    int32_t carrier_phase_rate_save;

    /*! \brief The update rate for the phase of the control channel carrier (i.e. the DDS increment). */
    int32_t cc_carrier_phase_rate;
    /*! \brief The update rate for the phase of the V.34 carrier (i.e. the DDS increment). */
    int32_t v34_carrier_phase_rate;

    /*! \brief The root raised cosine (RRC) pulse shaping filter buffer. */
#if defined(SPANDSP_USE_FIXED_POINT)
    int16_t rrc_filter[V34_RX_FILTER_STEPS];
#else
    float rrc_filter[V34_RX_FILTER_STEPS];
#endif
    /*! \brief Current offset into the RRC pulse shaping filter buffer. */
    int rrc_filter_step;
    /*! \brief Current read offset into the equalizer buffer. */
    int eq_step;
    /*! \brief Current write offset into the equalizer buffer. */
    int eq_put_step;
    int shaper_sets;

#if defined(SPANDSP_USE_FIXED_POINT)
    /*! \brief The scaling factor assessed by the AGC algorithm. */
    int16_t agc_scaling;
    /*! \brief The previous value of agc_scaling, needed to reuse old training. */
    int16_t agc_scaling_save;
#else
    /*! \brief The scaling factor assessed by the AGC algorithm. */
    float agc_scaling;
    /*! \brief The previous value of agc_scaling, needed to reuse old training. */
    float agc_scaling_save;
#endif
    ted_t pri_ted;
    ted_t cc_ted;

#if defined(SPANDSP_USE_FIXED_POINT)
    /*! \brief The proportional part of the carrier tracking filter. */
    float carrier_track_p;
    /*! \brief The integral part of the carrier tracking filter. */
    float carrier_track_i;
#else
    /*! \brief The proportional part of the carrier tracking filter. */
    float carrier_track_p;
    /*! \brief The integral part of the carrier tracking filter. */
    float carrier_track_i;
#endif

    const v34_rx_shaper_t *shaper_re;
    const v34_rx_shaper_t *shaper_im;

    /*! \brief The total symbol timing correction since the carrier came up.
               This is only for performance analysis purposes. */
    int total_baud_timing_correction;

    /*! \brief The current half of the baud. */
    int baud_half;
    /*! \brief The measured round trip delay estimate, in sample times */
    int round_trip_delay_estimate;

    int duration;
    int bit_count;
    int target_bits;
    uint16_t crc;
    uint32_t last_angles[2];

    /*! \brief Buffer for receiving info frames. */
    uint8_t info_buf[25];

    int super_frame;
    int data_frame;
    int s_bit_cnt;
    int aux_bit_cnt;

    uint8_t rxbuf[50];
    int rxbits;
    int rxptr;

    int blip_duration;

    v34_capabilities_t far_capabilities;

    /*! \brief Whether or not a carrier drop was detected and the signal delivery is pending. */
    int carrier_drop_pending;
    /*! \brief A count of the current consecutive samples below the carrier off threshold. */
    int low_samples;
    /*! \brief A highest magnitude sample seen. */
    int16_t high_sample;

    bool info0_acknowledgement;

    union
    {
        info1a_t info1a;
        info1c_t info1c;
        infoh_t infoh;
    };

    int step;
    int persistence1;
    int persistence2;

    /* MP or MPh receive tracking data */
    int mp_count;
    int mp_len;
    int mp_and_fill_len;
    int mp_seen;

    int dft_ptr;
#if defined(SPANDSP_USE_FIXED_POINT)
    int16_t dft_buffer[160];
    int32_t l1_l2_gains[25];
    int32_t l1_l2_phases[25];
    int32_t base_phase;
    complexf_t last_sample;
    #else
    complexf_t dft_buffer[160];
    float l1_l2_gains[25];
    float l1_l2_phases[25];
    float base_phase;
    complexf_t last_sample;
#endif
    int l1_l2_duration;

    int current_demodulator;

    /*! \brief Used to align the transmit and receive positions, to ensure things like
               round trip delay are properly handled. */
    span_sample_timer_t sample_time;

    span_sample_timer_t tone_ab_hop_time;

    /* Primary channel receiver state for phases 3 and 4 */
    /*! \brief The current stage of the primary channel receiver (V34_PRI_RX_xxx) */
    int pri_stage;
    /*! \brief Which start-up phase (3 or 4) the primary channel receiver is in */
    int pri_phase;
    /*! \brief Cumulative V34_PRI_EVENT_xxx bits */
    int pri_events;
    /*! \brief The position of the next T/2 sample, in 1/(V34_RX_PULSESHAPER_COEFF_SETS*7) sample units */
    int pri_put_step;
    /*! \brief The T/2 step, in the same units as pri_put_step */
    int pri_half_baud_step;
    /*! \brief Which half of the baud (0 or 1) is treated as the symbol centre */
    int pri_sym_half;
    int pri_half;
    /*! \brief Equalizer coefficients */
    complexf_t pri_eq_coeff[V34_PRI_EQ_LEN];
    /*! \brief Equalizer delay line, at T/2 spacing */
    complexf_t pri_eq_buf[V34_PRI_EQ_BUF_MASK + 1];
    int pri_eq_step;
    float pri_eq_delta;
    /*! \brief The equalizer step size set at the S to S-bar transition. TRN reduces the
               step from this, so a TRN with no S before it (the caller's phase 4 TRN
               follows J') does not reduce it twice. */
    float pri_eq_delta_base;
    /*! \brief The equalizer step size kept from phase 3, for phase 4 */
    float pri_eq_delta_save;
    /*! \brief Average power of the T/2 samples entering the equalizer */
    float pri_in_power;
    /*! \brief Recent equalizer outputs, for each half baud, used while searching for S */
    complexf_t pri_hist[2][V34_PRI_HISTORY];
    int pri_hist_ptr[2];
    /*! \brief S pattern quality metric for each half baud */
    float pri_s_metric[2];
    int pri_s_count[2];
    /*! \brief Symbol counter within the current stage */
    int pri_count;
    /*! \brief The last decided quadrant, for differential decoding */
    int pri_last_quadrant;
    /*! \brief Statistics for TRN */
    int pri_trn_bits;
    int pri_trn_errors;
    float pri_mse;
    int pri_mse_count;
    /*! \brief The last 32 descrambled bits from the differential decoder */
    uint32_t pri_bit_history;
    int pri_ones_run;
    /*! \brief MP receive buffer, one byte per bit */
    uint8_t pri_mp_bits[200];
    int pri_mp_bit_count;
    int pri_mp_len;
    /*! \brief The last MP received */
    mp_t mp;
    /*! \brief The last MPh received on the control channel */
    mph_t mph;
    /*! \brief The MPh we sent, which the half-duplex data rate depends on */
    mph_t local_mph;
    /*! \brief What the control channel receiver is looking for (V34_CC_RX_xxx) */
    int cc_mode;
    /*! \brief For each half baud phase, the count of recent alternating symbols of Sh,
               the last phase change, and the last equalizer output */
    int cc_half_sh_count[2];
    int cc_half_change[2];
    complexf_t cc_half_last[2];
    bool cc_sh_seen;
    /*! \brief Symbols since the control channel signal was last present */
    int cc_quiet_count;
    /*! \brief Runs of 180 degree phase changes, for spotting AC, per half baud phase while
               waiting for Sh, and on the chosen phase otherwise */
    int cc_half_ac_count[2];
    int cc_ac_count;
    /*! \brief Recent phase changes, per half baud phase, for spotting PPh while waiting
               for Sh */
    uint8_t cc_half_hist[2][16];
    /*! \brief Symbols spent waiting for the far end's Sh */
    int cc_wait_symbols;
    /*! \brief The most this modem will accept on the primary channel, as a rate code N
               (2400N bit/s), from what it has measured. 0 for no limit. */
    int hdx_rate_limit;
    /*! \brief The rate code N of the primary channel data last received */
    int hdx_rate_in_use;
    /*! \brief Samples spent waiting for the primary channel to start after the control
               channel turned off */
    int pri_wait_samples;
    /*! \brief True while looking for PPh on both half baud phases */
    bool cc_hunt;
    /*! \brief True when E is expected after Sh, rather than after MPh */
    bool cc_e_after_sh;
    /*! \brief The control channel's error power, summed over its data, for reporting */
    float cc_err_acc;
    int cc_err_n;
    /*! \brief Primary channel timing recovery: the learned clock offset, in half symbols
               per symbol, and the fraction of a step not yet applied */
    float pri_timing_freq;
    float pri_timing_acc;
    /*! \brief A least squares line through the equalizer's centre of energy, over a page */
    int pri_fit_n;
    float pri_fit_x;
    float pri_fit_y;
    float pri_fit_xx;
    float pri_fit_xy;
    /*! \brief True for a primary channel resynchronisation (V.34/12.5), where B1 follows PP */
    bool pri_resync;
    /*! \brief The PP alignment training found, and the symbol count where PP ends */
    int pri_pp_align;
    int pri_pp_end;
    /*! \brief The received level during half-duplex data, for spotting its end */
    int32_t pri_data_power_ref;
    /*! \brief The run of ones in half-duplex data, and whether the turn-off has been seen */
    int pri_ones_count;
    bool pri_ones_squelch;
    /*! \brief True once PPh has been seen on the control channel */
    bool cc_pph_seen;
    /*! \brief Recent control channel phase changes, in quarter turns, for spotting PPh */
    uint8_t cc_hist[16];
    /*! \brief The number of control channel symbols received */
    int cc_symbols;
    /*! \brief The control channel equalizer, T/2 spaced (V34_CC_EQ_LEN taps) */
    complexf_t cc_eq_coeff[15];
    complexf_t cc_eq_buf[15];
    int cc_eq_step;
    /*! \brief The control channel carrier phase correction */
    complexf_t cc_rot;
    /*! \brief Average power of the control channel equalizer input, for its AGC */
    float cc_eq_power;
    float cc_eq_power_max;
    int cc_eq_settle;
    /*! \brief Mean squared error at the control channel equalizer output */
    float cc_eq_mse;
    /*! \brief The high carrier selections from our INFO1c, indexed by symbol rate */
    bool pri_high_carrier_table[6];
    /*! \brief Least squares equalizer training accumulators, used during PP */
    complexf_t pri_ls_r[V34_PRI_EQ_LEN][V34_PRI_EQ_LEN];
    complexf_t pri_ls_b[V34_PRI_EQ_LEN];
    float pri_ls_d2;
    /*! \brief A running average of the recent squared error in TRN */
    float pri_mse_recent;
    /*! \brief After a gap in the data, symbols left to check that the data came back, the
               error over them, and whether it did not */
    int pri_gap_check;
    float pri_gap_err;
    bool pri_gap_failed;
    /*! \brief A gap in the data was ridden through on this page */
    bool pri_gap_seen;
    int pri_ls_n;
    /*! \brief The T/2 samples received during PP, for finding the PP alignment */
    complexf_t pri_pp_samples[2*288 + 2*V34_PRI_EQ_LEN + 8];
    int pri_pp_sample_count;
    /*! \brief The index in pri_pp_samples of the newest sample at each PP symbol */
    int16_t pri_pp_sym_idx[288];
    /*! \brief Extra PP symbols to skip, if PP turned out to start later than expected */
    int pri_pp_extra;
    /*! \brief Candidate starts for differential data at the end of TRN */
    uint32_t pri_cand_reg[V34_PRI_CANDIDATES];
    int pri_cand_count[V34_PRI_CANDIDATES];
    int pri_cand_mask[V34_PRI_CANDIDATES];
    int pri_cand_errors[V34_PRI_CANDIDATES];
    int pri_cand_ref[V34_PRI_CANDIDATES];
    uint8_t pri_cand_bits[V34_PRI_CANDIDATES][V34_PRI_CAND_BITS];
    int pri_cand_mp_len[V34_PRI_CANDIDATES];
    /*! \brief Half-duplex phase 2: INFO0 has been received */
    bool hdx_info0_seen;
    /*! \brief Half-duplex phase 2: the far end's tone has been seen */
    bool hdx_far_tone_seen;
    /*! \brief Half-duplex phase 2: good INFO0 frames received */
    int hdx_info0_count;
    /*! \brief Half-duplex phase 2: the far end has sent INFO0 again without acknowledging
               ours (bit 28 clear), so it did not get ours, and we must repeat INFO0 too */
    bool hdx_info0_repeat_req;
    /*! \brief Half-duplex phase 2: steady tone, in info bits, before INFO0 has been received */
    int hdx_info0_tone_run;
    /*! \brief Half-duplex phase 2: the signal has come up after at least 40ms of silence while
               we wait for the far end's INFO0. Until then what we hear may be the tail of its
               V.8 JM. */
    bool hdx_info0_gap_seen;
    /*! \brief Half-duplex phase 2: samples of silence since the signal went down, while we wait
               for the far end's INFO0 */
    int hdx_info0_quiet;
    /*! \brief Half-duplex phase 2: info bits since phase 2 started, while waiting for the far
               end's INFO0, so the missed INFO0 checks start anyway if no gap is ever seen */
    int hdx_info0_wait;
    /*! \brief Half-duplex phase 2: consecutive info bits received with the signal present,
               used to spot the recipient restarting its tone and phase reversal */
    int hdx_signal_bits;
    /*! \brief Half-duplex phase 2: times the recipient has been seen restarting its tone
               and phase reversal after we sent L1/L2 */
    int hdx_restarts_seen;
    /*! \brief Half-duplex source: INFOh has been received, and until the recipient's PPh
               comes we watch for its tone, which means it wants phase 3 again (V.34/12.3.3) */
    bool hdx_p3_watch;
    /*! \brief Half-duplex source: length of the current run of steady tone in that watch,
               in info bits or control channel symbols (one per half baud phase while
               hunting) */
    int hdx_tone_run[2];
    /*! \brief Half-duplex recipient: samples since INFOh was sent, while S has not been
               seen, or -1 (V.34/12.3.3 allows 2s) */
    int hdx_s_wait;
    /*! \brief Half-duplex: the length of TRN set by INFOh, in symbols */
    int pri_hdx_trn_symbols;
    /*! \brief A descrambler fed differentially decoded bits during TRN */
    uint32_t pri_shadow_reg;
    /*! \brief True if the 16 point training constellation is being received */
    bool pri_trn16;
    /*! \brief True if the far end's J asked us to use the 16 point constellation in phase 4 */
    bool pri_j16;
    /*! \brief True if our J asked the far end for the 16 point constellation in phase 4 */
    bool pri_request_trn16;
    int pri_cand_n;
    /*! \brief Count of quiet symbols, for detecting signal loss */
    int pri_quiet_count;

    logging_state_t *logging;
} v34_rx_state_t;

/*!
    V.34 modem descriptor. This defines the working state for a single instance
    of a V.34 modem.
*/
struct v34_state_s
{
    /*! \brief True if this is the calling side modem. */
    bool calling_party;
    /*! \brief True if this is a full duplex modem. */
    bool duplex;
    /*! The current source end when in half-duplex mode */
    int half_duplex_source;
    /*! The current operating state when in half-duplex mode */
    int half_duplex_state;
    /*! \brief The bit rate of the modem. */
    int bit_rate;

    v34_tx_state_t tx;
    v34_rx_state_t rx;
    modem_echo_can_state_t *ec;

    /*! \brief Error and flow logging control */
    logging_state_t logging;
};

#endif
/*- End of file ------------------------------------------------------------*/
