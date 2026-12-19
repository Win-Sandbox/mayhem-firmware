#ifndef RECEIVER_CONFIG_HPP
#define RECEIVER_CONFIG_HPP

#include "baseband_api.hpp"

namespace baseband::receiver_config {

// FIR coefficients are immutable. Referencing the shared tables avoids storing
// another complete copy of every filter in each modulation and zoom preset.
struct AMConfig {
    const fir_taps_real<32>& decim_1;  // added to handle two var LPF in AMFM to avoid aliasing when spectrum zoom factor 2.
    const fir_taps_real<32>& decim_2;  // added to handle two var types decim_2 9k, 6k
    const fir_taps_complex<64>& channel;
    const AMConfigureMessage::Modulation modulation;
    const iir_biquad_config_t& audio_12k_iir_filter_config;  // added to handle two var IIR filter types : 300 hpf(as before) , 1500Hz lpf for Wefax.
    const size_t spectrum_decimation_factor;

    void apply(AMConfigureMessage::Zoom_waterfall spectrum_zoom, uint8_t squelch_level = 0) const;
};

struct NBFMConfig {
    const fir_taps_real<24>& decim_0;
    const fir_taps_real<32>& decim_1;
    const fir_taps_real<32>& channel;
    const size_t deviation;

    void apply(const uint8_t squelch_level) const;
};

struct WFMConfig {
    const fir_taps_real<24>& decim_0;  // To handle all 3 WFM filters , 200k, 180k and 80K-
    const fir_taps_real<16>& decim_1;

    void apply(bool stereo = false) const;
};

struct WFMAMConfig {
    const fir_taps_real<24>& decim_0;  // To handle WFM filter   BW=40K for NOAA APT
    const fir_taps_real<32>& decim_1;
    const fir_taps_real<64>& taps_64_lp_bpf;  // to handle dynamically  LPF / BPF .

    void apply() const;
};

}  // namespace baseband::receiver_config

#endif
