// European roulette rules. Pure logic, no hardware, so it can be tested on a PC.
#pragma once
#include <stdint.h>
#include <stdio.h>
#include <string.h>

namespace rl {

// Every legal bet is a point on a half-cell lattice laid over the table:
//   hx  -1 = zero, 0..23 = numbers (odd = centre of a column, even = line), 24 = "2 to 1"
//   hy  0,2,4 = centre of a row, 1,3 = line between rows, 5 = bottom edge of the numbers,
//       6 = dozens, 7 = even-money bets
struct Spot {
    int hx, hy;
};

constexpr int kSpots   = 26 * 8;
constexpr int kPockets = 37;

// Clockwise order of a real single-zero wheel.
static const uint8_t kWheel[kPockets] = {0,  32, 15, 19, 4,  21, 2,  25, 17, 34, 6,  27, 13, 36, 11, 30, 8,  23, 10,
                                         5,  24, 16, 33, 1,  20, 14, 31, 9,  22, 18, 29, 7,  28, 12, 35, 3,  26};

inline int spotId(Spot s) { return (s.hx + 1) * 8 + s.hy; }
inline Spot spotOf(int id) { return {id / 8 - 1, id % 8}; }

inline bool isRed(int n)
{
    // 1-10 and 19-28: odd is red. 11-18 and 29-36: even is red.
    if (n == 0) return false;
    bool odd = n & 1;
    return (n <= 10 || (n >= 19 && n <= 28)) ? odd : !odd;
}

// Number in table column c (0..11), row r (0 = top).
inline int numAt(int c, int r) { return 3 * c + 3 - r; }

inline Spot spotForNumber(int n)
{
    if (n == 0) return {-1, 2};
    return {((n - 1) / 3) * 2 + 1, (2 - (n - 1) % 3) * 2};
}

// True when s is the one canonical position of a legal bet.
inline bool valid(Spot s)
{
    if (s.hy < 0 || s.hy > 7) return false;
    if (s.hx == -1) return s.hy == 2;
    if (s.hx == 24) return s.hy == 0 || s.hy == 2 || s.hy == 4;
    if (s.hx < 0 || s.hx > 24) return false;
    if (s.hy == 6) return s.hx % 8 == 4;
    if (s.hy == 7) return s.hx % 4 == 2;
    return true;
}

// Bit n is set when the bet covers number n.
inline uint64_t mask(Spot s)
{
    uint64_t m = 0;
    auto add   = [&m](int n) { m |= 1ULL << n; };
    if (!valid(s)) return 0;
    if (s.hx == -1) {
        add(0);
    } else if (s.hx == 24) {
        for (int c = 0; c < 12; c++) add(numAt(c, s.hy / 2));
    } else if (s.hy == 6) {
        int d = s.hx / 8;
        for (int i = 1; i <= 12; i++) add(d * 12 + i);
    } else if (s.hy == 7) {
        int k = s.hx / 4;
        for (int n = 1; n <= 36; n++) {
            bool in = k == 0   ? n <= 18
                      : k == 1 ? n % 2 == 0
                      : k == 2 ? isRed(n)
                      : k == 3 ? !isRed(n)
                      : k == 4 ? n % 2 == 1
                               : n >= 19;
            if (in) add(n);
        }
    } else {
        int r0 = s.hy / 2, r1 = (s.hy + 1) / 2;
        if (s.hy == 5) r0 = 0, r1 = 2;  // bottom edge covers the whole street
        int c0 = s.hx & 1 ? s.hx / 2 : s.hx / 2 - 1;
        int c1 = s.hx / 2;
        for (int c = c0; c <= c1; c++) {
            if (c < 0) {
                add(0);
                continue;
            }
            for (int r = r0; r <= r1; r++) add(numAt(c, r));
        }
    }
    return m;
}

inline int coverage(Spot s) { return __builtin_popcountll(mask(s)); }
inline bool wins(Spot s, int n) { return (mask(s) >> n) & 1; }

// "x to 1". 35 straight, 17 split, 11 street, 8 corner, 5 six line, 2 dozen/column, 1 even money.
inline int odds(Spot s) { return 36 / coverage(s) - 1; }

// Total handed back (stake + winnings), 0 on a loss.
inline int64_t payout(Spot s, int64_t stake, int n) { return wins(s, n) ? stake * (odds(s) + 1) : 0; }

inline void describe(Spot s, char* out, size_t len)
{
    static const char* const kOut[] = {"LOW 1-18", "EVEN", "RED", "BLACK", "ODD", "HIGH 19-36"};
    if (s.hx == 24) {
        snprintf(out, len, "COLUMN %d", 3 - s.hy / 2);
        return;
    }
    if (s.hy == 6) {
        snprintf(out, len, "DOZEN %d-%d", s.hx / 8 * 12 + 1, s.hx / 8 * 12 + 12);
        return;
    }
    if (s.hy == 7) {
        snprintf(out, len, "%s", kOut[s.hx / 4]);
        return;
    }
    int n[6], k = 0;
    uint64_t m = mask(s);
    for (int i = 0; i < kPockets && k < 6; i++)
        if ((m >> i) & 1) n[k++] = i;
    switch (k) {
        case 1: snprintf(out, len, "STRAIGHT %d", n[0]); break;
        case 2: snprintf(out, len, "SPLIT %d/%d", n[0], n[1]); break;
        case 3: snprintf(out, len, "%s %d/%d/%d", n[0] ? "STREET" : "TRIO", n[0], n[1], n[2]); break;
        case 4: snprintf(out, len, "%s %d/%d/%d/%d", n[0] ? "CORNER" : "FIRST 4", n[0], n[1], n[2], n[3]); break;
        case 6: snprintf(out, len, "SIX LINE %d-%d", n[0], n[5]); break;
        default: snprintf(out, len, "?");
    }
}

// Cursor movement. Always returns a valid spot.
inline Spot move(Spot s, int dx, int dy)
{
    if (s.hx == -1) {
        if (dx > 0) return {0, 2};
        if (dy > 0) return {4, 6};
        return s;
    }
    if (s.hx == 24) {
        if (dx < 0) return {23, s.hy};
        if (dy > 0) return s.hy == 4 ? Spot{20, 6} : Spot{24, s.hy + 2};
        if (dy < 0 && s.hy > 0) return {24, s.hy - 2};
        return s;
    }
    if (s.hy >= 6) {
        int step = s.hy == 6 ? 8 : 4;
        int nx   = s.hx + dx * step;
        if (nx > 0 && nx < 24) s.hx = nx;
        if (dy > 0 && s.hy == 6) return {s.hx / 8 * 8 + 2, 7};
        if (dy < 0) return s.hy == 7 ? Spot{s.hx / 8 * 8 + 4, 6} : Spot{s.hx + 1, 5};
        return s;
    }
    if (dx < 0 && s.hx == 0) return {-1, 2};
    if (dx > 0 && s.hx == 23) return {24, s.hy == 5 ? 4 : s.hy / 2 * 2};
    s.hx += dx;
    if (dy > 0 && s.hy == 5) return {(s.hx > 23 ? 23 : s.hx) / 8 * 8 + 4, 6};
    if (dy < 0 && s.hy == 0) return s;
    s.hy += dy;
    return s;
}

}  // namespace rl
