#include <stdio.h>
#include <stdint.h>
#include <string.h>
#include "gbk_table.h"
#include "big5_table.h"
int main(void) {
    /* GBK for 中文标题 = D6D0 CEC4 B1EA CCE2 */
    unsigned char g[] = {0xD6,0xD0,0xCE,0xC4,0xB1,0xEA,0xCC,0xE2};
    for (int i = 0; i < 8; i += 2) {
        unsigned char c = g[i], t = g[i+1];
        uint16_t cp = gbk_tab[(c - 0x81) * 191 + (t - 0x40) - (t > 0x7F ? 1 : 0)];
        printf("GBK %02X %02X -> U+%04X\n", c, t, cp);
    }
    /* Big5 for 繁體標題 = C1c3 C5e9 BCh0 C3D0 approx: use real bytes below from python */
    return 0;
}
