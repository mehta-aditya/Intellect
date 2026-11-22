#include "engine.hpp"
#include "eval.hpp"
#include "protocol.hpp"

inline void Engine::update_pv(Moves &move, int ply) {
    pv[ply][ply] = move; //update pv table
    
    for (int next_ply = ply + 1; next_ply < pv_len[ply + 1]; next_ply++){
        // copy move from deeper ply into a current ply's line
        pv[ply][next_ply] = pv[ply + 1][next_ply];
    }
        // adjust PV length
    pv_len[ply] = pv_len[ply + 1];           
}

//check engine limits
inline bool Engine::check_limits() {
    if (stop) {return true;}
    if (active_limits.nodes && nodes >= *active_limits.nodes) {return true;}
    if (active_limits.infinite || pondering) {return false;}
    auto clock_start = start_time;
    if (active_limits.ponder) {
        clock_start = time_point<steady_clock>(milliseconds(ponder_start.load()));
    }
    return duration_cast<milliseconds>(steady_clock::now() - clock_start).count() >= time_for_move;
}

bool Engine::enter_node() {
    if (check_limits()) {
        search_aborted = true;
        return false;
    }
    ++nodes;
    return true;
}

void Engine::prepare_search(const EngineLimits &limits) {
    stop = false;
    pondering = limits.ponder;
    ponder_start = 0;
}

void Engine::ponderhit() {
    {
        lock_guard<mutex> lock(search_mutex);
        if (!pondering) {return;}
        ponder_start = duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count();
        pondering = false;
    }
    search_changed.notify_all();
}

bool Engine::allowed_root_move(Moves move) {
    if (!active_limits.restrict_moves) {return true;}
    for (auto candidate : active_limits.search_moves) {
        if (candidate.from_square == move.from_square && candidate.to_square == move.to_square
            && candidate.promoted == move.promoted) {return true;}
    }
    return false;
}

namespace {
constexpr int FIFTY_MOVE_PLIES = 100;

int adjust_mate_score(int value, int ply) {
    if (value >= MATE_V - MAX_DEPTH) {return value + ply;}
    if (value <= -MATE_V + MAX_DEPTH) {return value - ply;}
    return value;
}

bool can_claim_draw(const Board &board) {
    return !board.in_null_search() &&
           (board.halfmove_clock >= FIFTY_MOVE_PLIES || board.is_repetition());
}
}

size_t Engine::tt_index(const Board &board) const {
    const U64 key = board.zobrist_hash ^ (0x9e3779b97f4a7c15ULL * board.halfmove_clock);
    return key % tt_table.size();
}

const TTEntry *Engine::probe_tt(const Board &board) const {
    if (tt_table.empty() || board.in_null_search()) {return nullptr;}
    const TTEntry &entry = tt_table[tt_index(board)];
    if (entry.generation == tt_generation && entry.hash == board.zobrist_hash &&
        entry.halfmove_clock == board.halfmove_clock) {
        return &entry;
    }
    return nullptr;
}

void Engine::store_tt(const Board &board, int value, const Moves &move, int depth, TTFLAG flag, int ply) {
    if (tt_table.empty() || board.in_null_search()) {return;}
    const TTEntry *previous = probe_tt(board);
    if (previous && previous->depth > depth) {return;}

    tt_table[tt_index(board)] = {board.zobrist_hash, tt_generation, board.halfmove_clock,
                                adjust_mate_score(value, ply), depth, flag, move};
}

int Engine::quiesce(Board &board, int alpha, int beta, int depth, int ply) {
    if (!enter_node()) {return 0;}
    pv_len[ply] = ply;

    const bool in_check = board.in_check(board.turn);
    if (is_insufficient(board)) {return DRAW_V;}
    const bool claim_draw = can_claim_draw(board);
    // A quiet move can make a draw claim available on the next ply.
    const bool rule50_moves = !board.in_null_search() && board.halfmove_clock == FIFTY_MOVE_PLIES - 1;
    const bool search_all_moves = in_check || rule50_moves;
    const bool is_pv = beta - alpha != 1;
    const int tt_depth = min(depth, QUIESCE_MAX_DEPTH) - QUIESCE_MAX_DEPTH;
    Moves tt_move;
    if (const TTEntry *entry = probe_tt(board); entry && !claim_draw) {
        tt_move = entry->move;
        if (!is_pv && entry->depth >= tt_depth) {
            const int value = adjust_mate_score(entry->value, -ply);
            if (entry->flag == TT_EXACT ||
                (entry->flag == TT_ALPHA && value <= alpha) ||
                (entry->flag == TT_BETA && value >= beta)) {
                return value;
            }
        }
    }

    vector<Moves> moves = board.generate_psuedolegal_moves();
    if (!board.has_legal_move(moves)) {return in_check ? -MATE_V + ply : DRAW_V;}
    if (claim_draw) {return DRAW_V;}
    if (ply >= MAX_DEPTH - 1) {return evaluation(board);}

    const int original_alpha = alpha;
    int best_v = -MAX_V;
    Moves best_m;
    if (!search_all_moves) {
        best_v = evaluation(board);
        if (depth <= 0 || best_v >= beta) {return best_v;}
        const auto is_promotion = [](const Moves &move) {return move.promoted > PAWN_I;};
        if (best_v + DELTA_MARGIN < alpha &&
            none_of(moves.begin(), moves.end(), is_promotion)) {
            return best_v;
        }
        alpha = max(alpha, best_v);
        moves.erase(remove_if(moves.begin(), moves.end(), [&](const Moves &move) {
            return !move.is_capture() && !is_promotion(move);
        }), moves.end());
        score_quiesce_moves(board, moves, tt_move);
    } else {
        score_moves(board, moves, tt_move, ply, Moves{});
    }
    sort(moves.begin(), moves.end(), move_sort());

    for (Moves &move : moves) {
        if (!search_all_moves && move.is_capture() && move.promoted <= PAWN_I && !see(board, move, 0)) {
            continue;
        }
        board.push(move);
        if (board.in_check(board.turn ^ 1)) {
            board.pop();
            continue;
        }
        const int value = -quiesce(board, -beta, -alpha, depth - 1, ply + 1);
        board.pop();
        if (search_aborted) {return 0;}

        if (value > best_v) {
            best_v = value;
            best_m = move;
        }
        if (value >= beta) {break;}
        if (value > alpha) {
            alpha = value;
            update_pv(move, ply);
        }
    }

    const TTFLAG flag = best_v >= beta ? TT_BETA : best_v > original_alpha ? TT_EXACT : TT_ALPHA;
    store_tt(board, best_v, best_m, tt_depth, flag, ply);
    return best_v;
}


//run a negamax (PVS) search
int Engine::negamax(Board &board, int alpha, int beta, int depth, int ply, NodeInfo info) {
    if (depth <= 0 || ply >= MAX_DEPTH - 1) {
        return quiesce(board, alpha, beta, QUIESCE_MAX_DEPTH, ply);
    }
    if (!enter_node()) {return 0;}
    int value;
    int best_v = -MAX_V;
    Moves best_m, tt_move;
    int legal_moves = 0; // number of legal moves tested in this node
    TTFLAG flag = TT_ALPHA; //presume we will fail high
    bool is_pv = beta - alpha != 1; 
    bool not_tactical;

    //store info
    bool null = info.null; 
    Moves prev_move = info.prev_move; 
    bool in_check;
    //if we know it is a check just use that
    if (prev_move == Moves()) {
        in_check = board.in_check(board.turn);
    }
    else {
        in_check = info.prev_check;
    }
    

    pv_len[ply] = ply;

    if (is_insufficient(board)) {return DRAW_V;}
    if (can_claim_draw(board)) {
        if (in_check && !board.has_legal_move(board.generate_psuedolegal_moves())) {
            return -MATE_V + ply;
        }
        return DRAW_V;
    }

    const TTEntry *tt_entry = probe_tt(board);
    if (tt_entry) {
        tt_move = tt_entry->move;
        if (ply && !is_pv && tt_entry->depth >= depth) {
            const int tt_value = adjust_mate_score(tt_entry->value, -ply);
            if (tt_entry->flag == TT_EXACT ||
                (tt_entry->flag == TT_ALPHA && tt_value <= alpha) ||
                (tt_entry->flag == TT_BETA && tt_value >= beta)) {
                return tt_value;
            }
        }
    }

    //IID reduction technique/IIR
    //If there was no value in transposition table and we meet other requirements we can reduce depth
    if (depth >= 4 && !tt_entry) {depth--;}

    //static evaluation of position
    const int eval = evaluation(board);
    const bool rule50_close = board.halfmove_clock >= FIFTY_MOVE_PLIES - depth - QUIESCE_MAX_DEPTH;

    //reverse futility pruning/static null move pruning
    //if we are sufficiently above beta we can prune and meet requirements
    if (!in_check && !is_pv && !rule50_close && depth < 6
        && eval - REVERSE_FUTILITY_MARGIN * depth >= beta 
        && eval >= beta && !(beta >= MATE_V-MAX_DEPTH || beta <= -MATE_V+MAX_DEPTH)) {
        return board.has_legal_move(board.generate_psuedolegal_moves())
            ? eval - REVERSE_FUTILITY_MARGIN * depth : DRAW_V;
    }

    //null move pruning
    //if we don't play a move but still have a good position we can prune
    // *add methods to stop zugzwang 
    int R;
    if (null && !in_check && !rule50_close && depth >= 3 && !is_pv && eval <= beta) {
        R = 3 + (depth/6);
        R = min(depth-2, R);
        board.push_null();
        value = -negamax(board, -beta, -beta+1, depth-R-1, ply+1, NodeInfo(false, Moves(), eval, false));
        board.pop_null();
        if (search_aborted) {return 0;}
        //check for beta cutoff
        if (value >= beta) {
            return board.has_legal_move(board.generate_psuedolegal_moves()) ? value : DRAW_V;
        }
    } 

    //razoring **NEEDS TESTING
    //if we are sufficiently below alpha then we can prune
    // if (depth <= 5 && !is_pv && !in_check && eval + RAZORING_MARGIN*depth <= alpha) {
    //     value = quiesce(board, alpha, beta);
    //     if (value <= alpha) {return value;}
    // }

    //move generation
    vector<Moves> moves = board.generate_psuedolegal_moves();
    score_moves(board, moves, tt_move, ply, prev_move);
    sort(moves.begin(), moves.end(), move_sort());

    //search moves
    for (Moves &move : moves) {
        if (ply == 0 && !allowed_root_move(move)) {continue;}

        board.push(move); // play move
        //check move legality; if it isn't legal skip the move
        if(board.in_check(board.turn^1)) {
            board.pop();
            continue;
        }
        bool next_check = board.in_check(board.turn); //the move gave a check
        //check if a move is tactical or related to checks
        not_tactical = !move.is_capture() && !in_check && move.promoted == PAWN_I && !next_check;

        //if legal increase legal move count
        legal_moves++;  

        // // late move pruning (LMP)
        // // we can prune moves that are late in the node cause they are probably not as good
        if (depth <= 5 && !is_pv && not_tactical && legal_moves > LMP_TABLE[depth]) {
            board.pop();
            continue;
        }

        // // futility pruning *Needs more testing
        // //if we are far enough below alpha we can prune
        // if (depth <= 2 && legal_moves > 1 && not_tactical && !is_pv 
        //     && eval + FUTILITY_MARGIN[depth] <= alpha) {
        //     board.pop();
        //     continue;
        // }

        R = 0; //reduction

        //use late move reduction (LMR)
        //reduces search depth for moves that are late in the node
        //also don't reduce deep pawn pushes
        if (depth >= 3 && legal_moves >= 4 && not_tactical \
            && !(move.piece == PAWN_I && ((move.to_square >= 40 && board.turn) || (move.to_square < 24 && !board.turn)))) {
            R = LMR_TABLE[min(depth, MAX_DEPTH-1)][min(legal_moves, 63)] + !is_pv;

            //don't reduce as much if it is a killer or counter
            R -= (killers[0][ply] == move || killers[1][ply] == move ||
                (prev_move.from_square != NO_SQ && prev_move.to_square != NO_SQ &&
                 countermoves[board.turn^1][prev_move.from_square][prev_move.to_square] == move));
            // R -= history[board.turn^1][move.piece][move.to_square] / 1000;
            R = min(depth - 1, max(R, 0));
        }

        //zero window
        if (legal_moves > 1 || !is_pv) {  
            value = -negamax(board, -alpha-1, -alpha, depth-1-R, ply+1, NodeInfo(true, move, eval, next_check)); //search with lmr
            //research the move at full depth if late move didn't fail low
            if (!search_aborted && R && value > alpha) {
                value = -negamax(board, -alpha-1, -alpha, depth-1, ply+1, NodeInfo(true, move, eval, next_check));
            }

            //search again using a full window
            if (!search_aborted && value > alpha && value < beta) {
                value = -negamax(board, -beta, -alpha, depth-1, ply+1, NodeInfo(true, move, eval, next_check));
            } 
        }
        //full window
        else {
            value = -negamax(board, -beta, -alpha, depth-1, ply+1, NodeInfo(true, move, eval, next_check)); //search
        }
        board.pop(); //unmake move

        //make sure we don't have to stop
        if (search_aborted) {return 0;}

        //alpha beta pruning
        if (value > best_v) {
            //update best move
            best_v = value; 
            best_m = move;   

            //fail high/cut node: this is so good that the opponent wouldn't let us do this
            if(value >= beta) {
                flag = TT_BETA; //fail low
                //update various heuristics (killer, countermove, history)
                if (!move.is_capture()) {
                    killers[1][ply] = killers[0][ply];
                    killers[0][ply] = move;
                    if (prev_move.from_square != NO_SQ && prev_move.to_square != NO_SQ) {
                        countermoves[board.turn][prev_move.from_square][prev_move.to_square] = move;
                    }
                    history[board.turn][move.piece][move.to_square] += depth*depth;
                    //age the histories
                    if (history[board.turn][move.piece][move.to_square] > MAX_HISTORY_V) {
                        for (int c = WHITE; c <= BLACK; c++) {
                            for (int p = PAWN_I; p <= KING_I; p++) {
                                for (int s = 0; s < 64; s++) {
                                    history[c][p][s] /= 2;
                                }
                            }  
                        }
                    }
                }
                break; //cutoff
            }

            //this is good so it is our new minimium
            if (value > alpha) {
                alpha = value;
                flag = TT_EXACT; //we were in alpha-beta bounds
                update_pv(move, ply);
            }
        }       
    }
    
    //check for stalemate and checkmate
    if (legal_moves == 0) {
        //-MATE because current player does not want to get checkmated + ply (so we look for fastest mate)
        if(in_check) {return -MATE_V + ply;}
        //STALEMATE
        else {return DRAW_V;}
    }

    store_tt(board, best_v, best_m, depth, flag, ply);
    
    return best_v;
}
//iterative deepening loop
inline void Engine::iterative_deepening(Board& board) {
    Moves best_move = Moves(); //holds best move from previous play
    start_time = steady_clock::now();   
    for (auto move : board.generate_psuedolegal_moves()) {
        if (!allowed_root_move(move)) {continue;}
        board.push(move);
        bool legal = !board.in_check(board.turn^1);
        board.pop();
        if (legal) {
            best_move = move;
            break;
        }
    }
    int alpha = -MAX_V, beta = MAX_V;
    int value = 0;
    int delta_v = 10;
    for (int depth = 1; best_move.from_square != NO_SQ && depth <= search_depth; depth++) {
        //check engine limits
        if (check_limits()) {break;}
        //don't use aspiration windows at low depths
        if (depth <= 5) {
           value = negamax(board, alpha, beta, depth);
        }
        else {
            while (true) {
                const int lowerbound = max(alpha, value - delta_v);
                const int upperbound = min(beta, value + delta_v);
                value = negamax(board, lowerbound, upperbound, depth);
                if (search_aborted || (value > lowerbound && value < upperbound) ||
                    (lowerbound == alpha && upperbound == beta)) {
                    break;
                }
                delta_v = min(delta_v + delta_v / 2, 2 * MAX_V);
            }
        }

        if (search_aborted) {break;}
        int elapsed_time = duration_cast<milliseconds>(steady_clock::now() - start_time).count();

        //print uci info
        ostringstream output;
        output << "info";
        if (value < -MATE_V+MAX_DEPTH+1) {output << " score mate " << (int)((-MATE_V-value)/2);}
        else if (value > MATE_V-MAX_DEPTH-1) {output << " score mate " << (int)((MATE_V-value+1)/2);}
        else {output << " score cp " << value;}
        output << " depth " << depth;
        output << " time " << elapsed_time;
        output << " nodes " << nodes;
        output << " pv ";

        // loop over the moves within a PV line
        if (pv_len[0] > 0) {best_move = pv[0][0];}
        for (int count = 0; count < pv_len[0]; count++){
            // print PV move
            output << to_uci(pv[0][count]) << "  ";
        }     
        send_uci(output.str());
        if (active_limits.mate > 0 && value > MATE_V-MAX_DEPTH-1 &&
            (MATE_V-value+1)/2 <= active_limits.mate) {break;}
    }
    //bestmove for uci

    {
        unique_lock<mutex> lock(search_mutex);
        search_changed.wait(lock, [this] {return stop || (!active_limits.infinite && !pondering);});
    }
    send_uci("info nodes " + to_string(nodes));
    send_uci("bestmove " + (best_move.from_square == NO_SQ ? string("0000") : to_uci(best_move)));
}

void Engine::search(Board& board, EngineLimits &limits) {
    //reset important values
    active_limits = limits;
    nodes = 0;
    search_aborted = false;
    reset();
    //infinite
    search_depth = MAX_DEPTH-1;
    time_for_move = MAX_TIME;
    if (limits.depth != 0) {
        search_depth = min(limits.depth, MAX_DEPTH-1);
    }
    if (limits.mate > 0) {
        search_depth = min(search_depth, static_cast<int>(min<int64_t>(2LL * limits.mate, MAX_DEPTH-1)));
    }
    if (limits.move_time >= 0) {
        time_for_move = limits.move_time;
    }
    else if (limits.co_time[board.turn] >= 0) {
        //there are no moves until next time control (ie. sudden death): use TIME_DIVIDER
        int divider;
        limits.moves_to_go == 0 ? divider = TIME_DIVIDER : divider = limits.moves_to_go;
        
        int64_t budget = limits.co_time[board.turn]/divider - OVERHEAD_TIME;
        //add on increment if we can
        if (limits.co_time[board.turn] > limits.co_inc[board.turn]) {budget += limits.co_inc[board.turn];}
        time_for_move = static_cast<int>(min<int64_t>(budget, max(0, limits.co_time[board.turn] - OVERHEAD_TIME)));

    }
    time_for_move = max(time_for_move, 0);


    iterative_deepening(board);
}
