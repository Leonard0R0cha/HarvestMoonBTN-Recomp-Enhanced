/* Hard mode (hardmode): the farm's work costs more, the rest is slower, the shops dearer and the
 * shipping bin pays less.
 *
 * The game's own (GF_FARM): 800D622C(a0, a1, a2) adds a0 to the player's stamina (80071A12, up to
 * the most at +014), a1 to the tiredness (+016, 0-100) and a2 to +058; a0 and a1 are bytes. Its
 * callers: the tools (800C66C0, a0 from the table at 801231C0), an item's effect (800D58D0 takes
 * the function and its bytes from the item's record, jalr at 800D593C: the food and the medicine,
 * ra 800D5944), the night's sleep (800CCD94-800CCE40, ra inside SLEEP_FROM..SLEEP_TO), the hourly
 * tiredness (800CD4B4, a0 0) and a resting player (800C6C60: +2 stamina, -1 tiredness each time).
 * A shop's price is the item record's +010 (800D6014, called only by the shops), the shipping
 * bin's the record's +012 (800D603C, added to the bin's gold at 800F3C24 and, for the basket, at
 * 800F3E78).
 *
 * Here: stamina spent (a0 < 0, any caller) and the tiredness that comes with it count SPEND times;
 * the stamina an item gives (food, medicine) a quarter more; any other rest but the night's sleep
 * (the hot springs) one time in REST_EVERY. The shops ask half as much again (up to 32767: the
 * game reads the price as a signed halfword), the bin pays SELL_TENTHS tenths. */
#include "psx.h"
#include "psx_recomp.h"
#include <stdint.h>

#define ITEM_EFFECT_RA 0x800D5944u
#define SLEEP_FROM 0x800CCD90u
#define SLEEP_TO 0x800CCE50u
#define ITEMS 0x8006C858u           /* the item records, 40 bytes each */
#define BUY_PRICE 16                /* the record's shop price (halfword) */
#define SPEND 2
#define REST_EVERY 3
#define SELL_TENTHS 7

static int clamp8(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }

/* 800D622C's entry: 1 = skip the call (it returns 1) */
int hard_stamina(CPU *c) {
    static unsigned rests[2];
    if (!g_cfg.hardmode) return 0;
    int st = (int8_t)c->r[4], tired = (int8_t)c->r[5];
    uint32_t ra = c->r[31];
    if (st < 0) {
        c->r[4] = (uint32_t)clamp8(st * SPEND);
        if (tired > 0) c->r[5] = (uint32_t)clamp8(tired * SPEND);
    } else if (st > 0) {
        if (ra == ITEM_EFFECT_RA) c->r[4] = (uint32_t)clamp8(st + (st + 3) / 4);
        else if (ra < SLEEP_FROM || ra >= SLEEP_TO) {
            if (rests[g_view2_run ? 1 : 0]++ % REST_EVERY) return 1;
        }
    }
    return 0;
}

/* 800D6014's entry: 1 = the price is in R2 */
int hard_buy(CPU *c) {
    if (!g_cfg.hardmode) return 0;
    uint32_t item = c->r[4] & 0xFFFF;
    int32_t p = (int16_t)MEM_R16(MEM_R32(ITEMS) + item * 40u + BUY_PRICE);
    if (p > 0) {
        p += p / 2;
        if (p > 32767) p = 32767;
    }
    c->r[2] = (uint32_t)p;
    return 1;
}

/* what the shipping bin pays for one */
uint32_t hard_sell(uint32_t v) {
    if (!g_cfg.hardmode || (int32_t)v <= 0) return v;
    uint32_t s = v * SELL_TENTHS / 10;
    return s ? s : 1;
}
