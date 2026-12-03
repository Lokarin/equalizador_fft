/* vim: set ai et ts=4 sw=4: */
/*
 * Driver ST7735 (baseado na versao Adafruit/afiskon).
 *
 * Mudancas em relacao a versao original (a API publica continua a mesma):
 *
 *  - Um buffer estatico (st7735_buf) agrupa varios pixels em uma unica
 *    chamada HAL_SPI_Transmit. Antes era uma chamada por pixel.
 *  - ST7735_FillRectangle monta (e reaproveita) uma linha/bloco da cor
 *    pedida e envia em blocos. Nao usa mais malloc.
 *    ST7735_FillRectangleFast e ST7735_FillScreenFast agora so chamam
 *    as versoes normais (mantidas por compatibilidade).
 *  - ST7735_WriteChar monta o caractere inteiro no buffer e envia de
 *    uma vez.
 *  - Nova funcao ST7735_DrawColumnColors: desenha um retangulo em que
 *    cada linha de pixels tem sua propria cor (para barras com
 *    degrade verde/amarelo/vermelho em uma unica transacao).
 *  - ST7735_SetAddressWindow agora aceita uint16_t.
 *
 * ATENCAO: o buffer e compartilhado e estatico, entao o driver NAO e
 * reentrante. So uma task deve desenhar (hoje: displayTask).
 */

#include "stm32f4xx_hal.h"
#include "st7735.h"

#define DELAY 0x80

/* -------------------------------------------------------------------------- */
/* Buffer de transmissao                                                      */
/* -------------------------------------------------------------------------- */

/* 1024 bytes = 512 pixels RGB565. Cabe um caractere de 16x26 (832 bytes). */
#define ST7735_BUF_BYTES   1024U
#define ST7735_BUF_PIXELS  (ST7735_BUF_BYTES / 2U)

static uint8_t  st7735_buf[ST7735_BUF_BYTES];

/*
 * Cache do preenchimento solido: se o buffer ja contem "st7735_solid_px"
 * pixels da cor "st7735_solid_color" no inicio, nao precisa preencher
 * de novo. Qualquer funcao que use o buffer para outra coisa deve zerar
 * st7735_solid_px.
 */
static uint16_t st7735_solid_color = 0;
static uint32_t st7735_solid_px = 0;

// based on Adafruit ST7735 library for Arduino
static const uint8_t
  init_cmds1[] = {            // Init for 7735R, part 1 (red or green tab)
    15,                       // 15 commands in list:
    ST7735_SWRESET,   DELAY,  //  1: Software reset, 0 args, w/delay
      150,                    //     150 ms delay
    ST7735_SLPOUT ,   DELAY,  //  2: Out of sleep mode, 0 args, w/delay
      255,                    //     500 ms delay
    ST7735_FRMCTR1, 3      ,  //  3: Frame rate ctrl - normal mode, 3 args:
      0x01, 0x2C, 0x2D,       //     Rate = fosc/(1x2+40) * (LINE+2C+2D)
    ST7735_FRMCTR2, 3      ,  //  4: Frame rate control - idle mode, 3 args:
      0x01, 0x2C, 0x2D,       //     Rate = fosc/(1x2+40) * (LINE+2C+2D)
    ST7735_FRMCTR3, 6      ,  //  5: Frame rate ctrl - partial mode, 6 args:
      0x01, 0x2C, 0x2D,       //     Dot inversion mode
      0x01, 0x2C, 0x2D,       //     Line inversion mode
    ST7735_INVCTR , 1      ,  //  6: Display inversion ctrl, 1 arg, no delay:
      0x07,                   //     No inversion
    ST7735_PWCTR1 , 3      ,  //  7: Power control, 3 args, no delay:
      0xA2,
      0x02,                   //     -4.6V
      0x84,                   //     AUTO mode
    ST7735_PWCTR2 , 1      ,  //  8: Power control, 1 arg, no delay:
      0xC5,                   //     VGH25 = 2.4C VGSEL = -10 VGH = 3 * AVDD
    ST7735_PWCTR3 , 2      ,  //  9: Power control, 2 args, no delay:
      0x0A,                   //     Opamp current small
      0x00,                   //     Boost frequency
    ST7735_PWCTR4 , 2      ,  // 10: Power control, 2 args, no delay:
      0x8A,                   //     BCLK/2, Opamp current small & Medium low
      0x2A,
    ST7735_PWCTR5 , 2      ,  // 11: Power control, 2 args, no delay:
      0x8A, 0xEE,
    ST7735_VMCTR1 , 1      ,  // 12: Power control, 1 arg, no delay:
      0x0E,
    ST7735_INVOFF , 0      ,  // 13: Don't invert display, no args, no delay
    ST7735_MADCTL , 1      ,  // 14: Memory access control (directions), 1 arg:
      ST7735_ROTATION,        //     row addr/col addr, bottom to top refresh
    ST7735_COLMOD , 1      ,  // 15: set color mode, 1 arg, no delay:
      0x05 },                 //     16-bit color

#if (defined(ST7735_IS_128X128) || defined(ST7735_IS_160X128))
  init_cmds2[] = {            // Init for 7735R, part 2 (1.44" display)
    2,                        //  2 commands in list:
    ST7735_CASET  , 4      ,  //  1: Column addr set, 4 args, no delay:
      0x00, 0x00,             //     XSTART = 0
      0x00, 0x7F,             //     XEND = 127
    ST7735_RASET  , 4      ,  //  2: Row addr set, 4 args, no delay:
      0x00, 0x00,             //     XSTART = 0
      0x00, 0x7F },           //     XEND = 127
#endif // ST7735_IS_128X128

#ifdef ST7735_IS_160X80
  init_cmds2[] = {            // Init for 7735S, part 2 (160x80 display)
    3,                        //  3 commands in list:
    ST7735_CASET  , 4      ,  //  1: Column addr set, 4 args, no delay:
      0x00, 0x00,             //     XSTART = 0
      0x00, 0x4F,             //     XEND = 79
    ST7735_RASET  , 4      ,  //  2: Row addr set, 4 args, no delay:
      0x00, 0x00,             //     XSTART = 0
      0x00, 0x9F ,            //     XEND = 159
    ST7735_INVON, 0 },        //  3: Invert colors
#endif

  init_cmds3[] = {            // Init for 7735R, part 3 (red or green tab)
    4,                        //  4 commands in list:
    ST7735_GMCTRP1, 16      , //  1: Gamma Adjustments (pos. polarity), 16 args, no delay:
      0x02, 0x1c, 0x07, 0x12,
      0x37, 0x32, 0x29, 0x2d,
      0x29, 0x25, 0x2B, 0x39,
      0x00, 0x01, 0x03, 0x10,
    ST7735_GMCTRN1, 16      , //  2: Gamma Adjustments (neg. polarity), 16 args, no delay:
      0x03, 0x1d, 0x07, 0x06,
      0x2E, 0x2C, 0x29, 0x2D,
      0x2E, 0x2E, 0x37, 0x3F,
      0x00, 0x00, 0x02, 0x10,
    ST7735_NORON  ,    DELAY, //  3: Normal display on, no args, w/delay
      10,                     //     10 ms delay
    ST7735_DISPON ,    DELAY, //  4: Main screen turn on, no args w/delay
      100 };                  //     100 ms delay

/* -------------------------------------------------------------------------- */
/* Baixo nivel                                                                */
/* -------------------------------------------------------------------------- */

static void ST7735_Select() {
    HAL_GPIO_WritePin(ST7735_CS_GPIO_Port, ST7735_CS_Pin, GPIO_PIN_RESET);
}

void ST7735_Unselect() {
    HAL_GPIO_WritePin(ST7735_CS_GPIO_Port, ST7735_CS_Pin, GPIO_PIN_SET);
}

static void ST7735_Reset() {
    HAL_GPIO_WritePin(ST7735_RES_GPIO_Port, ST7735_RES_Pin, GPIO_PIN_RESET);
    HAL_Delay(5);
    HAL_GPIO_WritePin(ST7735_RES_GPIO_Port, ST7735_RES_Pin, GPIO_PIN_SET);
}

static void ST7735_WriteCommand(uint8_t cmd) {
    HAL_GPIO_WritePin(ST7735_DC_GPIO_Port, ST7735_DC_Pin, GPIO_PIN_RESET);
    HAL_SPI_Transmit(&ST7735_SPI_PORT, &cmd, sizeof(cmd), HAL_MAX_DELAY);
}

static void ST7735_WriteData(uint8_t* buff, size_t buff_size) {
    HAL_GPIO_WritePin(ST7735_DC_GPIO_Port, ST7735_DC_Pin, GPIO_PIN_SET);
    HAL_SPI_Transmit(&ST7735_SPI_PORT, buff, (uint16_t)buff_size, HAL_MAX_DELAY);
}

static void ST7735_ExecuteCommandList(const uint8_t *addr) {
    uint8_t numCommands, numArgs;
    uint16_t ms;

    numCommands = *addr++;
    while(numCommands--) {
        uint8_t cmd = *addr++;
        ST7735_WriteCommand(cmd);

        numArgs = *addr++;
        // If high bit set, delay follows args
        ms = numArgs & DELAY;
        numArgs &= ~DELAY;
        if(numArgs) {
            ST7735_WriteData((uint8_t*)addr, numArgs);
            addr += numArgs;
        }

        if(ms) {
            ms = *addr++;
            if(ms == 255) ms = 500;
            HAL_Delay(ms);
        }
    }
}

static void ST7735_SetAddressWindow(uint16_t x0, uint16_t y0, uint16_t x1, uint16_t y1) {
    uint16_t xa = x0 + ST7735_XSTART;
    uint16_t xb = x1 + ST7735_XSTART;
    uint16_t ya = y0 + ST7735_YSTART;
    uint16_t yb = y1 + ST7735_YSTART;
    uint8_t data[4];

    // column address set
    ST7735_WriteCommand(ST7735_CASET);
    data[0] = (uint8_t)(xa >> 8);
    data[1] = (uint8_t)(xa & 0xFF);
    data[2] = (uint8_t)(xb >> 8);
    data[3] = (uint8_t)(xb & 0xFF);
    ST7735_WriteData(data, sizeof(data));

    // row address set
    ST7735_WriteCommand(ST7735_RASET);
    data[0] = (uint8_t)(ya >> 8);
    data[1] = (uint8_t)(ya & 0xFF);
    data[2] = (uint8_t)(yb >> 8);
    data[3] = (uint8_t)(yb & 0xFF);
    ST7735_WriteData(data, sizeof(data));

    // write to RAM
    ST7735_WriteCommand(ST7735_RAMWR);
}

/*
 * Ajusta (x, y, w, h) para caber na tela. Retorna 0 se nao sobrou nada
 * para desenhar.
 */
static int ST7735_ClipRect(uint16_t *x, uint16_t *y, uint16_t *w, uint16_t *h) {
    if((*w == 0) || (*h == 0)) return 0;
    if((*x >= ST7735_WIDTH) || (*y >= ST7735_HEIGHT)) return 0;
    if(((uint32_t)*x + *w) > ST7735_WIDTH)  *w = ST7735_WIDTH  - *x;
    if(((uint32_t)*y + *h) > ST7735_HEIGHT) *h = ST7735_HEIGHT - *y;
    return 1;
}

/* -------------------------------------------------------------------------- */
/* API publica                                                                */
/* -------------------------------------------------------------------------- */

void ST7735_Init() {
    ST7735_Select();
    ST7735_Reset();
    ST7735_ExecuteCommandList(init_cmds1);
    ST7735_ExecuteCommandList(init_cmds2);
    ST7735_ExecuteCommandList(init_cmds3);
    ST7735_Unselect();
}

void ST7735_DrawPixel(uint16_t x, uint16_t y, uint16_t color) {
    if((x >= ST7735_WIDTH) || (y >= ST7735_HEIGHT))
        return;

    ST7735_Select();

    ST7735_SetAddressWindow(x, y, x+1, y+1);
    uint8_t data[] = { color >> 8, color & 0xFF };
    ST7735_WriteData(data, sizeof(data));

    ST7735_Unselect();
}

/*
 * Monta o caractere inteiro no buffer e envia em uma unica transmissao.
 * Assume que CS ja esta ativo (chamado por ST7735_WriteString).
 */
static void ST7735_WriteChar(uint16_t x, uint16_t y, char ch, FontDef font, uint16_t color, uint16_t bgcolor) {
    uint32_t i, b, j;
    uint32_t idx = 0;
    uint8_t color_hi = (uint8_t)(color >> 8);
    uint8_t color_lo = (uint8_t)(color & 0xFF);
    uint8_t bg_hi = (uint8_t)(bgcolor >> 8);
    uint8_t bg_lo = (uint8_t)(bgcolor & 0xFF);

    if((ch < 32) || (ch > 126)) ch = '?';

    if(((uint32_t)font.width * font.height * 2U) > ST7735_BUF_BYTES) return;

    ST7735_SetAddressWindow(x, y, x+font.width-1, y+font.height-1);

    for(i = 0; i < font.height; i++) {
        b = font.data[(ch - 32) * font.height + i];
        for(j = 0; j < font.width; j++) {
            if((b << j) & 0x8000)  {
                st7735_buf[idx++] = color_hi;
                st7735_buf[idx++] = color_lo;
            } else {
                st7735_buf[idx++] = bg_hi;
                st7735_buf[idx++] = bg_lo;
            }
        }
    }

    st7735_solid_px = 0; /* o buffer nao tem mais um preenchimento solido */
    ST7735_WriteData(st7735_buf, idx);
}

void ST7735_WriteString(uint16_t x, uint16_t y, const char* str, FontDef font, uint16_t color, uint16_t bgcolor) {
    ST7735_Select();

    while(*str) {
        if(x + font.width >= ST7735_WIDTH) {
            x = 0;
            y += font.height;
            if(y + font.height >= ST7735_HEIGHT) {
                break;
            }

            if(*str == ' ') {
                // skip spaces in the beginning of the new line
                str++;
                continue;
            }
        }

        ST7735_WriteChar(x, y, *str, font, color, bgcolor);
        x += font.width;
        str++;
    }

    ST7735_Unselect();
}

void ST7735_FillRectangle(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color) {
    uint32_t total, chunk, remaining, n, i;

    if(!ST7735_ClipRect(&x, &y, &w, &h)) return;

    total = (uint32_t)w * h;
    chunk = (total < ST7735_BUF_PIXELS) ? total : ST7735_BUF_PIXELS;

    /* Reaproveita o buffer se ja estiver preenchido com essa cor */
    if(color != st7735_solid_color) {
        st7735_solid_color = color;
        st7735_solid_px = 0;
    }
    if(st7735_solid_px < chunk) {
        uint8_t hi = (uint8_t)(color >> 8);
        uint8_t lo = (uint8_t)(color & 0xFF);
        for(i = st7735_solid_px; i < chunk; i++) {
            st7735_buf[2 * i]     = hi;
            st7735_buf[2 * i + 1] = lo;
        }
        st7735_solid_px = chunk;
    }

    ST7735_Select();
    ST7735_SetAddressWindow(x, y, x+w-1, y+h-1);
    HAL_GPIO_WritePin(ST7735_DC_GPIO_Port, ST7735_DC_Pin, GPIO_PIN_SET);

    remaining = total;
    while(remaining > 0) {
        n = (remaining < chunk) ? remaining : chunk;
        HAL_SPI_Transmit(&ST7735_SPI_PORT, st7735_buf, (uint16_t)(n * 2U), HAL_MAX_DELAY);
        remaining -= n;
    }

    ST7735_Unselect();
}

/* Mantida por compatibilidade: a versao normal ja envia em blocos. */
void ST7735_FillRectangleFast(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t color) {
    ST7735_FillRectangle(x, y, w, h, color);
}

void ST7735_FillScreen(uint16_t color) {
    ST7735_FillRectangle(0, 0, ST7735_WIDTH, ST7735_HEIGHT, color);
}

void ST7735_FillScreenFast(uint16_t color) {
    ST7735_FillRectangle(0, 0, ST7735_WIDTH, ST7735_HEIGHT, color);
}

/*
 * Desenha um retangulo w x h em que a linha de pixels r tem a cor
 * row_colors[r] (row_colors[0] = linha do topo). Cada linha ocupa toda
 * a largura w. row_colors precisa ter pelo menos h elementos.
 *
 * Util para barras com degrade vertical: uma unica janela de endereco
 * e poucas transmissoes SPI, em vez de varios FillRectangle.
 */
void ST7735_DrawColumnColors(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t *row_colors) {
    uint32_t r, px, idx = 0;
    uint32_t row_bytes;

    if(!ST7735_ClipRect(&x, &y, &w, &h)) return;

    row_bytes = (uint32_t)w * 2U;
    if(row_bytes > ST7735_BUF_BYTES) return;

    st7735_solid_px = 0; /* vamos sobrescrever o buffer */

    ST7735_Select();
    ST7735_SetAddressWindow(x, y, x+w-1, y+h-1);
    HAL_GPIO_WritePin(ST7735_DC_GPIO_Port, ST7735_DC_Pin, GPIO_PIN_SET);

    for(r = 0; r < h; r++) {
        uint16_t c = row_colors[r];
        uint8_t hi = (uint8_t)(c >> 8);
        uint8_t lo = (uint8_t)(c & 0xFF);

        if((idx + row_bytes) > ST7735_BUF_BYTES) {
            HAL_SPI_Transmit(&ST7735_SPI_PORT, st7735_buf, (uint16_t)idx, HAL_MAX_DELAY);
            idx = 0;
        }
        for(px = 0; px < w; px++) {
            st7735_buf[idx++] = hi;
            st7735_buf[idx++] = lo;
        }
    }
    if(idx > 0) {
        HAL_SPI_Transmit(&ST7735_SPI_PORT, st7735_buf, (uint16_t)idx, HAL_MAX_DELAY);
    }

    ST7735_Unselect();
}

void ST7735_DrawImage(uint16_t x, uint16_t y, uint16_t w, uint16_t h, const uint16_t* data) {
    if((x >= ST7735_WIDTH) || (y >= ST7735_HEIGHT)) return;
    if((x + w - 1) >= ST7735_WIDTH) return;
    if((y + h - 1) >= ST7735_HEIGHT) return;

    ST7735_Select();
    ST7735_SetAddressWindow(x, y, x+w-1, y+h-1);
    ST7735_WriteData((uint8_t*)data, sizeof(uint16_t)*w*h);
    ST7735_Unselect();
}

void ST7735_InvertColors(bool invert) {
    ST7735_Select();
    ST7735_WriteCommand(invert ? ST7735_INVON : ST7735_INVOFF);
    ST7735_Unselect();
}

void ST7735_SetGamma(GammaDef gamma)
{
    ST7735_Select();
    ST7735_WriteCommand(ST7735_GAMSET);
    ST7735_WriteData((uint8_t *) &gamma, sizeof(gamma));
    ST7735_Unselect();
}

//------------------------------------------------------------------------------
// Minhas funcoes
//------------------------------------------------------------------------------

/* Linha vertical de y_init (inclusive) ate y_end (exclusive), 1 px de largura. */
void ST7735_draw_vertical_line(uint32_t y_init, uint32_t y_end, uint32_t x, uint16_t color)
{
    if(y_end <= y_init) return;
    ST7735_FillRectangle((uint16_t)x, (uint16_t)y_init, 1, (uint16_t)(y_end - y_init), color);
}
