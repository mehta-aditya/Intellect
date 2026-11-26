#ifndef TIME_MANAGEMENT_HPP
#define TIME_MANAGEMENT_HPP

#include <algorithm>
#include <cstdint>
#include <optional>

class TimeManagement {
    int soft_limit;
    int hard_limit;
    int stable_iterations = 0;
    bool use_reserve = false;
    int64_t previous_elapsed = 0;

public:
    TimeManagement(int available, int nominal_budget, int moves_left)
        : soft_limit(std::max(nominal_budget, available / moves_left / 2)),
          hard_limit(static_cast<int>(std::min<int64_t>(2LL * soft_limit,
                                                       std::max(soft_limit, available / 8)))) {}

    int hard_time() const {return hard_limit;}
    int nominal_time() const {return soft_limit;}

    bool finish_iteration(int depth, bool same_move, std::optional<int> score_drop, int64_t elapsed) {
        const int64_t iteration_time = elapsed - previous_elapsed;
        previous_elapsed = elapsed;
        if (same_move && score_drop && *score_drop >= -25 && *score_drop <= 25) {
            ++stable_iterations;
        } else {
            stable_iterations = 0;
        }
        if (depth >= 5 && !same_move && score_drop && *score_drop >= 50) {
            // Keep the extra time available for the rest of this search.
            use_reserve = true;
        }

        const bool stable = depth >= 6 && stable_iterations >= 2 && !use_reserve;
        int64_t target = soft_limit;
        if (use_reserve) {
            target = std::min<int64_t>(hard_limit, target + target / 2);
        } else if (stable) {
            target = target * 85 / 100;
        }

        // At a stable root, bank the remaining time if another iteration looks too expensive.
        return elapsed >= target ||
            (stable && elapsed * 3 >= target * 2 && iteration_time >= target - elapsed);
    }
};

#endif
