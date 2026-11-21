#include "board.hpp"
#include <cstring>
#include <math.h>
#include <atomic>
#include <unordered_map>
#include <condition_variable>
#include <mutex>

#ifndef ENGINE_HPP
#define ENGINE_HPP

using TTFLAG = uint_fast8_t;

//Key Engine Parameters
constexpr int MAX_DEPTH = 64;
constexpr int MAX_TIME = 300000000;
constexpr int TIME_DIVIDER = 35;
constexpr int OVERHEAD_TIME = 25;
constexpr int DEFUALT_TT_MB = 128;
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

struct EngineLimits {
    vector<Moves> search_moves;
    bool ponder, infinite;
    bool restrict_moves = false;
    int co_time[2], co_inc[2];
    int move_time;
    int moves_to_go, depth, mate;
    uint64_t nodes = 0;
     //Constructor
    EngineLimits() {
        ponder = false, infinite = false;
        co_time[WHITE] = -1, co_time[BLACK] = -1, co_inc[WHITE] = 0, co_inc[BLACK] = 0;
        move_time = -1;
        moves_to_go = 0, depth = 0, nodes = 0, mate = 0;
    }  
};

//Use this structure for the transposition table
struct TTEntry{
    int value, depth;
    TTFLAG flag;
    Moves move;
    TTEntry(int v, Moves m, int d, uint_fast8_t f) {
        value = v;
        move = m;
        depth = d;
        flag = f;
    }
    TTEntry() {}
};
typedef unordered_map<U64, TTEntry> TTMAP;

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

        //transposition table
        int TT_MAX_SIZE = 1e7;
        TTMAP tt_table;
        int set_tt_memory(TTMAP &tt_table, int megabytes);
        //engine.cpp
        //initialize engine table
        Engine() {
            TT_MAX_SIZE = set_tt_memory(tt_table, DEFUALT_TT_MB);
            for (int d = 0; d < MAX_DEPTH; d++) {
                for (int m = 0; m < 64; m++) {
                    LMR_TABLE[d][m] = (int) (max(1, d/4));
                    //LMR_TABLE[d][m] = (int) (0.75 + log(d) * log(m) / 2.25);
                }
            }
        }
        inline void update_pv(Moves &move, int ply);
        inline bool check_limits();
        bool allowed_root_move(Moves move);
        void prepare_search(const EngineLimits &limits);
        void ponderhit();

        inline int quiesce(Board &board, int alpha, int beta, int depth);
        inline int negamax(Board &board, int alpha, int beta, int depth, int ply, NodeInfo info);
        inline void iterative_deepening(Board& board);
        void search(Board& board, EngineLimits &limits);

        //search parameters
        int search_depth;
        int time_for_move;
        time_point<steady_clock> start_time;
        
        //eval.cpp
        int evaluation(Board &board);
        bool is_insufficient(Board &board);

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
            tt_table.clear();
            // memset 0 works since these are always based on comparisons
            memset(killers, 0, sizeof(killers));
            memset(countermoves, 0, sizeof(countermoves));
            memset(history, 0, sizeof(history));

            for (auto &line : pv) {
                std::fill(std::begin(line), std::end(line), Moves{});
            }
            memset(pv_len, 0, sizeof(pv_len));
        }
};

#endif
