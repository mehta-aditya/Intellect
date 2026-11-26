#ifndef PAIR_EVAL_HPP
#define PAIR_EVAL_HPP

#include <algorithm>
#include <cstdint>
#include <iosfwd>

namespace PairEval {
constexpr int Rank = 8;
constexpr int Scale = 64;
constexpr int MaxWeight = 255;
constexpr int Divisor = 2 * Scale * Scale;
constexpr int MaxCorrection = 120; // Centipawns, added to the base evaluation.
constexpr int FullCorrection = 100;
constexpr int Material[6] = {105, 308, 335, 540, 992, 0};

struct alignas(32) Weights {
    int16_t values[2 * Rank];
};

struct Model {
    // Directly indexed by actual piece color, type, and square. Each row
    // contains the vectors for the white and black views of that piece.
    Weights rows[2][6][64];
    int norm_differences[2][6][64];
    bool classic_base = false;
    int correction_percent = FullCorrection;

    bool load(std::istream &input);
};

struct State {
    int sums[2 * Rank]{};
    int norm_difference = 0;
    int material = 0;

    template<int Sign>
    void update(const Model &model, int color, int type, int square) {
        const auto &row = model.rows[color][type][square];
        for (int i = 0; i < 2 * Rank; ++i) {
            sums[i] += Sign * row.values[i];
        }
        norm_difference += Sign * model.norm_differences[color][type][square];
        material += (color == 0 ? Sign : -Sign) * Material[type];
    }

    void move(const Model &model, int color, int type, int from, int to) {
        const auto &rows = model.rows[color][type];
        for (int i = 0; i < 2 * Rank; ++i) {
            sums[i] += rows[to].values[i] - rows[from].values[i];
        }
        norm_difference += model.norm_differences[color][type][to] - model.norm_differences[color][type][from];
    }

    int white_correction(int percent = FullCorrection) const {
        if (percent == 0) {return 0;}
        // Even a full 64-square board fits in int for each view's sum of squares.
        static_assert(int64_t(Rank) * 64 * 64 * MaxWeight * MaxWeight <= INT32_MAX);
        int difference = 0;
        for (int i = 0; i < Rank; ++i) {
            difference += sums[i] * sums[i] - sums[Rank + i] * sums[Rank + i];
        }
        const int correction = static_cast<int>((int64_t(difference) - norm_difference) / Divisor);
        const int bounded = std::clamp(correction, -MaxCorrection, MaxCorrection);
        return percent == FullCorrection ? bounded : bounded * percent / FullCorrection;
    }

    int white_score(int percent = FullCorrection) const {return material + white_correction(percent);}
};
}

#endif
