
#ifndef FFT_H
#define FFT_H

#include "main.h"
#include "arm_math.h"

/* FFT configuration */
#define FFT_SIZE        1024
#define FFT_SAMPLE_RATE 48000.0f

/**
 * @brief Upper frequency limit displayed in the spectrum.
 *
 * The actual frequency resolution is determined by:
 *
 * FFT_SAMPLE_RATE / FFT_SIZE = 46.875 Hz per bin.
 *
 * Since bin 0 represents DC, the first usable frequency bin
 * corresponds to approximately 46.875 Hz.
 */
#define FFT_AUDIO_MAX_FREQ 20000.0f

/**
 * @brief Number of logarithmically spaced frequency bands.
 *
 * The display uses 53 bars, each occupying 2 pixels with a
 * 1-pixel gap. This produces a total width of 159 pixels,
 * fitting the 160-pixel display width with a 1-pixel margin.
 */
#define FFT_NUM_BARS 53

/**
 * @brief Reference magnitude used for absolute dB normalization.
 */
#define FFT_REF_MAGNITUDE 523776.0f

/**
 * @brief Lower limit of the displayed magnitude range, in dB.
 */
#define FFT_DB_FLOOR -60.0f

/* Public functions */

/**
 * @brief Initializes the FFT processing module.
 *
 * Initializes the CMSIS-DSP real FFT instance, precomputes the
 * Hann window, and calculates the frequency-band boundaries.
 */
void FFT_Init(void);

/**
 * @brief Processes an ADC sample buffer and calculates its spectrum.
 *
 * Converts the ADC samples to floating-point values, removes the DC
 * component, applies the Hann window, and computes the real FFT.
 *
 * Updates the frequency magnitudes, peak information, and normalized
 * logarithmic frequency bands.
 *
 * @param adc_data Pointer to the ADC sample buffer.
 *                 Must contain FFT_SIZE samples.
 */
void FFT_Process(uint16_t *adc_data);

/* Peak information */

/** @brief Frequency of the strongest detected spectral component, in Hz. */
extern float32_t fft_peak_frequency;

/** @brief Magnitude of the strongest detected spectral component. */
extern float32_t fft_peak_magnitude;

/** @brief FFT bin index corresponding to the strongest spectral component. */
extern uint32_t fft_peak_bin;

/**
 * @brief Linear magnitudes of the positive-frequency FFT bins.
 *
 * Contains FFT_SIZE / 2 values, indexed by their corresponding
 * frequency-bin number. The DC component (bin 0) is set to zero.
 */
extern float32_t fft_magnitudes[FFT_SIZE / 2];

/**
 * @brief Normalized magnitudes of the logarithmic frequency bands.
 *
 * Each element represents the maximum magnitude found within its
 * corresponding frequency band, converted to an absolute dB scale
 * and normalized to the range [0.0, 1.0].
 *
 * The normalization reference is defined by FFT_REF_MAGNITUDE,
 * and the lower dB limit is defined by FFT_DB_FLOOR.
 *
 * Values are ready to be scaled by the display's graph height.
 */
extern float32_t fft_bars_norm[FFT_NUM_BARS];

#endif /* FFT_H */
