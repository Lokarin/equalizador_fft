
#include "fft.h"

#include <math.h>

/** @brief CMSIS-DSP real FFT instance. */
static arm_rfft_fast_instance_f32 fft_instance;

/** @brief Input buffer used by the FFT. */
static float32_t fft_input[FFT_SIZE];

/** @brief Output buffer containing the FFT results. */
static float32_t fft_output[FFT_SIZE];

/**
 * @brief Precomputed Hann window coefficients.
 *
 * The window reduces spectral leakage by gradually attenuating
 * the beginning and end of the sampled signal.
 */
static float32_t fft_window[FFT_SIZE];

/**
 * @brief Starting FFT bin for each display frequency band.
 *
 * The bands are logarithmically distributed between bin 1
 * and the bin corresponding to FFT_AUDIO_MAX_FREQ.
 * These limits are calculated once during FFT_Init().
 */
static uint32_t fft_band_start[FFT_NUM_BARS];

/**
 * @brief Ending FFT bin for each display frequency band.
 *
 * The ending index is exclusive, following the convention
 * used by the band-processing loop.
 */
static uint32_t fft_band_end[FFT_NUM_BARS];

/** @brief Frequency of the strongest detected spectral component, in Hz. */
float32_t fft_peak_frequency = 0.0f;

/** @brief Magnitude of the strongest detected spectral component. */
float32_t fft_peak_magnitude = 0.0f;

/** @brief FFT bin containing the strongest detected spectral component. */
uint32_t fft_peak_bin = 0;

/**
 * @brief Magnitude spectrum for all positive-frequency FFT bins.
 *
 * Index 0 represents the DC component and is not used by the display.
 */
float32_t fft_magnitudes[FFT_SIZE / 2];

/**
 * @brief Normalized magnitude values for the display frequency bands.
 *
 * Each value is mapped to the range [0.0, 1.0], according to
 * the configured absolute dB reference and noise floor.
 */
float32_t fft_bars_norm[FFT_NUM_BARS];

/**
 * @brief Calculates the FFT bin limits for all display bands.
 *
 * The frequency range is divided logarithmically, from bin 1
 * to the bin corresponding to FFT_AUDIO_MAX_FREQ.
 *
 * Logarithmic spacing provides greater visual resolution at lower
 * frequencies, where musical content is typically more concentrated.
 *
 * Each band is represented by a start and an exclusive end index.
 *
 * @note This calculation is performed only once during FFT_Init().
 */
static void FFT_ComputeBands(void)
{
    uint32_t i;
    uint32_t max_bin;
    float32_t bin_hz = FFT_SAMPLE_RATE / (float32_t)FFT_SIZE;
    float32_t log_min;
    float32_t log_max;
    float32_t step;

    max_bin = (uint32_t)(FFT_AUDIO_MAX_FREQ / bin_hz);

    if (max_bin >= FFT_SIZE / 2)
    {
        max_bin = (FFT_SIZE / 2) - 1;
    }

    log_min = log10f(1.0f);
    log_max = log10f((float32_t)max_bin);
    step = (log_max - log_min) / (float32_t)FFT_NUM_BARS;

    for (i = 0; i < FFT_NUM_BARS; i++)
    {
        float32_t f_start = powf(10.0f, log_min + step * (float32_t)i);
        float32_t f_end = powf(10.0f, log_min + step * (float32_t)(i + 1));

        fft_band_start[i] = (uint32_t)f_start;

        if (fft_band_start[i] < 1)
        {
            fft_band_start[i] = 1;
        }

        fft_band_end[i] = (uint32_t)f_end;

        /*
         * Ensure that each band contains at least one FFT bin.
         * This prevents adjacent logarithmic boundaries from
         * collapsing to the same integer bin after conversion.
         */
        if (fft_band_end[i] <= fft_band_start[i])
        {
            fft_band_end[i] = fft_band_start[i] + 1;
        }
    }

    /*
     * Extend the final band to include the maximum configured bin,
     * accounting for possible rounding errors in the boundaries.
     */
    fft_band_end[FFT_NUM_BARS - 1] = max_bin + 1;
}

/**
 * @brief Initializes the FFT processing module.
 *
 * Initializes the CMSIS-DSP real FFT instance, precomputes the Hann
 * window coefficients, and calculates the logarithmic band limits.
 *
 * @note If FFT initialization fails, execution remains in an
 *       infinite loop while toggling the debug LED.
 */
void FFT_Init(void)
{
    arm_status status;
    uint32_t n;

    status = arm_rfft_fast_init_f32(&fft_instance, FFT_SIZE);

    if (status != ARM_MATH_SUCCESS)
    {
        /*
         * FFT initialization failed.
         * Halt execution and indicate the error using the debug LED.
         */
        while (1)
        {
            HAL_GPIO_TogglePin(LED_DEBUG_GPIO_Port, LED_DEBUG_Pin);
            HAL_Delay(100);
        }
    }

    /*
     * Precompute the Hann window coefficients.
     * This avoids recalculating the cosine function for every FFT frame.
     */
    for (n = 0; n < FFT_SIZE; n++)
    {
        fft_window[n] =
            0.5f * (1.0f - arm_cos_f32(2.0f * PI * (float32_t)n / (float32_t)(FFT_SIZE - 1)));
    }

    FFT_ComputeBands();
}

/**
 * @brief Processes an ADC sample buffer and calculates its frequency spectrum.
 *
 * Converts the ADC samples to floating-point values, removes the DC offset,
 * applies the precomputed Hann window, and executes the real FFT.
 *
 * The resulting positive-frequency magnitudes are used to identify
 * the strongest spectral component and calculate the normalized
 * magnitude of each logarithmic display band.
 *
 * @param[in] adc_data Pointer to the input ADC buffer containing FFT_SIZE samples.
 *
 * @note The input buffer must contain at least FFT_SIZE uint16_t samples.
 * @note The DC component (bin 0) is excluded from the displayed spectrum.
 */
void FFT_Process(uint16_t *adc_data)
{
    uint32_t n;
    uint32_t k;
    uint32_t b;
    uint32_t max_bin = 0;
    float32_t max_magnitude = 0.0f;
    float32_t real;
    float32_t imag;
    float32_t magnitude;

    /*
     * Copy the ADC samples into the floating-point FFT input buffer.
     * The ADC provides uint16_t samples, while the FFT operates on float32_t.
     */
    for (n = 0; n < FFT_SIZE; n++)
    {
        fft_input[n] = (float32_t)adc_data[n];
    }

    /*
     * Calculate the mean value of the input samples.
     * This value represents the DC offset of the sampled signal.
     */
    float32_t mean = 0.0f;

    for (n = 0; n < FFT_SIZE; n++)
    {
        mean += fft_input[n];
    }

    mean /= FFT_SIZE;

    /*
     * Remove the DC offset and apply the Hann window in a single pass.
     */
    for (n = 0; n < FFT_SIZE; n++)
    {
        fft_input[n] = (fft_input[n] - mean) * fft_window[n];
    }

    /*
     * Execute the real-valued forward FFT.
     */
    arm_rfft_fast_f32(
        &fft_instance,
        fft_input,
        fft_output,
        0
    );

    /*
     * Calculate the magnitude of each positive-frequency bin
     * and identify the bin with the highest magnitude.
     */
    for (k = 1; k < FFT_SIZE / 2; k++)
    {
        real = fft_output[2 * k];
        imag = fft_output[2 * k + 1];

        magnitude = sqrtf(
            real * real +
            imag * imag
        );

        fft_magnitudes[k] = magnitude;

        if (magnitude > max_magnitude)
        {
            max_magnitude = magnitude;
            max_bin = k;
        }
    }

    fft_magnitudes[0] = 0.0f; /* DC bin is not used in the displayed spectrum. */

    fft_peak_bin = max_bin;

    fft_peak_frequency =
        ((float32_t)max_bin * FFT_SAMPLE_RATE) /
        (float32_t)FFT_SIZE;

    fft_peak_magnitude = max_magnitude;

    /*
     * Group the FFT bins into FFT_NUM_BARS logarithmic frequency bands.
     *
     * The maximum magnitude within each band is used as its representative
     * value. Each band is then converted to a normalized height using
     * the absolute magnitude reference defined by FFT_REF_MAGNITUDE.
     */
    for (b = 0; b < FFT_NUM_BARS; b++)
    {
        float32_t band_max = 0.0f;
        float32_t ratio;
        float32_t db;

        for (k = fft_band_start[b]; k < fft_band_end[b] && k < FFT_SIZE / 2; k++)
        {
            if (fft_magnitudes[k] > band_max)
            {
                band_max = fft_magnitudes[k];
            }
        }

        ratio = band_max / FFT_REF_MAGNITUDE;
        db = 20.0f * log10f(ratio + 1.0e-6f);

        if (db < FFT_DB_FLOOR)
        {
            db = FFT_DB_FLOOR;
        }

        if (db > 0.0f)
        {
            db = 0.0f;
        }

        /* Map the configured dB range [FFT_DB_FLOOR, 0] to [0.0, 1.0]. */
        fft_bars_norm[b] = (db - FFT_DB_FLOOR) / (0.0f - FFT_DB_FLOOR);
    }
}
