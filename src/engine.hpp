#include "board.hpp"
#include <cstring>
#include <math.h>
#include <atomic>
#include <optional>
#include <condition_variable>
#include <mutex>

#ifndef ENGINE_HPP
#define ENGINE_HPP

class TimeManagement;

using TTFLAG = uint8_t;

//Key Engine Parameters
constexpr int MAX_DEPTH = 64;
constexpr int MAX_TIME = 300000000;
constexpr int TIME_DIVIDER = 35;
constexpr int OVERHEAD_TIME = 25;
constexpr size_t DEFAULT_TT_MB = 16;
constexpr size_t MAX_TT_MB = 1024;
constexpr int QUIESCE_MAX_DEPTH = 8;
//Values for different pruning and reduction methods
constexpr int REVERSE_FUTILITY_MARGIN = 100;
constexpr int RAZORING_MARGIN = 200;
constexpr int DELTA_MARGIN = 1000;
constexpr int LMP_TABLE[6] = {0, 16, 20, 24, 28, 30}; //lmp move cutoff
constexpr int FUTILITY_MARGIN[3] = {0, 120, 240}; //futility margin
constexpr int MAX_HISTORY_V = 50000; //based on move ordering values

//Values used in engine eval
enum VALUES : int {
    MAX_V = 20000,
    MATE_V = 10000,
    DRAW_V = 0
};

//TT_EXACT: within alpha and beta, TT_ALPHA: below alpha, TT_BETA: above beta
enum TTFlags : TTFLAG{
    TT_EXACT = 0,
    TT_BETA = 1,
    TT_ALPHA = 2
};

//Use this structure to sort
struct move_sort {
    inline bool operator() (const Moves& move1, const Moves& move2) const {
        return (move1.order > move2.order);
    }
};

enum class SearchProbe { Off, Width, Evaluation };

struct EngineLimits {
    vector<Moves> search_moves;
    bool ponder, infinite;
    bool restrict_moves = false;
    SearchProbe probe = SearchProbe::Off;
    int co_time[2], co_inc[2];
    int move_time;
    int moves_to_go, depth, mate;
    std::optional<uint64_t> nodes;
     //Constructor
    EngineLimits() {
        ponder = false, infinite = false;
        co_time[WHITE] = -1, co_time[BLACK] = -1, co_inc[WHITE] = 0, co_inc[BLACK] = 0;
        move_time = -1;
        moves_to_go = 0, depth = 0, mate = 0;
    }  
};

//Use this structure for the transposition table
struct TTEntry{
    U64 hash = EMPTY_BB;
    uint32_t generation = 0;
    int halfmove_clock = 0;
    int16_t value = 0;
    int8_t depth = 0;
    TTFLAG flag = TT_ALPHA;
    uint16_t packed_move = 0;

    static uint16_t encode_move(const Moves &move) {
        if (move.from_square == NO_SQ) {return 0;}
        return static_cast<uint16_t>(move.from_square | (move.to_square << 6) | (move.promoted << 12));
    }

    // Ordering only needs the squares and promotion of the stored move.
    Moves ordering_move() const {
        if (packed_move == 0) {return {};}
        return {packed_move & 63, (packed_move >> 6) & 63, NO_PIECE, NO_FLAG, packed_move >> 12};
    }
};

static_assert(sizeof(TTEntry) == 24);
static_assert(MAX_V + MAX_DEPTH <= INT16_MAX && MAX_DEPTH <= INT8_MAX && -QUIESCE_MAX_DEPTH >= INT8_MIN);

//used to pass down info to child node
struct NodeInfo {
    bool null; //
    Moves prev_move; // used for countermove 
    int prev_eval;
    bool prev_check;
    NodeInfo(bool n = true, Moves prev_m = Moves(), int prev_e=0, bool prev_c=false) {
        null = n; 
        prev_move = prev_m; 
        prev_eval = prev_e;
        prev_check = prev_c;
    }
};

class Engine{
    struct ReplyHint {
        Moves root_move;
        Moves reply;
        bool searched = false;
    };

    bool search_aborted = false;
    std::optional<ReplyHint> reply_hint;
    vector<Moves> move_lists[MAX_DEPTH];
    vector<TTEntry> tt_table;
    uint32_t tt_generation = 1;
    uint32_t tt_game_start = 1;

    bool enter_node();
    bool check_limits();
    int64_t elapsed_clock_time() const;
    static bool can_claim_draw(const Board &board);
    std::optional<ReplyHint> find_probe_reply(Board &board, Moves root_move,
                                            Moves expected_reply, uint64_t budget,
                                            int64_t deadline);
    size_t tt_index(const Board &board) const;
    TTEntry *tt_slot(const Board &board);
    bool tt_matches(const TTEntry &entry, const Board &board, bool reuse_root_move = false) const;
    void store_tt(TTEntry *slot, const Board &board, int value, const Moves &move, int depth,
                  TTFLAG flag, int ply);
    void rank_first_quiet(const Board &board, vector<Moves> &moves, size_t first,
                          int depth, int eval_gap, const Moves &previous);

    public: 
        //init
        void init_eval();

        atomic<bool> stop = false;
        uint64_t nodes = 0;
        atomic<bool> pondering = false;
        atomic<int64_t> ponder_start = 0;
        mutex search_mutex;
        condition_variable search_changed;
        EngineLimits active_limits;
        //used for triangular pv table
        int pv_len[MAX_DEPTH+1];
        Moves pv[MAX_DEPTH+1][MAX_DEPTH+1];
        //various heuristic tables and pruning
        Moves killers[2][MAX_DEPTH];
        Moves countermoves[2][64][64];
        int history[2][6][64]; //[turn][piece][to]
        int LMR_TABLE[MAX_DEPTH][64];

        //engine.cpp
        //initialize engine table
        explicit Engine(size_t tt_megabytes = DEFAULT_TT_MB)
            : tt_table(tt_megabytes * 1000000 / sizeof(TTEntry)) {
            for (int d = 0; d < MAX_DEPTH; d++) {
                for (int m = 0; m < 64; m++) {
                    LMR_TABLE[d][m] = (int) (max(1, d/4));
                    //LMR_TABLE[d][m] = (int) (0.75 + log(d) * log(m) / 2.25);
                }
            }
        }
        inline void update_pv(Moves &move, int ply);
        void resize_hash(size_t megabytes);
        bool allowed_root_move(Moves move);
        void prepare_search(const EngineLimits &limits);
        void ponderhit();

        int quiesce(Board &board, int alpha, int beta, int depth, int ply);
        int negamax(Board &board, int alpha, int beta, int depth, int ply = 0, NodeInfo info = {});
        inline void iterative_deepening(Board& board, TimeManagement *clock);
        void search(Board& board, EngineLimits &limits);

        //search parameters
        int search_depth;
        int time_for_move;
        time_point<steady_clock> start_time;
        
        //eval.cpp
        int evaluation(Board &board);
        bool is_insufficient(const Board &board);

        //sort.cpp
        void score_moves(Board &board, vector<Moves> &moves, Moves tt_move, int ply, Moves prev_move);
        void score_quiesce_moves(Board &board, vector<Moves> &moves, Moves tt_move);  
        bool see(Board &board, Moves move, int threshold);

        inline void halt() {
            {
                lock_guard<mutex> lock(search_mutex);
                stop = true;
            }
            search_changed.notify_all();
        }

        inline void reset() {
            if (++tt_generation == 0) {
                for (auto &entry : tt_table) {entry.generation = 0;}
                tt_generation = 1;
                tt_game_start = 1;
            }
            // memset 0 works since these are always based on comparisons
            memset(killers, 0, sizeof(killers));
            memset(countermoves, 0, sizeof(countermoves));
            memset(history, 0, sizeof(history));

            for (auto &line : pv) {
                std::fill(std::begin(line), std::end(line), Moves{});
            }
            memset(pv_len, 0, sizeof(pv_len));
        }

        void new_game() {
            reset();
            tt_game_start = tt_generation;
        }
};

#endif
