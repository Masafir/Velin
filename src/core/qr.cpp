#include "core/qr.h"

#include <climits>
#include <cstdint>
#include <cstdlib>
#include <algorithm>
#include <vector>

namespace velin {
namespace {

constexpr int kData = 44, kEcc = 26; // un seul bloc

uint8_t Mul(uint8_t a, uint8_t b) { // GF(256), polynôme 0x11D
    int r = 0;
    for (int i = 7; i >= 0; --i) {
        r = (r << 1) ^ ((r >> 7) * 0x11D);
        r ^= ((b >> i) & 1) * a;
    }
    return uint8_t(r);
}

std::vector<uint8_t> Ecc(const std::vector<uint8_t>& data) {
    std::vector<uint8_t> gen(kEcc, 0);
    gen[kEcc - 1] = 1;
    uint8_t root = 1;
    for (int i = 0; i < kEcc; ++i) {
        for (int j = 0; j < kEcc; ++j)
            gen[size_t(j)] = uint8_t(Mul(gen[size_t(j)], root) ^ (j + 1 < kEcc ? gen[size_t(j) + 1] : 0));
        root = Mul(root, 2);
    }
    std::vector<uint8_t> rest(kEcc, 0);
    for (uint8_t b : data) {
        uint8_t f = b ^ rest[0];
        rest.erase(rest.begin());
        rest.push_back(0);
        for (int j = 0; j < kEcc; ++j)
            rest[size_t(j)] ^= Mul(gen[size_t(j)], f);
    }
    return rest;
}

bool Masked(int mask, int r, int c) {
    switch (mask) {
    case 0: return (r + c) % 2 == 0;
    case 1: return r % 2 == 0;
    case 2: return c % 3 == 0;
    case 3: return (r + c) % 3 == 0;
    case 4: return (r / 2 + c / 3) % 2 == 0;
    case 5: return r * c % 2 + r * c % 3 == 0;
    case 6: return (r * c % 2 + r * c % 3) % 2 == 0;
    default: return ((r + c) % 2 + r * c % 3) % 2 == 0;
    }
}

int Penalty(const QrCode& q) {
    int score = 0, dark = 0;
    for (int turn = 0; turn < 2; ++turn)
        for (int r = 0; r < kQrSide; ++r) {
            auto at = [&](int c) { return turn ? q[size_t(c)][size_t(r)] : q[size_t(r)][size_t(c)]; };
            int run = 1;
            for (int c = 1; c <= kQrSide; ++c) {
                if (c < kQrSide && at(c) == at(c - 1)) {
                    ++run;
                    continue;
                }
                if (run >= 5)
                    score += run - 2;
                run = 1;
            }
            for (int c = 0; c + 11 <= kQrSide; ++c) {
                int bits = 0;
                for (int k = 0; k < 11; ++k)
                    bits = bits * 2 + at(c + k);
                if (bits == 0x5D0 || bits == 0x05D)
                    score += 40;
            }
        }
    for (size_t r = 0; r < kQrSide; ++r)
        for (size_t c = 0; c < kQrSide; ++c) {
            dark += q[r][c];
            if (r + 1 < kQrSide && c + 1 < kQrSide && q[r][c] == q[r][c + 1] && q[r][c] == q[r + 1][c] && q[r][c] == q[r + 1][c + 1])
                score += 3;
        }
    return score + std::abs(dark * 20 - kQrSide * kQrSide * 10) / (kQrSide * kQrSide) * 10;
}

} // namespace

bool MakeQr(std::string_view text, QrCode& out) {
    if (text.size() > 42)
        return false;
    std::vector<bool> bits;
    auto put = [&](unsigned v, int n) {
        for (int i = n - 1; i >= 0; --i)
            bits.push_back((v >> i) & 1);
    };
    put(4, 4); // octets
    put(unsigned(text.size()), 8);
    for (unsigned char c : text)
        put(c, 8);
    put(0, 4);
    std::vector<uint8_t> data;
    for (size_t i = 0; i < bits.size(); i += 8) {
        int b = 0;
        for (size_t k = 0; k < 8; ++k)
            b = b * 2 + (i + k < bits.size() && bits[i + k]);
        data.push_back(uint8_t(b));
    }
    for (uint8_t pad = 0xEC; data.size() < kData; pad ^= 0xEC ^ 0x11)
        data.push_back(pad);
    auto ecc = Ecc(data);
    data.insert(data.end(), ecc.begin(), ecc.end());

    QrCode base{}, fixed{};
    auto set = [&](int r, int c, bool on) {
        if (r < 0 || c < 0 || r >= kQrSide || c >= kQrSide)
            return;
        base[size_t(r)][size_t(c)] = on;
        fixed[size_t(r)][size_t(c)] = true;
    };
    for (int i = 0; i < kQrSide; ++i) {
        set(6, i, i % 2 == 0);
        set(i, 6, i % 2 == 0);
    }
    for (auto [r, c] : {std::pair{3, 3}, {3, kQrSide - 4}, {kQrSide - 4, 3}})
        for (int y = -4; y <= 4; ++y)
            for (int x = -4; x <= 4; ++x) {
                int d = std::max(std::abs(x), std::abs(y));
                set(r + y, c + x, d != 2 && d != 4);
            }
    for (int y = -2; y <= 2; ++y)
        for (int x = -2; x <= 2; ++x)
            set(22 + y, 22 + x, std::max(std::abs(x), std::abs(y)) != 1);
    auto format = [&](int mask) {
        int v = mask, rem = v; // correction moyenne : 00
        for (int i = 0; i < 10; ++i)
            rem = (rem << 1) ^ ((rem >> 9) * 0x537);
        int f = ((v << 10) | rem) ^ 0x5412;
        auto bit = [&](int i) { return ((f >> i) & 1) != 0; };
        for (int i = 0; i <= 5; ++i)
            set(i, 8, bit(i));
        set(7, 8, bit(6));
        set(8, 8, bit(7));
        set(8, 7, bit(8));
        for (int i = 9; i < 15; ++i)
            set(8, 14 - i, bit(i));
        for (int i = 0; i < 8; ++i)
            set(8, kQrSide - 1 - i, bit(i));
        for (int i = 8; i < 15; ++i)
            set(kQrSide - 15 + i, 8, bit(i));
        set(kQrSide - 8, 8, true);
    };
    format(0); // réserve la place
    size_t i = 0;
    for (int right = kQrSide - 1; right >= 1; right -= 2) {
        if (right == 6)
            right = 5;
        for (int v = 0; v < kQrSide; ++v)
            for (int j = 0; j < 2; ++j) {
                int c = right - j;
                bool up = ((right + 1) & 2) == 0;
                int r = up ? kQrSide - 1 - v : v;
                if (fixed[size_t(r)][size_t(c)])
                    continue;
                base[size_t(r)][size_t(c)] = i < data.size() * 8 && ((data[i / 8] >> (7 - i % 8)) & 1);
                ++i;
            }
    }
    const QrCode reserved = fixed, plain = base;
    int best = INT_MAX;
    for (int mask = 0; mask < 8; ++mask) {
        base = plain;
        for (int r = 0; r < kQrSide; ++r)
            for (int c = 0; c < kQrSide; ++c)
                if (!reserved[size_t(r)][size_t(c)] && Masked(mask, r, c))
                    base[size_t(r)][size_t(c)] = !base[size_t(r)][size_t(c)];
        format(mask);
        if (int p = Penalty(base); p < best) {
            best = p;
            out = base;
        }
    }
    return true;
}

} // namespace velin
