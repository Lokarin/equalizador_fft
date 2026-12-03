
#ifndef DISPLAY_H
#define DISPLAY_H

#include "main.h"
#include "fft.h"

#define DISPLAY_WIDTH  160
#define DISPLAY_HEIGHT 128

/**
 * @brief Initializes the display driver and prepares the screen.
 *
 * Initializes the ST7735 display, clears the screen, initializes the
 * spectrum rendering state, and draws the static graph elements.
 *
 * Must be called once before the display update loop.
 */
void Display_Init(void);

/**
 * @brief Updates the spectrum visualization.
 *
 * Renders the spectrum bars using the normalized frequency-band data
 * calculated by FFT_Process().
 *
 * Must be called periodically after new FFT data becomes available.
 */
void Display_Update(void);

#endif /* DISPLAY_H */
