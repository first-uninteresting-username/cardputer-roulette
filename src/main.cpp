// Pass-and-play European roulette for M5Stack Cardputer / Cardputer ADV.
#include <Arduino.h>
#include <M5Cardputer.h>
#include <Preferences.h>
#include <math.h>

#include "roulette.h"

using rl::Spot;

// ---------------------------------------------------------------- config
static const int kMaxPlayers      = 8;
static const int kNameLen         = 8;
static const int64_t kMaxBank     = 999999999;
static const int kStartChips[]    = {100, 200, 500, 1000, 2000, 5000, 10000};
static const int kNumStart        = sizeof(kStartChips) / sizeof(kStartChips[0]);
static const int kDenoms[]        = {1, 5, 10, 25, 100, 500, 1000, 5000};
static const int kNumDenoms       = sizeof(kDenoms) / sizeof(kDenoms[0]);
static const uint32_t kSpinMs     = 7000;
static const int kHistory         = 16;

#define RGB(r, g, b) ((uint16_t)((((r)&0xF8) << 8) | (((g)&0xFC) << 3) | ((b) >> 3)))
static const uint16_t C_BG    = RGB(6, 34, 22);
static const uint16_t C_FELT  = RGB(8, 78, 46);
static const uint16_t C_LINE  = RGB(200, 200, 180);
static const uint16_t C_RED   = RGB(200, 24, 32);
static const uint16_t C_BLACK = RGB(16, 16, 20);
static const uint16_t C_GREEN = RGB(0, 140, 60);
static const uint16_t C_GOLD  = RGB(255, 205, 70);
static const uint16_t C_WHITE = RGB(255, 255, 255);
static const uint16_t C_DIM   = RGB(130, 165, 145);
static const uint16_t C_WOOD  = RGB(92, 50, 20);
static const uint16_t kPlayerCol[kMaxPlayers] = {
    RGB(255, 220, 60),  RGB(70, 215, 255),  RGB(255, 145, 40),  RGB(255, 125, 215),
    RGB(170, 255, 90),  RGB(185, 155, 255), RGB(240, 240, 240), RGB(120, 165, 255)};

// ---------------------------------------------------------------- state
enum State { SETUP, NAMES, BET, SPIN, RESULT, OVER, HELP, QUIT };

struct Player {
    char name[kNameLen + 1];
    int64_t bank, bought, staked, returned;
    int32_t bets[rl::kSpots];
    int32_t last[rl::kSpots];
    bool playing;  // had chips at the start of this round
};

static M5Canvas cv(&M5Cardputer.Display);
static Preferences prefs;
static Player pl[kMaxPlayers];
static State state = SETUP, backTo = SETUP;
static int numPlayers = 2, startIdx = 3, volume = 3;
static int menuRow = 0, cur = 0, chipIdx = 2, helpPage = 0;
static Spot cursor = {15, 2};
static int history[kHistory], histLen = 0;
static int result = 0, roundNo = 0;
static bool dirty = true;

static char toast[32];
static uint16_t toastCol;
static uint32_t toastUntil = 0;
static int typed           = -1;
static uint32_t typedAt    = 0;

static uint32_t spinStart = 0, landedAt = 0;
static bool landed        = false;
static float wheelStart = 0, ballTurns = 0;
static int lastTick = -1;

// ---------------------------------------------------------------- helpers
static void beep(int freq, int ms)
{
    if (volume) M5Cardputer.Speaker.tone(freq, ms);
}

static void applyVolume() { M5Cardputer.Speaker.setVolume(volume * 45); }

static void say(const char* s, uint16_t col, uint32_t ms = 1100)
{
    snprintf(toast, sizeof(toast), "%s", s);
    toastCol   = col;
    toastUntil = millis() + ms;
    dirty      = true;
}

static const char* money(int64_t v, char* out, size_t len)
{
    int64_t a = v < 0 ? -v : v;
    if (a < 1000000)
        snprintf(out, len, "%ld", (long)v);
    else
        snprintf(out, len, "%s%ld.%02ldM", v < 0 ? "-" : "", (long)(a / 1000000), (long)(a % 1000000 / 10000));
    return out;
}

static void chipLabel(int32_t v, char* out, size_t len)
{
    if (v < 1000)
        snprintf(out, len, "%ld", (long)v);
    else if (v < 100000)
        snprintf(out, len, "%ldk", (long)(v / 1000));
    else
        snprintf(out, len, "MAX");
}

// esp_random() alone is only pseudo-random with the radio off, so key-press
// timing (microseconds, i.e. human jitter) is stirred in as well.
static uint64_t pool = 0x9E3779B97F4A7C15ULL;
static void stir(uint32_t x)
{
    pool ^= x;
    pool *= 0xBF58476D1CE4E5B9ULL;
    pool ^= pool >> 29;
}
static uint32_t rnd()
{
    stir(esp_random());
    stir(micros());
    return esp_random() ^ (uint32_t)(pool >> 32);
}
static uint32_t rndBelow(uint32_t n)
{
    uint32_t limit = UINT32_MAX - UINT32_MAX % n;  // reject the tail: no modulo bias
    uint32_t r;
    do r = rnd();
    while (r >= limit);
    return r % n;
}

static uint16_t numCol(int n) { return n == 0 ? C_GREEN : rl::isRed(n) ? C_RED : C_BLACK; }

static void text(const char* s, int x, int y, uint16_t col, const lgfx::IFont* f = &fonts::Font0,
                 textdatum_t d = top_left)
{
    cv.setFont(f);
    cv.setTextDatum(d);
    cv.setTextColor(col);
    cv.drawString(s, x, y);
}

// ---------------------------------------------------------------- game flow
static void saveSettings()
{
    prefs.putInt("players", numPlayers);
    prefs.putInt("chips", startIdx);
    prefs.putInt("volume", volume);
}

static void clearBets(Player& p)
{
    p.bank += p.staked;
    p.staked = 0;
    memset(p.bets, 0, sizeof(p.bets));
}

static void announceTurn()
{
    char b[32];
    snprintf(b, sizeof(b), "%s, place bets", pl[cur].name);
    typed = -1;
    say(b, kPlayerCol[cur]);
    beep(880, 60);
}

static void startRound()
{
    roundNo++;
    int first = -1;
    for (int i = 0; i < numPlayers; i++) {
        Player& p = pl[i];
        p.playing = p.bank > 0;
        p.staked = p.returned = 0;
        memset(p.bets, 0, sizeof(p.bets));
        if (p.playing && first < 0) first = i;
    }
    if (first < 0) {
        state = OVER;
        beep(200, 400);
        return;
    }
    cur   = first;
    state = BET;
    announceTurn();
}

static void startGame()
{
    for (int i = 0; i < numPlayers; i++) {
        Player& p = pl[i];
        if (!p.name[0]) snprintf(p.name, sizeof(p.name), "P%d", i + 1);
        p.bank = p.bought = kStartChips[startIdx];
        memset(p.last, 0, sizeof(p.last));
    }
    histLen = roundNo = 0;
    startRound();
}

static void startSpin()
{
    result     = rndBelow(rl::kPockets);  // decided here, the animation only shows it
    wheelStart = rndBelow(3600) / 10.0f;
    ballTurns  = 6 + rndBelow(100) / 100.0f;
    spinStart  = millis();
    landed     = false;
    lastTick   = -1;
    toastUntil = 0;
    state      = SPIN;
}

static void settle()
{
    bool anyWin = false;
    for (int i = 0; i < numPlayers; i++) {
        Player& p = pl[i];
        if (!p.playing) continue;
        p.returned = 0;
        for (int s = 0; s < rl::kSpots; s++)
            if (p.bets[s]) p.returned += rl::payout(rl::spotOf(s), p.bets[s], result);
        p.bank += p.returned;
        if (p.bank > kMaxBank) p.bank = kMaxBank;
        if (p.staked) memcpy(p.last, p.bets, sizeof(p.last));
        if (p.returned > p.staked) anyWin = true;
    }
    if (histLen < kHistory) histLen++;
    for (int i = histLen - 1; i > 0; i--) history[i] = history[i - 1];
    history[0] = result;
    beep(anyWin ? 1320 : 330, anyWin ? 250 : 200);
}

static void nextPlayer()
{
    for (int i = cur + 1; i < numPlayers; i++) {
        if (pl[i].playing) {
            cur = i;
            announceTurn();
            return;
        }
    }
    startSpin();
}

static void placeChips(int64_t amount)
{
    Player& p = pl[cur];
    if (amount > p.bank || amount <= 0) {
        say(p.bank ? "Not enough chips" : "You're all in", C_RED);
        beep(180, 120);
        return;
    }
    p.bets[rl::spotId(cursor)] += amount;
    p.bank -= amount;
    p.staked += amount;
    beep(1500, 25);
}

static void repeatBets()
{
    Player& p     = pl[cur];
    int64_t total = 0;
    for (int s = 0; s < rl::kSpots; s++) total += p.last[s];
    if (!total) {
        say("No previous bets", C_RED);
        return;
    }
    if (total > p.bank + p.staked) {
        say("Can't afford that again", C_RED);
        beep(180, 120);
        return;
    }
    clearBets(p);
    memcpy(p.bets, p.last, sizeof(p.bets));
    p.staked = total;
    p.bank -= total;
    beep(1500, 40);
}

// ---------------------------------------------------------------- drawing: table
static const int GX = 22, GY = 31, CW = 16, CH = 18;  // top-left of the number grid
static const int DY = GY + 3 * CH, EY = DY + 14, OH = 14;

static void spotXY(Spot s, int& x, int& y)
{
    x = s.hx == -1 ? GX - 10 : s.hx == 24 ? GX + 12 * CW + 10 : GX + s.hx * CW / 2;
    y = s.hy == 6 ? DY + OH / 2 : s.hy == 7 ? EY + OH / 2 : GY + CH / 2 + s.hy * CH / 2;
}

static void cell(int x, int y, int w, int h, uint16_t bg, const char* s)
{
    cv.fillRect(x, y, w, h, bg);
    cv.drawRect(x, y, w + 1, h + 1, C_LINE);
    text(s, x + w / 2 + 1, y + h / 2 + 1, C_WHITE, &fonts::Font0, middle_center);
}

static void drawTable()
{
    char b[12];
    cell(GX - 19, GY, 19, 3 * CH, C_GREEN, "0");
    for (int c = 0; c < 12; c++)
        for (int r = 0; r < 3; r++) {
            int n = rl::numAt(c, r);
            snprintf(b, sizeof(b), "%d", n);
            cell(GX + c * CW, GY + r * CH, CW, CH, numCol(n), b);
        }
    for (int r = 0; r < 3; r++) cell(GX + 12 * CW, GY + r * CH, 20, CH, C_FELT, "2:1");
    static const char* const doz[] = {"1st 12", "2nd 12", "3rd 12"};
    for (int d = 0; d < 3; d++) cell(GX + d * 4 * CW, DY, 4 * CW, OH, C_FELT, doz[d]);
    static const char* const eve[] = {"1-18", "EVEN", "RED", "BLK", "ODD", "19-36"};
    for (int k = 0; k < 6; k++)
        cell(GX + k * 2 * CW, EY, 2 * CW, OH, k == 2 ? C_RED : k == 3 ? C_BLACK : C_FELT, eve[k]);

    // Outline every number the current spot covers.
    uint64_t m = rl::mask(cursor);
    if (m & 1) {
        cv.drawRect(GX - 19, GY, 20, 3 * CH + 1, C_GOLD);
        cv.drawRect(GX - 18, GY + 1, 18, 3 * CH - 1, C_GOLD);
    }
    for (int c = 0; c < 12; c++)
        for (int r = 0; r < 3; r++)
            if ((m >> rl::numAt(c, r)) & 1) {
                cv.drawRect(GX + c * CW, GY + r * CH, CW + 1, CH + 1, C_GOLD);
                cv.drawRect(GX + c * CW + 1, GY + r * CH + 1, CW - 1, CH - 1, C_GOLD);
            }

    // Other players' chips as small dots around the spot, own chips on top.
    int x, y;
    for (int i = 0; i < numPlayers; i++) {
        if (i == cur || !pl[i].playing) continue;
        for (int s = 0; s < rl::kSpots; s++)
            if (pl[i].bets[s]) {
                spotXY(rl::spotOf(s), x, y);
                x += lroundf(5 * cosf(i * 0.785f));
                y += lroundf(5 * sinf(i * 0.785f));
                cv.fillCircle(x, y, 2, kPlayerCol[i]);
                cv.drawCircle(x, y, 3, C_BLACK);
            }
    }
    for (int s = 0; s < rl::kSpots; s++)
        if (pl[cur].bets[s]) {
            spotXY(rl::spotOf(s), x, y);
            cv.fillCircle(x, y, 7, C_BLACK);
            cv.fillCircle(x, y, 6, kPlayerCol[cur]);
            chipLabel(pl[cur].bets[s], b, sizeof(b));
            text(b, x + 1, y + 1, C_BLACK, &fonts::TomThumb, middle_center);
        }

    spotXY(cursor, x, y);
    uint16_t cc = (millis() / 300) & 1 ? C_WHITE : C_GOLD;
    cv.drawCircle(x, y, 8, cc);
    cv.drawCircle(x, y, 9, C_BLACK);
    if (!pl[cur].bets[rl::spotId(cursor)]) cv.fillCircle(x, y, 2, cc);
}

static void drawHistory(int y)
{
    char b[12];
    for (int i = 0; i < histLen && i < 15; i++) {
        int x = 4 + i * 15;
        cv.fillRect(x, y, 14, 10, numCol(history[i]));
        if (i == 0) cv.drawRect(x - 1, y - 1, 16, 12, C_GOLD);
        snprintf(b, sizeof(b), "%d", history[i]);
        text(b, x + 7, y + 5, C_WHITE, &fonts::Font0, middle_center);
    }
    if (!histLen) text("No spins yet. Press I for help.", 4, y + 1, C_DIM);
}

static void drawBet()
{
    char b[48], m[16];
    Player& p = pl[cur];
    cv.fillRect(0, 0, 60, 16, kPlayerCol[cur]);
    text(p.name, 30, 8, C_BLACK, &fonts::Font0, middle_center);
    snprintf(b, sizeof(b), "BANK %s", money(p.bank, m, sizeof(m)));
    text(b, 66, 4, C_WHITE);
    snprintf(b, sizeof(b), "BET %s", money(p.staked, m, sizeof(m)));
    text(b, 236, 4, C_GOLD, &fonts::Font0, top_right);
    drawHistory(18);
    drawTable();

    char d[32];
    rl::describe(cursor, d, sizeof(d));
    text(d, 4, 116, C_WHITE);
    snprintf(b, sizeof(b), "pays %d:1", rl::odds(cursor));
    text(b, 236, 116, C_GOLD, &fonts::Font0, top_right);

    snprintf(b, sizeof(b), "CHIP %d", kDenoms[chipIdx]);
    cv.fillRoundRect(2, 125, 58, 10, 3, C_GOLD);
    text(b, 31, 130, C_BLACK, &fonts::Font0, middle_center);
    text("TAB chip  ENT bet  G done", 236, 126, C_DIM, &fonts::Font0, top_right);
}

// ---------------------------------------------------------------- drawing: wheel
static void polar(float deg, float r, int& x, int& y)
{
    float a = deg * 0.01745329f;
    x       = 67 + lroundf(r * cosf(a));
    y       = 67 + lroundf(r * sinf(a));
}

static void drawWheel(float wheel, float ball, float ballR)
{
    const float step = 360.0f / rl::kPockets;
    char b[4];
    cv.fillCircle(67, 67, 67, C_WOOD);
    cv.drawCircle(67, 67, 67, C_GOLD);
    cv.fillCircle(67, 67, 61, C_GOLD);
    for (int i = 0; i < rl::kPockets; i++) {
        float a = wheel + i * step;
        int x0, y0, x1, y1;
        polar(a - step / 2, 60, x0, y0);
        polar(a + step / 2, 60, x1, y1);
        cv.fillTriangle(67, 67, x0, y0, x1, y1, numCol(rl::kWheel[i]));
    }
    for (int i = 0; i < rl::kPockets; i++) {
        int x, y;
        polar(wheel + (i + 0.5f) * step, 60, x, y);
        cv.drawLine(67, 67, x, y, C_DIM);
    }
    for (int i = 0; i < rl::kPockets; i++) {
        int x, y;
        polar(wheel + i * step, 54, x, y);
        snprintf(b, sizeof(b), "%d", rl::kWheel[i]);
        text(b, x + 1, y + 1, C_WHITE, &fonts::TomThumb, middle_center);
    }
    cv.fillCircle(67, 67, 39, C_GOLD);
    cv.fillCircle(67, 67, 37, C_WOOD);
    for (int i = 0; i < 4; i++) {
        int x, y;
        polar(wheel + i * 90, 26, x, y);
        cv.drawWideLine(67, 67, x, y, 2, C_GOLD);
        cv.fillCircle(x, y, 4, C_GOLD);
    }
    cv.fillCircle(67, 67, 8, C_GOLD);
    int bx, by;
    polar(ball, ballR, bx, by);
    cv.fillCircle(bx, by, 4, C_BLACK);
    cv.fillCircle(bx, by, 3, C_WHITE);
}

static void drawSpin()
{
    const float step = 360.0f / rl::kPockets;
    uint32_t now     = millis();
    float t          = (now - spinStart) / 1000.0f;
    float end        = kSpinMs / 1000.0f;
    float p          = t >= end ? 1.0f : t / end;
    // Wheel turns clockwise and slows a little; the ball runs the other way and
    // drifts onto the winning pocket, then rides along with it.
    float wheel = wheelStart + 70 * t - (t < end ? 3 * t * t : 3 * end * (2 * t - end));
    int idx     = 0;
    while (rl::kWheel[idx] != result) idx++;
    float q    = 1 - p;
    float rel  = idx * step + ballTurns * 360 * q * q;  // ball angle relative to the wheel
    float ball = wheel + rel;

    float r = 63.5f;
    if (p > 0.72f) {
        float d = (p - 0.72f) / 0.28f;
        r       = 63.5f - 19.5f * d + 7 * fabsf(sinf(d * 9.42f)) * (1 - d);
        int pk  = (int)(rel / step + 0.5f);
        if (pk != lastTick && !landed) {
            lastTick = pk;
            beep(2400, 8);
        }
    }
    drawWheel(fmodf(wheel, 360), fmodf(ball, 360), r);

    if (p >= 1 && !landed) {
        landed   = true;
        landedAt = now;
        settle();
    }

    char b[24], m[16];
    if (!landed) {
        text("NO MORE BETS", 190, 6, C_GOLD, &fonts::Font0, top_center);
        for (int i = 0; i < numPlayers; i++) {
            int y = 24 + i * 13;
            text(pl[i].name, 142, y, pl[i].playing ? kPlayerCol[i] : C_DIM);
            text(pl[i].playing ? money(pl[i].staked, m, sizeof(m)) : "OUT", 238, y, C_WHITE, &fonts::Font0,
                 top_right);
        }
    } else {
        cv.fillRoundRect(145, 10, 88, 70, 8, numCol(result));
        cv.drawRoundRect(145, 10, 88, 70, 8, C_GOLD);
        snprintf(b, sizeof(b), "%d", result);
        text(b, 189, 46, C_WHITE, &fonts::FreeSansBold24pt7b, middle_center);
        text(result == 0 ? "ZERO" : rl::isRed(result) ? "RED" : "BLACK", 189, 90, C_WHITE, &fonts::Font2, top_center);
        if (result)
            snprintf(b, sizeof(b), "%s  %s", result & 1 ? "ODD" : "EVEN", result <= 18 ? "1-18" : "19-36");
        else
            snprintf(b, sizeof(b), "House wins");
        text(b, 189, 110, C_DIM, &fonts::Font0, top_center);
    }
}

// ---------------------------------------------------------------- drawing: the rest
static void drawResult()
{
    char b[24], m[16];
    cv.fillRoundRect(4, 2, 30, 18, 4, numCol(result));
    snprintf(b, sizeof(b), "%d", result);
    text(b, 19, 11, C_WHITE, &fonts::Font2, middle_center);
    snprintf(b, sizeof(b), "ROUND %d", roundNo);
    text(b, 40, 7, C_DIM);
    text("BET", 128, 7, C_DIM, &fonts::Font0, top_right);
    text("+/-", 180, 7, C_DIM, &fonts::Font0, top_right);
    text("BANK", 236, 7, C_DIM, &fonts::Font0, top_right);
    bool broke = false;
    for (int i = 0; i < numPlayers; i++) {
        Player& p = pl[i];
        int y     = 25 + i * 12;
        text(p.name, 6, y, kPlayerCol[i]);
        if (p.playing) {
            int64_t net = p.returned - p.staked;
            text(money(p.staked, m, sizeof(m)), 128, y, C_WHITE, &fonts::Font0, top_right);
            snprintf(b, sizeof(b), "%s%s", net > 0 ? "+" : "", money(net, m, sizeof(m)));
            text(b, 180, y, net > 0 ? RGB(110, 255, 120) : net < 0 ? RGB(255, 110, 110) : C_DIM, &fonts::Font0,
                 top_right);
        }
        if (p.bank > 0)
            text(money(p.bank, m, sizeof(m)), 236, y, C_WHITE, &fonts::Font0, top_right);
        else {
            text("BUST", 236, y, RGB(255, 110, 110), &fonts::Font0, top_right);
            broke = true;
        }
    }
    text(broke ? "ENTER next round    B buy back in" : "ENTER next round", 120, 125, C_GOLD, &fonts::Font0,
         top_center);
}

static void drawOver()
{
    char b[24], m[16];
    int order[kMaxPlayers];
    for (int i = 0; i < numPlayers; i++) order[i] = i;
    auto score = [](int i) { return pl[i].bank - pl[i].bought; };
    for (int i = 1; i < numPlayers; i++)
        for (int j = i; j > 0 && score(order[j]) > score(order[j - 1]); j--) {
            int t        = order[j];
            order[j]     = order[j - 1];
            order[j - 1] = t;
        }
    text("CASH OUT", 6, 4, C_GOLD, &fonts::Font2);
    text("PROFIT", 170, 9, C_DIM, &fonts::Font0, top_right);
    text("BANK", 236, 9, C_DIM, &fonts::Font0, top_right);
    for (int k = 0; k < numPlayers; k++) {
        int i = order[k], y = 25 + k * 12;
        int64_t net = score(i);
        snprintf(b, sizeof(b), "%d. %s", k + 1, pl[i].name);
        text(b, 6, y, kPlayerCol[i]);
        snprintf(b, sizeof(b), "%s%s", net > 0 ? "+" : "", money(net, m, sizeof(m)));
        text(b, 170, y, net > 0 ? RGB(110, 255, 120) : net < 0 ? RGB(255, 110, 110) : C_DIM, &fonts::Font0, top_right);
        text(money(pl[i].bank, m, sizeof(m)), 236, y, C_WHITE, &fonts::Font0, top_right);
    }
    text("ENTER new game", 120, 125, C_GOLD, &fonts::Font0, top_center);
}

static void drawSetup()
{
    char v[24];
    text("ROULETTE", 120, 5, C_GOLD, &fonts::FreeSansBold12pt7b, top_center);
    for (int i = 0; i < 37; i++) cv.fillRect(9 + i * 6, 29, 5, 3, numCol(rl::kWheel[i]));
    static const char* const label[] = {"Players", "Starting chips", "Volume", "START"};
    for (int i = 0; i < 4; i++) {
        int y    = 38 + i * 21;
        bool sel = i == menuRow;
        cv.fillRoundRect(20, y, 200, 18, 4, sel ? C_GOLD : C_FELT);
        uint16_t col = sel ? C_BLACK : C_WHITE;
        if (i == 3) {
            text(label[i], 120, y + 9, col, &fonts::Font2, middle_center);
            continue;
        }
        if (i == 0) snprintf(v, sizeof(v), "< %d >", numPlayers);
        if (i == 1) snprintf(v, sizeof(v), "< %d >", kStartChips[startIdx]);
        if (i == 2) snprintf(v, sizeof(v), volume ? "< %d >" : "< off >", volume);
        text(label[i], 28, y + 9, col, &fonts::Font2, middle_left);
        text(v, 212, y + 9, col, &fonts::Font2, middle_right);
    }
    text("Arrows change, ENTER next, I help", 120, 125, C_DIM, &fonts::Font0, top_center);
}

static void drawNames()
{
    char b[24];
    text("WHO'S PLAYING?", 120, 3, C_GOLD, &fonts::Font2, top_center);
    for (int i = 0; i < numPlayers; i++) {
        int x = i < 4 ? 10 : 124, y = 24 + (i % 4) * 24;
        bool sel = i == menuRow;
        cv.fillRoundRect(x, y, 106, 20, 4, sel ? kPlayerCol[i] : C_FELT);
        bool blink = sel && ((millis() / 300) & 1);
        if (pl[i].name[0] || sel)
            snprintf(b, sizeof(b), "%d %s%s", i + 1, pl[i].name, blink ? "_" : "");
        else
            snprintf(b, sizeof(b), "%d P%d", i + 1, i + 1);
        text(b, x + 8, y + 10, sel ? C_BLACK : kPlayerCol[i], &fonts::Font2, middle_left);
    }
    text("Type a name, ENTER next, ESC back", 120, 125, C_DIM, &fonts::Font0, top_center);
}

static void drawHelp()
{
    static const char* const pages[2][12] = {
        {"KEYS", "Arrows   move (half a cell)", "0-36     jump to number", "R B E O  red black even odd",
         "L H      1-18 / 19-36", "TAB - =  change chip size", "ENTER    place chip", "BKSP     take bet back",
         "X        clear all my bets", "P        repeat last bets", "A        all in on this spot",
         "G or G0  done, next player"},
        {"PAYOUTS", "Straight  1 number     35:1", "Split     2 numbers    17:1", "Street    3 numbers    11:1",
         "Corner    4 numbers     8:1", "Six line  6 numbers     5:1", "Dozen, column           2:1",
         "Red, even, 1-18 etc     1:1", "", "Put the cursor on a line to", "bet on all numbers it touches.",
         "On 0 all outside bets lose."}};
    for (int i = 0; i < 12; i++) text(pages[helpPage][i], 8, 4 + i * 10, i ? C_WHITE : C_GOLD);
    text(helpPage ? "2/2  any key: back" : "1/2  any key: payouts", 236, 126, C_DIM, &fonts::Font0, top_right);
}

static void drawToast()
{
    if (state != BET || (int32_t)(toastUntil - millis()) <= 0) return;
    cv.setFont(&fonts::Font2);
    int w = cv.textWidth(toast) + 20;
    cv.fillRoundRect(120 - w / 2, 48, w, 26, 6, C_BLACK);
    cv.drawRoundRect(120 - w / 2, 48, w, 26, 6, toastCol);
    text(toast, 120, 61, C_WHITE, &fonts::Font2, middle_center);
}

static void draw()
{
    cv.fillScreen(C_BG);
    switch (state) {
        case SETUP: drawSetup(); break;
        case NAMES: drawNames(); break;
        case BET: drawBet(); break;
        case SPIN: drawSpin(); break;
        case RESULT: drawResult(); break;
        case OVER: drawOver(); break;
        case HELP: drawHelp(); break;
        case QUIT:
            text("Cash out and end the game?", 120, 45, C_WHITE, &fonts::Font2, top_center);
            text("ENTER yes     ESC no", 120, 75, C_GOLD, &fonts::Font0, top_center);
            break;
    }
    drawToast();
    cv.pushSprite(0, 0);
}

// ---------------------------------------------------------------- input
enum Key { K_UP = 1, K_DOWN, K_LEFT, K_RIGHT, K_ENTER, K_BACK, K_TAB, K_ESC, K_DONE };  // else: lower-case char

static int arrow(int k)
{
    switch (k) {
        case ';': return K_UP;
        case '.': return K_DOWN;
        case ',': return K_LEFT;
        case '/': return K_RIGHT;
    }
    return k;
}

static void keySetup(int k)
{
    k      = arrow(k);
    int dx = k == K_LEFT ? -1 : k == K_RIGHT ? 1 : 0;
    if (k == K_UP) menuRow = (menuRow + 3) % 4;
    if (k == K_DOWN) menuRow = (menuRow + 1) % 4;
    if (menuRow == 0 && k >= '1' && k <= '0' + kMaxPlayers) numPlayers = k - '0';
    if (menuRow == 0) numPlayers = constrain(numPlayers + dx, 1, kMaxPlayers);
    if (menuRow == 1) startIdx = constrain(startIdx + dx, 0, kNumStart - 1);
    if (menuRow == 2) {
        volume = constrain(volume + dx, 0, 5);
        applyVolume();
    }
    if (k == K_ENTER) {
        if (menuRow < 3) {
            menuRow++;
        } else {
            saveSettings();
            menuRow = 0;
            state   = NAMES;
        }
    }
    if (k == 'i') backTo = SETUP, helpPage = 0, state = HELP;
    beep(1000, 20);
}

static void keyNames(int k)
{
    char* n = pl[menuRow].name;
    int len = strlen(n);
    if (k == K_ENTER || k == K_TAB) {
        if (++menuRow >= numPlayers) {
            menuRow = 3;
            startGame();
            return;
        }
    } else if (k == K_ESC) {
        if (menuRow)
            menuRow--;
        else
            state = SETUP, menuRow = 3;
    } else if (k == K_BACK) {
        if (len) n[len - 1] = 0;
    } else if (k >= ' ' && k < 127 && len < kNameLen && !(k == ' ' && !len)) {
        n[len]     = toupper(k);
        n[len + 1] = 0;
    }
    beep(1000, 20);
}

static void keyBet(int k)
{
    Player& p = pl[cur];
    k         = arrow(k);
    if (k >= '0' && k <= '9') {
        int d = k - '0';
        // A second digit soon after the first makes a two-digit number.
        int n = typed > 0 && millis() - typedAt < 900 && typed * 10 + d <= 36 ? typed * 10 + d : d;
        typed   = n < 10 ? n : -1;
        typedAt = millis();
        cursor  = rl::spotForNumber(n);
        return;
    }
    typed = -1;
    switch (k) {
        case K_UP: cursor = rl::move(cursor, 0, -1); break;
        case K_DOWN: cursor = rl::move(cursor, 0, 1); break;
        case K_LEFT: cursor = rl::move(cursor, -1, 0); break;
        case K_RIGHT: cursor = rl::move(cursor, 1, 0); break;
        case 'l': cursor = {2, 7}; break;
        case 'e': cursor = {6, 7}; break;
        case 'r': cursor = {10, 7}; break;
        case 'b': cursor = {14, 7}; break;
        case 'o': cursor = {18, 7}; break;
        case 'h': cursor = {22, 7}; break;
        case K_TAB: chipIdx = (chipIdx + 1) % kNumDenoms; break;
        case '=': chipIdx = constrain(chipIdx + 1, 0, kNumDenoms - 1); break;
        case '-': chipIdx = constrain(chipIdx - 1, 0, kNumDenoms - 1); break;
        case K_ENTER:
        case ' ': placeChips(kDenoms[chipIdx]); break;
        case 'a': placeChips(p.bank); break;
        case K_BACK: {
            int32_t& s = p.bets[rl::spotId(cursor)];
            p.bank += s;
            p.staked -= s;
            s = 0;
            beep(700, 25);
            break;
        }
        case 'x':
            clearBets(p);
            beep(500, 60);
            break;
        case 'p': repeatBets(); break;
        case 'g':
        case K_DONE: nextPlayer(); break;
        case 'i': backTo = BET, helpPage = 0, state = HELP; break;
        case K_ESC: backTo = BET, state = QUIT; break;
    }
}

static void onKey(int k)
{
    dirty      = true;
    toastUntil = millis();  // any key dismisses the pop-up
    switch (state) {
        case SETUP: keySetup(k); break;
        case NAMES: keyNames(k); break;
        case BET: keyBet(k); break;
        case SPIN:
            if (k != K_ENTER && k != ' ' && k != K_DONE) break;
            if (landed)
                state = RESULT;
            else if (millis() - spinStart < kSpinMs * 7 / 10)
                spinStart = millis() - kSpinMs * 7 / 10;  // impatient: skip to the drop
            break;
        case RESULT:
            if (k == K_ENTER || k == ' ' || k == K_DONE) startRound();
            if (k == K_ESC) backTo = RESULT, state = QUIT;
            if (k == 'b')
                for (int i = 0; i < numPlayers; i++)
                    if (pl[i].bank <= 0) {
                        pl[i].bank = kStartChips[startIdx];
                        pl[i].bought += kStartChips[startIdx];
                    }
            break;
        case OVER:
            if (k == K_ENTER) state = SETUP, menuRow = 3;
            break;
        case HELP:
            if (helpPage == 0)
                helpPage = 1;
            else
                state = backTo;
            break;
        case QUIT:
            if (k == K_ENTER) {
                if (backTo == BET)  // unspun bets go back to their owners
                    for (int i = 0; i < numPlayers; i++) clearBets(pl[i]);
                state = OVER;
            } else if (k == K_ESC) {
                state = backTo;
            }
            break;
    }
}

static int translate(uint8_t raw)
{
    switch (raw) {
        case KEY_ENTER: return K_ENTER;
        case KEY_BACKSPACE: return K_BACK;
        case KEY_TAB: return K_TAB;
        case '`': return K_ESC;
    }
    return raw >= ' ' && raw < 127 ? raw : 0;  // modifiers ignored, so Fn+arrow works too
}

// Edge detection per key plus auto-repeat for arrows and backspace.
static void pollKeys()
{
    static uint64_t prev  = 0;
    static int held       = 0;
    static uint32_t nextR = 0;
    uint64_t now          = 0;
    uint32_t t            = millis();
    int fresh[8], n = 0;
    bool heldDown = false;
    for (const auto& pos : M5Cardputer.Keyboard.keyList()) {
        if (pos.x < 0 || pos.x > 13 || pos.y < 0 || pos.y > 3) continue;
        uint64_t bit = 1ULL << (pos.y * 14 + pos.x);
        int k        = translate(M5Cardputer.Keyboard.getKeyValue(pos).value_first);
        now |= bit;
        if (k && k == held) heldDown = true;
        if (k && !(prev & bit) && n < 8) fresh[n++] = k;
    }
    prev = now;
    if (!heldDown) held = 0;
    for (int i = 0; i < n; i++) {
        stir(micros());
        held  = fresh[i];
        nextR = t + 350;
        onKey(fresh[i]);
    }
    if (n == 0 && held && (int32_t)(t - nextR) >= 0) {
        bool rep = arrow(held) != held ? state == BET || state == SETUP : held == K_BACK && state == NAMES;
        nextR    = t + 90;
        if (rep) onKey(held);
    }
    if (M5Cardputer.BtnA.wasPressed()) {
        stir(micros());
        onKey(K_DONE);
    }
}

// ---------------------------------------------------------------- main
void setup()
{
    auto cfg = M5.config();
    M5Cardputer.begin(cfg, true);
    // Rotation 0 is already landscape in M5GFX 0.3.2, so 1 would be portrait. Check, do not assume.
    auto& lcd = M5Cardputer.Display;
    if (lcd.width() < lcd.height()) lcd.setRotation(lcd.getRotation() ^ 1);
    cv.setColorDepth(16);
    if (!cv.createSprite(240, 135)) {
        M5Cardputer.Display.print("Out of memory");
        while (true) delay(1000);
    }
    prefs.begin("roulette", false);
    numPlayers = constrain((int)prefs.getInt("players", 2), 1, kMaxPlayers);
    startIdx   = constrain((int)prefs.getInt("chips", 3), 0, kNumStart - 1);
    volume     = constrain((int)prefs.getInt("volume", 3), 0, 5);
    applyVolume();
}

void loop()
{
    static uint32_t lastDraw = 0;
    static bool blink        = false;
    M5Cardputer.update();
    pollKeys();

    uint32_t t = millis();
    if (state == SPIN && landed && t - landedAt > 5000) state = RESULT, dirty = true;
    bool b = (t / 300) & 1;
    if (b != blink) blink = b, dirty = true;
    if ((dirty || state == SPIN) && t - lastDraw >= 25) {
        lastDraw = t;
        dirty    = false;
        draw();
    }
    delay(2);
}
