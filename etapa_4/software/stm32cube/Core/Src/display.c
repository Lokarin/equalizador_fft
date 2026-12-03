/**
 * @file display.c
 * @brief Spectrum analyzer display rendering and visualization.
 *
 * Implements the graphical interface for the three-band equalizer's
 * spectrum analyzer using the ST7735 display driver.
 *
 * The display presents the FFT magnitude spectrum as logarithmically
 * distributed bars, with a color gradient, dB reference lines,
 * frequency markers, and peak indicators.
 *
 * The spectrum is updated incrementally to minimize display operations.
 */

#include "display.h"
#include "st7735.h"
#include <stdio.h>
#include <math.h>
#include <string.h>

/**
 * @brief Display layout configuration.
 *
 * Display orientation: landscape (160 x 128 pixels).
 *
 * Vertical layout:
 *   y = 2..117    Spectrum plotting area (116 pixels).
 *   y = 118..119  Frequency axis markers.
 *   y = 120..127  Frequency labels.
 *
 * Horizontal layout:
 *   x = 1..159    Spectrum bars.
 *
 * The dB reference lines (-20, -40, and -60 dB) and their labels
 * are drawn as part of the static background. Spectrum bars are
 * rendered over them.
 *
 * The static frame is initialized once by Display_Init().
 */

/* Spectrum bar dimensions and horizontal spacing. */
#define BAR_WIDTH      2
#define BAR_GAP        1
#define BAR_PITCH      (BAR_WIDTH + BAR_GAP)

/* Spectrum plotting area position and dimensions. */
#define PLOT_X         1
#define PLOT_Y         2
#define PLOT_WIDTH     (FFT_NUM_BARS * BAR_PITCH)
#define PLOT_HEIGHT    (AXIS_Y - PLOT_Y)

/* Frequency axis position. */
#define AXIS_Y         118

/* Frequency label font and position. */
#define FONT_LABEL     Font_6x8
#define FONT_W         6
#define FONT_H         8
#define LABEL_Y        120

/**
 * @brief Configuration for dB labels rendered inside the plot area.
 *
 * LABEL_X defines the horizontal position of the first character.
 * LABEL_MAX_CHARS specifies the maximum label length.
 *
 * Since spectrum bars overlap these labels, the background pixels
 * underneath them must be preserved and restored when bars shrink.
 *
 * LABEL_FIRST_BAR and LABEL_LAST_BAR identify the bars that overlap
 * the label region.
 */
#define LABEL_X           (DISPLAY_WIDTH - 3 * FONT_W - 2)
#define LABEL_MAX_CHARS   3
#define LABEL_FIRST_BAR   ((LABEL_X - PLOT_X) / BAR_PITCH)
#define LABEL_LAST_BAR    ((LABEL_X + LABEL_MAX_CHARS * FONT_W - 1 - PLOT_X) / BAR_PITCH)
#define LABEL_BARS        (LABEL_LAST_BAR - LABEL_FIRST_BAR + 1)
#define IS_LABEL_BAR(b)   (((b) >= LABEL_FIRST_BAR) && ((b) <= LABEL_LAST_BAR))

_Static_assert((PLOT_X + PLOT_WIDTH) <= DISPLAY_WIDTH,
               "Barras nao cabem na largura da tela");
_Static_assert(LABEL_X >= PLOT_X, "Rotulo de dB comeca antes do grafico");
_Static_assert((LABEL_X + LABEL_MAX_CHARS * FONT_W) <= DISPLAY_WIDTH,
               "Rotulo de dB nao cabe na largura da tela");
_Static_assert((LABEL_Y + FONT_H) <= DISPLAY_HEIGHT,
               "Rotulos de frequencia nao cabem na altura da tela");

/** @brief Display color definitions. */#define COLOR_BG       ST7735_BLACK
#define COLOR_BAR      ST7735_GREEN
#define COLOR_GRID     ST7735_COLOR565(48, 48, 48)
#define COLOR_LABEL    ST7735_GRAY

/**
 * @brief Spectrum bar color gradient configuration.
 *
 * The gradient is based on the normalized bar height:
 *   t = 0.0: bottom of the plot.
 *   t = 1.0: top of the plot.
 *
 * The color transitions from green to yellow and then to red.
 * The transition thresholds are defined in dB and converted
 * to normalized height using FFT_DB_FLOOR.
 */
#define GRAD_DB_GREEN   -50.0f   /* Pure green below this threshold. */
#define GRAD_DB_YELLOW  -45.0f   /* Yellow at this threshold. */
#define GRAD_DB_RED     -30.0f   /* Red at and above this threshold. */

#define GRAD_T_GREEN    ((GRAD_DB_GREEN  - FFT_DB_FLOOR) / (0.0f - FFT_DB_FLOOR))
#define GRAD_T_YELLOW   ((GRAD_DB_YELLOW - FFT_DB_FLOOR) / (0.0f - FFT_DB_FLOOR))
#define GRAD_T_RED    ((GRAD_DB_RED    - FFT_DB_FLOOR) / (0.0f - FFT_DB_FLOOR))

#define GRAD_GREEN_R     0
#define GRAD_GREEN_G   220
#define GRAD_GREEN_B    60
#define GRAD_YELLOW_R  255
#define GRAD_YELLOW_G  220
#define GRAD_YELLOW_B    0
#define GRAD_RED_R     255
#define GRAD_RED_G      40
#define GRAD_RED_B       0

/* -------------------------------------------------------------------------- */
/* Internal state                                                             */
/* -------------------------------------------------------------------------- */

/**
 * @brief Smoothing time constants, in milliseconds.
 *
 * Separate time constants provide faster attack and slower release:
 * rising bars respond quickly, while falling bars decay gradually.
 */
#define SMOOTH_TAU_UP_MS     25.0f
#define SMOOTH_TAU_DOWN_MS  140.0f

/**
 * @brief Smoothed normalized height of each spectrum bar.
 *
 * Values range from 0.0 to 1.0.
 */
static float display_smooth[FFT_NUM_BARS];

/** @brief Tick count recorded during the previous spectrum update. */
static uint32_t display_last_tick = 0;

/**
 * @brief Previously rendered height of each spectrum bar, in pixels.
 *
 * Used to determine which portion of each bar must be redrawn.
 */
static uint16_t display_prev_height[FFT_NUM_BARS] = {0};

/**
 * @brief Background color of each row in the plotting area.
 *
 * Index 0 corresponds to the top row.
 * Rows containing dB reference lines use COLOR_GRID;
 * all other rows use COLOR_BG.
 *
 * This buffer allows spectrum bars to be erased without
 * removing the static background grid.
 */
static uint16_t plot_row_bg[PLOT_HEIGHT];

/**
 * @brief Precomputed foreground color for each plotting row.
 *
 * Each entry stores the gradient color associated with that row.
 * The values are calculated once by Display_BuildGradient().
 */
static uint16_t plot_row_fg[PLOT_HEIGHT];

/**
 * @brief Background colors of pixels underneath dB labels.
 *
 * Only bars overlapping the dB label region require this buffer.
 *
 * Array indexing:
 *   [bar - LABEL_FIRST_BAR][column within bar][plot row]
 *
 * These values preserve the label and grid pixels when
 * overlapping spectrum bars are erased.
 */
static uint16_t label_bar_bg[LABEL_BARS][BAR_WIDTH][PLOT_HEIGHT];

/** @brief dB reference levels displayed on the spectrum plot. */
static const int8_t db_marks[] = { -20, -40, -60 };
#define NUM_DB_MARKS (sizeof(db_marks) / sizeof(db_marks[0]))

/**
 * @brief Frequency axis marker definition.
 *
 * @param freq Frequency represented by the marker, in Hz.
 * @param label Text displayed below the marker.
 *              NULL indicates a minor marker without a label.
 */
typedef struct {
    float freq;
    const char *label;
} FreqMark;

/** @brief Frequency markers displayed along the horizontal axis. */
static const FreqMark freq_marks[] = {
    {   100.0f, "100" },
    {   200.0f, NULL  },
    {   500.0f, NULL  },
    {  1000.0f, "1k"  },
    {  2000.0f, NULL  },
    {  5000.0f, NULL  },
    { 10000.0f, "10k" },
};

#define NUM_FREQ_MARKS (sizeof(freq_marks) / sizeof(freq_marks[0]))

/**
 * @brief Current peak indicator height for each spectrum bar.
 *
 * Stored as a floating-point pixel height to allow gradual decay.
 */
static float display_peak_height[FFT_NUM_BARS];

/**
 * @brief Previous vertical position of each rendered peak indicator.
 *
 * Used to restore the underlying spectrum when the indicator moves.
 */
static int16_t display_prev_peak_y[FFT_NUM_BARS];

/** @brief Peak indicator dimensions and falling speed. */
#define PEAK_SIZE          1
#define PEAK_FALL_SPEED    0.035f
#define COLOR_PEAK         ST7735_WHITE

/**
 * @brief Converts a dB level into a corresponding plot height.
 *
 * Uses the same linear dB-to-height mapping as the spectrum bars,
 * ensuring that reference grid lines align with the displayed levels.
 *
 * @param[in] db Input level in dB.
 *
 * @return Corresponding plot height in pixels.
 */
static uint16_t Display_DbToHeight(float db)
{
    float norm = (db - FFT_DB_FLOOR) / (0.0f - FFT_DB_FLOOR);

    return (uint16_t)(norm * PLOT_HEIGHT);
}

/**
 * @brief Converts a dB level into a vertical plot row.
 *
 * Row 0 represents the top of the plot. The row is calculated by
 * subtracting the corresponding height from the plot height.
 *
 * The result is clamped to the last valid plot row to prevent
 * an out-of-range coordinate.
 *
 * @param[in] db Input level in dB.
 *
 * @return Vertical plot row, where 0 is the topmost row.
 */
static uint16_t Display_DbToRow(float db)
{
    uint16_t row = PLOT_HEIGHT - Display_DbToHeight(db);

    if (row >= PLOT_HEIGHT)
    {
        row = PLOT_HEIGHT - 1;
    }

    return row;
}

/**
 * @brief Converts a frequency into its horizontal plot coordinate.
 *
 * Uses the same logarithmic frequency mapping as FFT_ComputeBands()
 * to keep frequency markers aligned with the spectrum bars.
 *
 * The normalized position is clamped to the interval [0.0, 1.0]
 * before being converted into a horizontal pixel coordinate.
 *
 * @param[in] freq Input frequency in Hz.
 *
 * @return Horizontal plot coordinate in pixels.
 */
static uint16_t Display_FreqToX(float freq)
{
    float bin_hz  = FFT_SAMPLE_RATE / (float)FFT_SIZE;
    float max_bin = (float)(uint32_t)(FFT_AUDIO_MAX_FREQ / bin_hz);
    float pos     = log10f(freq / bin_hz) / log10f(max_bin);

    if (pos < 0.0f) pos = 0.0f;
    if (pos > 1.0f) pos = 1.0f;

    return (uint16_t)(PLOT_X + pos * PLOT_WIDTH);
}

/**
 * @brief Performs linear interpolation between two integer values.
 *
 * @param[in] a Starting value.
 * @param[in] b Ending value.
 * @param[in] k Interpolation factor.
 *
 * @return Interpolated integer value.
 */
static int Display_Lerp(int a, int b, float k)
{
    return a + (int)((float)(b - a) * k);
}

/**
 * @brief Calculates the RGB565 color for a normalized bar height.
 *
 * Selects or interpolates between green, yellow, and red according
 * to the configured gradient thresholds.
 *
 * @param[in] t Normalized bar height, where 0.0 represents the
 *              bottom of the plot and 1.0 represents the top.
 *
 * @return Corresponding color in RGB565 format.
 */
static uint16_t Display_GradientColor(float t){
    int r;
    int g;
    int b;
    float k;

    if (t <= GRAD_T_GREEN)
    {
        r = GRAD_GREEN_R;
        g = GRAD_GREEN_G;
        b = GRAD_GREEN_B;
    }
    else if (t <= GRAD_T_YELLOW)
    {
        k = (t - GRAD_T_GREEN) /
            (GRAD_T_YELLOW - GRAD_T_GREEN);

        r = Display_Lerp(GRAD_GREEN_R, GRAD_YELLOW_R, k);
        g = Display_Lerp(GRAD_GREEN_G, GRAD_YELLOW_G, k);
        b = Display_Lerp(GRAD_GREEN_B, GRAD_YELLOW_B, k);
    }
    else if (t <= GRAD_T_RED)
    {
        k = (t - GRAD_T_YELLOW) /
            (GRAD_T_RED - GRAD_T_YELLOW);

        r = Display_Lerp(GRAD_YELLOW_R, GRAD_RED_R, k);
        g = Display_Lerp(GRAD_YELLOW_G, GRAD_RED_G, k);
        b = Display_Lerp(GRAD_YELLOW_B, GRAD_RED_B, k);
    }
    else
    {
        r = GRAD_RED_R;
        g = GRAD_RED_G;
        b = GRAD_RED_B;
    }

    return ST7735_COLOR565(r, g, b);
}

/**
 * @brief Precomputes the foreground color for every plot row.
 *
 * Each row receives a gradient color based on the minimum bar
 * height required to reach that row.
 *
 * The resulting colors are stored in plot_row_fg for reuse
 * during spectrum rendering.
 */
static void Display_BuildGradient(void){
    uint16_t r;

    for (r = 0; r < PLOT_HEIGHT; r++)
    {
    	/* Row 0 is the top of the plot; only bars reaching this row can paint it. */
    	float t = (float)(PLOT_HEIGHT - r) / (float)PLOT_HEIGHT;

        plot_row_fg[r] = Display_GradientColor(t);
    }
}

/**
 * @brief Checks whether a specific pixel is set in a font glyph.
 *
 * Characters outside the supported printable ASCII range are
 * replaced with '?' before accessing the font bitmap.
 *
 * @param[in] ch Character to inspect.
 * @param[in] gx Horizontal pixel coordinate within the glyph.
 * @param[in] gy Vertical pixel coordinate within the glyph.
 *
 * @return 1 if the pixel is set, or 0 otherwise.
 */
static int Display_GlyphPixel(char ch, uint16_t gx, uint16_t gy)
{
    uint32_t bits;

    if (ch < 32 || ch > 126)
    {
        ch = '?';
    }

    bits = FONT_LABEL.data[(ch - 32) * FONT_H + gy];
    return ((bits << gx) & 0x8000) != 0;
}

/**
 * @brief Draws the static elements of the spectrum display.
 *
 * Initializes the plot background, draws the dB reference lines
 * and labels, and renders the frequency axis with its markers.
 *
 * Also prepares the background buffers used by incremental
 * spectrum rendering, preserving grid and label pixels when
 * bars are erased or redrawn.
 *
 * This function is intended to be called once during display
 * initialization.
 */
static void Display_DrawFrame(void)
{
    uint32_t i;
    uint32_t c;
    uint16_t r;
    uint16_t px;
    uint16_t gx;
    uint16_t gy;
    uint32_t b;

    /* Initialize the plot background: black by default, with gray dB reference rows. */
    for (r = 0; r < PLOT_HEIGHT; r++)
    {
        plot_row_bg[r] = COLOR_BG;
    }

    for (i = 0; i < NUM_DB_MARKS; i++)
    {
        plot_row_bg[Display_DbToRow((float)db_marks[i])] = COLOR_GRID;
    }

    /* Initialize label-overlapping bar backgrounds using the plot background colors. */
    for (b = 0; b < LABEL_BARS; b++)
    {
        for (px = 0; px < BAR_WIDTH; px++)
        {
            for (r = 0; r < PLOT_HEIGHT; r++)
            {
                label_bar_bg[b][px][r] = plot_row_bg[r];
            }
        }
    }

    /* Draw full-width dB reference lines and place their labels immediately above them. */
    for (i = 0; i < NUM_DB_MARKS; i++)
    {
        char     text[8];
        uint16_t row = Display_DbToRow((float)db_marks[i]);
        int16_t  ty  = (int16_t)(PLOT_Y + row) - FONT_H;
        uint16_t tx  = LABEL_X;
        uint32_t len;

        if (ty < PLOT_Y) ty = PLOT_Y;

        ST7735_FillRectangle(0, PLOT_Y + row, DISPLAY_WIDTH, 1, COLOR_GRID);

        snprintf(text, sizeof(text), "%d", db_marks[i]);
        len = strlen(text);

        ST7735_WriteString(tx, (uint16_t)ty, text, FONT_LABEL, COLOR_GRID, COLOR_BG);

        /* Store label pixels in the background buffers of the bars beneath them. */
        for (c = 0; c < len; c++)
        {
            for (gy = 0; gy < FONT_H; gy++)
            {
                for (gx = 0; gx < FONT_W; gx++)
                {
                    uint16_t x;
                    uint16_t rel;
                    uint16_t bar;
                    uint16_t col;
                    int16_t  y_row;

                    if (!Display_GlyphPixel(text[c], gx, gy))
                    {
                        continue;
                    }

                    x   = (uint16_t)(tx + c * FONT_W + gx);
                    rel = (uint16_t)(x - PLOT_X);
                    bar = rel / BAR_PITCH;
                    col = rel % BAR_PITCH;
                    y_row = (int16_t)(ty - PLOT_Y + gy);

                    if (col < BAR_WIDTH && IS_LABEL_BAR(bar) &&
                        y_row >= 0 && y_row < PLOT_HEIGHT)
                    {
                        label_bar_bg[bar - LABEL_FIRST_BAR][col][y_row] = COLOR_GRID;
                    }
                }
            }
        }
    }

    /* Draw frequency axis markers and their corresponding labels. */
    for (i = 0; i < NUM_FREQ_MARKS; i++)
    {
        uint16_t x = Display_FreqToX(freq_marks[i].freq);

        if (freq_marks[i].label != NULL)
        {
            uint16_t len = (uint16_t)strlen(freq_marks[i].label);
            int16_t  tx  = (int16_t)x - (int16_t)((FONT_W * len) / 2);

            if (tx < 0) tx = 0;

            ST7735_FillRectangle(x, AXIS_Y, 1, 2, COLOR_LABEL);
            ST7735_WriteString((uint16_t)tx, LABEL_Y, freq_marks[i].label,
                               FONT_LABEL, COLOR_LABEL, COLOR_BG);
        }
        else
        {
            ST7735_FillRectangle(x, AXIS_Y, 1, 1, COLOR_LABEL);
        }
    }
}

/**
 * @brief Returns the background color of a specific plot pixel.
 *
 * Bars overlapping dB labels use the dedicated background buffer
 * to preserve both grid lines and label pixels. All other bars
 * use the shared background color for the corresponding plot row.
 *
 * @param[in] b Bar index.
 * @param[in] px Horizontal pixel coordinate within the bar.
 * @param[in] row Vertical pixel coordinate within the plot.
 *
 * @return Background color in RGB565 format.
 */
static uint16_t Display_BgColor(uint32_t b, uint16_t px, uint16_t row)
{
    if (IS_LABEL_BAR(b))
    {
        return label_bar_bg[b - LABEL_FIRST_BAR][px][row];
    }
    return plot_row_bg[row];
}

/**
 * @brief Restores the background of a specified range of plot rows.
 *
 * For bars overlapping dB labels, each column is restored separately
 * using its dedicated background buffer to preserve text and grid pixels.
 *
 * All other bars are restored in a single operation using the shared
 * plot background buffer.
 *
 * @param[in] b Bar index.
 * @param[in] x Horizontal starting coordinate of the bar.
 * @param[in] first_row First plot row to restore, where 0 is the top.
 * @param[in] rows Number of consecutive rows to restore.
 */
static void Display_EraseRows(uint32_t b, uint16_t x,
                              uint16_t first_row, uint16_t rows)
{
    uint16_t px;

    if (IS_LABEL_BAR(b))
    {
        for (px = 0; px < BAR_WIDTH; px++)
        {
            ST7735_DrawColumnColors(
                x + px,
                PLOT_Y + first_row,
                1,
                rows,
                &label_bar_bg[b - LABEL_FIRST_BAR][px][first_row]
            );
        }
    }
    else
    {
        ST7735_DrawColumnColors(
            x,
            PLOT_Y + first_row,
            BAR_WIDTH,
            rows,
            &plot_row_bg[first_row]
        );
    }
}

/**
 * @brief Restores the previous position of a peak indicator.
 *
 * Each pixel is restored using the appropriate foreground or
 * background color. Pixels inside the bar are restored with the
 * corresponding gradient color, while pixels outside the bar
 * recover their original plot background.
 *
 * Bars overlapping dB labels are restored column by column to
 * preserve the underlying text and grid pixels.
 *
 * @param[in] b Bar index.
 * @param[in] x Horizontal starting coordinate of the bar.
 * @param[in] y Previous vertical position of the peak indicator.
 * @param[in] bar_height Current height of the corresponding bar.
 */
static void Display_RestorePeak(uint32_t b,
                                uint16_t x,
                                int16_t y,
                                uint16_t bar_height)
{
    uint16_t i;
    uint16_t px;
    uint16_t bar_top = PLOT_Y + PLOT_HEIGHT - bar_height;

    uint16_t step = IS_LABEL_BAR(b) ? 1 : BAR_WIDTH;

    for (i = 0; i < PEAK_SIZE; i++)
    {
        int16_t screen_y = y + i;

        if (screen_y < PLOT_Y ||
            screen_y >= PLOT_Y + PLOT_HEIGHT)
        {
            continue;
        }

        uint16_t row = screen_y - PLOT_Y;

        for (px = 0; px < BAR_WIDTH; px += step)
        {
            uint16_t color = (screen_y >= bar_top)
                           ? plot_row_fg[row]
                           : Display_BgColor(b, px, row);

            ST7735_FillRectangle(x + px, screen_y, step, 1, color);
        }
    }
}

/**
 * @brief Updates the spectrum bars and their peak indicators.
 *
 * Applies time-dependent smoothing to the FFT bar values, using
 * separate attack and release coefficients for rising and falling
 * signal levels.
 *
 * Updates each bar incrementally, drawing only the newly exposed
 * area or restoring the background of the removed area.
 *
 * Peak indicators follow bar growth immediately and fall at a
 * configured rate when the bar level decreases. Their previous
 * positions are restored before drawing the updated indicators.
 *
 * The elapsed time between frames is used to keep smoothing and
 * peak decay independent of the display update rate.
 */
static void Display_DrawSpectrum(void){
    uint32_t b;

    uint32_t now = HAL_GetTick();
    float dt = (float)(now - display_last_tick);
    float a_up;
    float a_down;

    display_last_tick = now;
    if (dt < 1.0f)   dt = 1.0f;
    if (dt > 100.0f) dt = 100.0f;

    a_up   = 1.0f - expf(-dt / SMOOTH_TAU_UP_MS);
    a_down = 1.0f - expf(-dt / SMOOTH_TAU_DOWN_MS);

    for (b = 0; b < FFT_NUM_BARS; b++)
    {
        float target  = fft_bars_norm[b];
        float current = display_smooth[b];

        current += (target - current) * ((target > current) ? a_up : a_down);
        display_smooth[b] = current;

        uint16_t new_height = (uint16_t)(current * PLOT_HEIGHT);
        uint16_t old_height = display_prev_height[b];
        uint16_t x = (uint16_t)(PLOT_X + b * BAR_PITCH);

        if (display_prev_peak_y[b] >= PLOT_Y)
        {
            Display_RestorePeak(
                b,
                x,
                display_prev_peak_y[b],
                old_height
            );
        }

        if (new_height > PLOT_HEIGHT)
        {
            new_height = PLOT_HEIGHT;
        }

        if (new_height > old_height)
        {
            ST7735_DrawColumnColors(
                x,
                PLOT_Y + PLOT_HEIGHT - new_height,
                BAR_WIDTH,
                new_height - old_height,
                &plot_row_fg[PLOT_HEIGHT - new_height]
            );
        }
        else if (new_height < old_height)
        {
            Display_EraseRows(b, x, PLOT_HEIGHT - old_height, old_height - new_height);
        }

        display_prev_height[b] = new_height;

        if ((float)new_height > display_peak_height[b])
        {
            display_peak_height[b] = (float)new_height;
        }
        else
        {
            display_peak_height[b] -= PEAK_FALL_SPEED * dt;

            if (display_peak_height[b] < (float)new_height)
            {
                display_peak_height[b] = (float)new_height;
            }
        }

        if (display_peak_height[b] >= 1.0f)
        {
            int16_t peak_y =
                (int16_t)(PLOT_Y + PLOT_HEIGHT
                          - display_peak_height[b] - PEAK_SIZE);

            if (peak_y < PLOT_Y)
            {
                peak_y = PLOT_Y;
            }

            ST7735_FillRectangle(
                x,
                peak_y,
                BAR_WIDTH,
                PEAK_SIZE,
                COLOR_PEAK
            );

            display_prev_peak_y[b] = peak_y;
        }
        else
        {
            display_prev_peak_y[b] = -1;
        }
    }
}

/**
 * @brief Initializes the display module.
 *
 * Initializes the ST7735 driver, clears the screen, resets the
 * spectrum rendering state, builds the bar color gradient, and
 * draws the static display frame.
 *
 * Must be called once before Display_Update().
 */
void Display_Init(void)
{
    uint32_t b;

    ST7735_Init();
    ST7735_FillScreen(COLOR_BG);

    for (b = 0; b < FFT_NUM_BARS; b++)
    {
        display_prev_height[b] = 0;
        display_smooth[b] = 0.0f;
        display_peak_height[b] = 0.0f;
        display_prev_peak_y[b] = -1;
    }
    display_last_tick = HAL_GetTick();

    Display_BuildGradient();
    Display_DrawFrame();
}

/**
 * @brief Updates the display with the latest spectrum data.
 *
 * Calls the spectrum rendering routine to update the bar graph
 * and peak indicators.
 *
 * Intended to be called periodically by the display task.
 */
void Display_Update(void){
    Display_DrawSpectrum();
}
