#include "tas58xx_helpers.h"

#include <algorithm>
#include <climits>
#include <cmath>

#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

// the micro-dsp library designs the biquads and packs them for the DSP (see audio_dac.py for the dependency)
#include "micro_dsp.h"
#include "micro_dsp_formats.h"

namespace esphome::tas58xx {

ESPHOME_LOG_TAG(TAG, "tas58xx.helpers");

// Q of the low pass and high pass filters = 1 / sqrt(2)
static constexpr double INVERSE_SQRT2 = 0.7071067811865475244;

// 10^(gain / 20) = exp(gain * ln(10) / 20)
static constexpr float LN10_DIV_20 = 0.11512925464970228420f;

// ripple of the Chebyshev filters in dB, the value in the main branch presets (TI PurePath Console 3 defaults to 1.0)
static constexpr double CHEBYSHEV_RIPPLE_DB = 0.5;

// Gain range of each filter in dB, where its coefficients fit the 5.27 range (just under +16) from 20 Hz to 16 kHz.
// A cut never overflows; -24 dB is the lowest gain used. The high shelf and high pass have b1 = about -2 x the linear
// gain, which overflows above +18 dB; the other filters fit up to +24 dB. Each filter limits its own gain with these,
// so every caller is protected whatever range the YAML allows.
static constexpr int8_t FILTER_MIN_GAIN_DB = -24;
static constexpr int8_t FILTER_MAX_GAIN_DB = 24;
static constexpr int8_t FILTER_MAX_GAIN_DB_HIGH = 18;  // high shelf and high pass

// gain limited to FILTER_MIN_GAIN_DB to max_gain, with a warning when it is changed
static int8_t limit_gain(int8_t gain, int8_t max_gain, const char *filter) {
  const int8_t limited = std::clamp(gain, FILTER_MIN_GAIN_DB, max_gain);
  if (limited != gain) {
    ESP_LOGW(TAG, "%s gain %ddB is outside its range (%ddB to %ddB), %ddB is used", filter, gain, FILTER_MIN_GAIN_DB,
             max_gain, limited);
  }
  return limited;
}

int32_t gain_to_fixed_9_23(int8_t gain) {
  static constexpr float SCALE = 8388608.0f;  // 2^23

  // 9.23 range is -256 to just under 256, float cannot hold the upper limit so the largest value below 256 is used
  static constexpr float MAX_VALUE = 255.99998f;
  static constexpr float MIN_VALUE = -256.0f;

  float linear = std::exp(static_cast<float>(gain) * LN10_DIV_20);
  if (linear > MAX_VALUE) linear = MAX_VALUE;
  if (linear < MIN_VALUE) linear = MIN_VALUE;

  const int32_t fixed_9_23 = static_cast<int32_t>(linear * SCALE);
  return byteswap(fixed_9_23);
}

BiquadCoefficients make_biquad(FilterType type, uint32_t sample_rate, uint16_t frequency, int8_t gain,
                               double q_factor) {
  micro_dsp::FilterType library_type;
  switch (type) {
    case FILTER_TYPE_EQUALIZER:
      library_type = micro_dsp::FilterType::EQUALIZER;
      gain = limit_gain(gain, FILTER_MAX_GAIN_DB, "Equalizer");
      break;
    case FILTER_TYPE_PEAKING:
      library_type = micro_dsp::FilterType::PEAKING;
      gain = limit_gain(gain, FILTER_MAX_GAIN_DB, "Peaking");
      break;
    case FILTER_TYPE_LOW_SHELF:
      library_type = micro_dsp::FilterType::LOW_SHELF;
      gain = limit_gain(gain, FILTER_MAX_GAIN_DB, "Low Shelf");
      break;
    case FILTER_TYPE_HIGH_SHELF:
      library_type = micro_dsp::FilterType::HIGH_SHELF;
      gain = limit_gain(gain, FILTER_MAX_GAIN_DB_HIGH, "High Shelf");
      break;
    case FILTER_TYPE_LOW_PASS:
      library_type = micro_dsp::FilterType::LOW_PASS;
      gain = limit_gain(gain, FILTER_MAX_GAIN_DB, "Low Pass");
      q_factor = INVERSE_SQRT2;
      break;
    case FILTER_TYPE_HIGH_PASS:
      library_type = micro_dsp::FilterType::HIGH_PASS;
      gain = limit_gain(gain, FILTER_MAX_GAIN_DB_HIGH, "High Pass");
      q_factor = INVERSE_SQRT2;
      break;
    case FILTER_TYPE_NOTCH:
      library_type = micro_dsp::FilterType::NOTCH;
      break;
    case FILTER_TYPE_BAND_PASS:
      library_type = micro_dsp::FilterType::BAND_PASS;
      break;
    case FILTER_TYPE_LOW_PASS_CHEBYSHEV:
      library_type = micro_dsp::FilterType::LOW_PASS_CHEBYSHEV;
      gain = limit_gain(gain, FILTER_MAX_GAIN_DB, "Low Pass Chebyshev");
      break;
    case FILTER_TYPE_HIGH_PASS_CHEBYSHEV:
      library_type = micro_dsp::FilterType::HIGH_PASS_CHEBYSHEV;
      gain = limit_gain(gain, FILTER_MAX_GAIN_DB_HIGH, "High Pass Chebyshev");
      break;
    case FILTER_TYPE_ALL_PASS:
    default:
      return ALL_PASS;
  }

  const micro_dsp::Biquad biquad =
      micro_dsp::design_biquad(library_type, sample_rate, frequency, gain, q_factor, CHEBYSHEV_RIPPLE_DB);

  // 5.27, big endian, b0 b1 b2 a1 a2: the 20 bytes the DSP reads, the same as BiquadCoefficients holds
  BiquadCoefficients result{};
  if (!micro_dsp::pack_biquad(micro_dsp::TI_TAS58XX_EQ, biquad, reinterpret_cast<uint8_t *>(&result)).ok) {
    ESP_LOGW(TAG, "filter type %d at %dHz does not fit the DSP, flat is used", type, frequency);
    return ALL_PASS;
  }
  return result;
}

}  // namespace esphome::tas58xx
